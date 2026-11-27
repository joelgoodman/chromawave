# dr_wav (vendored, unmodified)

- Upstream: https://github.com/mackron/dr_libs
- File: `dr_wav.h`, header version string "v0.14.7 - TBD" (unreleased; newer than tag `wav-0.14.6`)
- Commit: `dfbebc36e7a17a0f9511798c1bd77d96f0e74413` (2026-11-26)
- SHA-256: `b5e762adf507b1d7ed02bc479475b5520a80522f32fa8e25701c4279e50f5969`
- Licence: public domain (Unlicense) or MIT No Attribution, at the user's choice
  (text at the end of the header). We use it under MIT-0.
- Why this commit and not the tag: it includes "Fix some metadata parsing errors"
  (ebfea72a, 2026-11-08), and we read `smpl`/`inst` metadata.

Update by replacing the file with another pinned commit and changing the lines above.
Do not edit the header itself; wrap it in `chromawave/engine/sample.hpp` instead.
