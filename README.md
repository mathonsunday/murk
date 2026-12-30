# murk

murk is a video codec for underwater footage, written from scratch in about 900 dense lines of C. Deep-sea video is full of drifting specks, known as marine snow, that ordinary codecs spend many bits on or smear away. murk finds the specks, stores each one once as a moving object, and draws them back over the decoded video.

![Left: the scene without specks. Middle: the specks alone. Right: the decoded video.](demo/layers.png)

*A synthetic clip: scene, specks, and the two combined ([video](demo/layers.mp4)). Dark marks in the left panel are spots where a speck was slightly over-removed; drawing it back cancels them.*

## Does designing for underwater video help?

<!-- results: written by tools/release.py, do not edit -->
**No, not in this test.** murk's one underwater feature is storing drifting specks separately. Across 12 new underwater clips, turning it on made no real difference to file size. The most it saved on any clip was 3% (hydrothermal vent with drifting specks).

For comparison, AV1 is a widely used modern video format, and these are two programs that make AV1 files. At the same picture quality:

- murk's files were **19% bigger** than libaom's on average.
- murk's files were **9% bigger** than SVT-AV1's on average, but clips varied too much to call that a real difference.

Against libaom, murk's best clip was 32% smaller (jellyfish dive, mostly plain blue water) and its worst was 35% bigger (rocky seafloor near the Eiffel Tower vent).

<details><summary>Every clip</summary>

File size at the same picture quality.

| Clip | Specks stored separately, vs not | murk vs libaom | murk vs SVT-AV1 |
|---|---|---|---|
| **Deep sea, average** | **the same size** | **19% bigger** | **8% bigger** |
| [Rocky seafloor near the Eiffel Tower vent](https://commons.wikimedia.org/wiki/File:En_direction_de_la_source_hydrothermale_Tour_Eiffel_(Ifremer_00700-81190).webm) | 1% bigger | 35% bigger | 24% bigger |
| [Hydrothermal vent with drifting specks](https://commons.wikimedia.org/wiki/File:Chemin%C3%A9es_hydrothermales_sur_le_site_Lucky_Strike_durant_la_campagne_MOMARSAT_2026_(Ifremer_01096-120768_-_518752).webm) | 3% smaller | 19% bigger | 14% bigger |
| [Boulders on the deep seafloor](https://commons.wikimedia.org/wiki/File:Fond_abyssal_(Ifremer_00701-81314).webm) | the same size | 27% bigger | 21% bigger |
| [Red animal on the seafloor](https://commons.wikimedia.org/wiki/File:Ex1402-dive06_red_animal.webm) | the same size | 14% bigger | 9% bigger |
| [Seafloor beside the Titan submersible wreck](https://commons.wikimedia.org/wiki/File:OceanGate_Titan_submersible_ocean_floor_footage.webm) | the same size | 24% bigger | 12% bigger |
| [Giant isopod on sand](https://commons.wikimedia.org/wiki/File:Bathynomus_giganteus_as_seen_by_remotely_operated_vehicle_(ROV)_Deep_Discoverer_at_a_depth_of_816_meters_at_South_Reed,_Gulf_of_Mexico,_2017-11-30.webm) | the same size | 29% bigger | 10% bigger |
| [Hydrothermal vent, orange rock](https://commons.wikimedia.org/wiki/File:Chemin%C3%A9es_hydrothermales_sur_le_site_Lucky_Strike_durant_la_campagne_MOMARSAT_2026_(Ifremer_01096-120768_-_518759).webm) | the same size | 32% bigger | 27% bigger |
| [Jellyfish dive, mostly plain blue water](https://commons.wikimedia.org/wiki/File:HPD0084-20020310-105552.3670-SHHD-Front-1920x1080_HDCAM-1o4--NoImpose-Santjordia_pagesi-Dhugal_Lindsay-SEKIJUUJIKURAGE-843m-2ndspecimen-20020310T015552.3670Z-h264.webm) | 2% smaller | 32% smaller | 49% smaller |
| **Shallow sea, average** | **the same size** | **20% bigger** | **10% bigger** |
| [Angelfish on a reef](https://commons.wikimedia.org/wiki/File:Sichel-Kaiserfisch_(Pomacanthus_maculosus)_im_Roten_Meer,_%C3%84gypten_DSCF5841.webm) | the same size | 11% bigger | the same size |
| [Red cuttlefish hunting](https://commons.wikimedia.org/wiki/File:Red_cuttle_hunting.webm) | the same size | 22% bigger | 7% bigger |
| [Feather star on a reef](https://commons.wikimedia.org/wiki/File:Unidentified_near_Phuket.webm) | the same size | 22% bigger | 11% bigger |
| [Close-up of a mussel](https://commons.wikimedia.org/wiki/File:Mytilus_edulis_-_Moule_commune_-_001.ogv) | the same size | 24% bigger | 21% bigger |

</details>

<details><summary>How it was measured</summary>

12 clips from Wikimedia Commons, 8 deep sea and 4 shallow sea, each 97 frames scaled to 960x512. AV1 encoders: libaom 10-bit at cpu-used 2 and SVT-AV1 8-bit at preset 2. murk ran with its default settings. Every file was decoded by the separate decoder and matched the encoder's picture exactly. This is codec version `84ca391`, frozen before the clips were downloaded.

Quality above means PSNR. SSIM is a second quality measure. The range is where the average would likely fall with a different set of clips (95% bootstrap); a difference counts as real when the PSNR range does not include zero.

| | PSNR | Range | SSIM | Range |
|---|---|---|---|---|
| Snow layer, on vs off | 0% | -1% to 0% | -1% | -2% to 0% |
| murk vs libaom (AV1) | +19% | +8% to +26% | +31% | +23% to +39% |
| murk vs SVT-AV1 | +9% | -4% to +17% | +21% | +10% to +31% |

Every round so far:

- Round 1 (`88e1a8f`): closed without a result: on one very grainy clip, murk's fixed quality settings did not reach the quality AV1 did, so the two could not be compared; the tool now adds settings when a clip needs them.
- Round 2 (`84ca391`): Snow layer, on vs off 0%, murk vs libaom (AV1) +19%, murk vs SVT-AV1 +9%.

</details>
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
