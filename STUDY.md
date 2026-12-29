# Is there anything underwater for a specialised codec to win?

Written before any measurement.

**Question:** what share of AV1's bits goes to drifting particles and haze, and how much could a specialised model save at best?

**Method.** Encode four versions of each clip with the same AV1 settings and quality number, and compare file sizes:

| Version | What is removed |
|---|---|
| A | nothing |
| B | particles, replaced by the local background |
| D | particles and sensor noise in open water; the smooth haze stays |
| F | everything in open water, replaced by one flat colour |

A-B is the cost of particles, B-D of water noise, D-F of haze.

**Best-case saving** = particle bits - the cheapest description of those particles + all haze bits, as a share of A.
Every assumption favours the project: haze costs nothing, each particle is a perfect moving spot, it costs 27 bits to introduce and 1 bit per frame to follow, and particles not worth their bits are dropped free.
Water noise is reported but not counted, because random noise cannot be predicted; replacing it with look-alike grain is something AV1 already offers.

**Stopping rule.** Take the mean over clips that are at least half open water, at the middle quality (CRF 40), using libaom. Under 10%: the project ends. 10% or more: build only that part.

**Check on the method.** Add synthetic particles with known positions to a cleaned clip. The remover must bring the file size back to within 10% of the added cost.

---

# Result

**Inconclusive.** The best case was 15.7%, above the 10% threshold, so the rule written in advance says to build the particle layer. But that rule was one-sided and the method check failed, so this shows neither that a particle layer would work nor that it wouldn't. Only building one can.

| Part of the picture | Mean share of AV1's bits, 10 open-water clips |
|---|---|
| Particles | 31% (range 4% to 73%) |
| Water noise | 1% |
| Haze | about 0% |

- **Method check failed.** The remover left 20-36% of planted particle cost behind (limit: 10%), so particle shares are probably too low. That pushes in favour of continuing.
- **The source clips limit the haze and noise result.** They were H.264 web copies, scaled down from 1080p. Both steps can remove faint noise and haze texture before AV1 sees them, so the near-zero figures may not hold for raw footage.
- **The rule was one-sided.** It used a best case, so it could prove "stop" but not "go". That was a design mistake.
- **The verdict rests on one assumption**, 1 bit per particle per frame. At 2 bits the best case is 8.4%, at 3 bits 4.0%, at 4 bits 1.7%.
- **AV1 already spends only 2-5 bits per detected particle per frame**, covering position, shape and brightness.
- **Tracks measured here need 4-8 bits** (whole-pixel path plus brightness), which leaves about 1% saving. This is pessimistic: it includes jitter from the detector and codes every wobble.
- redhead-larvacean's "particles" are mostly the animal's own mucus house. Without that clip the best case is 15.1%.
- The "upper figure" column in `study_report.py` is not meaningful (it exceeds 100%) and is not used.
- One quality level (CRF 40) and one encoder were tested. The sensitivity and track measurements were added after seeing the result.

---

# Afterwards: the layer was built

**This study's best case was wrong.** It put the most a particle layer could save on `occ` at 32%. The real layer saved 58% there, measured at equal quality.

The study compared file sizes at one quality setting. It didn't count the quality lost when AV1 smears or drops specks, so it missed half of the benefit. The full results are in [README.md](README.md).
