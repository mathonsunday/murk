// murkenc: decides how to code each block, designs the filters and writes the file.
#include "format.h"
#include "snow.h"
#include <time.h>
#include <sys/wait.h>
#include <unistd.h>
// ---------- settings (encoder only; none of these change the format) ----------
static float LAMK = 0.42f;                      // how much quality one bit must buy
static int QOFF[8] = {-1, 1, 2, 3, 4, 5, 6, 6}; // coarser quality for less referenced frames
static int IQ = -2;                             // the same, for key frames
static int CQ = 0;                              // the same, for colour
static float ML = 1.0f;                         // weight of bits in the motion search
static int NMR = 3;                             // candidates given a full trial
static float MCUT = 1.25f;                      // ... unless this much worse than the best
static int noalf, nodb, nobt, FAST;             // turn parts off, for experiments
static float lam, slam;                         // price of a bit in squared, absolute error
static uint8_t *srcb;                           // the whole input video
static pel *S[3];                               // source as 10-bit

typedef struct {
  pel p[SB * SB * 3 / 2];
  int16_t l[3][SB * SB];
  Info g[64];
  Hist h;
} Save;

static void save(Codec *C, int x, int y, int w, int h, Save *s) {
  pel *o = s->p;
  for (int pl = 0; pl < 3; pl++) {
    int k = pl > 0, st = C->cur->st[pl];
    pel *p = C->cur->p[pl] + (y >> k) * st + (x >> k);
    for (int j = 0; j < h >> k; j++, o += w >> k)
      memcpy(o, p + j * st, (w >> k) * 2);
    int16_t *L = C->L[pl] + ((y & 63) >> k) * SB + ((x & 63) >> k), *M = s->l[pl];
    for (int j = 0; j < h >> k; j++)
      memcpy(M + j * (w >> k), L + j * SB, (w >> k) * 2);
  }
  for (int j = 0; j < h >> 3; j++)
    memcpy(s->g + j * 8, G(C, x, y + j * 8), (w >> 3) * sizeof(Info));
  s->h = C->h;
}

static void restore(Codec *C, int x, int y, int w, int h, const Save *s) {
  const pel *o = s->p;
  for (int pl = 0; pl < 3; pl++) {
    int k = pl > 0, st = C->cur->st[pl];
    pel *p = C->cur->p[pl] + (y >> k) * st + (x >> k);
    for (int j = 0; j < h >> k; j++, o += w >> k)
      memcpy(p + j * st, o, (w >> k) * 2);
    int16_t *L = C->L[pl] + ((y & 63) >> k) * SB + ((x & 63) >> k);
    const int16_t *M = s->l[pl];
    for (int j = 0; j < h >> k; j++)
      memcpy(L + j * SB, M + j * (w >> k), (w >> k) * 2);
  }
  for (int j = 0; j < h >> 3; j++)
    memcpy(G(C, x, y + j * 8), s->g + j * 8, (w >> 3) * sizeof(Info));
  C->h = s->h;
}

#include "snowfit.h"
static int SNOW = 2; /* 0 off, 1 on, 2 try both and keep the better file */
static Speck *SP_;
static int NSP;
static int *SD;

static float now_bits(Codec *C) {
  return C->c.bits;
}

// ---------- quantisation: walk the scan in coding order, choosing each level by cost ----------
static inline float bcost(Codec *C, int el, const int *cx, int b) {
  int p = (C->c.s[el][0][cx[0]].p + C->c.s[el][1][cx[1]].p) >> 1;
  return costT[(b ? p : 65536 - p) >> 4];
}

static float numcost(Codec *C, int el, int ctx, int v) {
  Coder *c = &C->c;
  float b = c->bits;
  c->bits = 0;
  int m = c->mode;
  c->mode = COUNT;
  num(c, el, ctx, v);
  float r = c->bits;
  c->bits = b;
  c->mode = m;
  return r;
}

// returns distortion+lambda*rate, or the zero-block cost if that is better (levels cleared)
static float quant(Codec *C, const float *co, int16_t *l, int w, int h, float step, const CC *q,
                   int *nz) {
  int cw = MIN(w, 32), ch = MIN(h, 32), n = cw * ch;
  const uint16_t *s = SCAN[ilog2(cw)][ilog2(ch)];
  float inv = 1 / step, ss = step * step;
  int hi = -1;
  static __thread float e0[1025];
  e0[0] = 0;
  for (int i = 0; i < n; i++) {
    float v = co[(s[i] >> 8) * cw + (s[i] & 255)];
    e0[i + 1] = e0[i] + v * v;
    if (fabsf(v) * inv >= 0.6f)
      hi = i;
  }
  for (int y = 0; y < ch; y++)
    memset(l + y * SB, 0, cw * 2);
  *nz = 0;
  if (hi < 0)
    return e0[n];
  int esig = q->pl ? E_SIGC : E_SIG, eg = q->pl ? E_G1C : E_G1;
  float best = 1e30f;
  int bl = -1;
  float lastc[1024];
  int lk = -1;
  float lv = 0;
  for (int i = 0; i <= hi; i++) {
    int k = ilog2(i + 1);
    if (k != lk) {
      lk = k;
      lv = numcost(C, E_LAST, q->sc * 4 + q->pl * 2 + q->inter, i);
    }
    lastc[i] = lv;
  }
  float suf[1025];
  int16_t lev[1024];
  suf[hi + 1] = 0;
  for (int i = hi; i >= 0; i--) {
    int x = s[i] & 255, y = s[i] >> 8, cx[6], g;
    int16_t *p = l + y * SB + x;
    float v = co[y * cw + x], a = fabsf(v) * inv;
    sigctx(p, x, y, cw, ch, i, hi, q, cx, &g);
    int m = (int)(a + 0.5f);
    float z = bcost(C, esig, cx, 0), o = bcost(C, esig, cx, 1);
    float bj = a * a * ss + lam * z;
    int bm = 0;
    float asz = 0;
    for (int t = MAX(1, m - 1); t <= m; t++) {
      float r =
          1 + (t == 1 ? bcost(C, eg, cx, 0)
                      : bcost(C, eg, cx, 1) +
                            (t == 2 ? bcost(C, E_G2, cx, 0)
                                    : bcost(C, E_G2, cx, 1) +
                                          numcost(C, E_REM, q->pl * 3 + MIN(cx[0] & 7, 2), t - 3)));
      float d = a - t, j = d * d * ss + lam * (r + o);
      if (j < bj) {
        bj = j;
        bm = t;
        asz = o;
      }
    }
    lev[i] = bm;
    *p = v < 0 ? -bm : bm;
    suf[i] = suf[i + 1] + bj;
    // if this were the last coefficient, nothing above it is coded and its significance is free
    if (bm) {
      float alone = e0[n] - e0[i + 1] + lam * lastc[i] + (bj - lam * asz) - suf[i];
      if (alone < best) {
        best = alone;
        bl = i;
      }
    }
  }
  if (bl < 0) {
    for (int i = 0; i <= hi; i++)
      l[(s[i] >> 8) * SB + (s[i] & 255)] = 0;
    return e0[n];
  }
  float tot = best + suf[0];
  if (tot >= e0[n]) {
    for (int i = 0; i <= hi; i++)
      l[(s[i] >> 8) * SB + (s[i] & 255)] = 0;
    return e0[n];
  }
  for (int i = bl + 1; i <= hi; i++)
    l[(s[i] >> 8) * SB + (s[i] & 255)] = 0;
  *nz = 1;
  return tot;
}

static float sse(const int *P, int ps, const pel *s, int ss, int w, int h) {
  int64_t t = 0;
  for (int j = 0; j < h; j++) {
    int u = 0;
    for (int i = 0; i < w; i++) {
      int d = P[j * ps + i] - s[j * ss + i];
      u += d * d;
    }
    t += u;
  }
  return t;
}

static int satd8(const int *d, int s) {
  int m[64];
  for (int j = 0; j < 8; j++) {
    const int *p = d + j * s;
    int a0 = p[0] + p[4], a1 = p[1] + p[5], a2 = p[2] + p[6], a3 = p[3] + p[7], a4 = p[0] - p[4],
        a5 = p[1] - p[5], a6 = p[2] - p[6], a7 = p[3] - p[7];
    int b0 = a0 + a2, b1 = a1 + a3, b2 = a0 - a2, b3 = a1 - a3, b4 = a4 + a6, b5 = a5 + a7,
        b6 = a4 - a6, b7 = a5 - a7;
    int *o = m + j * 8;
    o[0] = b0 + b1;
    o[1] = b0 - b1;
    o[2] = b2 + b3;
    o[3] = b2 - b3;
    o[4] = b4 + b5;
    o[5] = b4 - b5;
    o[6] = b6 + b7;
    o[7] = b6 - b7;
  }
  int t = 0;
  for (int j = 0; j < 8; j++) {
    int *p = m + j;
    int a0 = p[0] + p[32], a1 = p[8] + p[40], a2 = p[16] + p[48], a3 = p[24] + p[56],
        a4 = p[0] - p[32], a5 = p[8] - p[40], a6 = p[16] - p[48], a7 = p[24] - p[56];
    int b0 = a0 + a2, b1 = a1 + a3, b2 = a0 - a2, b3 = a1 - a3, b4 = a4 + a6, b5 = a5 + a7,
        b6 = a4 - a6, b7 = a5 - a7;
    t += AB(b0 + b1) + AB(b0 - b1) + AB(b2 + b3) + AB(b2 - b3) + AB(b4 + b5) + AB(b4 - b5) +
         AB(b6 + b7) + AB(b6 - b7);
  }
  return t >> 3;
}

static int satd(const int *P, const pel *s, int w, int h) {
  int t = 0, d[64];
  for (int y = 0; y < h; y += 8)
    for (int x = 0; x < w; x += 8) {
      for (int j = 0; j < 8; j++)
        for (int i = 0; i < 8; i++)
          d[j * 8 + i] = P[(y + j) * 64 + x + i] - s[(y + j) * W + x + i];
      t += satd8(d, 8);
    }
  return t;
}

// ---------- evaluate one block choice completely ----------
static void resid(const int *P, int ps, const pel *s, int ss, int w, int h, int *r) {
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++)
      r[j * w + i] = s[j * ss + i] - P[j * ps + i];
}

static float code_plane(Codec *C, Info *I, int pl, int x, int y, int w, int h, const int *P, int ps,
                        const pel *s, int ss, int lx, int ly, float step, int *nz) {
  int r[64 * 64];
  float co[1024];
  resid(P, ps, s, ss, w, h, r);
  int64_t e_ = 0;
  for (int j = 0; j < h; j++) {
    int u = 0;
    for (int i = 0; i < w; i++)
      u += r[j * w + i] * r[j * w + i];
    e_ += u;
  }
  float e = e_, k = 0;
  if (e < 0.36f * step * step) {
    for (int j = 0; j < MIN(h, 32); j++)
      memset(C->L[pl] + (ly + j) * SB + lx, 0, MIN(w, 32) * 2);
    *nz = 0;
    return e;
  } // no coefficient can survive
  fdct(r, w, co, w, h);
  CC q = mkcc(C, I, pl, w, h, x, y);
  for (int i = 0; i < MIN(w, 32) * MIN(h, 32); i++)
    k += co[i] * co[i];
  return quant(C, co, C->L[pl] + ly * SB + lx, w, h, step, &q, nz) + e - k;
}

static float bits_leaf(Codec *C, Info *I, int x, int y, int w, int h) {
  C->c.mode = COUNT;
  C->c.bits = 0;
  leaf_code(C, I, x, y, w, h);
  C->c.mode = ENC;
  return C->c.bits;
}

static float dist_leaf(Codec *C, int x, int y, int w, int h) {
  float d = 0;
  for (int pl = 0; pl < 3; pl++) {
    int k = pl > 0, st = C->cur->st[pl], W_ = W >> k;
    pel *p = C->cur->p[pl] + (y >> k) * st + (x >> k), *s = S[pl] + (y >> k) * W_ + (x >> k);
    int64_t t = 0;
    for (int j = 0; j < h >> k; j++)
      for (int i = 0; i < w >> k; i++) {
        int e = p[j * st + i] - s[j * W_ + i];
        t += e * e;
      }
    d += t;
  }
  return d;
}

static void clrL(Codec *C, int x, int y, int w, int h) {
  for (int j = 0; j < h; j++)
    memset(C->L[0] + ((y & 63) + j) * SB + (x & 63), 0, w * 2);
  for (int k = 1; k < 3; k++)
    for (int j = 0; j < h / 2; j++)
      memset(C->L[k] + ((y & 63) / 2 + j) * SB + (x & 63) / 2, 0, w);
}

typedef struct {
  float j;
  Info I;
  Save s;
} Best;

static void keep(Codec *C, Info *I, int x, int y, int w, int h, float j, Best *b) {
  if (j < b->j) {
    b->j = j;
    b->I = *I;
    save(C, x, y, w, h, &b->s);
  }
}

// inter block with motion already chosen; tries skip (if merge), no split and split transforms
static void try_inter(Codec *C, Info *I, int x, int y, int w, int h, Best *b) {
  int A[4096], B[1024], D[1024], *P[3] = {A, B, D};
  pred_full(C, &I->m, x, y, w, h, P);
  if (I->merge) {
    Info K = *I;
    K.skip = 1;
    K.cbf = 0;
    K.txs = 0;
    clrL(C, x, y, w, h);
    float r = bits_leaf(C, &K, x, y, w, h);
    float d = sse(A, 64, S[0] + y * W + x, W, w, h) +
              sse(B, 32, S[1] + y / 2 * (W / 2) + x / 2, W / 2, w / 2, h / 2) +
              sse(D, 32, S[2] + y / 2 * (W / 2) + x / 2, W / 2, w / 2, h / 2);
    if (d + lam * r < b->j) {
      store(C->cur, 0, x, y, w, h, A, 64);
      store(C->cur, 1, x / 2, y / 2, w / 2, h / 2, B, 32);
      store(C->cur, 2, x / 2, y / 2, w / 2, h / 2, D, 32);
      keep(C, &K, x, y, w, h, d + lam * r, b);
    }
  }
  I->skip = 0;
  clrL(C, x, y, w, h);
  int uv = 0, nz;
  for (int k = 1; k < 3; k++) {
    code_plane(C, I, k, x, y, w / 2, h / 2, P[k], 32, S[k] + y / 2 * (W / 2) + x / 2, W / 2,
               (x & 63) / 2, (y & 63) / 2, C->stepc, &nz);
    uv |= nz << (k - 1);
  }
  for (int t = 0; t <= (w >= TXMIN && h >= TXMIN); t++) {
    int tw = w >> t, th = h >> t, cb = 0;
    I->txs = t;
    for (int j = 0; j < h; j++)
      memset(C->L[0] + ((y & 63) + j) * SB + (x & 63), 0, w * 2);
    for (int i = 0; i < (t ? 4 : 1); i++) {
      int ox = (i & 1) * tw, oy = (i >> 1) * th;
      code_plane(C, I, 0, x, y, tw, th, A + oy * 64 + ox, 64, S[0] + (y + oy) * W + x + ox, W,
                 (x & 63) + ox, (y & 63) + oy, C->step, &nz);
      cb |= nz << i;
    }
    I->cbf = cb | uv << 4;
    if (!cb && t)
      continue;
    if (!I->cbf && I->merge)
      continue;
    float r = bits_leaf(C, I, x, y, w, h);
    if (lam * r >= b->j)
      continue;
    leaf_recon(C, I, x, y, w, h);
    keep(C, I, x, y, w, h, dist_leaf(C, x, y, w, h) + lam * r, b);
  }
}

static void try_intra(Codec *C, Info *I, int x, int y, int w, int h, Best *b,
                      int cms) { // imode chosen
  int L[132], T[132], A[4096], Q[1024], nz;
  I->intra = 1;
  I->skip = I->merge = 0;
  I->m.ref[0] = I->m.ref[1] = -1;
  for (int t = 0; t <= (w >= TXMIN && h >= TXMIN); t++) {
    int tw = w >> t, th = h >> t, cb = 0;
    I->txs = t;
    clrL(C, x, y, w, h);
    C->bx = x;
    C->by = y;
    C->bw = w;
    C->bh = h;
    for (int i = 0; i < (t ? 4 : 1); i++) {
      int ox = (i & 1) * tw, oy = (i >> 1) * th;
      C->sub = t ? i : -1;
      intra_ref(C, 0, x + ox, y + oy, tw, th, L, T);
      intra_pred(I->imode, tw, th, L, T, A, 64, 1);
      code_plane(C, I, 0, x, y, tw, th, A, 64, S[0] + (y + oy) * W + x + ox, W, (x & 63) + ox,
                 (y & 63) + oy, C->step, &nz);
      cb |= nz << i;
      if (t) {
        if (nz)
          add_resid(C->L[0] + ((y & 63) + oy) * SB + (x & 63) + ox, tw, th, C->step, A, 64);
        store(C->cur, 0, x + ox, y + oy, tw, th, A, 64);
      }
    }
    C->sub = -1;
    if (t && !cb)
      continue;
    I->cbf = cb;
    I->cmode = 3;
    leaf_recon(C, I, x, y, w, h); // luma must be final before chroma-from-luma
    for (int c = 0; c < 3; c++) {
      int cm = c == 0 ? 3 : c == 1 ? 1 : 0;
      if (!(cms >> c & 1))
        continue;
      int uv = 0;
      for (int k = 1; k < 3; k++) {
        intra_ref(C, k, x / 2, y / 2, w / 2, h / 2, L, T);
        if (cm == 3)
          cfl(C, k, x / 2, y / 2, w / 2, h / 2, L, T, Q);
        else
          intra_pred(cm == 1 ? 0 : I->imode, w / 2, h / 2, L, T, Q, 32, 0);
        code_plane(C, I, k, x, y, w / 2, h / 2, Q, 32, S[k] + y / 2 * (W / 2) + x / 2, W / 2,
                   (x & 63) / 2, (y & 63) / 2, C->stepc, &nz);
        uv |= nz << (k - 1);
      }
      I->cbf = cb | uv << 4;
      I->cmode = cm;
      float r = bits_leaf(C, I, x, y, w, h);
      if (lam * r >= b->j)
        continue;
      leaf_recon(C, I, x, y, w, h);
      keep(C, I, x, y, w, h, dist_leaf(C, x, y, w, h) + lam * r, b);
    }
  }
}

// ---------- motion search ----------
static int sad(const pel *a, int as, const pel *s, int w, int h) {
  int t = 0;
  for (int j = 0; j < h; j++) {
    int u = 0;
    for (int i = 0; i < w; i++)
      u += AB(((a[j * as + i] + 8) >> 4) - s[j * W + i]);
    t += u;
  }
  return t;
}

static int sadb(const pel *a, const int *o, int as, const pel *s, int w, int h) {
  int t = 0;
  for (int j = 0; j < h; j++) {
    int u = 0;
    for (int i = 0; i < w; i++)
      u += AB(((a[j * as + i] + o[j * 64 + i] + 16) >> 5) - s[j * W + i]);
    t += u;
  }
  return t;
}

static int satdm(const pel *a, const int *o, int as, const pel *s, int w, int h) {
  int t = 0, d[64];
  for (int y = 0; y < h; y += 8)
    for (int x = 0; x < w; x += 8) {
      for (int j = 0; j < 8; j++)
        for (int i = 0; i < 8; i++) {
          int k = (y + j) * as + x + i;
          d[j * 8 + i] = (o ? (a[k] + o[(y + j) * 64 + x + i] + 16) >> 5 : (a[k] + 8) >> 4) -
                         s[(y + j) * W + x + i];
        }
      t += satd8(d, 8);
    }
  return t;
}

static inline float mvb(int dx, int dy) {
  return 2 * (ilog2(AB(dx) + 1) + ilog2(AB(dy) + 1)) + 2;
}

static float msearch(Codec *C, int r, const int *o, int x, int y, int w, int h, const int16_t *pr,
                     int16_t (*st)[2], int ns, int16_t *mv, int range) {
  const pel *s = S[0] + y * W + x;
  int as = C->cur->st[0];
  float best = 1e30f;
  int16_t b[2] = {0, 0}, t[2];
#define TRY(X, Y, F)                                                                               \
  do {                                                                                             \
    t[0] = X;                                                                                      \
    t[1] = Y;                                                                                      \
    int16_t u_[2] = {t[0], t[1]};                                                                  \
    mvclip(u_, x, y, w, h);                                                                        \
    if (u_[0] != t[0] || u_[1] != t[1])                                                            \
      break;                                                                                       \
    const pel *a_ = phref(C, r, t, x, y);                                                          \
    float j_ = (F) + slam * mvb(t[0] - pr[0], t[1] - pr[1]);                                       \
    if (j_ < best) {                                                                               \
      best = j_;                                                                                   \
      b[0] = t[0];                                                                                 \
      b[1] = t[1];                                                                                 \
      hit = 1;                                                                                     \
    }                                                                                              \
  } while (0)
  int hit;
  for (int i = 0; i < ns; i++) {
    int X = (st[i][0] + 2) >> 2, Y = (st[i][1] + 2) >> 2;
    TRY(X * 4, Y * 4, o ? sadb(a_, o, as, s, w, h) : sad(a_, as, s, w, h));
  }
  TRY(0, 0, o ? sadb(a_, o, as, s, w, h) : sad(a_, as, s, w, h));
  for (int d = range; d >= 1;) {
    hit = 0;
    int bx = b[0], by = b[1];
    static const int8_t DX[8] = {1, -1, 0, 0, 1, 1, -1, -1}, DY[8] = {0, 0, 1, -1, 1, -1, 1, -1};
    for (int k = 0; k < (d > 1 ? 8 : 4); k++)
      TRY(bx + DX[k] * d * 4, by + DY[k] * d * 4,
          o ? sadb(a_, o, as, s, w, h) : sad(a_, as, s, w, h));
    if (!hit)
      d >>= 1;
  }
  {
    int bx = b[0], by = b[1];
    best = 1e30f;
    TRY(bx, by, satdm(a_, o, as, s, w, h));
    for (int i = 0; i < ns; i++)
      TRY(st[i][0], st[i][1], satdm(a_, o, as, s, w, h));
  }
  for (int d = 2; d >= 1; d--) {
    hit = 0;
    int bx = b[0], by = b[1];
    for (int j = -1; j <= 1; j++)
      for (int i = -1; i <= 1; i++)
        if (i | j)
          TRY(bx + i * d, by + j * d, satdm(a_, o, as, s, w, h));
  }
  mv[0] = b[0];
  mv[1] = b[1];
  return best;
}

typedef struct {
  int16_t mv[NREF][2];
  int ok;
} MvP;

static float leaf_best(Codec *C, int x, int y, int w, int h, MvP *par, Best *b) {
  b->j = 1e30f;
  Info I;
  memset(&I, 0, sizeof I);
  I.m.ref[0] = I.m.ref[1] = -1;
  float bestsatd = 1e30f;
  if (!C->intra_only) {
    Mot cd[NMERGE];
    int nc = cands(C, x, y, w, h, cd);
    int A[4096], *P[3] = {A, 0, 0};
    float mj[NMERGE];
    int ord[NMERGE], nm = 0;
    for (int i = 0; i < nc; i++) {
      int dup = 0;
      for (int k = 0; k < i; k++)
        dup |= mot_eq(&cd[i], &cd[k]);
      if (dup)
        continue;
      pred_inter(C, &cd[i], x, y, w, h, P, 1);
      mj[i] = satd(A, S[0] + y * W + x, w, h) + slam * (i + 1);
      int k = nm++;
      while (k > 0 && mj[ord[k - 1]] > mj[i]) {
        ord[k] = ord[k - 1];
        k--;
      }
      ord[k] = i;
    }
    bestsatd = mj[ord[0]];
    for (int k = 0; k < MIN(nm, NMR); k++) {
      if (k && mj[ord[k]] > MCUT * bestsatd)
        break;
      Info M = I;
      M.merge = 1;
      M.midx = ord[k];
      M.m = cd[ord[k]];
      try_inter(C, &M, x, y, w, h, b);
    }
    int skipgood = b->I.skip && b->j < lam * 4 + 0.02f * 0;
    if (!skipgood) {
      float uj[NREF];
      int br = 0;
      MvP me = {.ok = 1};
      for (int r = 0; r < C->nr; r++) {
        int16_t pr[2], st[8][2];
        int n = 0;
        mvpred(C, cd, nc, r, pr);
        st[n][0] = pr[0];
        st[n++][1] = pr[1];
        if (par->ok) {
          st[n][0] = par->mv[r][0];
          st[n++][1] = par->mv[r][1];
        }
        for (int i = 0; i < nc && n < 5; i++)
          for (int k = 0; k < 2; k++)
            if (cd[i].ref[k] == r && n < 5) {
              st[n][0] = cd[i].mv[k][0];
              st[n++][1] = cd[i].mv[k][1];
            }
        if (r && n < 6) {
          int d0 = C->ref[0]->poc - C->cur->poc, d = C->ref[r]->poc - C->cur->poc;
          st[n][0] = clampi(me.mv[0][0] * d / d0, -8000, 8000);
          st[n++][1] = clampi(me.mv[0][1] * d / d0, -8000, 8000);
        }
        uj[r] =
            msearch(C, r, 0, x, y, w, h, pr, st, n, me.mv[r], par->ok ? 2 : 16) + slam * (r + 1);
        if (uj[r] < uj[br])
          br = r;
      }
      if (!par->ok || w * h >= 256)
        *par = me;
      Info M = I;
      M.m.ref[0] = br;
      memcpy(M.m.mv[0], me.mv[br], 4);
      float uni = uj[br];
      Info Bi = I;
      float bj = 1e30f;
      if (C->nr > 1) {
        int r2 = br == 0 ? 1 : 0;
        for (int r = 0; r < C->nr; r++)
          if (r != br && uj[r] < uj[r2])
            r2 = r;
        int a = br, c = r2;
        int16_t ma[2], mc[2];
        memcpy(ma, me.mv[a], 4);
        memcpy(mc, me.mv[c], 4);
        for (int it = 0; it < 2; it++) {
          int o[4096];
          const pel *q = phref(C, a, ma, x, y);
          int as = C->cur->st[0];
          for (int j = 0; j < h; j++)
            for (int i = 0; i < w; i++)
              o[j * 64 + i] = q[j * as + i];
          int16_t pr[2];
          mvpred(C, cd, nc, c, pr);
          int16_t st[1][2] = {{mc[0], mc[1]}};
          bj = msearch(C, c, o, x, y, w, h, pr, st, 1, mc, 1);
          int16_t p2[2];
          mvpred(C, cd, nc, a, p2);
          bj += slam * (mvb(ma[0] - p2[0], ma[1] - p2[1]) + a + c + 2);
          int t = a;
          a = c;
          c = t;
          int16_t tm[2];
          memcpy(tm, ma, 4);
          memcpy(ma, mc, 4);
          memcpy(mc, tm, 4);
        }
        if (a > c) {
          int t = a;
          a = c;
          c = t;
          int16_t tm[2];
          memcpy(tm, ma, 4);
          memcpy(ma, mc, 4);
          memcpy(mc, tm, 4);
        }
        Bi.m.ref[0] = a;
        Bi.m.ref[1] = c;
        memcpy(Bi.m.mv[0], ma, 4);
        memcpy(Bi.m.mv[1], mc, 4);
      }
      if (uni < bestsatd)
        bestsatd = uni;
      if (bj < bestsatd)
        bestsatd = bj;
      if (uni < 1.15f * bestsatd)
        try_inter(C, &M, x, y, w, h, b);
      if (bj < 1.15f * bestsatd)
        try_inter(C, &Bi, x, y, w, h, b);
    }
  }
  if (C->intra_only || (!b->I.skip && b->j > lam * 20)) {
    int L[132], T[132], A[4096];
    float sj[35];
    int ord[35], n = 0;
    intra_ref(C, 0, x, y, w, h, L, T);
    for (int m = 0; m < 35; m++) {
      if (m > 1 && !C->intra_only && (m & 1))
        continue;
      intra_pred(m, w, h, L, T, A, 64, 1);
      sj[m] = satd(A, S[0] + y * W + x, w, h) + slam * (m < 2 ? 2 : 6);
      int k = n++;
      while (k > 0 && sj[ord[k - 1]] > sj[m]) {
        ord[k] = ord[k - 1];
        k--;
      }
      ord[k] = m;
    }
    if (C->intra_only)
      for (int k = 0; k < (FAST ? 2 : 4); k++) {
        I.imode = ord[k];
        try_intra(C, &I, x, y, w, h, b, k < 2 ? 7 : 1);
      }
    else if (sj[ord[0]] < 1.1f * bestsatd) {
      I.imode = ord[0];
      try_intra(C, &I, x, y, w, h, b, 5);
    }
  }
  restore(C, x, y, w, h, &b->s);
  leaf_done(C, &b->I, x, y, w, h);
  return b->j;
}

typedef struct {
  uint8_t s[400];
  int n;
} PL;

static float split_bits(Codec *C, int s, int x, int y, int w, int h, int bt) {
  C->c.mode = COUNT;
  C->c.bits = 0;
  split_code(C, s, x, y, w, h, bt);
  C->c.mode = ENC;
  return C->c.bits;
}

static float search(Codec *C, int x, int y, int w, int h, int bt, PL *pl, MvP par, float lim) {
  Hist h0 = C->h;
  cleardone(C, x, y, w, h);
  Best *b = malloc(sizeof(Best));
  Save *sv = malloc(sizeof(Save));
  float sb0 = split_bits(C, 0, x, y, w, h, bt) * lam;
  float best = leaf_best(C, x, y, w, h, &par, b) + sb0;
  save(C, x, y, w, h, sv);
  pl->n = 1;
  pl->s[0] = 0;
  int q = w == h && bt == 0 && w > 8, hs = bt < 2 && h > 8 && !nobt, vs = bt < 2 && w > 8 && !nobt;
  int flat = b->I.skip && (best < lam * 6 || (FAST && w <= 32));
  if (b->I.cbf == 0 && b->I.intra && best < lam * 8)
    flat = 1;
  if (FAST && (w != h || bt || w > 32 || w < 16))
    hs = vs = 0;
  if (b->I.skip && bt)
    hs = vs = 0;
  float jq = 1e30f;
  for (int s = 1; s <= 3 && !flat; s++) {
    if (s == 1 && !q)
      continue;
    if (s == 2 && !hs)
      continue;
    if (s == 3 && !vs)
      continue;
    if (s > 1 && q && w == 64 && jq < 0.9f * (b->j + sb0))
      continue;
    if (s > 1 && q && jq < 0.75f * (b->j + sb0))
      continue;
    C->h = h0;
    cleardone(C, x, y, w, h);
    float j = split_bits(C, s, x, y, w, h, bt) * lam;
    PL t;
    t.n = 1;
    t.s[0] = s;
    int n = s == 1 ? 4 : 2;
    for (int i = 0; i < n && j < best; i++) {
      PL u;
      int ww = s == 2 ? w : w / 2, hh = s == 3 ? h : h / 2,
          xx = s == 1   ? x + (i & 1) * ww
               : s == 3 ? x + i * ww
                        : x,
          yy = s == 1   ? y + (i >> 1) * hh
               : s == 2 ? y + i * hh
                        : y;
      j += search(C, xx, yy, ww, hh, s == 1 ? 0 : bt + 1, &u, par, best - j);
      memcpy(t.s + t.n, u.s, u.n);
      t.n += u.n;
    }
    if (s == 1)
      jq = j;
    if (j < best) {
      best = j;
      *pl = t;
      save(C, x, y, w, h, sv);
    }
  }
  restore(C, x, y, w, h, sv);
  free(b);
  free(sv);
  return best;
}

static void emit(Codec *C, PL *p, int *k, int x, int y, int w, int h, int bt, const Info *g) {
  int s = split_code(C, p->s[(*k)++], x, y, w, h, bt);
  if (s == 1) {
    for (int i = 0; i < 4; i++)
      emit(C, p, k, x + (i & 1) * w / 2, y + (i >> 1) * h / 2, w / 2, h / 2, 0, g);
    return;
  }
  if (s == 2) {
    emit(C, p, k, x, y, w, h / 2, bt + 1, g);
    emit(C, p, k, x, y + h / 2, w, h / 2, bt + 1, g);
    return;
  }
  if (s == 3) {
    emit(C, p, k, x, y, w / 2, h, bt + 1, g);
    emit(C, p, k, x + w / 2, y, w / 2, h, bt + 1, g);
    return;
  }
  Info I = g[((y & 63) >> 3) * 8 + ((x & 63) >> 3)];
  leaf_code(C, &I, x, y, w, h);
  leaf_recon(C, &I, x, y, w, h);
  mark_edges(C, &I, x, y, w, h);
  leaf_done(C, &I, x, y, w, h);
}

// ---------- adaptive filter design ----------
static int solve(double *A, double *b, int n) { // Cholesky with a small ridge
  for (int i = 0; i < n; i++)
    A[i * n + i] += A[i * n + i] * 1e-6 + 1;
  for (int i = 0; i < n; i++) {
    for (int j = 0; j <= i; j++) {
      double s = A[i * n + j];
      for (int k = 0; k < j; k++)
        s -= A[i * n + k] * A[j * n + k];
      if (i == j) {
        if (s <= 0)
          return 0;
        A[i * n + i] = sqrt(s);
      } else
        A[i * n + j] = s / A[j * n + j];
    }
  }
  for (int i = 0; i < n; i++) {
    for (int k = 0; k < i; k++)
      b[i] -= A[i * n + k] * b[k];
    b[i] /= A[i * n + i];
  }
  for (int i = n - 1; i >= 0; i--) {
    for (int k = i + 1; k < n; k++)
      b[i] -= A[k * n + i] * b[k];
    b[i] /= A[i * n + i];
  }
  return 1;
}

typedef struct {
  double A[144], b[12];
} St;

static double gain(const St *s, const int16_t *c) {
  double e = 0;
  for (int i = 0; i < 12; i++) {
    double t = 0;
    for (int j = 0; j < 12; j++)
      t += s->A[i * 12 + j] * c[j] / 256.0;
    e += c[i] / 256.0 * (t - 2 * s->b[i]);
  }
  return e;
} // change in squared error

static double fit(const St *s, int16_t *c) {
  St t = *s;
  for (int i = 0; i < 12; i++)
    c[i] = 0;
  if (!solve(t.A, t.b, 12))
    return 0;
  for (int i = 0; i < 12; i++)
    c[i] = clampi((int)lrint(t.b[i] * 256), -255, 255);
  double g = gain(s, c);
  if (g >= 0) {
    memset(c, 0, 24);
    return 0;
  } // coordinate descent toward cheaper coefficients
  for (int it = 0; it < 2; it++)
    for (int i = 0; i < 12; i++) {
      int a = c[i];
      if (!a)
        continue;
      for (int d = -1; d <= 1; d += 2) {
        int16_t o = c[i];
        c[i] = o + d;
        double q = gain(s, c);
        if (q + lam * 2 * ilog2(AB(c[i]) + 1) < g + lam * 2 * ilog2(AB(o) + 1))
          g = q;
        else
          c[i] = o;
      }
    }
  return g;
}

static double fbits(const int16_t *c) {
  double b = 0;
  for (int i = 0; i < 12; i++)
    b += 1.5 + 2 * ilog2(AB(c[i]) + 1);
  return b;
}

static float alf_bits(Codec *C, int m, Alf *a) {
  C->c.mode = COUNT;
  C->c.bits = 0;
  Alf t = *a;
  alf_syntax(C, &m, &t);
  C->c.mode = ENC;
  return C->c.bits;
}

static void alf_choose(Codec *C, int *mode, Alf *out) {
  Pic *f = C->cur;
  extend(f);
  int st = f->st[0], nb = (W / 4) * (H / 4);
  uint8_t *cl = malloc(nb);
  const pel *p = f->p[0];
  alf_classes(p, st, cl);
  int o[2][12];
  alf_off(st, o);
  int nsb = (W >> 6) * (H >> 6);
  St(*sb)[25] = calloc(nsb, sizeof *sb);
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      int k = cl[(y / 4) * (W / 4) + x / 4];
      St *s = &sb[(y >> 6) * (W >> 6) + (x >> 6)][k & 31];
      const int *of = o[k >> 5];
      const pel *q = p + y * st + x;
      double d[12], e = S[0][y * W + x] - q[0];
      for (int i = 0; i < 12; i++)
        d[i] = q[of[i]] + q[-of[i]] - 2 * q[0];
      for (int i = 0; i < 12; i++) {
        double di = d[i];
        s->b[i] += di * e;
        for (int j = 0; j < 12; j++)
          s->A[i * 12 + j] += di * d[j];
      }
    }
  Alf cand[6];
  int nc = 0;
  uint8_t on[6][1024];
  double J[6];
  memset(cand, 0, sizeof cand);
  // candidates: new set, then stored sets
  {
    uint8_t use[1024];
    memset(use, 1, nsb);
    Alf *A = &cand[0];
    for (int pass = 0; pass < 2; pass++) {
      St *t = calloc(25, sizeof(St));
      for (int s = 0; s < nsb; s++)
        if (use[s])
          for (int k = 0; k < 25; k++)
            for (int i = 0; i < 156; i++)
              ((double *)&t[k])[i] += ((double *)&sb[s][k])[i];
      int grp[25], n = 25;
      St m[25];
      int16_t c[25][12];
      double g[25];
      for (int k = 0; k < 25; k++) {
        grp[k] = k;
        m[k] = t[k];
        g[k] = fit(&m[k], c[k]);
      }
      double jb = 1e30;
      int cur[25];
      memcpy(cur, grp, sizeof grp);
      int alive[25];
      for (int k = 0; k < 25; k++)
        alive[k] = 1;
      while (1) {
        double j = lam * 25 * log2(n);
        for (int k = 0; k < 25; k++)
          if (alive[k])
            j += g[k] + lam * fbits(c[k]);
        if (j < jb) {
          jb = j;
          int id[25], q = 0;
          for (int k = 0; k < 25; k++)
            if (alive[k]) {
              id[k] = q;
              memcpy(A->c[q++], c[k], 24);
            }
          A->nf = q;
          for (int k = 0; k < 25; k++)
            A->map[k] = id[cur[k]];
        }
        if (n == 1)
          break;
        double bd = 1e300;
        int ba = 0, bb = 0;
        int16_t bc[12];
        double bg = 0;
        for (int a = 0; a < 25; a++)
          if (alive[a])
            for (int b = a + 1; b < 25; b++)
              if (alive[b]) {
                St u;
                for (int i = 0; i < 156; i++)
                  ((double *)&u)[i] = ((double *)&m[a])[i] + ((double *)&m[b])[i];
                int16_t q[12];
                double e = fit(&u, q);
                double d = e - g[a] - g[b] + lam * (fbits(q) - fbits(c[a]) - fbits(c[b]));
                if (d < bd) {
                  bd = d;
                  ba = a;
                  bb = b;
                  bg = e;
                  memcpy(bc, q, 24);
                }
              }
        for (int i = 0; i < 156; i++)
          ((double *)&m[ba])[i] += ((double *)&m[bb])[i];
        memcpy(c[ba], bc, 24);
        g[ba] = bg;
        alive[bb] = 0;
        for (int k = 0; k < 25; k++)
          if (cur[k] == bb)
            cur[k] = ba;
        n--;
      }
      free(t);
      int any = 0;
      for (int s = 0; s < nsb; s++) {
        double e = 0;
        for (int k = 0; k < 25; k++)
          e += gain(&sb[s][k], A->c[A->map[k]]);
        use[s] = e < 0;
        any |= use[s];
      }
      if (!any)
        break;
    }
    nc = 1;
  }
  for (int i = 0; i < C->nalf; i++)
    cand[nc++] = C->alf[i];
  // chroma filters for the new set; stored sets may reuse theirs

  double cg[6][2] = {{0}};
  for (int u = 0; u < 2; u++) {
    int s1 = f->st[1 + u], of[6];
    for (int k = 0; k < 6; k++)
      of[k] = BY[k] * s1 + BX[k];
    double A[36] = {0}, b[6] = {0};
    for (int y = 0; y < H / 2; y++)
      for (int x = 0; x < W / 2; x++) {
        const pel *q = f->p[1 + u] + y * s1 + x;
        double d[6], e = S[1 + u][y * (W / 2) + x] - q[0];
        for (int k = 0; k < 6; k++)
          d[k] = q[of[k]] + q[-of[k]] - 2 * q[0];
        for (int i = 0; i < 6; i++) {
          b[i] += d[i] * e;
          for (int j = 0; j < 6; j++)
            A[i * 6 + j] += d[i] * d[j];
        }
      }
    double AA[36], bb[6];
    memcpy(AA, A, sizeof A);
    memcpy(bb, b, sizeof b);
    if (solve(AA, bb, 6))
      for (int k = 0; k < 6; k++)
        cand[0].cc[u][k] = clampi((int)lrint(bb[k] * 256), -255, 255);
    for (int i = 0; i < nc; i++) {
      double e = 0;
      for (int a = 0; a < 6; a++) {
        double t = 0;
        for (int q = 0; q < 6; q++)
          t += A[a * 6 + q] * cand[i].cc[u][q] / 256.0;
        e += cand[i].cc[u][a] / 256.0 * (t - 2 * b[a]);
      }
      cg[i][u] = e;
      cand[i].con[u] = e < -lam * (i ? 2 : 30);
    }
  }

  double jb = 0;
  *mode = 0;
  C->c.mode = COUNT;
  C->c.bits = 0;
  {
    int z = 0;
    Alf t = cand[0];
    alf_syntax(C, &z, &t);
    jb = lam * C->c.bits;
  }
  C->c.mode = ENC;
  for (int i = 0; i < nc; i++) {
    double e = 0;
    for (int s = 0; s < nsb; s++) {
      double t = 0;
      for (int k = 0; k < 25; k++)
        t += gain(&sb[s][k], cand[i].c[cand[i].map[k]]);
      on[i][s] = t < -lam;
      if (on[i][s])
        e += t;
    }
    for (int s = 0; s < nsb; s++)
      C->alfsb[0][(s / (W >> 6)) * GW + s % (W >> 6)] = on[i][s];
    for (int u = 0; u < 2; u++)
      if (cand[i].con[u])
        e += cg[i][u];
    Alf t = cand[i];
    J[i] = e + lam * alf_bits(C, i + 1, &t);
    if (J[i] < jb) {
      jb = J[i];
      *mode = i + 1;
    }
  }
  if (*mode) {
    int i = *mode - 1;
    *out = cand[i];
    for (int s = 0; s < nsb; s++)
      C->alfsb[0][(s / (W >> 6)) * GW + s % (W >> 6)] = on[i][s];
  }
  free(sb);
  free(cl);
}

// ---------- look-ahead on the source: motion between originals ----------
// TF: denoise reference frames along motion. TPL: spend more on areas reused later (off, no gain)
static float TF = 1.0f, TPL = 0.0f;
static Pic **SP;
static long spclock, *SU;

static Pic *srcpic(int t) {
  SU[t] = ++spclock;
  if (SP[t])
    return SP[t];
  int n = 0, old = -1;
  for (int i = 0; i < N; i++)
    if (SP[i]) {
      n++;
      if (old < 0 || SU[i] < SU[old])
        old = i;
    }
  if (n >= 12) {
    pic_free(SP[old]);
    SP[old] = 0;
  }
  Pic *f = pic_new();
  f->poc = t;
  uint8_t *q = srcb + (size_t)t * W * H * 3 / 2;
  for (int pl = 0; pl < 3; pl++) {
    int w = W >> (pl > 0), h = H >> (pl > 0);
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++)
        f->p[pl][y * f->st[pl] + x] = *q++ << 2;
  }
  if (SNOW)
    for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++)
        f->p[0][y * f->st[0] + x] = clip10(RY[((size_t)t * H + y) * W + x]);
  extend(f);
  return SP[t] = f;
}

static inline const pel *sph(Pic *f, int mx, int my, int x, int y) {
  return f->ph[(my & 3) * 4 + (mx & 3)] + (y + (my >> 2)) * f->st[0] + x + (mx >> 2);
}

static int bsad(Pic *a, Pic *b, int x, int y, int n, int mx, int my,
                int lim) { // a: current, b: reference
  int X = x + (mx >> 2), Y = y + (my >> 2);
  if (X < -n - 40 || Y < -n - 40 || X > W + 40 || Y > H + 40)
    return 1 << 30;
  const pel *p = a->p[0] + y * a->st[0] + x, *q = sph(b, mx, my, x, y);
  int s = a->st[0], t = 0;
  for (int j = 0; j < n; j++) {
    int u = 0;
    for (int i = 0; i < n; i++)
      u += AB(((q[j * s + i] + 8) >> 4) - p[j * s + i]);
    t += u;
    if (t >= lim)
      return t;
  }
  return t;
}

typedef struct {
  int16_t x, y;
  int c;
} BM;

static BM *mfield(Pic *a, Pic *b, int n) { // one vector per n x n block
  PHCAP = 2;
  phases(SP, N, b);
  PHCAP = 5;
  int w = W / n, h = H / n;
  BM *m = malloc(sizeof(BM) * w * h);
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      BM z = {0, 0, bsad(a, b, x * n, y * n, n, 0, 0, 1 << 30)};
#define TB(X_, Y_)                                                                                 \
  do {                                                                                             \
    int X = X_, Y = Y_;                                                                            \
    int c = bsad(a, b, x * n, y * n, n, X, Y, z.c);                                                \
    if (c < z.c) {                                                                                 \
      z = (BM){X, Y, c};                                                                           \
      hit = 1;                                                                                     \
    }                                                                                              \
  } while (0)
      int hit;
      if (x)
        TB(m[y * w + x - 1].x, m[y * w + x - 1].y);
      if (y)
        TB(m[(y - 1) * w + x].x, m[(y - 1) * w + x].y);
      if (y && x + 1 < w)
        TB(m[(y - 1) * w + x + 1].x, m[(y - 1) * w + x + 1].y);
      for (int d = (x && y) ? 16 : 64; d >= 1;) {
        hit = 0;
        int bx = z.x, by = z.y;
        for (int j = -1; j <= 1; j++)
          for (int i = -1; i <= 1; i++)
            if (i | j)
              TB(bx + i * d, by + j * d);
        if (!hit || d < 4)
          d >>= 1;
      }
      m[y * w + x] = z;
    }
  return m;
}

static void tfilter(int t, int qp,
                    float str) { // motion-compensated denoise of a reference frame's source
  Pic *a = srcpic(t);
  float sig = (qp - 2) * (qp - 2) * 9.0f;
  if (qp < 4)
    return;
  float *A[3], *B[3];
  for (int pl = 0; pl < 3; pl++) {
    int n = (W * H) >> (pl ? 2 : 0);
    A[pl] = malloc(n * 4);
    B[pl] = malloc(n * 4);
    for (int i = 0; i < n; i++) {
      A[pl][i] = S[pl][i];
      B[pl][i] = 1;
    }
  }
  static const float RS[5] = {0, 0.85f, 0.57f, 0.41f, 0.33f};
  for (int d = -4; d <= 4; d++) {
    if (!d || t + d < 0 || t + d >= N)
      continue;
    Pic *b = srcpic(t + d);
    BM *m = mfield(a, b, 8);
    for (int by = 0; by < H / 8; by++)
      for (int bx = 0; bx < W / 8; bx++) {
        BM *v = &m[by * (W / 8) + bx];
        float e = v->c / 64.0f / 4; /* mean error, 8-bit */
        float bw = e < 2 ? 1.0f : e < 4 ? 0.8f : e < 8 ? 0.5f : 0.2f;
        const pel *q = sph(b, v->x, v->y, bx * 8, by * 8);
        int s = a->st[0];
        float k = str * 0.4f * RS[AB(d)] * bw;
        for (int j = 0; j < 8; j++)
          for (int i = 0; i < 8; i++) {
            int o = (by * 8 + j) * W + bx * 8 + i;
            float r = (q[j * s + i] + 8) >> 4, df = r - S[0][o], w = k * expf(-df * df / (2 * sig));
            A[0][o] += w * r;
            B[0][o] += w;
          }
        int s1 = a->st[1];
        int mx = v->x, my = v->y;
        const int *fx = CF[mx & 7], *fy = CF[my & 7];
        for (int pl = 1; pl < 3; pl++) {
          const pel *c = b->p[pl] + (by * 4 + (my >> 3)) * s1 + bx * 4 + (mx >> 3);
          for (int j = 0; j < 4; j++)
            for (int i = 0; i < 4; i++) {
              int u = 0;
              for (int g = 0; g < 4; g++) {
                int z = 0;
                for (int l = 0; l < 4; l++)
                  z += fx[l] * c[(j + g - 1) * s1 + i + l - 1];
                u += fy[g] * z;
              }
              int o = (by * 4 + j) * (W / 2) + bx * 4 + i;
              float r = (u + 2048) >> 12, df = r - S[pl][o],
                    w = str * 0.55f * RS[AB(d)] * bw * expf(-df * df / (2 * sig));
              A[pl][o] += w * r;
              B[pl][o] += w;
            }
        }
      }
    free(m);
  }
  for (int pl = 0; pl < 3; pl++) {
    int n = (W * H) >> (pl ? 2 : 0);
    for (int i = 0; i < n; i++)
      S[pl][i] = clip10((int)(A[pl][i] / B[pl][i] + 0.5f));
    free(A[pl]);
    free(B[pl]);
  }
}

// how much later frames reuse each 16x16 block, propagated backwards along motion
static float **IMP;

static void importance(Sch *s, int k) {
  int w = W / 16, h = H / 16, n = w * h;
  IMP = calloc(N, sizeof *IMP);
  for (int i = 0; i < N; i++)
    IMP[i] = calloc(n, 4);
  float *ic = malloc(n * 4);
  for (int i = k - 1; i >= 0; i--) {
    int t = s[i].poc;
    Pic *a = srcpic(t);
    int st = a->st[0];
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
        const pel *p = a->p[0] + y * 16 * st + x * 16;
        int m = 0, dc = 0, hz = 0, vt = 0;
        for (int j = 0; j < 16; j++)
          for (int q = 0; q < 16; q++)
            m += p[j * st + q];
        m = (m + 128) >> 8;
        for (int j = 0; j < 16; j++)
          for (int q = 0; q < 16; q++) {
            int v = p[j * st + q];
            dc += AB(v - m);
            hz += AB(v - p[j * st - 1]);
            vt += AB(v - p[q - st]);
          }
        ic[y * w + x] = MIN(dc, MIN(hz, vt)) + 64;
      }
    if (s[i].lo >= 0) {
      BM *m0 = mfield(a, srcpic(s[i].lo), 16),
         *m1 = s[i].hi >= 0 ? mfield(a, srcpic(s[i].hi), 16) : 0;
      for (int b = 0; b < n; b++) {
        int c0 = m0[b].c, c1 = m1 ? m1[b].c : 1 << 30;
        float c = MIN(c0, c1);
        int bi = m1 && AB(c0 - c1) < 0.25f * c;
        if (bi)
          c *= 0.8f;
        float fr = 1 - c / ic[b];
        if (fr <= 0)
          continue;
        float amt = (IMP[t][b] + ic[b]) * fr;
        for (int r = 0; r < 2; r++) {
          BM *M = r ? m1 : m0;
          if (!M || (!bi && (r ? c1 >= c0 : c0 > c1)))
            continue;
          float am = bi ? amt * 0.5f : amt;
          float *D = IMP[r ? s[i].hi : s[i].lo];
          float px = (b % w) + M[b].x / 64.0f, py = (b / w) + M[b].y / 64.0f;
          int ix = (int)floorf(px), iy = (int)floorf(py);
          float fx = px - ix, fy = py - iy;
          for (int q = 0; q < 4; q++) {
            int X = ix + (q & 1), Y = iy + (q >> 1);
            if (X >= 0 && Y >= 0 && X < w && Y < h)
              D[Y * w + X] += am * (q & 1 ? fx : 1 - fx) * (q >> 1 ? fy : 1 - fy);
          }
        }
      }
      free(m0);
      free(m1);
    }
    for (int b = 0; b < n; b++)
      IMP[t][b] = log2f((IMP[t][b] + ic[b]) / ic[b]);
  }
  free(ic);
}

// squared error (10-bit steps, as in the block coder) of a decoded file, plus its size, in one cost
static double file_cost(const char *in, const char *rec, const char *mk, int bq) {
  FILE *a = fopen(in, "rb"), *b = fopen(rec, "rb"), *m = fopen(mk, "rb");
  if (!a || !b || !m)
    return 1e300;
  size_t n = (size_t)W * H * 3 / 2;
  uint8_t *p = malloc(n), *q = malloc(n);
  double d = 0;
  for (int t = 0; t < N; t++) {
    if (fread(p, 1, n, a) != n || fread(q, 1, n, b) != n) {
      d = 1e300;
      break;
    }
    for (size_t i = 0; i < n; i++) {
      int z = p[i] - q[i];
      d += 16 * z * z;
    }
  }
  fseek(m, 0, 2);
  double bits = 8.0 * ftell(m);
  fclose(a);
  fclose(b);
  fclose(m);
  free(p);
  free(q);
  float s = qstep(bq + 6);
  return d / (LAMK * s * s * .26f) + bits;
}

static int try_both(int n, char **v, const char *rec, int bq, int verbose) {
  char f[2][2][4096];
  pid_t pid[2];
  for (int k = 0; k < 2; k++) {
    snprintf(f[k][0], 4096, "%s.try%d", v[6], k);
    snprintf(f[k][1], 4096, "%s.rec%d", v[6], k);
    if (!(pid[k] = fork())) {
      char **a = calloc(n + 4, sizeof *a);
      int c = 0;
      for (int i = 0; i < n; i++)
        if (i < 7 || (strchr(v[i], '=') && strncmp(v[i], "snow=", 5)))
          a[c++] = i == 6 ? f[k][0] : v[i];
      a[c++] = f[k][1];
      a[c++] = k ? "snow=1" : "snow=0";
      execvp(v[0], a);
      _exit(127);
    }
  }
  int bad = 0;
  for (int k = 0; k < 2; k++) {
    int st = 1;
    if (pid[k] < 0 || waitpid(pid[k], &st, 0) < 0 || st)
      bad = 1;
  }
  int best = 0;
  if (!bad) {
    double c0 = file_cost(v[1], f[0][1], f[0][0], bq), c1 = file_cost(v[1], f[1][1], f[1][0], bq);
    best = c1 < c0;
    if (verbose)
      fprintf(stderr, "snow layer: %s\n", best ? "kept" : "not worth it here");
    if (rename(f[best][0], v[6]) || (rec && rename(f[best][1], rec)))
      bad = 1;
  }
  for (int k = 0; k < 2; k++)
    for (int i = 0; i < 2; i++)
      unlink(f[k][i]);
  return bad;
}

int main(int ac_, char **v) {
  if (ac_ < 7) {
    fprintf(stderr, "murkenc in.yuv W H frames qp out.murk [recon.yuv] [key=value ...]\n");
    return 2;
  }
  W = atoi(v[2]);
  H = atoi(v[3]);
  N = atoi(v[4]);
  int bq = atoi(v[5]);
  char *rec = 0;
  int verbose = 0;
  for (int i = 7; i < ac_; i++) {
    char *e = strchr(v[i], '=');
    if (!e) {
      rec = v[i];
      continue;
    }
    double q = atof(e + 1);
#define K(s) !strncmp(v[i], s "=", strlen(s) + 1)
    if (K("lam"))
      LAMK = q;
    if (K("cq"))
      CQ = q;
    if (K("iq"))
      IQ = q;
    if (K("noalf"))
      noalf = q;
    if (K("nodb"))
      nodb = q;
    if (K("nobt"))
      nobt = q;
    if (K("fast"))
      FAST = q;
    if (K("v"))
      verbose = q;
    if (K("snow"))
      SNOW = q;
    if (K("snq"))
      SNQ = q;
    if (K("snsh"))
      SNSH = q;
    if (K("snc"))
      SNC = q;
    if (K("sna"))
      SNA = q;
    if (K("snt"))
      SNT = q;
    if (K("nmr"))
      NMR = q;
    if (K("mcut"))
      MCUT = q;
    if (K("ml"))
      ML = q;
    if (K("tf"))
      TF = q;
    if (K("tpl"))
      TPL = q;
    if (K("qoff")) {
      int k = 0;
      for (char *p = strtok(e + 1, ","); p && k < 8; p = strtok(0, ","))
        QOFF[k++] = atoi(p);
    }
  }
  if (W % 64 || H % 64) {
    fprintf(stderr, "size must be a multiple of 64\n");
    return 2;
  }
  if (getenv("MURK_PRIOR") && !prior_load(getenv("MURK_PRIOR"))) {
    fprintf(stderr, "bad statistics file\n");
    return 1;
  }
  char *dump = getenv("MURK_DUMP");
  if (dump)
    CNT = calloc((size_t)NEL * NC * CSZ * 2, 4);
  if (SNOW == 2)
    return try_both(ac_, v, rec, bq, verbose);
  init_all();
  size_t fs = (size_t)W * H * 3 / 2;
  srcb = malloc(fs * N);
  FILE *f = fopen(v[1], "rb");
  if (!f || fread(srcb, 1, fs * N, f) != fs * N) {
    fprintf(stderr, "cannot read input\n");
    return 1;
  }
  fclose(f);
  for (int i = 0; i < 3; i++)
    S[i] = malloc((size_t)W * H * 2);
  Codec *C = codec_new();
  uint8_t hd[10] = {'M', 'R', 'K', SNOW ? 2 : 1, W / 64, H / 64, N & 255, N >> 8, bq, (uint8_t)CQ};
  for (int i = 0; i < 10; i++)
    put(&C->c, hd[i]);
  enc_start(&C->c);
  if (SNOW) {
    snow_init();
    SNV = verbose;
    SD = malloc(sizeof(int) * W * H);
    RY = malloc((size_t)N * W * H * 2);
    for (int t = 0; t < N; t++)
      for (int i = 0; i < W * H; i++)
        RY[(size_t)t * W * H + i] = srcb[t * fs + i] << 2;
    SP_ = snow_fit(bq, &NSP);
    snow_syntax(&C->c, &SP_, NSP);
    if (verbose)
      fprintf(stderr, "snow: %d specks, %zu bytes\n", NSP, C->c.pos - 10);
  }
  uint8_t *out = rec ? malloc(fs * N) : 0;
  Sch s[4096];
  int k = sched(s);
  SP = calloc(N, sizeof *SP);
  SU = calloc(N, sizeof *SU);
  if (TPL > 0)
    importance(s, k);
  for (int i = 0; i < k; i++) {
    clock_t t0 = clock();
    size_t p0 = C->c.pos;
    frame_begin(C, &s[i]);
    uint8_t *q = srcb + s[i].poc * fs;
    for (int pl = 0; pl < 3; pl++) {
      int n = (W * H) >> (pl ? 2 : 0);
      for (int j = 0; j < n; j++)
        S[pl][j] = q[j] << 2;
      q += n;
    }
    if (SNOW)
      for (int j = 0; j < W * H; j++)
        S[0][j] = clip10(RY[(size_t)s[i].poc * W * H + j]);
    int off = C->intra_only ? IQ : QOFF[MIN(s[i].layer, 7)];
    off = MAX(off, -2) + 2;
    num(&C->c, E_HDR, s[i].layer, off);
    set_qp(C, bq + off, CQ);
    lam = LAMK * C->step * C->step * 0.26f * (C->intra_only ? 0.85f : s[i].layer > 1 ? 1.1f : 1.0f);
    slam = ML * sqrtf(lam);
    float fl = lam;
    pel *org[3];
    if (TF > 0 && s[i].layer <= 2) {
      for (int pl = 0; pl < 3; pl++) {
        size_t n = (size_t)((W * H) >> (pl ? 2 : 0)) * 2;
        org[pl] = malloc(n);
        memcpy(org[pl], S[pl], n);
      }
      tfilter(s[i].poc, C->qp, TF * (s[i].layer == 0 ? 1.5f : s[i].layer == 1 ? 0.95f : 0.6f));
    }
    float im[1024], av = 0;
    if (TPL > 0) {
      int ns = 0;
      for (int y = 0; y < H / 64; y++)
        for (int x = 0; x < W / 64; x++) {
          float a = 0;
          for (int j = 0; j < 16; j++)
            a += IMP[s[i].poc][(y * 4 + j / 4) * (W / 16) + x * 4 + j % 4];
          im[ns++] = a / 16;
          av += a / 16;
        }
      av /= ns;
    }
    for (int y = 0; y < H; y += SB)
      for (int x = 0; x < W; x += SB) {
        memset(C->L, 0, sizeof C->L);
        int dq = TPL > 0 ? (int)lrintf(-TPL * (im[(y / 64) * (W / 64) + x / 64] - av)) : 0;
        sb_qp(C, &dq);
        lam = fl * powf(2, dq / 3.0f);
        slam = ML * sqrtf(lam);
        PL p;
        MvP mp = {.ok = 0};
        Hist h0 = C->h;
        search(C, x, y, SB, SB, 0, &p, mp, 1e30f);
        Info g[64];
        for (int j = 0; j < 8; j++)
          memcpy(g + j * 8, G(C, x, y + j * 8), 8 * sizeof(Info));
        cleardone(C, x, y, SB, SB);
        C->h = h0;
        int z = 0;
        emit(C, &p, &z, x, y, SB, SB, 0, g);
      }
    lam = fl;
    slam = ML * sqrtf(lam);
    if (TF > 0 && s[i].layer <= 2)
      for (int pl = 0; pl < 3; pl++) {
        memcpy(S[pl], org[pl], (size_t)((W * H) >> (pl ? 2 : 0)) * 2);
        free(org[pl]);
      }
    if (!nodb)
      deblock(C);
    int m = 0;
    Alf a;
    memset(&a, 0, sizeof a);
    if (!noalf)
      alf_choose(C, &m, &a);
    alf_syntax(C, &m, &a);
    alf_apply(C, m, &a);
    frame_end(C);
    if (verbose) {
      double e = 0;
      for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
          int d = C->cur->p[0][y * C->cur->st[0] + x] - S[0][y * W + x];
          e += d * d;
        }
      fprintf(stderr, "poc %3d layer %d qp %d bytes %6zu Y %.2f alf %d  %.1fs\n", s[i].poc,
              s[i].layer, C->qp, C->c.pos - p0, 10 * log10(1023.0 * 1023 * W * H / e), m,
              (double)(clock() - t0) / CLOCKS_PER_SEC);
    }
    if (rec) {
      uint8_t *o = out + s[i].poc * fs;
      if (SNOW)
        snow_frame(SP_, NSP, s[i].poc, SD);
      for (int pl = 0; pl < 3; pl++) {
        int w = W >> (pl > 0), h = H >> (pl > 0);
        for (int y = 0; y < h; y++)
          for (int x = 0; x < w; x++) {
            int z = C->cur->p[pl][y * C->cur->st[pl] + x];
            if (SNOW && !pl)
              z = clip10(z + SD[y * W + x]);
            *o++ = clampi((z + 2) >> 2, 0, 255);
          }
      }
    }
  }
  if (dump) {
    f = fopen(dump, "wb");
    fwrite(CNT, 4, (size_t)NEL * NC * CSZ * 2, f);
    fwrite(C->c.w, 4, (size_t)NEL * NSEL * NC, f);
    fclose(f);
  }
  enc_end(&C->c);
  f = fopen(v[6], "wb");
  fwrite(C->c.buf, 1, C->c.pos, f);
  fclose(f);
  if (rec) {
    f = fopen(rec, "wb");
    fwrite(out, 1, fs * N, f);
    fclose(f);
  }
  return 0;
}
