// murkdec: reads a murk file and writes the video, or only the scene or only the specks.
#include "format.h"
#include "snow.h"

static void sbdec(Codec *C, int x, int y, int w, int h, int bt) {
  int s = split_code(C, 0, x, y, w, h, bt);
  if (s == 1) {
    for (int i = 0; i < 4; i++)
      sbdec(C, x + (i & 1) * w / 2, y + (i >> 1) * h / 2, w / 2, h / 2, 0);
    return;
  }
  if (s == 2) {
    sbdec(C, x, y, w, h / 2, bt + 1);
    sbdec(C, x, y + h / 2, w, h / 2, bt + 1);
    return;
  }
  if (s == 3) {
    sbdec(C, x, y, w / 2, h, bt + 1);
    sbdec(C, x + w / 2, y, w / 2, h, bt + 1);
    return;
  }
  Info I;
  leaf_code(C, &I, x, y, w, h);
  leaf_recon(C, &I, x, y, w, h);
  mark_edges(C, &I, x, y, w, h);
  leaf_done(C, &I, x, y, w, h);
}

int main(int c, char **v) {
  if (c < 3) {
    fprintf(stderr, "murkdec in.murk out.yuv [scene|specks]\n");
    return 2;
  }
  int view = c > 3 ? !strcmp(v[3], "scene")    ? 1
                     : !strcmp(v[3], "specks") ? 2
                                               : 0
                   : 0; // look at one part of the video
  FILE *f = fopen(v[1], "rb");
  if (!f)
    return 1;
  fseek(f, 0, 2);
  long n = ftell(f);
  rewind(f);
  uint8_t *b = malloc(n);
  if (fread(b, 1, n, f) != (size_t)n)
    return 1;
  fclose(f);
  if (n < 12 || memcmp(b, "MRK", 3) || b[3] < 1 || b[3] > 2) {
    fprintf(stderr, "not a murk file\n");
    return 1;
  }
  W = b[4] * 64;
  H = b[5] * 64;
  N = b[6] | b[7] << 8;
  int bq = b[8], cq = (int8_t)b[9];
  if (!W || !H || !N)
    return 1;
  init_all();
  if (getenv("MURK_PRIOR") && !prior_load(getenv("MURK_PRIOR"))) {
    fprintf(stderr, "bad statistics file\n");
    return 1;
  }
  Codec *C = codec_new();
  C->c.buf = b;
  C->c.len = n;
  C->c.pos = 10;
  dec_start(&C->c);
  int SNOW = b[3] == 2, NSP = 0, *SD = 0;
  Speck *SP_ = 0;
  if (SNOW) {
    snow_init();
    SD = malloc(sizeof(int) * W * H);
    NSP = snow_syntax(&C->c, &SP_, 0);
  }
  uint8_t *out = malloc((size_t)W * H * 3 / 2 * N);
  Sch s[4096];
  int k = sched(s);
  for (int i = 0; i < k; i++) {
    frame_begin(C, &s[i]);
    int dq = num(&C->c, E_HDR, s[i].layer, 0);
    set_qp(C, bq + dq, cq);
    for (int y = 0; y < H; y += SB)
      for (int x = 0; x < W; x += SB) {
        memset(C->L, 0, sizeof C->L);
        int q = 0;
        sb_qp(C, &q);
        sbdec(C, x, y, SB, SB, 0);
      }
    deblock(C);
    int m = 0;
    Alf a;
    memset(&a, 0, sizeof a);
    alf_syntax(C, &m, &a);
    alf_apply(C, m, &a);
    frame_end(C);
    uint8_t *o = out + (size_t)s[i].poc * W * H * 3 / 2;
    if (SNOW)
      snow_frame(SP_, NSP, s[i].poc, SD);
    for (int pl = 0; pl < 3; pl++) {
      int w = W >> (pl > 0), h = H >> (pl > 0);
      for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
          int z = C->cur->p[pl][y * C->cur->st[pl] + x];
          if (view == 2)
            z = pl ? 512 : 64;
          if (SNOW && !pl && view != 1)
            z = clip10(z + SD[y * W + x]);
          *o++ = clampi((z + 2) >> 2, 0, 255);
        }
    }
    if (C->c.pos > C->c.len + 8) {
      fprintf(stderr, "truncated or damaged stream\n");
      return 1;
    }
  }
  f = fopen(v[2], "wb");
  fwrite(out, 1, (size_t)W * H * 3 / 2 * N, f);
  fclose(f);
  return 0;
}
