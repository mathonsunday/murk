# murk

murk is a video codec for underwater footage, written from scratch in about 900 dense lines of C. Deep-sea video is full of drifting specks, known as marine snow, that ordinary codecs spend many bits on or smear away. murk finds the specks, stores each one once as a moving object, and draws them back over the decoded video.

![Left: the scene without specks. Middle: the specks alone. Right: the decoded video.](demo/layers.png)

*A synthetic clip: scene, specks, and the two combined ([video](demo/layers.mp4)). Dark marks in the left panel are spots where a speck was slightly over-removed; drawing it back cancels them.*

## Does designing for underwater video help?

<!-- results: written by tools/release.py, do not edit -->
No release has been measured yet.
<!-- end of results -->

## What we learned

- **Codecs don't only spend bits on specks, they lose them.** Counting only the bits AV1 spends on specks badly underestimates what a speck layer can save, because AV1 also blurs or drops many of them.
- **Small blocks matter.** murk's smallest transform was first 8x8 pixels, too coarse for specks a few pixels wide. Adding 4x4 was one of the largest gains.
- **Telling snow from animal is the hard part.** A speckled animal can match on brightness, shape and steady motion. So murk encodes each clip with and without the layer and keeps the better file.

## How it works

**The snow layer.** The encoder looks for small bright spots, follows each one from frame to frame, and keeps it only if it should save more bits than it costs. Each speck is stored as a size, a shape (dot or streak), a brightness, and a path made of straight segments. A new speck's motion is predicted from its nearest neighbour, because nearby specks drift together. The specks are subtracted before the rest of the video is coded, and the decoder adds them back.

**Everything else** follows the same broad design as HEVC, VVC and AV1:

1. Split each frame into blocks, from 64x64 down to 8x8.
2. Predict each block from other frames or from its neighbours.
3. Transform what the prediction missed, in pieces as small as 4x4, and round it.
4. Store the result with an arithmetic coder that blends several predictions for each bit.
5. Clean up the picture with a deblocking filter and an adaptive filter.

The design choices, including the ones that failed, are in [DECISIONS.md](DECISIONS.md).

## What could come next

- A better way to tell snow from speckled animals, and turning the layer on by area instead of for the whole clip.
- Zoom in the motion model, and better handling of detailed seafloor, where murk does worst.
- A model of haze, tested on uncompressed footage.

## Use

```
make
build/murkenc in.yuv 960 512 97 26 out.murk     # width, height, frames, quality number (lower = better)
build/murkdec out.murk out.yuv
build/murkdec out.murk scene.yuv scene            # without the specks
build/murkdec out.murk specks.yuv specks          # only the specks
```

Input is raw 8-bit 4:2:0 video whose sides are multiples of 64. There is no sound, seeking or recovery from damaged files. It has been run on Apple silicon.

## How results are produced

Every number in the results section comes from one command, `python3 tools/release.py run`. In order, it:

1. Refuses to start unless the code is committed, a second memory-checked build decodes to the same picture, and all 16 deliberately planted bugs are caught.
2. Freezes that commit. The commit's hash decides which clips are drawn from [the pool](release/pool.json), as set out in [the plan](release/plan.json).
3. Downloads the drawn clips. This is the first time they are on the machine.
4. Encodes, decodes, scores (adding quality settings for a clip whose quality ranges miss each other), and writes the results section, including the verdicts.

Drawn clips are then used up: they can be studied and tuned on, but never tested on again. A changed codec gets a new round with new clips. A git hook rejects results that differ from the recorded ones, measured numbers elsewhere in this file, and any codec on `main` that hasn't been through a round. The [ledger](release/ledger.jsonl) lists every round.

`python3 tools/test_release.py` tries to get around these rules and expects to be refused. `tools/run.py` is for development comparisons. All of this needs numpy, and ffmpeg with libaom and SVT-AV1; paths are at the top of `tools/clips.py`. Turn the hook on with `git config core.hooksPath .githooks`.

## Who made it

Claude wrote the code, made the design choices and ran the tests, directed by the repository owner.
