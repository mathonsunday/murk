# murk

murk is a video codec for underwater footage, written from scratch in about 900 dense lines of C. Deep-sea video is full of drifting specks, known as marine snow, that ordinary codecs spend many bits on or smear away. murk finds the specks, stores each one once as a moving object, and draws them back over the decoded video.

![Left: the scene without specks. Middle: the specks alone. Right: the decoded video.](demo/layers.png)

*A synthetic clip: scene, specks, and the two combined ([video](demo/layers.mp4)). Dark marks in the left panel are spots where a speck was slightly over-removed; drawing it back cancels them.*

## Does designing for underwater video help?

**Yes, when the footage is full of specks in open water. No for seafloor, or for animals that look speckled themselves.**

- The snow layer cut file sizes by 10% on average at equal quality on six test clips: 35% on the best one, nothing on three.
- With it, murk beats the best AV1 encoder tested on 1 of 6 test clips and 2 of 5 development clips.
- On average AV1 is still ahead on the test clips, by 18.5%. murk's general-purpose part is weaker than AV1's, and the snow layer only makes up for that when there is enough snow.

## Results

Bits needed for the same PSNR. Negative means murk needs fewer.

| Test clip | Snow layer on vs off | murk vs libaom (AV1) | murk vs SVT-AV1 |
|---|---|---|---|
| barrel | -35% | **-27%** | -26% |
| woolly-siphonophore | -15% | +3% | -1% |
| vol (animal shrinks in frame) | -8% | +43% | +23% |
| bomber-worm | 0% | +2% | -7% |
| redhead-larvacean (speckled animal) | 0% | +27% | +13% |
| predatory-tunicate (seafloor) | 0% | +63% | +43% |
| **Mean** | **-10%** | **+18.5%** | **+7.5%** |

| Development clip | Snow layer on vs off | murk vs libaom (AV1) |
|---|---|---|
| occ (most specks) | -58% | **-51%** |
| abyssal-comb-jelly | -9% | **-3%** |
| bio | -4% | +15% |
| red-siphonophore | -3% | +21% |
| angler-siphonophore | -3% | +5% |
| **Mean** | **-15%** | **-2.6%** |

By SSIM, another quality measure, murk needs 24% more bits than libaom on the test clips.

**How these were measured**

- The layer was tuned on the development clips, frozen (git tag `frozen-snow`), and scored once on the test clips.
- That frozen version always used the layer. It saved only 2% on average, because it made redhead-larvacean 42% worse by mistaking the animal for snow. murk then needed 30% more bits than libaom.
- After seeing that, one safeguard was added: encode with and without the layer, and keep the better file. The tables show this version. It was worked out from the same encodes, and it isn't tuned to any clip.
- The test clips weren't fully unseen: some had been looked at, and their specks measured, in an earlier study.
- AV1 settings: libaom 10-bit `cpu-used 2`, SVT-AV1 8-bit `preset 2`.
- Encoding a 97-frame 960x512 clip takes several minutes, because it is encoded twice. Decoding takes about 2 seconds.

## What we learned

- **Codecs don't only spend bits on specks, they lose them.** An earlier estimate ([STUDY.md](STUDY.md)) counted only the bits, put the best case for `occ` at 32%, and led to advice to stop. Building the layer saved 58%.
- **Small blocks matter.** murk's smallest transform was first 8x8 pixels, too coarse for specks a few pixels wide. Adding 4x4 was the main part of a change that cut file sizes by about 9%.
- **Telling snow from animal is the hard part.** The finder uses brightness, shape and steady motion, and a speckled animal can pass all three.
- **Haze is untested.** It cost AV1 almost nothing here, but these clips were already compressed for the web, which can remove faint haze and noise.

## How it works

**The snow layer.** The encoder looks for small bright spots, follows each one from frame to frame, and keeps it only if it should save more bits than it costs. Each speck is stored as a size, a shape (dot or streak), a brightness, and a path made of straight segments. A new speck's motion is predicted from its nearest neighbour, because nearby specks drift together. The specks are subtracted before the rest of the video is coded, and the decoder adds them back.

**Everything else** follows the same broad design as HEVC, VVC and AV1:

1. Split each frame into blocks, from 64x64 down to 8x8.
2. Predict each block from other frames or from its neighbours.
3. Transform what the prediction missed, in pieces as small as 4x4, and round it.
4. Store the result with an arithmetic coder that blends several predictions for each bit.
5. Clean up the picture with a deblocking filter and an adaptive filter.

The design choices, including the ones that failed, are in [DECISIONS.md](DECISIONS.md). The earlier particle and haze measurements are in [STUDY.md](STUDY.md).

## Limits of the evidence

- Eleven short clips from one institution (MBARI), already compressed once. The clips are not included because they aren't ours to share.
- Quality was measured by formula. Nobody has compared the videos by eye.
- The particle study used one AV1 encoder at one quality level, and its particle remover failed its own accuracy check.
- Exactness between encoder and decoder was only checked on one Mac.
- Research code: 8-bit 4:2:0 only, no sound, no seeking, no recovery from damaged data. Don't open files from people you don't trust.

## What could come next

- A better way to tell snow from speckled animals, and turning the layer on by area instead of for the whole clip.
- Zoom in the motion model, and better handling of detailed seafloor, where murk does worst.
- Uncompressed footage, to test haze and noise properly.

## Use

```
make
build/murkenc in.yuv 960 512 97 26 out.murk     # width, height, frames, quality number (lower = better)
build/murkdec out.murk out.yuv
build/murkdec out.murk scene.yuv scene            # without the specks
build/murkdec out.murk specks.yuv specks          # only the specks
```

Input is raw 8-bit 4:2:0 video whose sides are multiples of 64.

`python3 tools/check.py mutants` checks exactness and compression, then plants 16 bugs to see whether the checks notice; they catch 15. `tools/run.py` runs the full comparison. Both need numpy and your own clips; the comparison also needs ffmpeg with libaom. Paths are set at the top of `tools/clips.py`.

## Who made it

Claude wrote the code, made the design choices and ran the tests, directed by the repository owner.
