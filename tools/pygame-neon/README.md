# pygame with NEON

Debian's armhf `python3-pygame` (2.6.1) is built without NEON, and it says so
when it starts:

    RuntimeWarning: Your system is neon capable but pygame was not built with support for it.

That leaves every alpha blend running one pixel at a time on the Cortex-A7.
The home screen, Files, Navigator and Car Dash all draw with pygame, so this
is worth fixing.

Only one file has to change. pygame's blitters live in its `surface` module.
`build.sh` rebuilds that module from the pygame 2.6.1 source with
`-mfpu=neon -DPG_ENABLE_ARM_NEON=1`, which turns on pygame's SSE2 blitters
through sse2neon. The rest of Debian's package stays as it is.

## The sse2neon fix

Turned on as shipped, the NEON blitters crash with a bus error on
`BLEND_RGB_MULT` and the other 64-bit paths. The cause is pygame 2.6.1's copy
of sse2neon: it implements `_mm_storel_epi64` as a read-modify-write of a
whole 16-byte vector through an aligned pointer. That needs 16-byte alignment,
which pixel rows don't have, and it reads and writes 8 bytes past the pixel.
`_mm_loadl_epi64` had the same alignment assumption.

`sse2neon-unaligned.patch` replaces both with byte-granular `vld1_u8` /
`vst1_u8`. Those work at any alignment and touch exactly 8 bytes.

## Checks

`blit-compare.py` runs every blit flag, with and without per-surface alpha,
plus colour keys, subsurfaces and blend fills, at sizes from 1×1 to 101×37
and at odd offsets. It writes all the results to a file so that two builds
can be compared. Run under `qemu-arm-static` against Ubuntu 25.10's armhf
`python3-pygame` 2.6.1 (same Debian source), it showed:

- **Identical** results for every operation the n564 apps use: alpha surfaces
  onto opaque and alpha surfaces, `set_alpha` fades, opaque copies,
  `BLEND_PREMULTIPLIED` with valid premultiplied data, and blend fills.
- **Different** results in two cases the apps don't use, where pygame's x86
  SSE2 builds behave the same way as NEON:
  - `BLEND_PREMULTIPLIED` with colour values above alpha (stock wraps around,
    NEON clamps);
  - `BLEND_RGBA_*` from an opaque surface with `set_alpha` (the unused alpha
    byte).

On the tablet, `n564-pygame-neon install` repeats the app-style comparison
against the stock module before switching. It refuses if a single pixel
differs, keeps the stock module in `/var/lib/n564/pygame-neon/`, and
`n564-pygame-neon restore` puts it back.

Emulated timings for a 300×300 blit onto an 800×480 layer:

| Blend | Stock | NEON |
|---|---|---|
| premultiplied (dials) | 10.9 ms | 1.3 ms |
| alpha | 6.7 ms | 2.0 ms |

The tablet's own numbers are printed by `n564-pygame-neon test`.

The shipped module (`n564-update` bundle 2026-12-17a) has sha256
`083d47b2e0f5ea021957173fa84e6c3fc6343869f4737be1532ba3daa554b2a0` and needs
only `libSDL2-2.0.so.0` and glibc 2.4 symbols.
