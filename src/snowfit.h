// Encoder side of marine snow: find specks, follow them, keep those that should save more bits than
// they cost.
static float SNA = 3.0f;      // scale of the guess of what the block coder spends on a speck
static float SNT = 2.0f;      // a speck must save this many times its cost
static float SNQ = 0.5f;      // and explain this share of what stands out from the surroundings
static float SNC = 1;         // weight of pixels pushed below black
static int SNV = 0, SNSH = 1; // print details; allow streaks
static pel *RY;               // luma with the specks found so far removed
static float SL;              // squared error worth one bit

static inline float fb(float e) {
  return e <= 0 ? 0 : SNA * log2f(1 + e / (SNA * SL));
} // rough bits the block coder spends on a speck of this energy

static inline float g1(float d, float s) {
  return expf(-d * d / (2 * s * s));
}

static float fit_at(int t, float x, float y, int sg,
                    float *amp) { // energy explained by a speck here, over a flat background
  float s = SGV[sg];
  int r = (int)(2.5f * s) + 2, X = (int)floorf(x + .5f), Y = (int)floorf(y + .5f);
  int x0 = MAX(0, X - r), x1 = MIN(W - 1, X + r), y0 = MAX(0, Y - r), y1 = MIN(H - 1, Y + r);
  if (x1 - x0 < 3 || y1 - y0 < 3 || X < -1 || Y < -1 || X > W || Y > H)
    return 0;
  float gx[64], gy[64];
  for (int i = x0; i <= x1; i++)
    gx[i - x0] = g1(i - x, s);
  for (int j = y0; j <= y1; j++)
    gy[j - y0] = g1(j - y, s);
  float a = 0, b = 0, c = 0, d = 0;
  int n = (x1 - x0 + 1) * (y1 - y0 + 1);
  const pel *p = RY + (size_t)t * W * H;
  for (int j = y0; j <= y1; j++) {
    float u = 0, v = 0, q = 0, z = 0;
    for (int i = x0; i <= x1; i++) {
      float g = gx[i - x0], w = p[j * W + i];
      u += g;
      v += g * g;
      q += g * w;
      z += w;
    }
    a += u * gy[j - y0];
    b += v * gy[j - y0] * gy[j - y0];
    c += q * gy[j - y0];
    d += z;
  }
  float tt = b - a * a / n, tv = c - a * d / n;
  if (tt <= 1e-3f || tv <= 0)
    return 0;
  *amp = tv / tt;
  return tv * tv / tt;
}

static float refine(int t, float *x, float *y, int sg, float *amp) {
  float b = fit_at(t, *x, *y, sg, amp);
  for (float h = .5f; h > .1f; h *= .5f)
    for (int it = 0; it < 4; it++) {
      int m = 0;
      static const int D[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
      for (int k = 0; k < 4; k++) {
        float a, e = fit_at(t, *x + h * D[k][0], *y + h * D[k][1], sg, &a);
        if (e > b) {
          b = e;
          *x += h * D[k][0];
          *y += h * D[k][1];
          *amp = a;
          m = 1;
        }
      }
      if (!m)
        break;
    }
  return b;
}

typedef struct {
  float e;
  int16_t t, x, y, sg;
} Seed;

static int seedcmp(const void *a, const void *b) {
  float x = ((Seed *)a)->e, y = ((Seed *)b)->e;
  return x < y ? 1 : x > y ? -1 : ((Seed *)a)->t - ((Seed *)b)->t;
}

static int find_seeds(Seed **out, float emin) {
  int cap = 1 << 16, n = 0;
  Seed *S0 = malloc(cap * sizeof(Seed));
  float *tmp = malloc(4 * W * H), *cg = malloc(4 * W * H), *bx = malloc(4 * W * H),
        *E = malloc(4 * W * H);
  static const int SS[4] = {1, 3, 5, 7};
  uint8_t *mk = malloc(W * H);
  for (int t = 0; t < N; t++) {
    const pel *p = RY + (size_t)t * W * H;
    int f0 = n;
    for (int q = 0; q < 4; q++) {
      int sg = SS[q];
      float s = SGV[sg];
      int r = (int)(2.5f * s) + 2, m = 2 * r + 1;
      float g[64], a = 0, b = 0;
      for (int i = 0; i < m; i++) {
        g[i] = g1(i - r, s);
        a += g[i];
        b += g[i] * g[i];
      }
      float A = a * a, tt = b * b - A * A / (m * m);
      for (int pass = 0; pass < 2; pass++) {
        float *o = pass ? bx : cg;
        for (int y = 0; y < H; y++) {
          const pel *z = p + y * W;
          float *T = tmp + y * W;
          for (int x = 0; x < W; x++)
            T[x] = 0;
          for (int i = 0; i < m; i++) {
            float k = pass ? 1 : g[i];
            for (int x = r; x < W - r; x++)
              T[x] += k * z[x + i - r];
          }
        }
        for (int y = r; y < H - r; y++) {
          float *T = o + y * W;
          for (int x = 0; x < W; x++)
            T[x] = 0;
          for (int i = 0; i < m; i++) {
            float k = pass ? 1 : g[i];
            const float *z = tmp + (y + i - r) * W;
            for (int x = r; x < W - r; x++)
              T[x] += k * z[x];
          }
        }
      }
      memset(E, 0, 4 * W * H);
      for (int y = r; y < H - r; y++)
        for (int x = r; x < W - r; x++) {
          float v = cg[y * W + x] - A * bx[y * W + x] / (m * m);
          E[y * W + x] = v > 0 ? v * v / tt : 0;
        }
      for (int y = r; y < H - r; y++)
        for (int x = r; x < W - r; x++) {
          float e = E[y * W + x];
          if (e < emin)
            continue;
          const float *z = E + y * W + x;
          if (e < z[1] || e < z[-1] || e < z[W] || e < z[-W] || e < z[W + 1] || e < z[W - 1] ||
              e < z[-W + 1] || e < z[-W - 1])
            continue;
          if (n == cap) {
            cap *= 2;
            S0 = realloc(S0, cap * sizeof(Seed));
          }
          S0[n++] = (Seed){e, t, x, y, sg};
        }
    }
    qsort(S0 + f0, n - f0, sizeof(Seed), seedcmp);
    memset(mk, 0, W * H);
    int o = f0; // one seed per spot, strongest size wins
    for (int i = f0; i < n; i++) {
      Seed z = S0[i];
      if (mk[z.y * W + z.x])
        continue;
      int r = (int)(1.3f * SGV[z.sg]) + 1;
      for (int y = MAX(0, z.y - r); y <= MIN(H - 1, z.y + r); y++)
        for (int x = MAX(0, z.x - r); x <= MIN(W - 1, z.x + r); x++)
          mk[y * W + x] = 1;
      S0[o++] = z;
    }
    n = o;
  }
  free(tmp);
  free(cg);
  free(bx);
  free(E);
  free(mk);
  qsort(S0, n, sizeof(Seed), seedcmp);
  *out = S0;
  return n;
}

static int amp_idx(float a) {
  return clampi((int)lrintf(4 * log2f(MAX(a, 1) / 6)), 0, NAM - 1);
}

#define CELL 64
static uint8_t
    *DEAD; // places already tried and rejected, so the same object isn't retried in every frame
static float *VF; // last known drift per area and frame: vx, vy, weight

static void vf_get(int t, float x, float y, float *vx, float *vy, float *w) {
  *vx = *vy = *w = 0;
  int cx = clampi((int)x / CELL, 0, W / CELL - 1), cy = clampi((int)y / CELL, 0, H / CELL - 1);
  float n = 0;
  for (int j = -1; j <= 1; j++)
    for (int i = -1; i <= 1; i++)
      for (int k = -1; k <= 1; k++) {
        int X = cx + i, Y = cy + j, T = t + k;
        if (X < 0 || Y < 0 || T < 0 || X >= W / CELL || Y >= H / CELL || T >= N)
          continue;
        float *v = VF + 3 * (((size_t)T * (H / CELL) + Y) * (W / CELL) + X);
        *vx += v[0];
        *vy += v[1];
        n += v[2];
      }
  if (n > 0) {
    *vx /= n;
    *vy /= n;
    *w = n;
  }
}

static float speck_gain(Speck p, const float *pe, float *xp, float *vp) {
  float gain = 0, ev = 0, ex = 0;
  int lo = p.t0, hi = p.t0 + p.n - 1;
  static int *D;
  if (!D)
    D = calloc(W * H, sizeof(int));
  for (int u = lo; u <= hi; u++) {
    int X, Y, A;
    speck_at(&p, u, &X, &Y, &A);
    X >>= 4;
    Y >>= 4;
    int r = speck_r(&p), x0 = MAX(0, X - r), x1 = MIN(W - 1, X + r), y0 = MAX(0, Y - r),
        y1 = MIN(H - 1, Y + r);
    if (x1 <= x0 || y1 <= y0)
      continue;
    speck_draw(&p, u, D);
    const pel *q = RY + (size_t)u * W * H;
    float ss = 0, sv = 0, s1 = 0, v1 = 0, vv = 0, neg = 0;
    int c = 0;
    for (int j = y0; j <= y1; j++)
      for (int i = x0; i <= x1; i++) {
        float d = D[j * W + i] / 64.f, v = q[j * W + i];
        ss += d * d;
        sv += d * v;
        s1 += d;
        v1 += v;
        vv += v * v;
        c++;
        if (d > 0 && v < d)
          neg += v < 0 ? d * d : (d - v) * (d - v);
        D[j * W + i] = 0;
      }
    float de = 2 * (sv - s1 * v1 / c) - (ss - s1 * s1 / c);
    ev += vv - v1 * v1 / c;
    ex += de;
    float e0 = MAX(pe[u], de);
    if (pe[u] <= 0)
      e0 = MAX(0, de);
    gain += de > 0 ? fb(e0) - fb(e0 - de) : -fb(-de);
    gain -= SNC * neg / SL;
  } // pixels pushed below black are lost for good
  *xp = ex;
  *vp = ev;
  return gain;
}

static int fit_speck(const Seed *z, Speck *P) {
  float px[4096], py[4096], pe[4096], pa[4096];
  if (N > 4096)
    return 0;
  int t = z->t, sg = z->sg;
  float x = z->x, y = z->y, a, e = refine(t, &x, &y, sg, &a);
  if (e < .6f * z->e)
    return 0;
  {
    float s = SGV[sg];
    int r = (int)(2.5f * s) + 2, n = 0;
    float a1 = 0, a2 = 0;
    const pel *p = RY + (size_t)t * W * H;
    for (int j = MAX(0, z->y - r); j <= MIN(H - 1, z->y + r); j++)
      for (int i = MAX(0, z->x - r); i <= MIN(W - 1, z->x + r); i++) {
        float v = p[j * W + i];
        a1 += v;
        a2 += v * v;
        n++;
      }
    if (e < .6f * SNQ * (a2 - a1 * a1 / n))
      return 0;
  }
  for (int k = -1; k <= 1; k += 2) {
    while (sg + k >= 0 && sg + k < NSG) {
      float X = x, Y = y, A, E = refine(t, &X, &Y, sg + k, &A);
      if (E <= e)
        break;
      e = E;
      x = X;
      y = Y;
      a = A;
      sg += k;
    }
  }
  float s = SGV[sg];
  px[t] = x;
  py[t] = y;
  pe[t] = e;
  pa[t] = a;
  int lo = t, hi = t;
  float v0x = 0, v0y = 0;
  for (int dir = 1; dir >= -1; dir -= 2) {
    float X = x, Y = y, A = a, vx = v0x, vy = v0y, w;
    int known = dir < 0 && hi > t, miss = 0, last = t;
    if (!known) {
      vf_get(t, x, y, &vx, &vy, &w);
      vx *= dir;
      vy *= dir;
      known = w > 3;
    } else {
      vx = -vx;
      vy = -vy;
    }
    for (int u = t + dir; u >= 0 && u < N && miss < 3; u += dir) {
      int g = AB(u - last);
      float cx = X + vx * g, cy = Y + vy * g;
      if (cx < -1 || cy < -1 || cx > W || cy > H)
        break;
      int rad = (known ? 3 : 9) + (int)(s * .5f) + miss;
      float b = 0, bx = 0, by = 0, ba = 0;
      for (int j = -rad; j <= rad; j++)
        for (int i = -rad; i <= rad; i++) {
          float q, E = fit_at(u, cx + i, cy + j, sg, &q);
          if (q < .4f * A || q > 2.5f * A || E <= 0)
            continue;
          float sc = E * expf(-(i * i + j * j) / (known ? 18.f : 120.f));
          if (sc > b) {
            b = sc;
            bx = cx + i;
            by = cy + j;
            ba = q;
          }
        }
      if (b <= 0) {
        miss++;
        px[u] = cx;
        py[u] = cy;
        pe[u] = 0;
        pa[u] = A;
        continue;
      }
      float E = refine(u, &bx, &by, sg, &ba);
      if (E < .12f * pe[t] || E < 1.0f * SL) {
        miss++;
        px[u] = cx;
        py[u] = cy;
        pe[u] = 0;
        pa[u] = A;
        continue;
      }
      float nx = (bx - X) / g, ny = (by - Y) / g;
      if (known) {
        vx = .6f * vx + .4f * nx;
        vy = .6f * vy + .4f * ny;
      } else {
        vx = nx;
        vy = ny;
      }
      if (last == t && dir > 0) {
        v0x = nx;
        v0y = ny;
      }
      known = 1;
      px[u] = X = bx;
      py[u] = Y = by;
      pe[u] = E;
      pa[u] = A = .7f * A + .3f * ba;
      pa[u] = ba;
      last = u;
      miss = 0;
      if (dir > 0)
        hi = u;
      else
        lo = u;
    }
  }
  int n = hi - lo + 1;
  for (int u = lo; u <= hi; u++) {
    int X = (int)(px[u] + .5f), Y = (int)(py[u] + .5f);
    if (pe[u] > 0)
      for (int j = -1; j <= 1; j++)
        for (int i = -1; i <= 1; i++)
          if (X + i >= 0 && Y + j >= 0 && X + i < W && Y + j < H)
            DEAD[((size_t)u * H + Y + j) * W + X + i] = 1;
  }
  if (n < 3)
    return 0;
  // smooth corner positions, then choose corners by dynamic programming
  float qx[4096], qy[4096], qa[4096];
  for (int u = lo; u <= hi; u++) {
    float sw = 0, st = 0, stt = 0, sx = 0, sy = 0, sxt = 0, syt = 0, sa = 0;
    for (int k = MAX(lo, u - 3); k <= MIN(hi, u + 3); k++) {
      float w = pe[k] > 0 ? 1 : .01f, d = k - u;
      sw += w;
      st += w * d;
      stt += w * d * d;
      sx += w * px[k];
      sy += w * py[k];
      sxt += w * d * px[k];
      syt += w * d * py[k];
      sa += w * pa[k];
    }
    float D = sw * stt - st * st;
    if (D > 1e-3f) {
      qx[u] = (stt * sx - st * sxt) / D;
      qy[u] = (stt * sy - st * syt) / D;
    } else {
      qx[u] = sx / sw;
      qy[u] = sy / sw;
    }
    qa[u] = sa / sw;
  }
#define QP(v) ((int)lrintf(2 * (v)))
  static float dc[4096][NLEN + 1];
  static int8_t df[4096][NLEN + 1];
  int R = n;
  for (int i = 0; i < R; i++)
    for (int l = 0; l <= NLEN; l++)
      dc[i][l] = 1e30f;
  dc[0][NLEN] = 0;
  float vx0 = 0, vy0 = 0, w0;
  vf_get(lo, qx[lo], qy[lo], &vx0, &vy0, &w0);
  for (int i = 0; i < R - 1; i++)
    for (int l = 0; l < NLEN; l++) {
      int len = SLEN[l];
      if (l && SLEN[l - 1] >= R - 1 - i)
        break;
      len = MIN(len, R - 1 - i);
      int A = lo + i, B = A + len;
      float ax = QP(qx[A]) * .5f, ay = QP(qy[A]) * .5f, bx = QP(qx[B]) * .5f, by = QP(qy[B]) * .5f,
            c = 0;
      for (int u = 1; u <= len; u++) {
        float f = (float)u / len, dx = ax + (bx - ax) * f - px[A + u],
              dy = ay + (by - ay) * f - py[A + u];
        c += fb(pe[A + u] * MIN(1, (dx * dx + dy * dy) / (2 * s * s)));
      }
      int best = -1;
      float bc = 1e30f;
      for (int p = 0; p <= NLEN; p++) {
        if (dc[i][p] >= 1e29f)
          continue;
        float ux, uy;
        if (p == NLEN) {
          ux = vx0;
          uy = vy0;
        } else {
          int g = 0; /* length actually used before */
          g = SLEN[p];
          if (g > i)
            continue;
          ux = (QP(qx[A]) - QP(qx[A - g])) * .5f / g;
          uy = (QP(qy[A]) - QP(qy[A - g])) * .5f / g;
        }
        float ex = fabsf(bx - ax - ux * len) * 2, ey = fabsf(by - ay - uy * len) * 2,
              q = dc[i][p] + c + 3.5f + (ex < .5f ? 1 : 1.5f + 2 * log2f(1 + ex)) +
                  (ey < .5f ? 1 : 1.5f + 2 * log2f(1 + ey));
        if (q < bc) {
          bc = q;
          best = p;
        }
      }
      if (best >= 0 && bc < dc[i + len][l]) {
        dc[i + len][l] = bc;
        df[i + len][l] = best;
      }
    }
  int l = -1;
  for (int k = 0; k < NLEN; k++)
    if (l < 0 || dc[R - 1][k] < dc[R - 1][l])
      l = k;
  if (dc[R - 1][l] >= 1e29f)
    return 0;
  int st[KMAX], k = 0, i = R - 1, first = 1;
  st[k++] = i;
  while (i > 0) {
    int g = SLEN[l];
    int j;
    if (first) {
      j = -1;
      for (int q = 0; q < R; q++)
        if (MIN(g, R - 1 - q) == R - 1 - q && (l == 0 || SLEN[l - 1] < R - 1 - q) &&
            dc[q][df[i][l]] < 1e29f) { // the last piece may be cut short
          if (j < 0 || dc[q][df[i][l]] < dc[j][df[i][l]])
            j = q;
        }
      first = 0;
      if (j < 0)
        return 0;
    } else
      j = i - g;
    if (j < 0)
      return 0;
    l = df[i][l];
    i = j;
    if (k >= KMAX)
      return 0;
    st[k++] = i;
  }
  Speck p;
  memset(&p, 0, sizeof p);
  p.t0 = lo;
  p.n = n;
  p.sg = sg;
  p.nk = k;
  for (int q = 0; q < k; q++) {
    int u = lo + st[k - 1 - q];
    p.kt[q] = u;
    p.kx[q] = clampi(QP(qx[u]), -60, 2 * W + 60);
    p.ky[q] = clampi(QP(qy[u]), -60, 2 * H + 60);
    p.ka[q] = amp_idx(qa[u]);
    if (q && AB(p.ka[q] - p.ka[q - 1]) == 1)
      p.ka[q] = p.ka[q - 1];
  }
  Speck rnd = p;
  if (SNSH) { // is it a streak? compare shapes on a few frames
    static __thread int *D2;
    if (!D2)
      D2 = calloc(W * H, sizeof(int));
    float bj = 0;
    int bs = 0, bg = sg, ba = 0;
    Speck o = p;
    for (int g = MAX(0, sg - 2); g <= sg; g++)
      for (int sh = 0; sh < NSH; sh++) {
        if (!sh && g != sg)
          continue;
        p.sg = g;
        p.sh = sh;
        float sss = 0, ssv = 0, J = 0;
        int nf = 0;
        for (int q = 0; q < 5; q++) {
          int u = lo + (n - 1) * q / 4;
          if (pe[u] <= 0)
            continue;
          int X, Y, A;
          speck_at(&p, u, &X, &Y, &A);
          X >>= 4;
          Y >>= 4;
          int r = GR[sg] + 6, x0 = MAX(0, X - r), x1 = MIN(W - 1, X + r), y0 = MAX(0, Y - r),
              y1 = MIN(H - 1, Y + r);
          if (x1 <= x0 || y1 <= y0)
            continue;
          speck_draw(&p, u, D2);
          const pel *z_ = RY + (size_t)u * W * H;
          float ss = 0, sv = 0, s1 = 0, v1 = 0;
          int c = 0;
          for (int j = y0; j <= y1; j++)
            for (int i = x0; i <= x1; i++) {
              float d = D2[j * W + i] / 64.f, v = z_[j * W + i];
              ss += d * d;
              sv += d * v;
              s1 += d;
              v1 += v;
              c++;
            }
          int R2 = speck_r(&p) + 1;
          for (int j = MAX(0, Y - R2); j <= MIN(H - 1, Y + R2); j++)
            for (int i = MAX(0, X - R2); i <= MIN(W - 1, X + R2); i++)
              D2[j * W + i] = 0;
          sss += ss - s1 * s1 / c;
          ssv += sv - s1 * v1 / c;
          nf++;
        }
        if (!nf || ssv <= 0 || sss <= 0)
          continue;
        J = ssv * ssv / sss;
        if (J > bj * (sh && !bs ? 1.08f : 1)) {
          bj = J;
          bs = sh;
          bg = g;
          ba = (int)lrintf(4 * log2f(ssv / sss));
        }
      }
    p = o;
    p.sg = bg;
    p.sh = bs;
    if (bs)
      for (int q = 0; q < k; q++)
        p.ka[q] = clampi(p.ka[q] + ba, 0, NAM - 1);
    sg = bg;
  }
  // what the quantised speck really removes, frame by frame
  float gain = 0, cost = 27, ev = 0, ex = 0;
  for (int q = 1; q < k; q++) {
    int len = p.kt[q] - p.kt[q - 1];
    float ux, uy;
    if (q > 1) {
      int g = p.kt[q - 1] - p.kt[q - 2];
      ux = (float)(p.kx[q - 1] - p.kx[q - 2]) * len / g;
      uy = (float)(p.ky[q - 1] - p.ky[q - 2]) * len / g;
    } else {
      ux = 2 * vx0 * len;
      uy = 2 * vy0 * len;
    }
    cost += 3.5f + (p.ka[q] != p.ka[q - 1] ? 3 : 0) +
            (1.2f + 1.7f * log2f(1 + fabsf(p.kx[q] - p.kx[q - 1] - ux))) +
            (1.2f + 1.7f * log2f(1 + fabsf(p.ky[q] - p.ky[q - 1] - uy)));
  }
  static int *D;
  if (!D)
    D = calloc(W * H, sizeof(int));
  gain = speck_gain(p, pe, &ex, &ev);
  if (p.sh) {
    float x2, v2, g2 = speck_gain(rnd, pe, &x2, &v2);
    if (g2 + 4 >= gain) {
      p = rnd;
      sg = p.sg;
      gain = g2;
      ex = x2;
      ev = v2;
    }
  } // a streak must beat the round shape over its whole life
  if (gain < SNT * cost || ex < SNQ * ev)
    return 0; // the speck must explain most of what stands out from its surroundings
  for (int u = lo; u <= hi; u++) {
    speck_draw(&p, u, D);
    int X, Y, A;
    speck_at(&p, u, &X, &Y, &A);
    X >>= 4;
    Y >>= 4;
    int r = speck_r(&p);
    pel *q = RY + (size_t)u * W * H;
    for (int j = MAX(0, Y - r); j <= MIN(H - 1, Y + r); j++)
      for (int i = MAX(0, X - r); i <= MIN(W - 1, X + r); i++) {
        q[j * W + i] -= (D[j * W + i] + 32) >> 6;
        D[j * W + i] = 0;
      }
    if (u > lo && pe[u] > 0 && pe[u - 1] > 0) {
      int cx = clampi((int)px[u] / CELL, 0, W / CELL - 1),
          cy = clampi((int)py[u] / CELL, 0, H / CELL - 1);
      float *v = VF + 3 * (((size_t)u * (H / CELL) + cy) * (W / CELL) + cx);
      v[0] += px[u] - px[u - 1];
      v[1] += py[u] - py[u - 1];
      v[2]++;
    }
  }
  *P = p;
  return 1;
}

static int speckcmp(const void *a, const void *b) {
  const Speck *p = a, *q = b;
  return p->t0 != q->t0         ? p->t0 - q->t0
         : p->ky[0] != q->ky[0] ? p->ky[0] - q->ky[0]
                                : p->kx[0] - q->kx[0];
}

static Speck *snow_fit(int bq, int *np) { // RY must hold the 10-bit source luma
  float st = qstep(bq + 6);
  SL = LAMK * st * st * .26f;
  int cap = 65535, n = 0;
  Speck *P = malloc(sizeof(Speck) * cap);
  VF = calloc((size_t)N * (W / CELL) * (H / CELL) * 3, 4);
  for (int pass = 0; pass < 2; pass++) {
    Seed *z;
    int m = find_seeds(&z, 3 * SL), b = n;
    DEAD = calloc((size_t)N * W, H);
    for (int i = 0; i < m && n < cap; i++)
      if (!DEAD[((size_t)z[i].t * H + z[i].y) * W + z[i].x])
        n += fit_speck(&z[i], &P[n]);
    free(z);
    free(DEAD);
    if (SNV)
      fprintf(stderr, "snow pass %d: %d seeds, %d specks\n", pass, m, n - b);
  }
  qsort(P, n, sizeof(Speck), speckcmp);
  *np = n;
  free(VF);
  return P;
}
