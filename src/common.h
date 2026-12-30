// murk: basics shared by encoder and decoder: entropy coder, pictures, interpolation, transforms.
//
// The files: common.h (this), format.h (syntax, prediction, reconstruction, filters), snow.h (the
// speck layer), snowfit.h (finding specks, encoder only), enc.c and dec.c (the two programs).
//
// Encoder and decoder must compute exactly the same numbers. Floating point is IEEE single with
// fused multiply-add turned off (see Makefile), which should give the same results on any machine
// that follows the standard. It has only been checked on Apple silicon.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
typedef int16_t pel;
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define SB 64     // largest block
#define PAD 80    // border kept around each picture, so motion can point outside it
#define NREF 4    // reference pictures
#define PMAX 1023 // largest pixel value: 10 bits inside the codec

static inline int clampi(int v, int a, int b) {
  return v < a ? a : v > b ? b : v;
}

static inline int clip10(int v) {
  return v < 0 ? 0 : v > PMAX ? PMAX : v;
}

static inline int ilog2(int v) {
  return 31 - __builtin_clz(v);
}

static int W, H, N; // width, height, frames

// ---------- entropy coder: binary arithmetic coding of logistic-mixed predictions ----------
// Every bit is predicted by up to NC adaptive counters, each looking at different context. Their
// predictions are combined with weights that also adapt. COUNT mode only estimates the cost.
enum { ENC, DEC, COUNT };

#define NEL 48   // kinds of syntax element, see the E_ list in format.h
#define NC 6     // predictions mixed per bit
#define CSZ 1024 // contexts per prediction
#define NSEL 64  // weight sets per element

typedef struct {
  uint16_t p;
  uint16_t n;
} Slot;

typedef struct {
  int mode;
  uint32_t x1, x2, x;
  uint8_t *buf;
  size_t pos, cap, len;
  float bits;
  Slot s[NEL][NC][CSZ];
  float w[NEL][NSEL][NC];
} Coder;

static float stT[4096], sqT[4097], costT[4097], confT[256];
static float rateT[256];
static const float NSC[7] = {
    1,    3.2f, 1.7f, 1.2f,
    1.0f, 0.9f, 0.8f}; // so few-context elements start as confident as many-context ones

static double xln(double v) { // own logarithm: only + - * /, so identical everywhere
  int k = 0;
  while (v > 1.5) {
    v /= 2;
    k++;
  }
  while (v < 0.75) {
    v *= 2;
    k--;
  }
  double z = (v - 1) / (v + 1), z2 = z * z, t = z, s = 0;
  for (int i = 1; i < 40; i += 2) {
    s += t / i;
    t *= z2;
  }
  return 2 * s + k * 0.69314718055994530942;
}

static double xexp(double v) {
  int neg = v < 0;
  if (neg)
    v = -v;
  int k = 0;
  while (v > 0.1) {
    v /= 2;
    k++;
  }
  double t = 1, s = 1;
  for (int i = 1; i < 14; i++) {
    t *= v / i;
    s += t;
  }
  while (k--)
    s *= s;
  return neg ? 1 / s : s;
}
#ifndef W0
#define W0 0.3f
#endif
#ifndef MLR
#define MLR 0.01f
#endif
#ifndef LIMIT
#define LIMIT 160
#endif
static void init_tables(void) {
  for (int i = 0; i < 4096; i++) {
    double p = (i + 0.5) / 4096;
    stT[i] = (float)xln(p / (1 - p));
  }
  for (int i = 0; i <= 4096; i++) {
    double x = (i - 2048) / 170.0;
    sqT[i] = (float)(1 / (1 + xexp(-x)));
  }
  for (int i = 0; i <= 4096; i++) {
    double p = (i < 1 ? 0.5 : i) / 4096.0;
    costT[i] = (float)(-xln(p) / 0.69314718055994530942);
  }
  for (int i = 0; i < 256; i++) {
    confT[i] = (float)((i + 0.4) / (i + 1.6));
    rateT[i] = (float)(1 / (i + 1.6));
  }
}

// Experiment, off unless MURK_PRIOR names a file: start from statistics learned on other clips.
// It gained too little to use (see DECISIONS.md). Both programs need the same file.
// MURK_DUMP makes the encoder write the counts such a file is made from.
static Slot *PRS;
static float *PRW;
static uint32_t *CNT;

static int prior_load(const char *fn) {
  FILE *f = fopen(fn, "rb");
  if (!f)
    return 0;
  size_t a = (size_t)NEL * NC * CSZ, b = (size_t)NEL * NSEL * NC;
  PRS = malloc(a * sizeof(Slot));
  PRW = malloc(b * 4);
  int ok = fread(PRS, sizeof(Slot), a, f) == a && fread(PRW, 4, b, f) == b;
  fclose(f);
  return ok;
}

static void coder_reset(Coder *c) {
  if (PRS) {
    memcpy(c->s, PRS, sizeof c->s);
    memcpy(c->w, PRW, sizeof c->w);
    return;
  }
  for (int e = 0; e < NEL; e++) {
    for (int i = 0; i < NC; i++)
      for (int j = 0; j < CSZ; j++)
        c->s[e][i][j] = (Slot){32768, 0};
    for (int k = 0; k < NSEL; k++)
      for (int i = 0; i < NC; i++)
        c->w[e][k][i] = W0;
  }
}

static inline void put(Coder *c, int b) {
  if (c->pos == c->cap) {
    c->cap = c->cap * 2 + 4096;
    c->buf = realloc(c->buf, c->cap);
  }
  c->buf[c->pos++] = b;
}

static inline int get(Coder *c) {
  return c->pos < c->len ? c->buf[c->pos++] : (c->pos++, 0);
}

static void enc_start(Coder *c) {
  c->x1 = 0;
  c->x2 = ~0u;
  c->mode = ENC;
}

static void dec_start(Coder *c) {
  c->x1 = 0;
  c->x2 = ~0u;
  c->mode = DEC;
  c->x = 0;
  for (int i = 0; i < 4; i++)
    c->x = c->x << 8 | get(c);
}

static void enc_end(Coder *c) {
  uint32_t m = c->x1 + ((c->x2 - c->x1) >> 1);
  put(c, m >> 24);
  put(c, m >> 16);
  put(c, m >> 8);
  put(c, m);
}

static inline int ac(Coder *c, int b, uint32_t p1) { // p1 = P(1) in 1/65536
  uint32_t mid = c->x1 + (uint32_t)(((uint64_t)(c->x2 - c->x1) * p1) >> 16);
  if (c->mode == DEC)
    b = c->x <= mid;
  if (b)
    c->x2 = mid;
  else
    c->x1 = mid + 1;
  while (((c->x1 ^ c->x2) & 0xff000000) == 0) {
    if (c->mode == ENC)
      put(c, c->x2 >> 24);
    else
      c->x = c->x << 8 | get(c);
    c->x1 <<= 8;
    c->x2 = c->x2 << 8 | 255;
  }
  return b;
}

static inline int raw(Coder *c, int b) {
  if (c->mode == COUNT) {
    c->bits += 1;
    return b;
  }
  return ac(c, b, 32768);
}

static inline int bitn(Coder *c, int el, int sel, int b, int n, const int *cx) {
  if (c->mode ==
      COUNT) { // estimate from the two strongest contexts; the search never changes the model
    Slot *a = &c->s[el][0][cx[0]];
    int p = a->p;
    if (n > 1) {
      Slot *d = &c->s[el][1][cx[1]];
      p = (p + d->p) >> 1;
    }
    c->bits += costT[(b ? p : 65536 - p) >> 4];
    return b;
  }
  Slot *s[NC];
  float st[NC], dot = 0, *w = c->w[el][sel];
  for (int i = 0; i < n; i++) {
    s[i] = &c->s[el][i][cx[i]];
    int k = MIN(s[i]->n, 255);
    st[i] = stT[s[i]->p >> 4] * confT[k];
    dot = dot + w[i] * st[i];
  }
  dot = dot * NSC[n];
  if (dot > 11.9f)
    dot = 11.9f;
  if (dot < -11.9f)
    dot = -11.9f;
  float t = dot * 170.0f + 2048.0f;
  int ti = (int)t;
  float fr = t - (float)ti;
  float d1 = sqT[ti + 1] - sqT[ti];
  float p = sqT[ti] + fr * d1;
  int pi = (int)(p * 65536.0f);
  pi = clampi(pi, 24, 65536 - 24);
  b = ac(c, b, pi);
  if (CNT)
    for (int i = 0; i < n; i++)
      CNT[(((size_t)el * NC + i) * CSZ + cx[i]) * 2 + b]++;
  float err = ((b ? 1.0f : 0.0f) - p) * MLR;
  for (int i = 0; i < n; i++) {
    float dw = err * st[i];
    w[i] = w[i] + dw;
    int nn = s[i]->n;
    float r = rateT[nn];
    float d = (b ? 65535.0f : 0.0f) - (float)s[i]->p;
    float u = d * r;
    int q = (int)((float)s[i]->p + u);
    s[i]->p = clampi(q, 32, 65503);
    if (nn < LIMIT)
      s[i]->n = nn + 1;
  }
  return b;
}

#define BIT(c, el, sel, b, ...)                                                                    \
  ({                                                                                               \
    int cx_[] = {__VA_ARGS__};                                                                     \
    bitn(c, el, sel, b, (int)(sizeof(cx_) / sizeof(int)), cx_);                                    \
  })

// Exp-Golomb style number with adaptive bits
static int num(Coder *c, int el, int ctx, int v) {
  int k = 0, vk = c->mode == DEC ? 0 : ilog2(v + 1);
  while (k < 18 && BIT(c, el, 0, vk > k, ctx * 20 + k, k))
    k++;
  int r = 1;
  for (int i = k - 1; i >= 0; i--) {
    int b = c->mode == DEC ? 0 : ((v + 1) >> i) & 1;
    b = i == k - 1 ? BIT(c, el, 1, b, 600 + ctx * 20 + k, 600 + k) : raw(c, b);
    r = r * 2 + b;
  }
  return r - 1;
}

// ---------- pictures ----------
typedef struct {
  int16_t mv[2][2];
  int8_t ref[2];
} Mot; // ref -1 = unused; quarter-pel

typedef struct {
  uint8_t done, w8, h8, intra, skip, merge, midx, imode, cmode, txs, cbf, obmc;
  Mot m;
  int16_t mvd[2][2];
} Info;

typedef struct {
  int16_t mv[2];
  int16_t dpoc;
} TMv;

typedef struct {
  int poc, layer, qp;
  pel *base[3];
  pel *p[3];
  int st[3];
  TMv *tm;
  pel *ph[16];
  pel *phb;
  long used;
} Pic;

static int GW, GH;

static Pic *pic_new(void) {
  Pic *f = calloc(1, sizeof *f);
  for (int i = 0; i < 3; i++) {
    int s = i > 0, pd = PAD >> s;
    f->st[i] = (W >> s) + 2 * pd;
    f->base[i] = calloc(f->st[i] * ((H >> s) + 2 * pd), 2);
    f->p[i] = f->base[i] + pd * f->st[i] + pd;
  }
  f->tm = calloc(GW * GH, sizeof(TMv));
  return f;
}

static void pic_free(Pic *f) {
  for (int i = 0; i < 3; i++)
    free(f->base[i]);
  free(f->tm);
  free(f->phb);
  free(f);
}

static void extend(Pic *f) {
  for (int i = 0; i < 3; i++) {
    int s = i > 0, pd = PAD >> s, w = W >> s, h = H >> s, st = f->st[i];
    pel *p = f->p[i];
    for (int y = 0; y < h; y++)
      for (int x = 0; x < pd; x++) {
        p[y * st - 1 - x] = p[y * st];
        p[y * st + w + x] = p[y * st + w - 1];
      }
    for (int y = 1; y <= pd; y++) {
      memcpy(p - y * st - pd, p - pd, st * 2);
      memcpy(p + (h - 1 + y) * st - pd, p + (h - 1) * st - pd, st * 2);
    }
  }
}

static const int LF[4][8] = {{0, 0, 0, 64, 0, 0, 0, 0},
                             {-1, 4, -10, 58, 17, -5, 1, 0},
                             {-1, 4, -11, 40, 40, -11, 4, -1},
                             {0, 1, -5, 17, 58, -10, 4, -1}};
static const int CF[8][4] = {{0, 64, 0, 0},    {-2, 58, 10, -2}, {-4, 54, 16, -2},
                             {-6, 46, 28, -4}, {-4, 36, 36, -4}, {-4, 28, 46, -6},
                             {-2, 16, 54, -4}, {-2, 10, 58, -2}};
static long phclock;
// all 16 quarter-pel positions, 14-bit precision (pixel<<4)
static int PHCAP = 5;

static void phases(Pic **dpb, int nd, Pic *f) {
  f->used = ++phclock;
  if (f->phb)
    return;
  int cnt = 0;
  Pic *old = 0;
  for (int i = 0; i < nd; i++)
    if (dpb[i] && dpb[i]->phb) {
      cnt++;
      if (!old || dpb[i]->used < old->used)
        old = dpb[i];
    }
  int st = f->st[0], hh = H + 2 * PAD;
  size_t sz = (size_t)st * hh;
  if (cnt >= PHCAP) {
    f->phb = old->phb;
    old->phb = 0;
  } else
    f->phb = malloc(sz * 16 * 2);
  memset(f->phb, 0, sz * 32);
  for (int i = 0; i < 16; i++)
    f->ph[i] = f->phb + sz * i + PAD * st + PAD;
  int *t = malloc(sz * 4);
  pel *b = f->base[0];
  for (int fx = 0; fx < 4; fx++) {
    const int *c = LF[fx];
    for (int y = 0; y < hh; y++) {
      pel *r = b + y * st;
      int *o = t + y * st;
      for (int x = 3; x < st - 4; x++)
        o[x] = c[0] * r[x - 3] + c[1] * r[x - 2] + c[2] * r[x - 1] + c[3] * r[x] + c[4] * r[x + 1] +
               c[5] * r[x + 2] + c[6] * r[x + 3] + c[7] * r[x + 4];
    }
    for (int fy = 0; fy < 4; fy++) {
      const int *d = LF[fy];
      pel *O = f->phb + sz * (fy * 4 + fx);
      for (int y = 3; y < hh - 4; y++) {
        int *r = t + y * st;
        pel *o = O + y * st;
        for (int x = 3; x < st - 4; x++)
          o[x] = (d[0] * r[x - 3 * st] + d[1] * r[x - 2 * st] + d[2] * r[x - st] + d[3] * r[x] +
                  d[4] * r[x + st] + d[5] * r[x + 2 * st] + d[6] * r[x + 3 * st] +
                  d[7] * r[x + 4 * st] + 128) >>
                 8;
      }
    }
  }
  free(t);
}

// ---------- transforms (separable, any size 4..64, orthonormal) ----------
static float TM[7][64][64];

static void init_tx(void) {
  for (int l = 2; l <= 6; l++) {
    int n = 1 << l;
    for (int k = 0; k < n; k++)
      for (int i = 0; i < n; i++) {
        double v = sqrt((k ? 2.0 : 1.0) / n) * cos(M_PI * (2 * i + 1) * k / (2.0 * n));
        TM[l][k][i] = (float)(floor(v * 65536 + 0.5) / 65536);
      }
  }
}

static void fdct(const int *r, int rs, float *o, int w, int h) { // o: ch x cw low-frequency block
  int lw = ilog2(w), lh = ilog2(h), cw = MIN(w, 32), ch = MIN(h, 32);
  float t[64 * 32];
  for (int y = 0; y < h; y++) {
    for (int k = 0; k < cw; k++) {
      float s = 0;
      float *T = TM[lw][k];
      { // encoder only, so summation order need not be exact
#pragma clang fp reassociate(on)
        for (int x = 0; x < w; x++)
          s += T[x] * (float)r[y * rs + x];
      }
      t[y * cw + k] = s;
    }
  }
  for (int k = 0; k < ch; k++) {
    float *O = o + k * cw;
    for (int j = 0; j < cw; j++)
      O[j] = 0;
    for (int y = 0; y < h; y++) {
      float c = TM[lh][k][y], *q = t + y * cw;
      for (int j = 0; j < cw; j++)
        O[j] += c * q[j];
    }
  }
}

static void idct(const float *c, int *r, int rs, int w, int h) {
  int lw = ilog2(w), lh = ilog2(h), cw = MIN(w, 32), ch = MIN(h, 32);
  float t[64 * 32];
  memset(t, 0, sizeof(float) * h * cw);
  for (int k = 0; k < ch; k++) {
    int nz = 0;
    for (int j = 0; j < cw; j++)
      nz |= c[k * cw + j] != 0;
    if (!nz)
      continue;
    for (int y = 0; y < h; y++) {
      float a = TM[lh][k][y];
      float *q = t + y * cw;
      const float *C = c + k * cw;
      for (int j = 0; j < cw; j++) {
        float m = a * C[j];
        q[j] = q[j] + m;
      }
    }
  }
  for (int y = 0; y < h; y++) {
    float o[64];
    for (int x = 0; x < w; x++)
      o[x] = 0;
    for (int k = 0; k < cw; k++) {
      float a = t[y * cw + k];
      if (a == 0)
        continue;
      float *T = TM[lw][k];
      for (int x = 0; x < w; x++) {
        float m = a * T[x];
        o[x] = o[x] + m;
      }
    }
    for (int x = 0; x < w; x++)
      r[y * rs + x] = (int)floorf(o[x] + 0.5f);
  }
}

static uint16_t *SCAN[6][6]; // position lists by anti-diagonal

static void init_scan(void) {
  for (int a = 2; a <= 5; a++)
    for (int b = 2; b <= 5; b++) {
      int w = 1 << a, h = 1 << b, n = 0;
      uint16_t *s = malloc(w * h * 2);
      for (int d = 0; d < w + h - 1; d++)
        for (int i = 0; i <= d; i++) {
          int x = d & 1 ? i : d - i, y = d - x;
          if (x < w && y < h)
            s[n++] = y << 8 | x;
        }
      SCAN[a][b] = s;
    }
}

static float qstep(int qp) {
  float s = 1;
  int k = qp - 4;
  static const float f[6] = {1.f, 1.122462f, 1.259921f, 1.414214f, 1.587401f, 1.781797f};
  s = f[((k % 6) + 6) % 6];
  int e = (k - ((k % 6) + 6) % 6) / 6;
  while (e > 0) {
    s *= 2;
    e--;
  }
  while (e < 0) {
    s *= 0.5f;
    e++;
  }
  return s * 4;
} // *4: 10-bit pixels
