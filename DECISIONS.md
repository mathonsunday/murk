# Decisions

The main design choices, what else was considered, and what would change each one. Claude made them without asking first. The format comes from [ai-coding-kit](https://github.com/mathonsunday/ai-coding-kit/blob/main/templates/DECISIONS.md).

Percentages here come from comparisons during development, on the clips the codec was tuned on. They explain why an option was picked; they are not test results. Test results are in the [README](README.md).

## The snow layer

| # | What Decision Is This | Chosen Approach | Alternatives Not Picked (and Why) | Rationale | Known Trade-offs / Limits | What Would Reverse It |
|---|---|---|---|---|---|---|
| 1 | How to store specks | A table of moving objects drawn over the video | • *Leave them to the block coder*: larger on 5 of 5 development clips<br>• *Redraw lookalike specks*: would no longer show what was there | 15% fewer bits on the development clips, 58% on the one with most specks | The gain did not carry over to the test clips, which have fewer specks | A block-level method that does as well on speck-filled video |
| 2 | Speck shape | Round dots, plus streaks in four directions and two lengths | • *Round only*: 0.7% more bits | Fast specks blur into streaks | Out-of-focus discs aren't modelled. One clip got 3.5% worse with streaks | - |
| 3 | Which specks to keep | The expected saving must be twice the cost, the speck must stand out from its surroundings, and pixels pushed below black count against it | • *Looser or stricter*: four other settings were all worse<br>• *Ignoring the below-black loss*: about 1% more bits | Best of those tried | The saving is a rough formula | - |
| 4 | When to use the layer | Encode the clip with and without it and keep the better file | • *Always on*: made a clip of a speckled animal 42% worse, because its spots were taken for snow | Can't do much harm on any clip | More than doubles encoding time. Decides for the whole clip, not by area | A finder that can tell snow from animal |

## The rest of the codec

| # | What Decision Is This | Chosen Approach | Alternatives Not Picked (and Why) | Rationale | Known Trade-offs / Limits | What Would Reverse It |
|---|---|---|---|---|---|---|
| 5 | Basic design | Block-based prediction plus transform | • *Motion-compensated wavelets*: 6.5-13% more bits in a rough trial, and worse on all five clips<br>• *Neural codec*: far too few clips to train on | Won the trial on every clip | The trial used whole-pixel motion and estimated bits | A rival winning a trial |
| 6 | Smallest transform | 4x4, with split blocks predicted piece by piece | • *8x8*: specks are only a few pixels wide and smeared across the block | About 9% fewer bits on average, 21% on the clip with most specks | Blocks for motion still stop at 8x8 | - |
| 7 | Entropy coding | Mix several adaptive predictions for every bit | • *A single prediction, as in AV1*: faster to decode | Offline decoding can afford it | Decoding is slow and can't be split up. One damaged byte ruins the rest of the file | Real-time decoding becoming a goal |
| 8 | Arithmetic in the decoder | Single-precision floats with fused multiply-add off | • *All integers*: more work | Encoder and decoder agree exactly | Only checked on Apple silicon | A mismatch on another machine |
| 9 | Coding motion | Predict its size from how much neighbours disagree | • *Simple version*: 0.3% more bits | Motion is the largest cost in the cheapest frames | No zoom or rotation in the motion model | - |
| 10 | Denoising reference frames along motion | On, in the encoder | • *Off*: about 2% more bits on average | Helps three of five clips | Slightly worse on the other two | - |

## Tried and dropped

| # | Idea | Result | What Would Bring It Back |
|---|---|---|---|
| 11 | Spend more bits on areas that later frames reuse | 1.2% more bits on 33-frame runs of open-water clips. The code is still there, switched off (`tpl`) | A gain on full-length clips or on seafloor |
| 12 | Start from statistics learned on other clips | 0.3% fewer bits, for a 1.25 MB file. The code is still there, switched off (`MURK_PRIOR`) | A gain above about 2% |
| 13 | Blend block edges with the neighbours' motion | 0.5% more bits: it hurt where a speck passes over still water. Removed | A per-block switch that gains |

## Testing

| # | What Decision Is This | Chosen Approach | Alternatives Not Picked (and Why) | Rationale | Known Trade-offs / Limits | What Would Reverse It |
|---|---|---|---|---|---|---|
| 14 | How results are produced | One command, `tools/release.py run`: freeze the code, let the commit's hash draw the clips, download them only then, score, and write the README section | • *Hold back some clips kept on the same machine*: they can be looked at early, on purpose or by accident | Footage that isn't there can't influence the code | A drawn clip can't be a test clip again, so each new version needs new clips | - |
| 15 | Test footage | 53 openly licensed clips on Wikimedia Commons, listed in `release/pool.json`. Each round draws 8 deep sea and 4 shallow sea | • *The 11 MBARI clips used during development*: one institution, and not redistributable<br>• *Swimming pools, rivers, adverts, interviews*: not the sea, or not footage | Many cameras and institutions, and anyone can fetch the same files | Picked by title and catalogue entry, not by watching them. Already compressed once. More clips are needed after one more round | Uncompressed footage |
| 16 | What to compare with | libaom 10-bit at cpu-used 2, and SVT-AV1 8-bit at preset 2 | • *Only SVT-AV1*: the weaker of the two here, which would flatter murk | Two independent AV1 encoders | Slower libaom settings were not tried | A stronger AV1 setting |
| 17 | Scoring | Bits needed for equal PSNR, with SSIM also reported | • *VMAF*: not in the ffmpeg used | Simple and hard to game | PSNR is not the same as looking good, and there was no viewing test | - |
| 18 | Quality settings in a round | Five planned settings. Where a clip's quality ranges overlap too little to compare, add a murk setting at each end, up to three times | • *Fixed settings only*: a very grainy clip couldn't be compared<br>• *Drop such clips*: leaves out a hard kind of footage | The rule looks only at whether a comparison exists, not at who is ahead | A few more encodes on unusual clips | - |
| 19 | Checking the codec | Output must match the recorded output exactly, and each of 16 bugs planted on purpose must be caught | • *Only compare encoder and decoder*: misses a bug that both share<br>• *Allow small changes*: missed a planted bug | Shows that the check itself works | Every deliberate change must be recorded | - |
