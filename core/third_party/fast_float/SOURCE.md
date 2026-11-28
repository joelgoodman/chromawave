# fast_float (vendored, unmodified)

- Upstream: https://github.com/fastfloat/fast_float
- Files: `fast_float.h` (the single-header release asset), `LICENSE-MIT`
- Release: `v8.3.3` (2026-10-31), commit `dbeabeeb3e6791cb96994c2a7a084c36e62ccfb2`.
  v8.4.0 existed when vendored (2026-11-27) but was five days old; the previous
  release was taken.
- `fast_float.h` from `https://github.com/fastfloat/fast_float/releases/download/v8.3.3/fast_float.h`
- `LICENSE-MIT` from the same commit
- SHA-256 `fast_float.h`: `2a8d07368d7d7280741db8de9dbdc69ea3c2955afbcdd54b8165e67fea02cc04`
- SHA-256 `LICENSE-MIT`: `e562f3f974ced7e69dd1db77b820b36bcf8f30377f1aa105723fba449c53c4e6`
- Licence: Apache-2.0 OR BSL-1.0 OR MIT (upstream README "License" and the header's
  own notice). We use it under MIT, Copyright (c) 2021 The fast_float authors.
- Why fast_float: `std::from_chars(double)` is only in Apple's libc++ from macOS 26.0.
  fast_float is the algorithm behind most `from_chars` implementations (Eisel-Lemire
  with a big-integer fallback): exact round-to-nearest-even, locale-independent, does
  not allocate (upstream README), header-only, and needs only C++11.

`core/include/chromawave/json.hpp` validates the RFC 8259 number grammar first and
then calls `fast_float::from_chars`; `core/tests/test_json.cpp` pins exact bit
patterns, the out-of-range errors and locale independence. Behaviour matches the
`std::from_chars` it replaced, including `result_out_of_range` for overflow and for a
non-zero value that rounds to zero (probed against Apple libc++ before the switch).

Update by replacing both files from another pinned release and changing the lines
above. Do not edit the header.
