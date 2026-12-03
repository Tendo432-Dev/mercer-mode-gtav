# Third-party notices

The release zip contains third-party code in two ways: files shipped unmodified, and header-only libraries
compiled into the bridge's own binaries (`gta_bridge.asi`, `ProtoCompositor.asi`, `prototype_headless.dll`).
Each one's licence text is reproduced below.

## Shipped unmodified

- **Ultimate ASI Loader** v10.0.2 (x86), by ThirteenAG — MIT License (full text below).
  https://github.com/ThirteenAG/Ultimate-ASI-Loader — shipped as `third_party/ultimate-asi-loader/winmm.dll`
  and put into Prototype's folder only when Prototype has no ASI loader yet.
- **ReShade.fxh / ReShadeUI.fxh**, from crosire's reshade-shaders — `ReShade.fxh` states
  `SPDX-License-Identifier: CC0-1.0` (public domain dedication, https://creativecommons.org/publicdomain/zero/1.0/);
  `ReShadeUI.fxh` carries no licence header and comes from the same repository.
  https://github.com/crosire/reshade-shaders — put into GTA V's `reshade-shaders\Shaders` only if missing.

## Compiled into the bridge's binaries

- **nlohmann/json** v3.11.3 (`shared/protocol.hpp`, in `gta_bridge.asi` and `prototype_headless.dll`) — MIT
  License (full text below). https://github.com/nlohmann/json. Its single header also carries code by
  Björn Hoehrmann (2008-2009), Florian Loitsch (2009), Evan Nemerson (Hedley, 2016-2021) and The Abseil Authors
  (2018), each marked MIT in the header.
- **ReShade add-on API headers** (`reshade.hpp` and `reshade_*.hpp`, in `ProtoCompositor.asi`), by Patrick Mours
  (crosire) — `SPDX-License-Identifier: BSD-3-Clause OR MIT`; used here under the MIT License (full text below).
  https://github.com/crosire/reshade. (`reshade_overlay.hpp` also names Omar Cornut for its Dear ImGui part,
  which is compiled only with Dear ImGui and is not in this build.)

## Used to build, not redistributed

- **ScriptHookV SDK** v1.0.617.1a (Alexander Blade): its headers (`natives.h` and the rest) and `ScriptHookV.lib`
  are used to build `gta_bridge.asi`. None of its files are in the release zip, as its terms ask;
  `scripts\fetch-deps.ps1` downloads it from http://www.dev-c.com/gtav/scripthookv/ for a build. Players install
  ScriptHookV itself from that page.

Not included and never redistributed: any file of Grand Theft Auto V or Prototype, ScriptHookV itself,
ReShade itself. You install those yourself.

---

## Licence texts

### Ultimate ASI Loader — MIT License

```
MIT License

Copyright (c) ThirteenAG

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

### nlohmann/json — MIT License

```
MIT License

Copyright (c) 2013-2023 Niels Lohmann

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

The same notice covers the parts of `json.hpp` by Björn Hoehrmann (Copyright (c) 2008-2009), Florian Loitsch
(Copyright (c) 2009), Evan Nemerson (Copyright (c) 2016-2021) and The Abseil Authors (Copyright (c) 2018).

### ReShade add-on API headers — MIT License (chosen from "BSD-3-Clause OR MIT")

```
MIT License

Copyright (C) 2021 Patrick Mours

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

### ReShade.fxh — CC0 1.0 Universal

`SPDX-License-Identifier: CC0-1.0`: dedicated to the public domain; no conditions. Legal code:
https://creativecommons.org/publicdomain/zero/1.0/legalcode
