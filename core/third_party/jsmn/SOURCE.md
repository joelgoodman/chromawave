# jsmn (vendored, unmodified)

- Upstream: https://github.com/zserge/jsmn
- Files: `jsmn.h`, `LICENSE`
- Commit: `25647e692c7906b96ffd2b05ca54c097948e879c` (2021-10-14, latest on master when vendored 2026-11-27)
- SHA-256 `jsmn.h`: `c04533e9181e1e33baceb0f55ac449b05145bb936e8c68cc77dfe0d8277514fb`
- SHA-256 `LICENSE`: `4675b94a50d2afe811c52785463c854f1156056632cce17cc7133939eac8ed55`
- Licence: MIT, Copyright (c) 2010 Serge A. Zaitsev
- Why jsmn: a single 471-line header with no allocation and no dependencies, so the core
  stays header-only. nlohmann/json (MIT) was the alternative; it is about 25k lines.

jsmn only tokenises. It accepts several invalid documents (`[1,]`, `[1 2]`, `{"a":}`,
`01`, `tru`: probed on this commit), so `core/include/chromawave/json.hpp` checks
separators and primitives itself; `core/tests/test_json.cpp` pins those cases.

Update by replacing both files with another pinned commit and changing the lines above.
Do not edit the header; wrap it in `chromawave/json.hpp` instead.
