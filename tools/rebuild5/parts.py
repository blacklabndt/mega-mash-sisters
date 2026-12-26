# SPDX-License-Identifier: GPL-3.0-or-later
"""The tools and the outside pieces of the build: where each one lies, what it is, where it comes from, its licence.

Used by s40 (are the tools there?), s46 (gets the public sources), s47 (libraries), s52 (single objects) and s55 (the link).

"deps" is the toolchain folder: compiler, PS5 SDK, PS5_Vulkan and the Vulkan driver. You install it; README.md says where it is published.
Everything else from outside is fetched by s46 at one pinned version, checked, and changed with the files in patches/.
"""
from collections import namedtuple
from pathlib import Path

HERE = Path(__file__).resolve().parent
PATCHES = HERE / 'patches'

SDK_REVISION = '55a2de04e3364f0a6c8d6c337dc95436cf091ef0'
VULKAN_REVISION = '7f492b4c6f67a4e8c8c67a4272cfeef22abea9cc'
RADV_REVISION = '0f86253f674c425052948eb3cb116c81e646a734'
LIBC_SHA256 = 'e6ff45d16adf687855cc3b33b0c8a4132b6504360b221e0a34c7e99fb3ba0036'

# ---- what s46 gets ----------------------------------------------------------------------------------
Checkout = namedtuple('Checkout', 'place url commit')
DXVK_TAG, FSR_TAG = 'v3.1.1', 'v1.1.4'
DXVK = Checkout('', 'https://github.com/doitsujin/dxvk.git', 'b1a1c99ab52b687cf950d62c88bc2fa316b41663')
DXVK_PARTS = [                      # DXVK's git submodules, at the commits that DXVK names
    Checkout('include/native/directx', 'https://github.com/Joshua-Ashton/mingw-directx-headers.git', '9df86f2341616ef1888ae59919feaa6d4fad693d'),
    Checkout('include/spirv', 'https://github.com/KhronosGroup/SPIRV-Headers.git', '04f10f650d514df88b76d25e83db360142c7b174'),
    Checkout('include/vulkan', 'https://github.com/KhronosGroup/Vulkan-Headers.git', '8864cdc896bbc2a9b6eb36b3218fc9ef57908d77'),
    Checkout('subprojects/dxbc-spirv', 'https://github.com/doitsujin/dxbc-spirv.git', 'bf14419e5fa7eacb817b7b632f03cb61d61bbad7'),
    Checkout('subprojects/dxbc-spirv/submodules/spirv_headers', 'https://github.com/KhronosGroup/SPIRV-Headers.git', 'c8ad050fcb29e42a2f57d9f59e97488f465c436d'),
    Checkout('subprojects/libdisplay-info', 'https://github.com/doitsujin/libdisplay-info.git', '275e6459c7ab1ddd4b125f28d0440716e4888078')]
FSR = Checkout('', 'https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK.git', 'c6efa6bf7f2027b3ec94f28578bb5965eabb9e55')
FSR_FOLDERS = ['sdk/include', 'sdk/src/shared', 'sdk/src/backends/shared', 'sdk/src/backends/vk', 'sdk/src/components/frameinterpolation',
               'sdk/src/components/fsr3upscaler', 'sdk/src/components/opticalflow', 'sdk/tools/binary_store']

# folder in work/external, archive, address, SHA-256, a folder at the top of the archive that is left out, a file that shows it is there
Archive = namedtuple('Archive', 'folder file url sha256 top shows')
ARCHIVE_FILES = [
    Archive('vkd3d', 'vkd3d-2.1.tar.xz', 'https://dl.winehq.org/vkd3d/source/vkd3d-2.1.tar.xz',
            '7510146aff2adfb4ae07ab890701a607e5ff7c66e57100cfc9f630ec92eeda6a', 'vkd3d-2.1', 'include/vkd3d_shader.h'),
    Archive('spirv-headers', 'SPIRV-Headers-vulkan-sdk-1.4.363.0.tar.gz',
            'https://github.com/KhronosGroup/SPIRV-Headers/archive/refs/tags/vulkan-sdk-1.4.363.0.tar.gz',
            '5b3a0d099f5c7649e29c0938476c462e71d66ad89a0bde42fa1ba3eb476956c9', 'SPIRV-Headers-vulkan-sdk-1.4.363.0', 'include/spirv/unified1/spirv.h'),
    Archive('flex-bison', 'win_flex_bison-2.5.25.zip', 'https://github.com/lexxmark/winflexbison/releases/download/v2.5.25/win_flex_bison-2.5.25.zip',
            '8d324b62be33604b2c45ad1dd34ab93d722534448f55a16ca7292de32b6ac135', '', 'win_bison.exe'),
    Archive('glslang', 'glslang-16.7.0-windows-x86_64-release.zip',
            'https://github.com/KhronosGroup/glslang/releases/download/16.7.0/glslang-16.7.0-windows-x86_64-release.zip',
            '33ac52645145fe2f31f4d7bd451d9b5b8843a38d43efb8945aab49cc9fe28ae1', '', 'bin/glslang.exe')]

# who: 'you' = the person installs it, 'fetched' = s46 gets it, 'built' = a stage makes it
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
    return cfg.external / 'dxvk'


def dxvk_build(cfg):
    return cfg.library_folder / 'dxvk'


def vkd3d(cfg):
    return cfg.external / 'vkd3d'


def fsr_sdk(cfg):
    """AMD's SDK: the checkout that the toml names, used in place, or the one that s46 gets."""
    return (cfg.fsr_sdk or cfg.external / 'fidelityfx') / 'sdk'


# Linked archives. The four big DXVK ones are thin: they only name the objects beside them, so work/libraries/dxvk has to stay whole.
ARCHIVES = ['dxvk/' + a for a in (
    'src/d3d11/libdxvk_d3d11.a', 'src/dxgi/libdxvk_dxgi.a', 'src/dxvk/libdxvk.a', 'src/spirv/libspirv.a', 'src/util/libutil.a',
    'src/vulkan/libvkcommon.a', 'src/wsi/libwsi.a', 'subprojects/dxbc-spirv/libdxbc_spv.a', 'subprojects/libdisplay-info/libdisplay-info.a')]
OTHER_ARCHIVES = ['media/libopus.a', 'media/libvpx.a', 'vkd3d/libvkd3d-shader.a']


def fsr_object(cfg):
    return cfg.library_folder / 'fsr/amd-combined.o'


def installed(cfg):
    """The tools that have to be on the PC before anything runs, with the files that show each is there."""
    d, v = cfg.deps, 'PS5_Vulkan'
    found = [
        Tool('deps', 'LLVM and Clang 18.1.8', [llvm(cfg) / n for n in ('clang.exe', 'ld.lld.exe', 'llvm-nm.exe', 'llvm-ar.exe')],
             'compiles and links everything for the PS5', 'github.com/llvm/llvm-project, release llvmorg-18.1.8 (Windows build)',
             'Apache-2.0 WITH LLVM-exception', 'you'),
        Tool('deps', 'compiler runtime library', [d / 'llvm/lib/clang/18/lib/linux/libclang_rt.builtins-x86_64.a'],
             'helper functions that Clang calls', 'the Linux build of the same LLVM release', 'Apache-2.0 WITH LLVM-exception', 'you'),
        Tool('deps', 'PS5 payload SDK', [sdk(cfg) / n for n in ('include/stdio.h', 'include/c++/v1/vector', 'lib/libc++.a', 'lib/libc++abi.a', 'lib/libunwind.a',
                                                              'lib/libps5platform.a', 'lib/libkernel.so', 'lib/libSceVideoOut.so')],
             'headers and link libraries of the PS5', f'github.com/mihawk-99/PS5_PayloadSDK at {SDK_REVISION[:12]}, on ps5-payload-dev/sdk v0.42',
             'GPL-3.0-or-later; libc++ Apache-2.0 WITH LLVM-exception', 'you'),
        Tool('deps', 'PS5_Vulkan', [vulkan(cfg) / n for n in ('REVISION', 'build/radv-platform-local.map', 'tooling/native/app_crt.cpp', 'tooling/native/app-symbols.map',
                                                             'tooling/psbc/ps5-pie-unwind.ld', 'vendor/ps5/sdk/stubs/agc_canary_link_stub.c',
                                                             'vendor/ps5/sdk/stubs/agc_driver_canary_link_stub.c')],
             'start code, link scripts and link stubs of a PS5 title', f'github.com/mihawk-99/PS5_Vulkan at {VULKAN_REVISION[:12]}', 'GPL-3.0-or-later', 'you'),
        Tool('deps', 'ps5-native-tool', [native_tool(cfg)], 'turns the linked program into a PS5 one and gives it a fake signature',
             f'built from {v}/tooling/native at the same revision', 'GPL-3.0-or-later; zlib 1.3.1 inside', 'you'),
        Tool('deps', 'libc.prx', [vulkan(cfg) / 'runtime/libc.prx', vulkan(cfg) / 'runtime/libc.prx.sha256'],
             'the library file beside eboot.bin that the console expects; generated, with no console code in it',
             f'made by "make libc" of {v} from tooling/native/libc_builder.cpp', 'GPL-3.0-or-later', 'you'),
        Tool('deps', 'RADV for the PS5', [radv(cfg), radv(cfg).parent.parent / 'PROVENANCE.txt'], 'the Vulkan driver, linked into the program',
             f'github.com/mihawk-99/PS5_Mesa at {RADV_REVISION[:12]}, made by "tools/build-radv.sh release" of {v}', 'MIT and other licences of Mesa', 'you')]
    if cfg.package:
        found.append(Tool('package_tool', 'package maker', [cfg.package_tool] if cfg.package_tool else [], 'makes the fake-signed .pkg file',
                          'a Python port of parts of ps5upload-fpkg; not published with this tool, see GAPS-build.md', 'GPL-3.0-or-later', 'you'))
    return found


def fetched(cfg):
    """What s46 gets."""
    dx = dxvk(cfg)
    return [
        Tool('dxvk', 'DXVK 3.1.1 with the PS5 changes', [dx / n for n in (
            'include/native/windows/windows.h', 'include/native/directx/d3d11.h', 'include/vulkan/include/vulkan/vulkan.h', 'src/dxvk/dxvk_device.h',
            'src/wsi/ps4/wsi_platform_ps4.cpp', 'subprojects/dxbc-spirv/spirv/spirv_mapping.cpp', 'subprojects/libdisplay-info/edid.c')],
             'Direct3D 11 on Vulkan', f'github.com/doitsujin/dxvk at {DXVK_TAG} with patches/dxvk-3.1.1.patch and patches/libdisplay-info.patch', 'zlib', 'fetched'),
        Tool('fsr_sdk', 'AMD FidelityFX SDK 1.1.4', [fsr_sdk(cfg) / n for n in ('include/FidelityFX/host/ffx_fsr3upscaler.h', 'src/backends/vk/ffx_vk.cpp',
                                                                               'tools/binary_store/FidelityFX_SC.exe')],
             'FSR 3.1: Native AA and frame generation', f'github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK at {FSR_TAG}, with patches/fidelityfx-1.1.4.patch',
             'MIT; the ready-made shader compiler in it has its own licences', 'fetched'),
        Tool('downloads', 'vkd3d 2.1', [vkd3d(cfg) / 'include/vkd3d_shader.h'], 'compiles HLSL shaders inside the finished title',
             'dl.winehq.org/vkd3d, unchanged', 'LGPL-2.1-or-later', 'fetched'),
        Tool('downloads', 'SPIRV-Headers', [cfg.external / 'spirv-headers/include/spirv/unified1/spirv.h'], 'headers for vkd3d',
             'github.com/KhronosGroup/SPIRV-Headers at vulkan-sdk-1.4.363.0', 'MIT', 'fetched'),
        Tool('downloads', 'win_flex and win_bison 2.5.25', [cfg.external / 'flex-bison' / n for n in ('win_flex.exe', 'win_bison.exe')], 'make vkd3d\'s parsers',
             'github.com/lexxmark/winflexbison', 'GPL-3.0-or-later with the Bison exception; Flex BSD', 'fetched'),
        Tool('downloads', 'glslang 16.7.0', [cfg.external / 'glslang/bin/glslang.exe'], 'compiles DXVK\'s own shaders', 'github.com/KhronosGroup/glslang', 'BSD-3-Clause and others', 'fetched')]


def tools(cfg):
    return installed(cfg) + fetched(cfg)


def need(cfg):
    cfg.need('deps', *(['package_tool'] if cfg.package else []))


# ---- single objects that s52 compiles ---------------------------------------------------------------
# DXVK files with the port's changes. Each replaces the member of the same name in DXVK's archives, because objects come first in the link.
# (name, file of DXVK whose compile command is used, the source in the port, group in the link), in the order of the link
DXVK_OBJECTS = [
    ('interop37', 'd3d11_interop.cpp', 'runtime/ps5/fg/bridge/interop37.cpp', 'fg'),
    ('cs37', 'dxvk_cs.cpp', 'runtime/ps5/fg/bridge/cs37.cpp', 'fg'),
    ('queue40', 'dxvk_queue.cpp', 'runtime/ps5/fg/bridge/queue40.cpp', 'fg'),
    ('dxvk_adapter', 'dxvk_adapter.cpp', 'runtime/ps5/dxvk/dxvk_adapter.cpp', 'fg'),
    ('dxvk_image', 'dxvk_image.cpp', 'runtime/ps5/dxvk/dxvk_image.cpp', 'fg'),
    ('presentation-probe', 'wsi_platform_ps4.cpp', 'runtime/ps5/dxvk/presentation-probe.cpp', 'fg'),
    ('util_file', 'util_file.cpp', 'runtime/ps5/dxvk/util_file.cpp', 'cache'),
    ('dxvk_shader_cache', 'dxvk_shader_cache.cpp', 'runtime/ps5/dxvk/dxvk_shader_cache.cpp', 'cache'),
]
