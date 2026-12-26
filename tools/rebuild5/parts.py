# SPDX-License-Identifier: GPL-3.0-or-later
"""The tools and the ready-made pieces of the build: where each one lies, what it is, where it comes from, its licence.

Used by s40 (are they there?), s47 (libraries), s52 (single objects) and s55 (the link).

"deps" is the toolchain folder. "base_tree" is the folder with the port's older helper sources: DXVK as changed for the PS5, vkd3d, the
codecs, the scripts that build them, and the results of an earlier build of them. With libraries = "ready" those results are linked;
with "build" stage s47 makes them again in the work folder.
"""
from collections import namedtuple
from pathlib import Path

from common import Problem

AA = 'size-review/pacing/fsr31/native-aa'
SDK_REVISION = '55a2de04e3364f0a6c8d6c337dc95436cf091ef0'
VULKAN_REVISION = '7f492b4c6f67a4e8c8c67a4272cfeef22abea9cc'
RADV_REVISION = '0f86253f674c425052948eb3cb116c81e646a734'
LIBC_SHA256 = 'e6ff45d16adf687855cc3b33b0c8a4132b6504360b221e0a34c7e99fb3ba0036'

# who: 'bundle' = the released tool can carry it (its licence allows that), 'you' = the person installs it, 'built' = a stage makes it
Tool = namedtuple('Tool', 'key name files what origin licence who')


def llvm(cfg):
    return cfg.deps / 'windows/llvm/bin'


def clang(cfg):
    return llvm(cfg) / 'clang.exe'


def sdk(cfg):
    return cfg.deps / 'ps5-payload-sdk/target'


def vulkan(cfg):
    return cfg.deps / 'PS5_Vulkan'


def radv(cfg):
    return vulkan(cfg) / '.deps/native/radv-release/lib/libvulkan_radeon.ps5.a'


def native_tool(cfg):
    return cfg.deps / 'windows/bin/ps5-native-tool.exe'


def dxvk(cfg):
    return cfg.dxvk or (cfg.base_tree and cfg.base_tree / 'dxvk')


def vkd3d(cfg):
    return cfg.vkd3d or (cfg.base_tree and cfg.base_tree / 'shader-compiler/vkd3d-2.1')


def built_tree(cfg):
    """Where s47 makes the libraries: a copy of the needed part of base_tree."""
    return cfg.work / 'libraries' / cfg.base_tree.name


def library_tree(cfg):
    """The tree whose finished libraries are linked."""
    return built_tree(cfg) if cfg.libraries == 'build' else cfg.base_tree


# Linked archives. The four big DXVK ones are thin: they only name the objects beside them, so dxvk-build has to stay whole.
ARCHIVES = ['dxvk-build/' + a for a in (
    'src/d3d11/libdxvk_d3d11.a', 'src/dxgi/libdxvk_dxgi.a', 'src/dxvk/libdxvk.a', 'src/spirv/libspirv.a', 'src/util/libutil.a',
    'src/vulkan/libvkcommon.a', 'src/wsi/libwsi.a', 'subprojects/dxbc-spirv/libdxbc_spv.a', 'subprojects/libdisplay-info/libdisplay-info.a')]
OTHER_ARCHIVES = ['media-libs/libopus.a', 'media-libs/libvpx.a', 'shader-compiler/libvkd3d-shader.a']
FSR_OBJECT = f'{AA}/amd-combined.o'
CACHE_SCRIPT = f'{AA}/hitch54_dxvk.py'


def tools(cfg):
    """Every tool with the files that show it is there. Only those that this configuration uses."""
    d, v = cfg.deps, 'PS5_Vulkan'
    found = [
        Tool('deps', 'LLVM and Clang 18.1.8', [llvm(cfg) / n for n in ('clang.exe', 'ld.lld.exe', 'llvm-nm.exe', 'llvm-ar.exe')],
             'compiles and links everything for the PS5', 'github.com/llvm/llvm-project, release llvmorg-18.1.8 (Windows build)',
             'Apache-2.0 WITH LLVM-exception', 'bundle'),
        Tool('deps', 'compiler runtime library', [d / 'llvm/lib/clang/18/lib/linux/libclang_rt.builtins-x86_64.a'],
             'helper functions that Clang calls', 'the Linux build of the same LLVM release', 'Apache-2.0 WITH LLVM-exception', 'bundle'),
        Tool('deps', 'PS5 payload SDK', [sdk(cfg) / n for n in ('include/stdio.h', 'include/c++/v1/vector', 'lib/libc++.a', 'lib/libc++abi.a', 'lib/libunwind.a',
                                                              'lib/libps5platform.a', 'lib/libkernel.so', 'lib/libSceVideoOut.so')],
             'headers and link libraries of the PS5', f'github.com/mihawk-99/PS5_PayloadSDK at {SDK_REVISION[:12]}, on ps5-payload-dev/sdk v0.42',
             'GPL-3.0-or-later; libc++ Apache-2.0 WITH LLVM-exception', 'bundle'),
        Tool('deps', 'PS5_Vulkan', [vulkan(cfg) / n for n in ('REVISION', 'build/radv-platform-local.map', 'tooling/native/app_crt.cpp', 'tooling/native/app-symbols.map',
                                                             'tooling/psbc/ps5-pie-unwind.ld', 'vendor/ps5/sdk/stubs/agc_canary_link_stub.c',
                                                             'vendor/ps5/sdk/stubs/agc_driver_canary_link_stub.c')],
             'start code, link scripts and link stubs of a PS5 title', f'github.com/mihawk-99/PS5_Vulkan at {VULKAN_REVISION[:12]}', 'GPL-3.0-or-later', 'bundle'),
        Tool('deps', 'ps5-native-tool', [native_tool(cfg)], 'turns the linked program into a PS5 one and gives it a fake signature',
             f'built from {v}/tooling/native at the same revision', 'GPL-3.0-or-later; zlib 1.3.1 inside', 'bundle'),
        Tool('deps', 'libc.prx', [vulkan(cfg) / 'runtime/libc.prx', vulkan(cfg) / 'runtime/libc.prx.sha256'],
             'the library file beside eboot.bin that the console expects; generated, with no console code in it',
             f'made by {v}/tooling/native/libc_builder.cpp; not made again here', 'GPL-3.0-or-later', 'bundle'),
        Tool('deps', 'RADV for the PS5', [radv(cfg), radv(cfg).parent.parent / 'PROVENANCE.txt'], 'the Vulkan driver, linked into the program',
             f'github.com/mihawk-99/PS5_Mesa at {RADV_REVISION[:12]}, ready-made; not built here', 'MIT and other licences of Mesa', 'bundle'),
        Tool('dxvk', 'DXVK 3.1.1 with the PS5 changes', [dxvk(cfg) / n for n in (
            'include/native/windows/windows.h', 'include/native/directx/d3d11.h', 'include/vulkan/include/vulkan/vulkan.h', 'src/dxvk/dxvk_device.h',
            'subprojects/dxbc-spirv/spirv/spirv_mapping.cpp', 'subprojects/dxbc-spirv/util/util_log.cpp')],
             'Direct3D 11 on Vulkan: headers for the runtime, and the library', 'github.com/doitsujin/dxvk at tag v3.1.1 (b1a1c99ab52b) plus the port\'s patch',
             'zlib', 'bundle'),
        Tool('vkd3d', 'vkd3d 2.1', [vkd3d(cfg) / 'include/vkd3d_shader.h'], 'compiles HLSL shaders inside the finished title',
             'gitlab.winehq.org/wine/vkd3d at tag vkd3d-2.1, unchanged', 'LGPL-2.1-or-later', 'bundle'),
        Tool('base_tree', 'PS5 loader of the Vulkan driver', [cfg.base_tree / 'SSBU/tests/ps5-render/radv_loader.cpp'], 'connects DXVK with RADV',
             'written for this port, for the hook that the DXVK patch of github.com/iHaiDeeZ/SSBU has', 'GPL-3.0-or-later', 'bundle'),
        Tool('base_tree', 'DXVK\'s compile commands', [library_tree(cfg) / 'dxvk-build/compile_commands.json'],
             'the options for the single DXVK files that s52 compiles', 'written by Meson when DXVK is set up', '-', 'built'),
        Tool('base_tree', 'finished libraries', [library_tree(cfg) / a for a in [*ARCHIVES, *OTHER_ARCHIVES]],
             'DXVK, vkd3d, Opus and libvpx for the PS5', 'the sources above; Opus 1.5.2 and libvpx 1.15.2 are in the port\'s third_party folder',
             'zlib, LGPL-2.1-or-later, BSD-3-Clause', 'built'),
        Tool('base_tree', 'shader cache writer', [library_tree(cfg) / CACHE_SCRIPT], 'makes two changed DXVK files (the shader cache is written off the frame threads)',
             'the port\'s own script; belongs in the port\'s source, see GAPS-build.md', 'GPL-3.0-or-later; the DXVK files zlib', 'bundle'),
    ]
    if cfg.fg:
        found += [
            Tool('fsr_sdk', 'AMD FidelityFX SDK 1.1.4', [cfg.fsr_sdk / 'sdk/include/FidelityFX/host/ffx_fsr3upscaler.h'] if cfg.fsr_sdk else [],
                 'headers of FSR 3.1', 'github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK at c6efa6bf7f20 (v1.1.4)', 'MIT', 'bundle'),
            Tool('base_tree', 'FSR 3.1 for the PS5', [library_tree(cfg) / FSR_OBJECT], 'upscaling, Native AA and frame generation as one object',
                 'compiled from AMD\'s SDK', 'MIT', 'built')]
    if cfg.libraries == 'build':
        found += [
            Tool('base_tree', 'library build scripts', [cfg.base_tree / n for n in (
                'rebuild/libraries.py', 'rebuild/worktree.py', 'configure.ps1', 'build-libs.ps1', 'build-media.py', 'ps5-cross.ini', 'shader-compiler/build.py',
                'shader-compiler/flex/win_bison.exe', 'build-tools/bin/ninja.exe', 'glslang/bin/glslang.exe', 'probe-async-aa/queues.py')],
                 'compile DXVK, vkd3d, the codecs and FSR', 'the port\'s own scripts, with Meson 1.12.1, Ninja 1.13.2, glslang 16.7.0 and win_flex/win_bison 2.5.25',
                 'GPL-3.0-or-later, Apache-2.0, BSD and others', 'bundle'),
            Tool('pwsh', 'PowerShell 7', [cfg.pwsh] if cfg.pwsh.is_absolute() else [], 'runs two of those scripts', 'github.com/PowerShell/PowerShell', 'MIT', 'you'),
            Tool('git', 'Git for Windows', [Path('C:/Program Files/Git/usr/bin/touch.exe')], 'DXVK\'s build uses its touch.exe', 'gitforwindows.org', 'GPL-2.0', 'you')]
    if cfg.package:
        found.append(Tool('package_tool', 'package maker', [cfg.package_tool] if cfg.package_tool else [], 'makes the fake-signed .pkg file',
                          'a Python port of parts of ps5upload-fpkg', 'GPL-3.0-or-later', 'bundle'))
    return found


def need(cfg):
    cfg.need('deps', 'base_tree', *(['fsr_sdk'] if cfg.fg else []), *(['package_tool'] if cfg.package else []))


# ---- single objects that s52 compiles ---------------------------------------------------------------
# DXVK files with the port's changes. Each replaces the member of the same name in DXVK's archives, because objects come first in the link.
# (name, file of DXVK whose compile command is used, where the source is, only for 4k120)
# The source is looked for in the port's own source first. Those that are not there yet are taken from base_tree: see GAPS-build.md.
DXVK_OBJECTS = [
    ('interop37', 'd3d11_interop.cpp', ['runtime/ps5/fg/bridge/interop37.cpp'], None, True),
    ('cs37', 'dxvk_cs.cpp', ['runtime/ps5/fg/bridge/cs37.cpp'], None, True),
    ('queue40', 'dxvk_queue.cpp', ['runtime/ps5/fg/bridge/queue40.cpp'], None, True),
    ('dxvk_adapter', 'dxvk_adapter.cpp', ['runtime/ps5/dxvk/dxvk_adapter.cpp'], 'probe-async-aa/dxvk_adapter.cpp', True),
    ('dxvk_image', 'dxvk_image.cpp', ['runtime/ps5/dxvk/dxvk_image.cpp'], 'probe-async-aa/dxvk_image.cpp', True),
    ('presentation-probe', 'wsi_platform_ps4.cpp', ['runtime/ps5/dxvk/presentation-probe.cpp'], 'size-review/pacing/scan-test/presentation-probe.cpp', True),
]


def dxvk_source(cfg, name):
    """(file, True if it is still borrowed from base_tree)"""
    _, _, own, borrowed, _ = next(o for o in DXVK_OBJECTS if o[0] == name)
    for place in own:
        if (cfg.source_tree / place).is_file():
            return cfg.source_tree / place, False
    if borrowed and cfg.base_tree and (cfg.base_tree / borrowed).is_file():
        return cfg.base_tree / borrowed, True
    raise Problem(f'the source of {name} is neither {cfg.source_tree / own[0]}' + (f' nor {cfg.base_tree / borrowed}' if borrowed else ''))
