# `compat/d9` — attribution and provenance

This directory contains a reproducible composition recipe for the Z8EX D9
Unified Diag package (`04.71.d9`).  It does not contain Nikon firmware, keys,
models, audio files, precomputed binary patches, or upstream repositories.

## Upstream components referenced at build time

- [South-Bridge/z8-single-point-subject-detection](https://github.com/South-Bridge/z8-single-point-subject-detection)
  `v36-lite` (`GPL-3.0-only`), adapted by `compat/spaf/relocate_spaf.py` onto
  the D9 executable bank `0x409AA000..0x409AD000`.

Card WAV shutter sound is now a built-in optional module (`modules/card-wav/`,
enabled via `build.py --enable card-wav`) rather than an external D9 overlay.

## License

This composition recipe is distributed under **GPL-3.0-only**.  Upstream
copyright and GPLv3 notices apply to any composed output.
