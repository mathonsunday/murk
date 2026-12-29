# murk

**Is a video codec built for underwater footage worth making?**

Deep-sea video is unusual: a dark, hazy background, one animal, and thousands of drifting specks. murk is a video codec written from scratch in about 750 dense lines of C to explore whether a format could take advantage of that. It has an encoder, a separate decoder that reproduces the encoder's pictures exactly, and a test setup that compares it with AV1 and x265.

## The answer so far

**As a product: no, on this evidence.**

- murk needs 27% more bits than the best AV1 encoder tested, on clips it was never tuned on.
- Matching AV1 wouldn't be enough. AV1 already plays in browsers and has hardware decoders; a new format would need a large saving to be worth supporting.
- The most optimistic estimate for special handling of particles and haze was a 16% saving, on open-water clips only. Slightly less generous assumptions bring it under 10%.

**As a technical question: still open.** murk is a general-purpose codec tested on underwater video. Nothing in the format is specific to water yet, so these results don't show what a truly underwater design could do.

## What we learned

- **Drifting specks are expensive.** Removing them cut AV1's file size by 31% on average across ten open-water clips (4% to 73%). The remover missed some specks, so the real share is probably higher.
- **They are expensive because there are so many.** AV1 spends only about 2 to 5 bits per detected speck per frame, which leaves a specialised method little room.
- **Small blocks matter.** murk's smallest transform was first 8x8 pixels, too coarse for specks a few pixels wide. Adding 4x4 was the main part of a change that cut file sizes by about 9%.
- **Haze cost almost nothing, but these clips can't settle that.** They had already been compressed for the web and were then scaled down, which can remove faint haze and noise.

## Results

Extra bits murk needs for the same PSNR, on six clips kept unseen until the format was frozen. Lower is better.

| Clip | vs libaom (AV1) | vs SVT-AV1 |
|---|---|---|
| bomber-worm | +2% | -7% |
| barrel | +10% | +4% |
| woolly-siphonophore | +15% | +8% |
| redhead-larvacean | +27% | +13% |
| vol (animal shrinks in frame) | +48% | +25% |
| predatory-tunicate (seafloor) | +63% | +43% |
| **Mean** | **+27%** | **+14%** |

- By SSIM, another quality measure, the gap to libaom is 37%.
- On the five clips used during development the gap to libaom was 14.5%. Those were all open water, so tuning on them made murk look better than it is.
- On those development clips murk used 24% fewer bits than x265 (HEVC, `veryslow`). x265 was not run on the unseen clips.
- Encoding took about 155 seconds per 97-frame clip and decoding about 2 seconds, at 960x512 with six jobs running at once.

Settings: libaom 10-bit `cpu-used 2`, SVT-AV1 8-bit `preset 2`.

## How it works

murk follows the same broad design as HEVC, VVC and AV1:

1. Split each frame into blocks, from 64x64 down to 8x8.
2. Predict each block from other frames or from its neighbours.
3. Transform what the prediction missed, in pieces as small as 4x4, and round it.
4. Store the result with an arithmetic coder that blends several predictions for each bit.
5. Clean up the picture with a deblocking filter and an adaptive filter.

The design choices, including the ones that failed, are in [DECISIONS.md](DECISIONS.md). The particle and haze measurements are in [STUDY.md](STUDY.md).

## Limits of the evidence

- Eleven short clips from one institution (MBARI), already compressed once. The clips are not included because they aren't ours to share.
- Quality was measured by formula. Nobody has compared the videos by eye.
- The particle study used one AV1 encoder at one quality level, and its particle remover failed its own accuracy check.
- Exactness between encoder and decoder was only checked on one Mac.
- Research code: 8-bit 4:2:0 only, no sound, no seeking, no recovery from damaged data. Don't open files from people you don't trust.

## What would change the answer

- **A real particle layer**, storing specks as moving objects that the decoder redraws, compared at equal quality with the same codec without it.
- **Uncompressed footage**, to test haze and noise properly.
- **More varied footage**, especially seafloor and zoom, where murk did worst.

## Use

```
make
build/murkenc in.yuv 960 512 97 26 out.murk     # width, height, frames, quality number (lower = better)
build/murkdec out.murk out.yuv
```

Input is raw 8-bit 4:2:0 video whose sides are multiples of 64.

`python3 tools/check.py mutants` checks exactness and compression, then plants 12 bugs to see whether the checks notice; they catch 11. `tools/run.py` runs the full comparison. Both need numpy and your own clips; the comparison also needs ffmpeg with libaom. Paths are set at the top of `tools/clips.py`.

## Who made it

Claude wrote the code, made the design choices and ran the tests, directed by the repository owner.
