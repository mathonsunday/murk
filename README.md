# murk

An experimental video format for underwater footage: an encoder, a separate decoder, and a comparison with AV1.

**It does not beat AV1.** At equal PSNR on six clips it was never tuned on, murk needed **27% more bits** than libaom (cpu-used 2), and 14% more than SVT-AV1 (preset 2).

| Unseen clip | vs libaom 10-bit | vs SVT-AV1 |
|---|---|---|
| bomber-worm | +2% | -7% |
| barrel | +10% | +4% |
| woolly-siphonophore | +15% | +8% |
| redhead-larvacean | +27% | +13% |
| vol (animal shrinks in frame) | +48% | +25% |
| predatory-tunicate (seafloor) | +63% | +43% |
| **Mean** | **+27%** | **+14%** |

By SSIM the gap to libaom is 37%. On the five development clips the PSNR gap was 14.5%, so tuning on them flattered the codec. They were all animals in open water, with no seafloor.
On those development clips murk used about 24% fewer bits than x265 veryslow. x265 was not run on the unseen clips.

## Use

```
make
build/murkenc in.yuv 960 512 97 26 out.murk     # raw 8-bit 4:2:0; sides must be multiples of 64; lower number = higher quality
build/murkdec out.murk out.yuv
```

## Test

`python3 tools/check.py mutants` checks exactness and compression, then plants 12 bugs to confirm the checks notice.
`tools/run.py` runs the full comparison. The tools need ffmpeg with libaom and numpy, and use the paths at the top of `tools/clips.py`.

## Limits

- Research code: 8-bit 4:2:0 only, no sound, no seeking, no recovery from damaged data. Do not open files from people you don't trust.
- Scored by PSNR and SSIM on web-quality MBARI clips. Nobody has judged the pictures by eye in a controlled test.
- Exactness between encoder and decoder was only checked on one Mac.

Design choices, including the ones that failed, are in [DECISIONS.md](DECISIONS.md).
