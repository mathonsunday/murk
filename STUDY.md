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
