# Third-Party Notices

This directory (`src/Etterna/MultiKeyCalc/`) incorporates MIT-licensed algorithms,
tables, model weights, and source code from the following upstream projects.
All vendored components are used under the terms of the MIT License.

---

## Standard MIT License Text

```text
Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

---

## 1. aleju03/mania-hub (`dan-calc`, `prism`, `ln-skill`, `dan-core`)
- Upstream: https://github.com/aleju03/mania-hub
- License: MIT License
- Copyright: `Copyright (c) 2026 aleju03`
- Scope: Offline Rust crates `jsmath`, `chart-parser`, `dan-core`, `prism`,
  `ln-skill`, `leoblack-parser`, `leoblack-rework`, `leoblack-patterns`,
  `leoblack-interlude`, `leoblack-estimators`, `leoblack-ett`, `chart-pipeline`,
  and `dan-calc`.

## 2. LeoBlackMT/osumania_map_analyser (Polaris, SunnyWindow, Mixed v3.0, Roxy, Azusa)
- Upstream: https://github.com/LeoBlackMT/osumania_map_analyser
- License: MIT License
- Copyright: `Copyright (c) 2026 Leo_Black`
- Scope: 7K Polaris correction curves and estimator, SunnyWindow LN isolation,
  Mixed v3.0 Roxy/XDC1 discrepancy rule, Roxy/Azusa estimators, and Dan interval
  tables.

## 3. ka1z07/proj7k (Proj7k Spec v0.2.3 7K 8-Axis Difficulty Engine)
- Upstream: https://github.com/ka1z07/proj7k
- License: MIT License
- Copyright: `Copyright (c) 2026 Kai (ka1z07)`
- Scope: Native Rust port of the 7K 3-1-3 physical demand, 48s rhythm surprise,
  threshold solver, 8s burst, 8-axis skill scaling, and JinJin Dan table.

## 4. sunnyxxy/Star-Rating-Rebirth (Sunny Rework)
- Upstream: https://github.com/sunnyxxy/Star-Rating-Rebirth
- License: MIT License
- Copyright: `Copyright (c) sunnyxxy`
- Scope: Sunny Rework star rating model ported in `leoblack-rework`.

## 5. TheBagelOfMan/xdc1 and TheBagelOfMan/Daniel
- Upstream: https://github.com/TheBagelOfMan/xdc1 and https://github.com/TheBagelOfMan/Daniel
- License: MIT License
- Copyright: `Copyright (c) TheBagelOfMan`
- Scope: 4K XDC1 and Daniel difficulty estimators ported in `leoblack-estimators`
  and `leoblack-rework`.

## 6. Leinadix/companella (Companella 4K Dan ONNX Model)
- Upstream: https://github.com/Leinadix/companella
- License: MIT License
- Copyright: `Copyright (c) Leinadix`
- Scope: Bundled `dan_model.onnx` tree ensemble weights and pure-Rust evaluator
  in `leoblack-estimators`.

## 7. YAVSRG / prelude (Interlude Difficulty Rating)
- Upstream: https://github.com/YAVSRG/YAVSRG
- License: MIT License (`prelude/` library)
- Copyright: `Copyright (c) 2024 percyqaz`
- Scope: Offline Interlude star-rating algorithm ported in `leoblack-interlude`.

## 8. Etterna MinaCalc (`0.72.3`, `0.74.0`, `0.75.0`)
- Upstream: https://github.com/etternagame/etterna
- License: MIT License
- Copyright: `Copyright (c) 2016-2023 Etterna`
- Scope: Standalone C++20 MinaCalc snapshots in `rust/crates/leoblack-ett/native/`
  used for deterministic Companella and 4K marathon/MSD parity.

## 9. musl libc 1.2.5 (`src/math` subset)
- Upstream: https://musl.libc.org/
- License: MIT License
- Copyright: `Copyright (c) 2005-2020 Rich Felker, et al.`
- Scope: Deterministic transcendental math functions compiled in namespace `musl`
  under `rust/crates/leoblack-ett/native/musl/` (see `musl/COPYRIGHT`).
