# Third-party notices of the PS5 port

This adds to [NOTICE.md](NOTICE.md), which covers everything that comes from OpenSmash-Ultimate and stays as it is.

The port's own changes and new files are under the GNU General Public License, version 3 or (at your option) any later version
(GPL-3.0-or-later), like the project they belong to: see [LICENSE](LICENSE). As in the rest of the tree, a file without a notice of its own
is covered by that licence.

The licence covers source code only. It gives no rights to Super Smash Bros. Ultimate, its files, or anything built from them.

## Code in this repository that comes from elsewhere

| Files | From | Licence | Notice in the file |
|---|---|---|---|
| `runtime/ps4/`, `tools/ps4/`, and what the console branches in `runtime/linux/`, `runtime/host.c`, `runtime/kernel.c`, `runtime/gpu_d3d11.c` and other shared files of `runtime/` take from them | the PS4 port of the game, github.com/iHaiDeeZ/SSBU, commit 7e83c0e (`patches/windowsmash-ps4.patch`) | MIT | origin named in `tools/ps4/build_ps4.py`; text below |
| `runtime/ps5/fg/bridge/cs37.cpp`, `interop37.cpp`, `queue40.cpp` | DXVK 3.1.1 (`src/dxvk/dxvk_cs.cpp`, `src/d3d11/d3d11_interop.cpp`, `src/dxvk/dxvk_queue.cpp`), changed | zlib/libpng | yes, short; text below |
| `runtime/ps5/dxvk/dxvk_adapter.cpp`, `dxvk_image.cpp`, `dxvk_shader_cache.cpp`, `util_file.cpp` | DXVK 3.1.1 (`src/dxvk/`, `src/util/util_file.cpp`), changed; the last two with changes of the PS4 port too | zlib/libpng | yes, short; text below |
| `runtime/ps5/dxvk/presentation-probe.cpp` | the file `src/wsi/ps4/wsi_platform_ps4.cpp` that the PS4 port adds to DXVK, changed | zlib/libpng, as DXVK | yes, short; text below |
| `tools/rebuild5/patches/dxvk-3.1.1.patch` | changes to DXVK 3.1.1; most come from `patches/dxvk-ps4.patch` of the PS4 port | zlib/libpng, as DXVK | here; text below |
| `tools/rebuild5/patches/libdisplay-info.patch` | one changed line of libdisplay-info; Copyright (c) 2022 The libdisplay-info Contributors | MIT | here |
| `tools/rebuild5/patches/fidelityfx-1.1.4.patch` | changes to two files of the FidelityFX SDK 1.1.4 | MIT, as the SDK | in the patch; text below |
| `runtime/gpu_d3d11.c`, the shaders `easu` and `rcas` | AMD FidelityFX Super Resolution 1.0 (`ffx_fsr1.h`), rewritten for this renderer; it came with the PS4 port | MIT | origin and licence named; text below |
| `runtime/ps5/fg/shaders/fsr1_cs.hlsl`, and `easu_cs.h` and `rcas_cs.h` compiled from it | the same two shaders of FSR 1.0 (`ffx_fsr1.h`), as compute shaders for the generated pictures | MIT | origin and licence named in the `.hlsl`; text below |
| `runtime/ps5/sdk-heap/heap.c`, `placement.h` | PS5 payload SDK of mihawk-99, revision 55a2de04e3364f0a6c8d6c337dc95436cf091ef0, changed; Copyright (C) 2026 Mihawk | GPL-3.0-or-later | yes |
| `tools/rebuild5/stages/s60_app.py`, the function that makes `param.json` | PS5_VulkanTemplate of mihawk-99 | MIT | yes |
| `tools/rebuild5/gui-web/`, the start of the window's project | Flowbite React template, Themesberg | MIT | `gui-web/LICENSE` |
| `tools/rebuild5/gui-web/dist/` | React, React DOM, Scheduler, Flowbite React, Floating UI, Tailwind CSS and others, as bundled by Vite | MIT, BSD-3-Clause | texts below; versions in `gui-web/src/credits.json` |
| `tools/rebuild5/gui-web/dist/assets/*.woff2` | Public Sans | OFL-1.1 | `gui-web/public/licenses/public-sans-OFL.txt` |

In `runtime/ps4/` the files `data_directory.h` (new), `start.c` and `window.c` differ from the PS4 port's; so do later changes to the others.

`heap.c` was changed for this port on 2026-12-14: `reserve_range` tries fixed places that leave the game's own memory free; and on 2026-12-25: the bytes in use
are kept as a running total, so that a report does not have to count them. It may differ from the original elsewhere, and `placement.h` may differ from the original too. Their licence is the GPL, version 3 or later: [LICENSE](LICENSE).

The licence text for FSR 1.0 below was taken from `sdk/include/FidelityFX/gpu/fsr1/ffx_fsr1.h` and `LICENSE.txt` of the FidelityFX SDK 1.1.4 (commit
c6efa6bf7f2027b3ec94f28578bb5965eabb9e55), which holds AMD's current copy of that file. The copyright year is the one given there.

The game's movies and music are decoded by libvpx 1.15.2 and Opus 1.5.2, which come with OpenSmash-Ultimate: their licences lie beside them, in
[third_party/libvpx/LICENSE](third_party/libvpx/LICENSE), [third_party/libvpx/PATENTS](third_party/libvpx/PATENTS) and
[third_party/opus/COPYING](third_party/opus/COPYING).

## Knowledge taken from open sources, no code

- `runtime/ps5/ime59.h`: layouts and constants of the console's keyboard dialog as OpenOrbis, shadPS4 and ps5-ezremote-client have them.
  Offsets of the game's keyboard request: switchbrew's documentation and libnx.
- `runtime/ps5/pad.c`: the layout of a pad sample and the numbers of the buttons follow the platform layer of Longshot Oberon (GPL-3.0), whose
  file for it is Copyright (C) 2026 Mihawk, MIT.

## Used by the build, not in this repository

`runtime/ps5/dxvk/radv_loader.cpp` and `runtime/ps5/fg/fsr/` are the port's own, under the GPL, version 3 or later.

| Part | Licence |
|---|---|
| DXVK 3.1.1 with changes for the PS5 | zlib/libpng |
| RADV, Mesa's Vulkan driver, from the PS5 port of Mesa by mihawk-99 (github.com/mihawk-99/PS5_Mesa), built with that author's PS5_Vulkan (github.com/mihawk-99/PS5_Vulkan) | MIT for most of it; single files have others, as Mesa's `docs/license.rst` says |
| vkd3d 2.1 (`vkd3d-shader`), Wine project | LGPL-2.1-or-later |
| AMD FidelityFX SDK 1.1.4 (FSR 3.1), called by `runtime/ps5/fg/bridge/` | MIT; text below |
| PS5 payload SDK, PS5_Vulkan | GPL-3.0-or-later |
| SPIRV-Headers, to compile vkd3d | MIT and CC-BY-4.0 |
| win_flex and win_bison 2.5.25, glslang 16.7.0, Meson 1.12.1, Ninja 1.13.2: they run, nothing of them is linked | GPL-3.0-or-later with the Bison exception and BSD; BSD-3-Clause and others; Apache-2.0; Apache-2.0 |
| LLVM and Clang 18.1.8 | Apache-2.0 WITH LLVM-exception |

A finished build links these parts, so it carries their licences too. It also holds the game and must never be passed on.

## The PS4 port: MIT licence

    MIT License

    Copyright (c) 2026 ShiroKlein (the PS4 port)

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

    The license covers this project's code only. It grants nothing for Nintendo's game: no game code, assets or
    keys are part of this project. The patches in patches/ change other projects (WindowSmash, DXVK, Mesa); those
    projects and the other third-party components keep their own terms (see CREDITS.md).

WindowSmash is part of OpenSmash-Ultimate now, under GPL-3.0-or-later: see [NOTICE.md](NOTICE.md).

## DXVK: zlib/libpng license

                      Copyright (c) 2017 Philip Rebohle
                      Copyright (c) 2019 Joshua Ashton
                      Copyright (c) 2019 Robin Kertels
                      Copyright (c) 2023 Jeffrey Ellison

                              zlib/libpng license

    This software is provided 'as-is', without any express or implied
    warranty. In no event will the authors be held liable for any damages
    arising from the use of this software.

    Permission is granted to anyone to use this software for any purpose,
    including commercial applications, and to alter it and redistribute it
    freely, subject to the following restrictions:

    – The origin of this software must not be misrepresented; you must not
      claim that you wrote the original software. If you use this software
      in a product, an acknowledgment in the product documentation would be
      appreciated but is not required.

    – Altered source versions must be plainly marked as such, and must not
      be misrepresented as being the original software.

    – This notice may not be removed or altered from any source distribution.

## AMD FidelityFX Super Resolution 1.0 and FidelityFX SDK 1.1.4: MIT licence

    This file is part of the FidelityFX SDK.

    Copyright (C) 2024 Advanced Micro Devices, Inc.

    Permission is hereby granted, free of charge, to any person obtaining a copy
    of this software and associated documentation files(the "Software"), to deal
    in the Software without restriction, including without limitation the rights
    to use, copy, modify, merge, publish, distribute, sublicense, and /or sell
    copies of the Software, and to permit persons to whom the Software is
    furnished to do so, subject to the following conditions :

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
    OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
    THE SOFTWARE.

## The bundle of the rebuild tool's window

MIT:

    React, React DOM, Scheduler    Copyright (c) Meta Platforms, Inc. and affiliates.
    Flowbite React                 Copyright (c) 2025 Themesberg
    Tailwind CSS                   Copyright (c) Tailwind Labs, Inc.
    Floating UI (react, react-dom, dom, core, utils)
                                   Copyright (c) 2021-present Floating UI contributors
    tabbable                       Copyright (c) 2015 David Clark
    tailwind-merge                 Copyright (c) 2021 Dany Castillo
    klona                          Copyright (c) Luke Edwards <luke.edwards05@gmail.com> (lukeed.com)
    debounce                       Coprighht (c) Jeremy Ashkenas, Julian Gonggrijp, DocumentCloud, Investigative Reporters & Editors
                                   Copyright (c) Ben Carpenter, Billy Moon, Josh Goldberg, Julian Gruber, Kristofer Selbekk, Matthew Mueller, Nathan Rajlich, Oleg Pudeyev, Stephen Mathieson, TJ Holowaychuk, suhaotian, ven
                                   Copyright (c) Sindre Sorhus <sindresorhus@gmail.com> (https://sindresorhus.com)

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

deepmerge-ts:

    BSD 3-Clause License

    Copyright (c) 2021, Rebecca Stevens
    All rights reserved.

    Redistribution and use in source and binary forms, with or without
    modification, are permitted provided that the following conditions are met:

    1. Redistributions of source code must retain the above copyright notice, this
       list of conditions and the following disclaimer.

    2. Redistributions in binary form must reproduce the above copyright notice,
       this list of conditions and the following disclaimer in the documentation
       and/or other materials provided with the distribution.

    3. Neither the name of the copyright holder nor the names of its
       contributors may be used to endorse or promote products derived from
       this software without specific prior written permission.

    THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
    AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
    IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
    DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
    FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
    DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
    SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
    CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
    OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
    OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
