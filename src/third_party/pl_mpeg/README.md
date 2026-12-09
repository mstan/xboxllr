# pl_mpeg

Derived from upstream `pl_mpeg.h` at phoboslab/pl_mpeg commit `c871f2be022ece7ef4f64230b4fb8e1fb9eb6023`.

Source: https://raw.githubusercontent.com/phoboslab/pl_mpeg/c871f2be022ece7ef4f64230b4fb8e1fb9eb6023/pl_mpeg.h

Upstream SHA-256: `3a8cb30c83c2a1147719c30fe0c8b93da2987aa43140077c575b39aaa75fc2c9`. Upstream declares `SPDX-License-Identifier: MIT` and credits Dominic Szablewski.
The accompanying LICENSE expands that standard SPDX licence; upstream supplies no separate licence file.

The native movie service uses only the raw MPEG-1 video and buffer interfaces.
Original container parsing, presentation timestamps and audio remain outside this library.

Local patch: extend the luma/chroma DC-size VLC branches from size8 through size11.
The original anchor above is retained. The video state also carries the original
caller DC precision: slice predictors and intra-DC scaling honor it. Signed DC
scaling uses range-checked multiplication rather than signed-negative left shift.
Container, audio and presentation interfaces are unused.

The adapter selects coefficient-domain magnitude oddification and an accurate
portable separable IDCT for the original Sofdec contract, including its q=0
edge. The upstream integer transform remains available to other library users.
