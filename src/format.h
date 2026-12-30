// Everything the decoder needs: syntax, prediction, reconstruction and loop filters.
#include "common.h"

// kinds of syntax element, each with its own statistics
enum {
  E_SPLIT,
  E_BT,
  E_SKIP,
  E_MIDX,
  E_INTRA,
  E_MERGE,
  E_BI,
  E_REF,
  E_MVZ,
  E_MVN,
  E_TXS,
  E_CBFY,
  E_CBFC,
  E_IMPM,
  E_IM,
  E_CM,
  E_LAST,
  E_SIG,
  E_G1,
  E_G2,
  E_REM,
  E_SIGC,
  E_G1C,
  E_ALFM,
  E_ALFSB,
  E_ALFC,
  E_ALFMAP,
  E_HDR,
  E_SNOW = 29 // 28 is unused
};

typedef struct {
  int nf;
  uint8_t map[25];
  int16_t c[25][12];
  int con[2];
  int16_t cc[2][6];
} Alf;

typedef struct {
  Mot m[6];
  int n;
} Hist;

typedef struct {
  Coder c;
  Pic *dpb[256];
  int nd;
  Pic *cur;
  Pic *ref[NREF];
  int nr;
  int intra_only, layer, qp, cq;
  float step, stepc;
  Info *g;
  int16_t L[3][SB * SB];
  Hist h;
  uint8_t *ev, *eh;
  Alf alf[4];
  int nalf;
  uint8_t *alfsb[3];
  int bx, by, bw, bh, sub; // block being predicted piece by piece; sub<0 = whole
} Codec;

#define G(C, x, y) (&(C)->g[((y) >> 3) * GW + ((x) >> 3)])
static Info NONE;

static inline Info *nb(Codec *C, int x, int y) {
  if (x < 0 || y < 0 || x >= W || y >= H)
    return &NONE;
  Info *i = G(C, x, y);
  return i->done ? i : &NONE;
}

static Codec *codec_new(void) {
  Codec *C = calloc(1, sizeof *C);
  C->g = calloc(GW * GH, sizeof(Info));
  C->ev = calloc(GW * GH, 1);
  C->eh = calloc(GW * GH, 1);
  for (int i = 0; i < 3; i++)
    C->alfsb[i] = calloc(GW * GH, 1);
  C->sub = -1;
  coder_reset(&C->c);
  NONE.m.ref[0] = NONE.m.ref[1] = -1;
  return C;
}

static void setg(Codec *C, int x, int y, int w, int h, const Info *v) {
  for (int j = y; j < y + h; j += 8) {
    Info *p = G(C, x, j);
    for (int i = 0; i < w; i += 8)
      p[i >> 3] = *v;
  }
}

static void cleardone(Codec *C, int x, int y, int w, int h) {
  for (int j = y; j < y + h; j += 8) {
    Info *p = G(C, x, j);
    for (int i = 0; i < w; i += 8)
      p[i >> 3].done = 0;
  }
}

#define TXMIN 8 // smallest block that may be split into smaller transforms

// ---------- coefficients ----------
typedef struct {
  int sc, pl, inter, sz, nbc;
} CC;

static const uint8_t DQ[64] = {0, 1, 2, 2, 3, 3, 3, 4, 4, 4, 4, 4, 5, 5, 5, 5, 5, 5, 5, 5, 6, 6,
                               6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
                               7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7};

static inline int AB(int v) {
  return v < 0 ? -v : v;
}

static inline void sigctx(const int16_t *l, int x, int y, int cw, int ch, int i, int last,
                          const CC *q, int *cx, int *g) {
  int a = x + 1 < cw ? AB(l[1]) : 0, b = x + 2 < cw ? AB(l[2]) : 0, c = y + 1 < ch ? AB(l[SB]) : 0,
      d = y + 2 < ch ? AB(l[2 * SB]) : 0, e = (x + 1 < cw && y + 1 < ch) ? AB(l[SB + 1]) : 0;
  int f = (x + 2 < cw && y + 1 < ch ? AB(l[SB + 2]) : 0) +
          (x + 1 < cw && y + 2 < ch ? AB(l[2 * SB + 1]) : 0) + (x + 3 < cw ? AB(l[3]) : 0) +
          (y + 3 < ch ? AB(l[3 * SB]) : 0);
  int s = MIN(a, 4) + MIN(b, 4) + MIN(c, 4) + MIN(d, 4) + MIN(e, 4),
      nz = (a > 0) + (b > 0) + (c > 0) + (d > 0) + (e > 0), dg = DQ[x + y];
  int k = q->sc * 2 + q->pl;            // 0..7
  cx[0] = (k * 8 + dg) * 8 + MIN(s, 7); // 512
  cx[1] = (k * 8 + MIN(y, 7)) * 8 + MIN(x, 7);
  cx[2] = ((q->pl * 2 + q->inter) * 21 + s) * 6 + nz;         // 504
  cx[3] = ((q->pl * 8 + dg) * 7 + MIN(f, 6)) * 5 + MIN(s, 4); // 560
  cx[4] = ((q->pl * 4 + MIN(s, 3)) * 8 + (i * 8 / (last + 1))) * 8 + DQ[MIN(last, 63)];
  cx[5] = (((q->pl * 2 + q->inter) * 4 + q->nbc) * 8 + dg) * 4 + MIN(MIN(a, 2) + MIN(c, 2), 3);
  *g = q->pl * 8 + dg;
}

static void coefs(Codec *C, int16_t *l, int cw, int ch, const CC *q) {
  Coder *c = &C->c;
  const uint16_t *s = SCAN[ilog2(cw)][ilog2(ch)];
  int n = cw * ch, last = 0, dec = c->mode == DEC;
  if (!dec)
    for (int i = n - 1; i >= 0; i--)
      if (l[(s[i] >> 8) * SB + (s[i] & 255)]) {
        last = i;
        break;
      }
  last = num(c, E_LAST, q->sc * 4 + q->pl * 2 + q->inter, last);
  if (dec && last >= n)
    last = n - 1;
  int esig = q->pl ? E_SIGC : E_SIG, eg = q->pl ? E_G1C : E_G1;
  for (int i = last; i >= 0; i--) {
    int x = s[i] & 255, y = s[i] >> 8, cx[6], g;
    int16_t *p = l + y * SB + x;
    int v = dec ? 0 : AB(*p);
    sigctx(p, x, y, cw, ch, i, last, q, cx, &g);
    int z = i == last ? 1 : bitn(c, esig, g, v > 0, 6, cx);
    if (!z)
      continue;
    int m = 1;
    if (bitn(c, eg, g, v > 1, 6, cx)) {
      m = 2;
      if (bitn(c, E_G2, g, v > 2, 6, cx)) {
        m = 3 + num(c, E_REM, q->pl * 3 + MIN(cx[0] & 7, 2), v - 3);
      }
    }
    int sg = raw(c, !dec && *p < 0);
    if (dec)
      *p = sg ? -m : m;
  }
}

static inline CC mkcc(Codec *C, Info *I, int pl, int w, int h, int x, int y) {
  CC q;
  int l = (ilog2(w) + ilog2(h)) / 2;
  q.sc = clampi(l - 2, 0, 3);
  q.pl = pl > 0;
  q.inter = !I->intra;
  q.sz = 0;
  Info *a = nb(C, x - 1, y), *b = nb(C, x, y - 1);
  int m = pl == 0 ? 15 : pl == 1 ? 16 : 32;
  q.nbc = ((a->cbf & m) != 0) + ((b->cbf & m) != 0) + (C->intra_only);
  if (q.nbc > 3)
    q.nbc = 3;
  return q;
}

// ---------- motion candidates ----------
static int mot_eq(const Mot *a, const Mot *b) {
  for (int i = 0; i < 2; i++) {
    if (a->ref[i] != b->ref[i])
      return 0;
    if (a->ref[i] >= 0 && (a->mv[i][0] != b->mv[i][0] || a->mv[i][1] != b->mv[i][1]))
      return 0;
  }
  return 1;
}

static void mvclip(int16_t *mv, int x, int y, int w, int h) {
  mv[0] = clampi(mv[0], (-x - w - 8) * 4, (W - x + 8) * 4);
  mv[1] = clampi(mv[1], (-y - h - 8) * 4, (H - y + 8) * 4);
}

#define NMERGE 7

static int cands(Codec *C, int x, int y, int w, int h, Mot *o) {
  int n = 0;
  const int px[6] = {x - 1, x + w - 1, x + w, x - 1, x - 1, x + w / 2},
            py[6] = {y + h - 1, y - 1, y - 1, y + h, y - 1, y - 1};
#define ADD(M)                                                                                     \
  do {                                                                                             \
    Mot t_ = M;                                                                                    \
    for (int q_ = 0; q_ < 2; q_++)                                                                 \
      if (t_.ref[q_] >= 0)                                                                         \
        mvclip(t_.mv[q_], x, y, w, h);                                                             \
    int k_;                                                                                        \
    for (k_ = 0; k_ < n; k_++)                                                                     \
      if (mot_eq(&o[k_], &t_))                                                                     \
        break;                                                                                     \
    if (k_ == n && n < NMERGE)                                                                     \
      o[n++] = t_;                                                                                 \
  } while (0)
  for (int i = 0; i < 5 && n < 4; i++) {
    Info *b = nb(C, px[i], py[i]);
    if (b->done && !b->intra)
      ADD(b->m);
  }
  Pic *col = C->nr > 1 ? C->ref[1] : C->ref[0];
  int cp = C->cur->poc;
  for (int k = 0; k < 2; k++) {
    int cx = MIN(k ? x + w / 2 : x + w, W - 1), cy = MIN(k ? y + h / 2 : y + h, H - 1);
    TMv *t = &col->tm[(cy >> 3) * GW + (cx >> 3)];
    if (t->dpoc) {
      Mot m;
      for (int i = 0; i < 2; i++) {
        m.ref[i] = -1;
        m.mv[i][0] = m.mv[i][1] = 0;
        if (i < C->nr) {
          int d = C->ref[i]->poc - cp;
          m.ref[i] = i;
          for (int j = 0; j < 2; j++)
            m.mv[i][j] = clampi(t->mv[j] * d / t->dpoc, -8000, 8000);
        }
      }
      ADD(m);
    }
  }
  for (int i = C->h.n - 1; i >= 0 && n < NMERGE - 1; i--)
    ADD(C->h.m[i]);
  if (n > 1 && n < NMERGE && C->nr > 1) { // combine first two
    Mot m = o[0];
    int a = o[0].ref[0] >= 0 ? 0 : 1, b = o[1].ref[1] >= 0 ? 1 : 0;
    m.ref[0] = o[0].ref[a];
    m.mv[0][0] = o[0].mv[a][0];
    m.mv[0][1] = o[0].mv[a][1];
    m.ref[1] = o[1].ref[b];
    m.mv[1][0] = o[1].mv[b][0];
    m.mv[1][1] = o[1].mv[b][1];
    ADD(m);
  }
  Mot z = {{{0, 0}, {0, 0}}, {0, C->nr > 1 ? 1 : -1}};
  ADD(z);
  for (int r = 0; r < C->nr && n < NMERGE; r++) {
    Mot u = {{{0, 0}, {0, 0}}, {r, -1}};
    ADD(u);
  }
  while (n < NMERGE) {
    o[n] = o[n - 1];
    n++;
  }
  return n;
}

static void mvpred(Codec *C, const Mot *c, int n, int r, int16_t *mv) {
  for (int i = 0; i < n; i++)
    for (int k = 0; k < 2; k++)
      if (c[i].ref[k] == r) {
        mv[0] = c[i].mv[k][0];
        mv[1] = c[i].mv[k][1];
        return;
      }
  for (int i = 0; i < n; i++)
    for (int k = 0; k < 2; k++)
      if (c[i].ref[k] >= 0) {
        int d = C->ref[c[i].ref[k]]->poc - C->cur->poc, e = C->ref[r]->poc - C->cur->poc;
        mv[0] = clampi(c[i].mv[k][0] * e / d, -8000, 8000);
        mv[1] = clampi(c[i].mv[k][1] * e / d, -8000, 8000);
        return;
      }
  mv[0] = mv[1] = 0;
}

static void hist_add(Hist *h, const Mot *m) {
  int k;
  for (k = 0; k < h->n; k++)
    if (mot_eq(&h->m[k], m))
      break;
  if (k == h->n) {
    if (h->n < 6) {
      h->n++;
    } else
      k = 0;
  }
  for (; k < h->n - 1; k++)
    h->m[k] = h->m[k + 1];
  h->m[h->n - 1] = *m;
}

// ---------- block syntax ----------
static int spread(Codec *C, const Mot *c, int n, int r,
                  const int16_t *p) { // how far the other candidates are from the prediction
  int best = 1 << 20, seen = 0;
  for (int i = 0; i < n; i++)
    for (int k = 0; k < 2; k++)
      if (c[i].ref[k] == r) {
        int d = AB(c[i].mv[k][0] - p[0]) + AB(c[i].mv[k][1] - p[1]);
        if (!seen++)
          continue;
        if (d && d < best)
          best = d;
      }
  return seen < 2          ? 0
         : best == 1 << 20 ? 1
         : best < 3        ? 2
         : best < 7        ? 3
         : best < 15       ? 4
         : best < 40       ? 5
                           : 6;
}

static int mvnum(Coder *c, int v, int cs, int cl, int co) {
  int k = 0, dec = c->mode == DEC, vk = dec ? 0 : ilog2(v + 1);
  while (k < 14 && BIT(c, E_MVN, MIN(k, 7), vk > k, cs * 15 + k, cl * 15 + k, co * 15 + k,
                       (cs * 4 + MIN(co, 3)) * 15 + k))
    k++;
  int r = 1;
  for (int i = k - 1; i >= 0; i--) {
    int b = dec ? 0 : ((v + 1) >> i) & 1;
    b = i >= k - 2 ? BIT(c, E_MVN, 8 + (k - 1 - i), b, 512 + k * 4 + (i == k - 1 ? 0 : 2 + (r & 1)),
                         512 + (cl * 15 + k) * 4 + (i == k - 1 ? 0 : 2 + (r & 1)))
                   : raw(c, b);
    r = r * 2 + b;
  }
  return r - 1;
}

static int mvcomp(Coder *c, int v, int sz, int bi, int cs, int lay, int co) {
  int a = AB(v);
  if (!BIT(c, E_MVZ, 0, a > 0, cs * 8 + co, sz + 8 * bi, lay * 8 + co, cs * 8 + lay))
    return 0;
  a = 1 + mvnum(c, a - 1, cs, lay * 2 + bi, co);
  return raw(c, v < 0) ? -a : a;
}

static void leaf_code(Codec *C, Info *I, int x, int y, int w, int h) {
  Coder *c = &C->c;
  int dec = c->mode == DEC;
  Info *a = nb(C, x - 1, y + h - 1), *b = nb(C, x + w - 1, y - 1);
  int sz = ilog2(w) + ilog2(h) - 6, lay = MIN(C->layer, 5);
  Mot cd[NMERGE];
  int nc = 0;
  if (dec) {
    memset(I, 0, sizeof *I);
    I->m.ref[0] = I->m.ref[1] = -1;
  }
  I->w8 = w >> 3;
  I->h8 = h >> 3;
  if (!C->intra_only) {
    nc = cands(C, x, y, w, h, cd);
    int k = a->skip + b->skip;
    I->skip = BIT(c, E_SKIP, 0, I->skip, k * 8 + sz, k * 8 + lay,
                  k * 49 + MIN(a->w8, 6) * 7 + MIN(b->h8, 6), lay * 8 + sz);
    if (I->skip)
      I->merge = 1, I->intra = 0;
    else {
      I->intra = BIT(c, E_INTRA, 0, I->intra, (a->intra + b->intra) * 8 + sz, lay * 8 + sz);
      if (!I->intra)
        I->merge = BIT(c, E_MERGE, 0, I->merge, sz, (a->merge + b->merge) * 8 + lay);
    }
    if (!I->intra) {
      if (I->merge) {
        int m = dec ? 0 : I->midx, i = 0;
        while (i < NMERGE - 1 &&
               BIT(c, E_MIDX, 0, m > i, i, i * 8 + sz + 8, i * 8 + lay + 64, i * 2 + I->skip + 128))
          i++;
        I->midx = i;
        I->m = cd[i];
      } else {
        int nr = C->nr, bi = I->m.ref[1] >= 0;
        if (nr > 1)
          bi = BIT(c, E_BI, 0, bi, sz, (a->m.ref[1] >= 0) * 3 + (b->m.ref[1] >= 0) + 8 * lay);
        else
          bi = 0;
        for (int k = 0; k <= bi; k++) {
          int r = dec ? 0 : I->m.ref[k], i = 0;
          while (i < nr - 1 &&
                 BIT(c, E_REF, 0, r > i, i * 4 + bi * 2 + k, i * 32 + lay * 4 + bi * 2 + k + 16,
                     (i * 8 + (a->m.ref[0] == i || a->m.ref[1] == i) * 2 +
                      (b->m.ref[0] == i || b->m.ref[1] == i)) *
                             4 +
                         bi * 2 + k + 120))
            i++;
          I->m.ref[k] = i;
          int16_t p[2];
          mvpred(C, cd, nc, i, p);
          int cs = spread(C, cd, nc, i, p), co = 0;
          for (int j = 0; j < 2; j++) {
            int d = mvcomp(c, I->m.mv[k][j] - p[j], sz, bi, cs, lay, co);
            co = !d ? 1 : MIN(2 + ilog2(AB(d)), 7);
            if (dec)
              I->m.mv[k][j] = clampi(p[j] + d, -32000, 32000);
          }
          if (dec)
            mvclip(I->m.mv[k], x, y, w, h);
        }
        if (!bi)
          I->m.ref[1] = -1;
      }
    }
  } else
    I->intra = 1;
  if (I->intra) {
    I->m.ref[0] = I->m.ref[1] = -1;
    int la = a->intra ? a->imode : 1, lb = b->intra ? b->imode : 1, m0 = la, m1 = lb;
    if (m0 == m1)
      m1 = m0 == 1 ? 0 : 1;
    int m2 = m0 != 1 && m1 != 1 ? 1 : m0 != 0 && m1 != 0 ? 0 : 26;
    int m = I->imode;
    if (BIT(c, E_IMPM, 0, m == m0 || m == m1 || m == m2, sz, 8 + (la == lb))) {
      if (BIT(c, E_IMPM, 1, m == m0, 16 + (la == lb), 20 + sz))
        m = m0;
      else
        m = BIT(c, E_IMPM, 2, m == m1, 32) ? m1 : m2;
    } else {
      int t = 1;
      for (int i = 5; i >= 0; i--)
        t = t * 2 + BIT(c, E_IM, 0, (m >> i) & 1, t, 128 + t + 64 * (sz > 2));
      m = MIN(t - 64, 34);
    }
    I->imode = m;
    int cm = I->cmode;
    if (BIT(c, E_CM, 0, cm != 3, 0, 1 + sz))
      cm = BIT(c, E_CM, 1, cm != 0, 16, 17 + sz) ? 1 : 0;
    else
      cm = 3;
    I->cmode = cm;
  }
  if (I->skip) {
    I->cbf = 0;
    I->txs = 0;
    return;
  }
  I->txs = (w >= TXMIN && h >= TXMIN)
               ? BIT(c, E_TXS, 0, I->txs, sz + 8 * I->intra, lay * 2 + I->intra + 16)
               : 0;
  int cbf = I->cbf, o = 0, tw = w >> I->txs, th = h >> I->txs, nt = I->txs ? 4 : 1;
  int na = (a->cbf & 15) != 0, nbb = (b->cbf & 15) != 0, uv = (cbf >> 4) & 3;
  int cu = BIT(c, E_CBFC, 0, uv & 1, sz + 8 * I->intra,
               ((a->cbf >> 4) & 1) + ((b->cbf >> 4) & 1) + 3 * lay + 16);
  int cv = BIT(c, E_CBFC, 1, uv >> 1, cu * 16 + sz + 8 * I->intra + 64,
               cu * 32 + ((a->cbf >> 5) & 1) + ((b->cbf >> 5) & 1) + 3 * lay + 100);
  uv = cu | cv << 1;
  for (int i = 0; i < nt; i++) {
    o |= BIT(c, E_CBFY, 0, (cbf >> i) & 1, sz + 8 * I->intra + 16 * I->txs,
             (na + nbb) * 8 + lay + 32 * (o != 0) + 64 * I->txs + 64,
             (uv > 0) * 16 + I->intra * 8 + sz + 200 + 32 * i)
         << i;
  }
  I->cbf = o | uv << 4;
  int sx = x & (SB - 1), sy = y & (SB - 1);
  for (int i = 0; i < nt; i++)
    if (o >> i & 1) {
      CC q = mkcc(C, I, 0, tw, th, x, y);
      coefs(C, C->L[0] + (sy + (i >> 1) * th) * SB + sx + (i & 1) * tw, MIN(tw, 32), MIN(th, 32),
            &q);
    }
  for (int k = 0; k < 2; k++)
    if (uv >> k & 1) {
      CC q = mkcc(C, I, 1 + k, w / 2, h / 2, x, y);
      coefs(C, C->L[1 + k] + (sy / 2) * SB + sx / 2, w / 2, h / 2, &q);
    }
}

static int split_code(Codec *C, int s, int x, int y, int w, int h,
                      int bt) { // 0 none, 1 quad, 2 stacked, 3 side by side
  Coder *c = &C->c;
  Info *a = nb(C, x - 1, y), *b = nb(C, x, y - 1);
  int q = w == h && bt == 0 && w > 8, hs = bt < 2 && h > 8, vs = bt < 2 && w > 8;
  if (!q && !hs && !vs)
    return 0;
  int sz = ilog2(w) + ilog2(h) - 6, sm = (a->done && a->h8 * 8 < h) + (b->done && b->w8 * 8 < w),
      lay = C->intra_only ? 6 : MIN(C->layer, 5);
  if (!BIT(c, E_SPLIT, 0, s != 0, sm * 8 + sz + 32 * bt, lay * 8 + sz + 100 + 64 * bt,
           sm * 64 + lay * 8 + sz + 300))
    return 0;
  if (q && BIT(c, E_SPLIT, 1, s == 1, 600 + sm * 8 + sz, 640 + lay * 8 + sz))
    return 1;
  if (!vs)
    return 2;
  if (!hs)
    return 3;
  int dir = (a->done && a->h8 * 8 < h) - (b->done && b->w8 * 8 < w) + 1;
  return BIT(c, E_BT, 0, s == 3, dir * 8 + sz, 32 + (w > h) * 2 + (w < h) + 4 * bt) ? 3 : 2;
}

// ---------- inter prediction ----------
static inline pel *phref(Codec *C, int r, const int16_t *mv, int x, int y) {
  Pic *f = C->ref[r];
  return f->ph[(mv[1] & 3) * 4 + (mv[0] & 3)] + (y + (mv[1] >> 2)) * f->st[0] + x + (mv[0] >> 2);
}

static void chroma_mc(Codec *C, int r, const int16_t *mv, int pl, int x, int y, int w, int h,
                      int *o) { // o: 14-bit
  Pic *f = C->ref[r];
  int st = f->st[pl];
  const int *a = CF[mv[0] & 7], *b = CF[mv[1] & 7];
  pel *p = f->p[pl] + (y + (mv[1] >> 3) - 1) * st + x + (mv[0] >> 3);
  int t[35 * 32];
  for (int j = 0; j < h + 3; j++)
    for (int i = 0; i < w; i++)
      t[j * 32 + i] = a[0] * p[j * st + i - 1] + a[1] * p[j * st + i] + a[2] * p[j * st + i + 1] +
                      a[3] * p[j * st + i + 2];
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++)
      o[j * 32 + i] = (b[0] * t[j * 32 + i] + b[1] * t[j * 32 + 32 + i] +
                       b[2] * t[j * 32 + 64 + i] + b[3] * t[j * 32 + 96 + i] + 128) >>
                      8;
}

static void pred_inter(Codec *C, const Mot *m, int x, int y, int w, int h, int *P[3],
                       int planes) { // P strides: 64,32,32
  int st = C->cur->st[0];
  if (planes & 1) {
    int *o = P[0];
    if (m->ref[1] < 0) {
      pel *a = phref(C, m->ref[0], m->mv[0], x, y);
      for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++)
          o[j * 64 + i] = clip10((a[j * st + i] + 8) >> 4);
    } else {
      pel *a = phref(C, m->ref[0], m->mv[0], x, y), *b = phref(C, m->ref[1], m->mv[1], x, y);
      for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++)
          o[j * 64 + i] = clip10((a[j * st + i] + b[j * st + i] + 16) >> 5);
    }
  }
  if (planes & 2)
    for (int pl = 1; pl < 3; pl++) {
      int a[32 * 32], b[32 * 32], *o = P[pl];
      chroma_mc(C, m->ref[0], m->mv[0], pl, x / 2, y / 2, w / 2, h / 2, a);
      if (m->ref[1] >= 0) {
        chroma_mc(C, m->ref[1], m->mv[1], pl, x / 2, y / 2, w / 2, h / 2, b);
        for (int j = 0; j < h / 2; j++)
          for (int i = 0; i < w / 2; i++)
            o[j * 32 + i] = clip10((a[j * 32 + i] + b[j * 32 + i] + 16) >> 5);
      } else
        for (int j = 0; j < h / 2; j++)
          for (int i = 0; i < w / 2; i++)
            o[j * 32 + i] = clip10((a[j * 32 + i] + 8) >> 4);
    }
}

static void pred_full(Codec *C, const Mot *m, int x, int y, int w, int h, int *P[3]) {
  pred_inter(C, m, x, y, w, h, P, 3);
}

// ---------- intra prediction ----------
static const int ANG[35] = {0,  0,  32,  26,  21,  17,  13,  9,   5,   2,   0,   -2,
                            -5, -9, -13, -17, -21, -26, -32, -26, -21, -17, -13, -9,
                            -5, -2, 0,   2,   5,   9,   13,  17,  21,  26,  32};

// ref arrays: L[0]=corner, L[1..]=left going down; T[0]=corner, T[1..]=top going right
static inline int avail(Codec *C, int x, int y) { // luma position already decoded?
  if (C->sub >= 0 && x >= C->bx && y >= C->by && x < C->bx + C->bw && y < C->by + C->bh)
    return (y >= C->by + C->bh / 2) * 2 + (x >= C->bx + C->bw / 2) < C->sub;
  return nb(C, x, y)->done;
}

static void intra_ref(Codec *C, int pl, int x, int y, int w, int h, int *L,
                      int *T) { // x,y in plane units
  int s = pl > 0, st = C->cur->st[pl], u = 4;
  pel *p = C->cur->p[pl] + y * st + x;
  int nl = w + h, nt = w + h, have = 0, v = 512;
#define AV(px, py) avail(C, (px) * (1 << s), (py) * (1 << s))
  uint8_t aL[132] = {0}, aT[132] = {0};
  if (x > 0)
    for (int j = 0; j < nl; j += u) {
      if (!AV(x - 1, y + j))
        break;
      for (int k = j; k < MIN(j + u, nl); k++) {
        L[k + 1] = p[k * st - 1];
        aL[k + 1] = 1;
        have = 1;
      }
    }
  if (y > 0)
    for (int i = 0; i < nt; i += u) {
      if (!AV(x + i, y - 1))
        break;
      for (int k = i; k < MIN(i + u, nt); k++) {
        T[k + 1] = p[k - st];
        aT[k + 1] = 1;
        have = 1;
      }
    }
  if (x > 0 && y > 0 && AV(x - 1, y - 1)) {
    L[0] = p[-st - 1];
    aL[0] = 1;
    have = 1;
  }
  if (!have) {
    for (int i = 0; i <= nl; i++)
      L[i] = v;
    for (int i = 0; i <= nt; i++)
      T[i] = v;
    return;
  }
  if (!aL[nl]) {
    int k = nl;
    while (k >= 0 && !aL[k])
      k--;
    if (k >= 0)
      v = L[k];
    else {
      k = 1;
      while (k <= nt && !aT[k])
        k++;
      v = T[k];
    }
    L[nl] = v;
    aL[nl] = 1;
  }
  for (int i = nl - 1; i >= 0; i--)
    if (!aL[i])
      L[i] = L[i + 1];
  T[0] = L[0];
  for (int i = 1; i <= nt; i++)
    if (!aT[i])
      T[i] = T[i - 1];
}

static void intra_pred(int mode, int w, int h, int *L, int *T, int *o, int os, int filt) {
  int LL[132], TT[132], n = w + h;
  if (filt && mode != 0 && w * h >= 64) {
    int d = MIN(AB(mode - 26), AB(mode - 10));
    if (mode == 1 || d > (w * h >= 1024 ? 0 : w * h >= 256 ? 1 : 7)) {
      LL[0] = TT[0] = (L[1] + 2 * L[0] + T[1] + 2) >> 2;
      for (int i = 1; i < n; i++) {
        LL[i] = (L[i - 1] + 2 * L[i] + L[i + 1] + 2) >> 2;
        TT[i] = (T[i - 1] + 2 * T[i] + T[i + 1] + 2) >> 2;
      }
      LL[n] = L[n];
      TT[n] = T[n];
      L = LL;
      T = TT;
    }
  }
  if (mode == 0) {
    int s = 0;
    for (int i = 1; i <= w; i++)
      s += T[i];
    for (int j = 1; j <= h; j++)
      s += L[j];
    s = (s + (w + h) / 2) / (w + h);
    for (int j = 0; j < h; j++)
      for (int i = 0; i < w; i++)
        o[j * os + i] = s;
    if (filt) {
      for (int j = 0; j < h; j++)
        o[j * os] = (L[j + 1] + 3 * s + 2) >> 2;
      for (int i = 0; i < w; i++)
        o[i] = (T[i + 1] + 3 * s + 2) >> 2;
      o[0] = (L[1] + T[1] + 2 * s + 2) >> 2;
    }
    return;
  }
  if (mode == 1) {
    for (int j = 0; j < h; j++)
      for (int i = 0; i < w; i++)
        o[j * os + i] = (h * ((w - 1 - i) * L[j + 1] + (i + 1) * T[w + 1]) +
                         w * ((h - 1 - j) * T[i + 1] + (j + 1) * L[h + 1]) + w * h) /
                        (2 * w * h);
    return;
  }
  int A = ANG[mode], ver = mode >= 18;
  int *M = ver ? T : L, *S = ver ? L : T;
  int bw = ver ? w : h, bh = ver ? h : w, R_[300], *R = R_ + 130;
  for (int i = 0; i <= n; i++)
    R[i] = M[i];
  if (A < 0) {
    int inv = (8192 + (-A) / 2) / (-A);
    for (int i = 1;; i++) {
      int k = (i * inv + 128) >> 8;
      if (i > ((bh * -A) >> 5) + 1)
        break;
      R[-i] = S[MIN(k, n)];
    }
  }
  for (int j = 0; j < bh; j++) {
    int t = (j + 1) * A, ii = t >> 5, f = t & 31;
    for (int i = 0; i < bw; i++) {
      int v = ((32 - f) * R[MIN(i + ii + 1, n)] + f * R[MIN(i + ii + 2, n)] + 16) >> 5;
      if (ver)
        o[j * os + i] = v;
      else
        o[i * os + j] = v;
    }
  }
}

static void cfl(Codec *C, int pl, int x, int y, int w, int h, int *L, int *T,
                int *o) { // x,y,w,h chroma; line fitted on decoded neighbours
  int st = C->cur->st[0];
  pel *p = C->cur->p[0] + 2 * y * st + 2 * x;
  int n = 0;
  int64_t sx = 0, sy = 0, sxx = 0, sxy = 0;
#define LU(i, j)                                                                                   \
  ((p[2 * (j) * st + 2 * (i)] + p[2 * (j) * st + 2 * (i) + 1] + p[(2 * (j) + 1) * st + 2 * (i)] +  \
    p[(2 * (j) + 1) * st + 2 * (i) + 1] + 2) >>                                                    \
   2)
  if (y > 0)
    for (int i = 0; i < w; i++) {
      int a = LU(i, -1), b = T[i + 1];
      n++;
      sx += a;
      sy += b;
      sxx += a * a;
      sxy += a * b;
    }
  if (x > 0)
    for (int j = 0; j < h; j++) {
      int a = LU(-1, j), b = L[j + 1];
      n++;
      sx += a;
      sy += b;
      sxx += a * a;
      sxy += a * b;
    }
  int64_t al = 0, be = 512 << 8;
  if (n) {
    int64_t d = n * sxx - sx * sx;
    if (d > 0)
      al = (n * sxy - sx * sy) * 256 / d;
    al = al < -1024 ? -1024 : al > 1024 ? 1024 : al;
    be = ((sy << 8) - al * sx) / n;
  }
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++)
      o[j * 32 + i] = clip10((int)((al * LU(i, j) + be + 128) >> 8));
}

// ---------- residual reconstruction ----------
static void add_resid(const int16_t *l, int w, int h, float step, int *P, int ps) {
  int cw = MIN(w, 32), ch = MIN(h, 32);
  float c[32 * 32];
  int r[64 * 64];
  for (int y = 0; y < ch; y++)
    for (int x = 0; x < cw; x++)
      c[y * cw + x] = (float)l[y * SB + x] * step;
  idct(c, r, w, w, h);
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++)
      P[y * ps + x] = clip10(P[y * ps + x] + r[y * w + x]);
}

static void store(Pic *f, int pl, int x, int y, int w, int h, const int *P, int ps) {
  pel *d = f->p[pl] + y * f->st[pl] + x;
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++)
      d[j * f->st[pl] + i] = P[j * ps + i];
}

static void leaf_recon(Codec *C, Info *I, int x, int y, int w, int h) {
  int A[64 * 64], B[32 * 32], D[32 * 32], *P[3] = {A, B, D};
  int sx = x & 63, sy = y & 63, tw = w >> I->txs, th = h >> I->txs, nt = I->txs ? 4 : 1;
  if (!I->intra) {
    pred_full(C, &I->m, x, y, w, h, P);
    for (int i = 0; i < nt; i++)
      if (I->cbf >> i & 1)
        add_resid(C->L[0] + (sy + (i >> 1) * th) * SB + sx + (i & 1) * tw, tw, th, C->step,
                  A + (i >> 1) * th * 64 + (i & 1) * tw, 64);
    store(C->cur, 0, x, y, w, h, A, 64);
  } else {
    int L[132], T[132];
    C->bx = x;
    C->by = y;
    C->bw = w;
    C->bh = h;
    for (int i = 0; i < nt; i++) {
      int ox = (i & 1) * tw, oy = (i >> 1) * th;
      C->sub = I->txs ? i : -1;
      intra_ref(C, 0, x + ox, y + oy, tw, th, L, T);
      intra_pred(I->imode, tw, th, L, T, A, 64, 1);
      if (I->cbf >> i & 1)
        add_resid(C->L[0] + (sy + oy) * SB + sx + ox, tw, th, C->step, A, 64);
      store(C->cur, 0, x + ox, y + oy, tw, th, A, 64);
    }
    C->sub = -1;
    for (int k = 1; k < 3; k++) {
      intra_ref(C, k, x / 2, y / 2, w / 2, h / 2, L, T);
      if (I->cmode == 3)
        cfl(C, k, x / 2, y / 2, w / 2, h / 2, L, T, P[k]);
      else
        intra_pred(I->cmode == 1 ? 0 : I->imode, w / 2, h / 2, L, T, P[k], 32, 0);
    }
  }
  for (int k = 1; k < 3; k++) {
    if (I->cbf >> (3 + k) & 1)
      add_resid(C->L[k] + (sy / 2) * SB + sx / 2, w / 2, h / 2, C->stepc, P[k], 32);
    store(C->cur, k, x / 2, y / 2, w / 2, h / 2, P[k], 32);
  }
}

static void leaf_done(Codec *C, Info *I, int x, int y, int w, int h) {
  I->done = 1;
  setg(C, x, y, w, h, I);
  if (!I->intra)
    hist_add(&C->h, &I->m);
}

// ---------- loop filters ----------
static const uint8_t TC[54] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  0,  0,  0,  0,  0,  0,  0,  0,
                               1, 1, 1, 1, 1, 1, 1, 1, 1, 2,  2,  2,  2,  3,  3,  3,  3,  4,
                               4, 4, 5, 5, 6, 6, 7, 8, 9, 10, 11, 13, 14, 16, 18, 20, 22, 24};

static int beta(int q) {
  return q < 16 ? 0 : q <= 28 ? q - 10 : 2 * q - 38;
}

static void edge(pel *p, int s, int a, int tc,
                 int be) { // 8 samples along a, step s across; decided per 4
  for (int k = 0; k < 8; k += 4, p += 4 * a) {
#define Q(i, l) p[(i) * s + (l) * a]
    int dp0 = AB(Q(-3, 0) - 2 * Q(-2, 0) + Q(-1, 0)), dp3 = AB(Q(-3, 3) - 2 * Q(-2, 3) + Q(-1, 3)),
        dq0 = AB(Q(2, 0) - 2 * Q(1, 0) + Q(0, 0)), dq3 = AB(Q(2, 3) - 2 * Q(1, 3) + Q(0, 3));
    if (dp0 + dq0 + dp3 + dq3 >= be)
      continue;
    int st = 1;
    for (int l = 0; l < 4; l += 3) {
      int d = l ? dp3 + dq3 : dp0 + dq0;
      if (!(2 * d < (be >> 2) && AB(Q(-4, l) - Q(-1, l)) + AB(Q(3, l) - Q(0, l)) < (be >> 3) &&
            AB(Q(-1, l) - Q(0, l)) < ((5 * tc + 1) >> 1)))
        st = 0;
    }
    int ep = dp0 + dp3 < ((be + (be >> 1)) >> 3), eq = dq0 + dq3 < ((be + (be >> 1)) >> 3);
    for (int l = 0; l < 4; l++) {
      int p3 = Q(-4, l), p2 = Q(-3, l), p1 = Q(-2, l), p0 = Q(-1, l), q0 = Q(0, l), q1 = Q(1, l),
          q2 = Q(2, l), q3 = Q(3, l);
      if (st) {
#define LM(v, o) clampi(v, (o) - 2 * tc, (o) + 2 * tc)
        Q(-1, l) = LM((p2 + 2 * p1 + 2 * p0 + 2 * q0 + q1 + 4) >> 3, p0);
        Q(-2, l) = LM((p2 + p1 + p0 + q0 + 2) >> 2, p1);
        Q(-3, l) = LM((2 * p3 + 3 * p2 + p1 + p0 + q0 + 4) >> 3, p2);
        Q(0, l) = LM((p1 + 2 * p0 + 2 * q0 + 2 * q1 + q2 + 4) >> 3, q0);
        Q(1, l) = LM((p0 + q0 + q1 + q2 + 2) >> 2, q1);
        Q(2, l) = LM((p0 + q0 + q1 + 3 * q2 + 2 * q3 + 4) >> 3, q2);
      } else {
        int d = (9 * (q0 - p0) - 3 * (q1 - p1) + 8) >> 4;
        if (AB(d) >= 10 * tc)
          continue;
        d = clampi(d, -tc, tc);
        Q(-1, l) = clip10(p0 + d);
        Q(0, l) = clip10(q0 - d);
        if (ep)
          Q(-2, l) = clip10(p1 + clampi((((p2 + p0 + 1) >> 1) - p1 + d) >> 1, -(tc >> 1), tc >> 1));
        if (eq)
          Q(1, l) = clip10(q1 + clampi((((q2 + q0 + 1) >> 1) - q1 - d) >> 1, -(tc >> 1), tc >> 1));
      }
    }
  }
}

static int bstr(Codec *C, Info *a, Info *b, int same) {
  if (a->intra || b->intra)
    return 2;
  if ((a->cbf & 15) || (b->cbf & 15))
    return 1;
  if (same)
    return 0;
  int d = 0;
  for (int i = 0; i < 2; i++) {
    if (a->m.ref[i] != b->m.ref[i])
      return 1;
    if (a->m.ref[i] >= 0)
      d |= AB(a->m.mv[i][0] - b->m.mv[i][0]) >= 4 || AB(a->m.mv[i][1] - b->m.mv[i][1]) >= 4;
  }
  return d;
}

static void deblock(Codec *C) {
  Pic *f = C->cur;
  int st = f->st[0];
  for (int dir = 0; dir < 2; dir++) {
    uint8_t *E = dir ? C->eh : C->ev;
    for (int y = 0; y < H; y += 8)
      for (int x = 0; x < W; x += 8) {
        int k = (y >> 3) * GW + (x >> 3);
        if (!E[k])
          continue;
        Info *b = &C->g[k], *a = b - (dir ? GW : 1);
        int bs = bstr(C, a, b, E[k] == 2);
        if (!bs)
          continue;
        int q = C->qp, tc = TC[clampi(q + 2 * (bs - 1), 0, 53)] * 4,
            be = beta(clampi(q, 0, 51)) * 4;
        if (dir)
          edge(f->p[0] + y * st + x, st, 1, tc, be);
        else
          edge(f->p[0] + y * st + x, 1, st, tc, be);
        if (bs == 2 && !(dir ? y & 15 : x & 15))
          for (int pl = 1; pl < 3; pl++) {
            int s = f->st[pl], A = dir ? s : 1, L = dir ? 1 : s;
            pel *p = f->p[pl] + (y / 2) * s + x / 2;
            for (int l = 0; l < 4; l++, p += L) {
              int d = clampi((((p[0] - p[-A]) * 4) + p[-2 * A] - p[A] + 4) >> 3, -tc, tc);
              p[-A] = clip10(p[-A] + d);
              p[0] = clip10(p[0] - d);
            }
          }
      }
  }
}

static void mark_edges(Codec *C, Info *I, int x, int y, int w, int h) {
  int k = (y >> 3) * GW + (x >> 3);
  for (int j = 0; j < h >> 3; j++)
    for (int i = 0; i < w >> 3; i++)
      C->ev[k + j * GW + i] = C->eh[k + j * GW + i] = 0;
  if (I->txs && w >= 16 && h >= 16) {
    for (int j = 0; j < h >> 3; j++)
      C->ev[k + j * GW + (w >> 4)] = 2;
    for (int i = 0; i < w >> 3; i++)
      C->eh[k + (h >> 4) * GW + i] = 2;
  }
  if (x)
    for (int j = 0; j < h >> 3; j++)
      C->ev[k + j * GW] = 1;
  if (y)
    for (int i = 0; i < w >> 3; i++)
      C->eh[k + i] = 1;
}

// adaptive Wiener filter: 7x7 diamond (12 symmetric pairs), 25 texture classes per 4x4
static const int8_t AX[12] = {0, -1, 0, 1, -2, -1, 0, 1, 2, -3, -2, -1},
                    AY[12] = {-3, -2, -2, -2, -1, -1, -1, -1, -1, 0, 0, 0};
static const int8_t BX[6] = {0, -1, 0, 1, -2, -1}, BY[6] = {-2, -1, -1, -1, 0, 0};

static void alf_classes(const pel *p, int st, uint8_t *cl) { // W/4 x H/4, class | transpose<<5
  int w = W / 4, h = H / 4;
  int *s = malloc(sizeof(int) * 4 * (w + 2) * (h + 2));
  for (int y = -1; y <= h; y++)
    for (int x = -1; x <= w; x++) {
      int v = 0, hh = 0, a = 0, b = 0;
      const pel *q = p + y * 4 * st + x * 4;
      for (int j = 0; j < 4; j++)
        for (int i = j & 1; i < 4; i += 2) {
          const pel *r = q + j * st + i;
          int c = 2 * r[0];
          v += AB(c - r[-st] - r[st]);
          hh += AB(c - r[-1] - r[1]);
          a += AB(c - r[-st - 1] - r[st + 1]);
          b += AB(c - r[-st + 1] - r[st - 1]);
        }
      int *o = s + 4 * ((y + 1) * (w + 2) + x + 1);
      o[0] = v;
      o[1] = hh;
      o[2] = a;
      o[3] = b;
    }
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      int g[4] = {0};
      for (int j = 0; j < 3; j++)
        for (int i = 0; i < 3; i++)
          for (int k = 0; k < 4; k++)
            g[k] += s[4 * ((y + j) * (w + 2) + x + i) + k];
      int hi = MAX(g[0], g[1]), lo = MIN(g[0], g[1]), di = MAX(g[2], g[3]), dl = MIN(g[2], g[3]),
          dir;
      int hv = (int64_t)hi * dl > (int64_t)di * lo;
      int a = hv ? hi : di, b = hv ? lo : dl;
      dir = 2 * a <= 3 * b ? 0 : (hv ? 1 : 3) + (2 * a > 9 * b);
      int act = (g[0] + g[1]) / 36; /* mean gradient, 10-bit */
      int q = act < 2 ? 0 : act < 4 ? 1 : act < 8 ? 2 : act < 18 ? 3 : 4;
      int tr = hv ? g[0] > g[1] : g[2] > g[3];
      cl[y * w + x] = (dir * 5 + q) | tr << 5;
    }
  free(s);
}

static inline void alf_off(int st, int o[2][12]) {
  for (int k = 0; k < 12; k++) {
    o[0][k] = AY[k] * st + AX[k];
    o[1][k] = AX[k] * st + AY[k];
  }
}

static void alf_luma(Codec *C, const Alf *A, const pel *src, const uint8_t *cl) {
  Pic *f = C->cur;
  int st = f->st[0], o[2][12];
  alf_off(st, o);
  for (int y = 0; y < H; y += 4)
    for (int x = 0; x < W; x += 4) {
      if (!C->alfsb[0][(y >> 6) * GW + (x >> 6)])
        continue;
      int k = cl[(y / 4) * (W / 4) + x / 4];
      const int16_t *c = A->c[A->map[k & 31]];
      const int *of = o[k >> 5];
      for (int j = y; j < y + 4; j++)
        for (int i = x; i < x + 4; i++) {
          const pel *p = src + j * st + i;
          int v = 0, p0 = 2 * p[0];
          for (int t = 0; t < 12; t++)
            v += c[t] * (p[of[t]] + p[-of[t]] - p0);
          f->p[0][j * st + i] = clip10(p[0] + ((v + 128) >> 8));
        }
    }
}

static void alf_chroma(Codec *C, const Alf *A, int pl, const pel *src) {
  Pic *f = C->cur;
  int st = f->st[pl], o[6];
  for (int k = 0; k < 6; k++)
    o[k] = BY[k] * st + BX[k];
  const int16_t *c = A->cc[pl - 1];
  for (int j = 0; j < H / 2; j++)
    for (int i = 0; i < W / 2; i++) {
      const pel *p = src + j * st + i;
      int v = 0, p0 = 2 * p[0];
      for (int t = 0; t < 6; t++)
        v += c[t] * (p[o[t]] + p[-o[t]] - p0);
      f->p[pl][j * st + i] = clip10(p[0] + ((v + 128) >> 8));
    }
}

static int snum(Coder *c, int ctx, int v) {
  int a = num(c, E_ALFC, ctx, AB(v));
  return a && raw(c, v < 0) ? -a : a;
}

static void
alf_set_code(Coder *c, Alf *a,
             const Alf *prev) { // coefficients relative to the previous set's average filter
  a->nf = 1 + num(c, E_ALFMAP, 0, a->nf - 1);
  if (a->nf > 25)
    a->nf = 25;
  if (a->nf > 1) {
    int nb = ilog2(a->nf - 1) + 1;
    for (int i = 0; i < 25; i++) {
      int t = 1;
      for (int k = nb - 1; k >= 0; k--)
        t = t * 2 +
            BIT(c, E_ALFMAP, 1, (a->map[i] >> k) & 1, t + (i ? a->map[i - 1] + 1 : 0) * 32, t);
      a->map[i] = MIN(t - (1 << nb), a->nf - 1);
    }
  } else
    memset(a->map, 0, 25);
  for (int f = 0; f < a->nf; f++)
    for (int k = 0; k < 12; k++) {
      int pr = f ? a->c[f - 1][k] : prev ? prev->c[0][k] : 0;
      a->c[f][k] = pr + snum(c, k, a->c[f][k] - pr);
    }
  for (int u = 0; u < 2; u++) {
    a->con[u] = BIT(c, E_ALFM, 3, a->con[u], 20 + u);
    if (a->con[u])
      for (int k = 0; k < 6; k++)
        a->cc[u][k] = snum(c, 12 + k, a->cc[u][k]);
  }
}

static void alf_push(Codec *C, const Alf *a) {
  for (int i = 3; i > 0; i--)
    C->alf[i] = C->alf[i - 1];
  C->alf[0] = *a;
  if (C->nalf < 4)
    C->nalf++;
}

// ---------- frame structure ----------
#define GOP 32 // frames between the frames coded first

typedef struct {
  int poc, layer, lo, hi;
} Sch;

static int sched(Sch *s) {
  int n = 0;
  s[n++] = (Sch){0, 0, -1, -1};
  for (int a = 0; a < N - 1;) {
    int b = MIN(a + GOP, N - 1);
    s[n++] = (Sch){b, 0, a, -1};
    int st[64][3], k = 0;
    st[k][0] = a;
    st[k][1] = b;
    st[k++][2] = 1;
    while (k) {
      k--;
      int l = st[k][0], h = st[k][1], d = st[k][2];
      if (h - l < 2)
        continue;
      int m = (l + h) / 2;
      s[n++] = (Sch){m, d, l, h};
      st[k][0] = m;
      st[k][1] = h;
      st[k++][2] = d + 1;
      st[k][0] = l;
      st[k][1] = m;
      st[k++][2] = d + 1;
    }
    a = b;
  }
  return n;
}

static Pic *find(Codec *C, int poc) {
  for (int i = 0; i < C->nd; i++)
    if (C->dpb[i]->poc == poc)
      return C->dpb[i];
  return 0;
}

static void frame_begin(Codec *C, Sch *s) {
  C->cur = pic_new();
  C->cur->poc = s->poc;
  C->cur->layer = s->layer;
  C->layer = s->layer;
  C->intra_only = s->lo < 0;
  C->h.n = 0;
  C->nr = 0;
  // keep only recent pictures
  for (int i = 0; i < C->nd;)
    if (C->dpb[i]->poc < s->poc - GOP - 8) {
      pic_free(C->dpb[i]);
      C->dpb[i] = C->dpb[--C->nd];
    } else
      i++;
  if (!C->intra_only) {
    C->ref[C->nr++] = find(C, s->lo);
    if (s->hi >= 0)
      C->ref[C->nr++] = find(C, s->hi);
    while (C->nr < NREF) {
      Pic *b = 0;
      int bs = 1 << 30;
      for (int i = 0; i < C->nd; i++) {
        Pic *p = C->dpb[i];
        int u = 0;
        for (int j = 0; j < C->nr; j++)
          u |= C->ref[j] == p;
        if (u)
          continue;
        int sc = AB(p->poc - s->poc) * 8 + p->layer * 4;
        if (sc < bs || (sc == bs && p->poc < b->poc)) {
          bs = sc;
          b = p;
        }
      }
      if (!b)
        break;
      C->ref[C->nr++] = b;
    }
    for (int i = 0; i < C->nr; i++)
      phases(C->dpb, C->nd, C->ref[i]);
  }
  for (int i = 0; i < GW * GH; i++)
    C->g[i].done = 0;
}

static void set_qp(Codec *C, int qp, int cq) {
  C->qp = qp;
  C->cq = cq;
  C->cur->qp = qp;
  C->step = qstep(qp);
  C->stepc = qstep(qp + cq);
}

// Quality change for this 64x64 area. Part of the format; the encoder always sends 0 for now.
static void sb_qp(Codec *C, int *d) {
  *d = snum(&C->c, 18, *d);
  *d = clampi(*d, -12, 12);
  C->step = qstep(C->qp + *d);
  C->stepc = qstep(C->qp + *d + C->cq);
}

static void frame_end(Codec *C) {
  Pic *f = C->cur;
  for (int k = 0; k < GW * GH; k++) {
    Info *I = &C->g[k];
    TMv *t = &f->tm[k];
    t->dpoc = 0;
    if (!I->intra) {
      int i = 0;
      t->mv[0] = I->m.mv[i][0];
      t->mv[1] = I->m.mv[i][1];
      t->dpoc = C->ref[I->m.ref[i]]->poc - f->poc;
    }
  }
  extend(f);
  C->dpb[C->nd++] = f;
}

static void alf_syntax(Codec *C, int *mode, Alf *a) { // mode 0 off, 1 new set, 2.. reuse
  Coder *c = &C->c;
  int lay = MIN(C->layer, 5);
  int m = *mode, i = 0;
  while (i < 1 + C->nalf && BIT(c, E_ALFM, 0, m > i, i * 8 + lay))
    i++;
  *mode = i;
  if (i == 1) {
    alf_set_code(c, a, C->nalf ? &C->alf[0] : 0);
  } else if (i > 1)
    *a = C->alf[i - 2];
  if (i)
    for (int p = 0; p < 1; p++)
      for (int y = 0; y < H >> 6; y++)
        for (int x = 0; x < W >> 6; x++) {
          uint8_t *s = &C->alfsb[p][y * GW + x];
          int n = (x ? s[-1] : 1) + (y ? s[-GW] : 1);
          *s = BIT(c, E_ALFSB, 0, *s, n, 8 + n + 4 * lay);
        }
  if (i > 1)
    for (int u = 0; u < 2; u++)
      a->con[u] = BIT(c, E_ALFM, 1, a->con[u], u, 2 + u + 4 * lay);
}

static void alf_apply(Codec *C, int mode, Alf *a) {
  if (!mode)
    return;
  Pic *f = C->cur;
  extend(f);
  for (int pl = 0; pl < 3; pl++) {
    if (pl && !a->con[pl - 1])
      continue;
    int st = f->st[pl], hh = (H >> (pl > 0)) + 2 * (PAD >> (pl > 0));
    pel *t = malloc((size_t)st * hh * 2);
    memcpy(t, f->base[pl], (size_t)st * hh * 2);
    pel *q = t + (f->p[pl] - f->base[pl]);
    if (!pl) {
      uint8_t *cl = malloc((W / 4) * (H / 4));
      alf_classes(q, st, cl);
      alf_luma(C, a, q, cl);
      free(cl);
    } else
      alf_chroma(C, a, pl, q);
    free(t);
  }
  if (mode == 1)
    alf_push(C, a);
}

static void init_all(void) {
  GW = W >> 3;
  GH = H >> 3;
  init_tables();
  init_tx();
  init_scan();
}
