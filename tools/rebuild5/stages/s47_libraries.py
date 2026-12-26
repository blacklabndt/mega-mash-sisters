# SPDX-License-Identifier: GPL-3.0-or-later
"""DXVK, vkd3d, Opus, libvpx and FSR 3.1 for the PS5, compiled from their sources into work/libraries.

    dxvk    Meson and Ninja, with a cross file that this stage writes. Its folder has to stay whole: four of its archives only name objects
    vkd3d   its parsers are made by win_bison and win_flex, then plain Clang commands
    media   Opus and libvpx of the port's third_party folder, with the file lists and options of the port's tools/codec_libs.py
    fsr     see fsr_build.py

libraries.json says from what each one was made, so only what changed is made again.
"""
import ast
import hashlib
import importlib.util
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import common
import fsr_build
import parts
from common import Problem

NAME = 'DXVK, the shader compiler, the codecs and FSR'
OPTIONS = ('deps', 'fsr_sdk')
DXVK_OPTIONS = ['--buildtype', 'release', '-Ddefault_library=static', '-Dnative_ps4=true', '-Denable_d3d8=false', '-Denable_d3d9=false', '-Denable_d3d10=false']
NINJA = 'import ninja, pathlib; print(pathlib.Path(ninja.BIN_DIR) / "ninja.exe")'


def record(cfg):
    return cfg.library_folder / 'libraries.json'


def files(cfg):
    return {'dxvk': [cfg.library_folder / a for a in parts.ARCHIVES] + [parts.dxvk_build(cfg) / 'compile_commands.json'],
            'vkd3d': [cfg.library_folder / a for a in parts.OTHER_ARCHIVES if a.startswith('vkd3d/')],
            'media': [cfg.library_folder / a for a in parts.OTHER_ARCHIVES if a.startswith('media/')],
            'fsr': [parts.fsr_object(cfg)]}


def codec_sources(cfg):
    tree = cfg.source_tree
    return [tree / 'tools/codec_libs.py', tree / 'third_party/opus', tree / 'third_party/libvpx']


def inputs(cfg):
    return [cfg.external / 'external.json', cfg.source_tree / 'tools/ps4/build_vkd3d_ps4.py', *codec_sources(cfg), *fsr_build.sources(cfg)]


def outputs(cfg):
    return [record(cfg)]


def fingerprint(paths, *texts):
    found = hashlib.sha256('\n'.join(map(str, texts)).encode())
    for path in sorted(common.files_of(paths)):
        found.update(path.name.encode() + path.read_bytes())
    return found.hexdigest()


def versions(cfg):
    """From what each library is made."""
    got = common.read_json(cfg.external / 'external.json') or {}
    return {'dxvk': fingerprint([], got.get('dxvk'), got.get('glslang'), cross_file(cfg), DXVK_OPTIONS),
            'vkd3d': fingerprint([cfg.source_tree / 'tools/ps4/build_vkd3d_ps4.py', Path(__file__)], cfg.deps, *(got.get(n) for n in ('vkd3d', 'spirv-headers', 'flex-bison'))),
            'media': fingerprint([*codec_sources(cfg), Path(__file__)], cfg.deps),
            'fsr': fingerprint([*fsr_build.sources(cfg), Path(fsr_build.__file__)], cfg.deps, parts.FSR.commit)}


# ---- DXVK -------------------------------------------------------------------------------------------
def cross_file(cfg):
    inc = parts.sdk(cfg) / 'include'
    c = ['-target', 'x86_64-sie-ps5', '-isystem', inc, '-femulated-tls', '-fPIC']
    cpp = ['-target', 'x86_64-sie-ps5', '-isystem', inc / 'c++/v1', '-isystem', inc, '-femulated-tls', '-fPIC', '-fms-extensions']

    def words(values):
        return '[' + ', '.join("'" + str(v).replace('\\', '/') + "'" for v in values) + ']'
    # DXVK's build for consoles calls "touch" to make empty files; Windows has none, and an empty file is all that is needed.
    touch = [cfg.python, '-c', 'import pathlib, sys; [pathlib.Path(n).touch() for n in sys.argv[1:]]']
    return (f'[binaries]\nc = {words([parts.clang(cfg)])}\ncpp = {words([parts.clang(cfg), "--driver-mode=g++"])}\nar = {words([parts.llvm(cfg) / "llvm-ar.exe"])}\n'
            f'glslang = {words([cfg.external / "glslang/bin/glslang.exe"])}\ntouch = {words(touch)}\n'
            '[properties]\nneeds_exe_wrapper = true\n'
            f'[built-in options]\nc_args = {words(c)}\ncpp_args = {words(cpp)}\n'
            "[host_machine]\nsystem = 'freebsd'\ncpu_family = 'x86_64'\ncpu = 'x86_64'\nendian = 'little'\n")


def build_dxvk(cfg, log):
    out, cross = parts.dxvk_build(cfg), cfg.library_folder / 'ps5-cross.ini'
    ninja = Path('ninja.exe') if cfg.dry_run else Path(common.output_of([cfg.python, '-c', NINJA]).strip())
    if not cfg.dry_run:
        common.write_new(cross, cross_file(cfg))
    common.run(cfg, log, [cfg.python, '-m', 'mesonbuild.mesonmain', 'setup', out, parts.dxvk(cfg), '--cross-file', cross, *DXVK_OPTIONS], env={'NINJA': ninja}, name='dxvk')
    common.run(cfg, log, [ninja, '-j', cfg.jobs, '-C', out, *(a.removeprefix('dxvk/') for a in parts.ARCHIVES)], name='dxvk')


# ---- vkd3d ------------------------------------------------------------------------------------------
def configuration(cfg):
    """config.h, as the port's script for the PS4 has it."""
    file = cfg.source_tree / 'tools/ps4/build_vkd3d_ps4.py'
    for node in ast.parse(file.read_text(encoding='utf-8')).body:
        if isinstance(node, ast.Assign) and getattr(node.targets[0], 'id', '') == 'CONFIG':
            return ast.literal_eval(node.value)
    raise Problem(f'{file} has no CONFIG')


def build_vkd3d(cfg, log):
    out, source, tools = cfg.library_folder / 'vkd3d', parts.vkd3d(cfg), cfg.external / 'flex-bison'
    gen, shader = out / 'gen', source / 'libs/vkd3d-shader'
    if not cfg.dry_run:
        (out / 'obj').mkdir(parents=True, exist_ok=True)
        common.write_new(out / 'config/config.h', configuration(cfg))
        common.write_new(gen / 'vkd3d_version.h', '#define VKD3D_VCS_ID ""\n')
    for name in ('hlsl', 'preproc'):
        common.run(cfg, log, [tools / 'win_bison.exe', '-d', '-o', f'{name}.tab.c', shader / f'{name}.y'], cwd=gen, name='vkd3d', quiet=True)
        common.run(cfg, log, [tools / 'win_flex.exe', '-o', f'{name}.yy.c', shader / f'{name}.l'], cwd=gen, name='vkd3d', quiet=True)
    if cfg.dry_run:
        log('would compile vkd3d-shader with Clang')
        return
    flags = ['-target', 'x86_64-sie-ps5', '-isystem', parts.sdk(cfg) / 'include', '-Dms_abi=sysv_abi', '-femulated-tls', '-fPIC', '-O2', '-std=gnu11',
             '-DLIBVKD3D_SHADER_SOURCE', '-DVKD3D_NO_VULKAN_H', '-DVKD3D_DEBUG_ENV=VKD3D_SHADER_DEBUG', '-DNDEBUG',
             f'-ffile-prefix-map={source}=vkd3d', f'-ffile-prefix-map={gen}=vkd3d-gen']       # no place of this PC in the program
    for folder in (out / 'config', gen, source / 'include', source / 'include/private', shader, cfg.external / 'spirv-headers/include'):
        flags += ['-I', folder]
    sources = sorted(shader.glob('*.c')) + [source / 'libs/vkd3d-common' / n for n in ('debug.c', 'error.c', 'memory.c', 'utf8.c')] + sorted(gen.glob('*.c'))
    objects = [out / 'obj' / f'{s.stem}.o' for s in sources]
    with ThreadPoolExecutor(cfg.jobs) as pool:
        list(pool.map(lambda job: common.run(cfg, log, [parts.clang(cfg), *flags, '-c', job[0], '-o', job[1]], cwd=out, name=f'vkd3d-{job[0].stem}', quiet=True),
                      zip(sources, objects)))
    archive = out / 'libvkd3d-shader.a'
    archive.unlink(missing_ok=True)                 # ar would add to it
    common.run(cfg, log, [parts.llvm(cfg) / 'llvm-ar.exe', 'rcs', archive, *objects], name='vkd3d', quiet=True)


# ---- Opus and libvpx --------------------------------------------------------------------------------
def build_media(cfg, log):
    if cfg.dry_run:
        log('would compile Opus and libvpx with Clang')
        return
    spec = importlib.util.spec_from_file_location('port_codec_libs', cfg.source_tree / 'tools/codec_libs.py')
    codecs = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(codecs)
    out, flags = cfg.library_folder / 'media', ['-target', 'x86_64-sie-ps5', '-march=znver2', '-fPIC', '-femulated-tls', '-ffp-contract=off', '-isystem', str(parts.sdk(cfg) / 'include'),
                                                   f'-ffile-prefix-map={cfg.source_tree}=port']
    out.mkdir(parents=True, exist_ok=True)
    # The plain C files, those of the 64-bit ARM build: the x86 ones need options that the port never tried on the console.
    for name, source, folders, includes, defines in (('opus', codecs.OPUS, codecs.OPUS_FOLDERS_ARM64, codecs.OPUS_INCLUDES, codecs.OPUS_DEFINES_ARM64),
                                                     ('vpx', codecs.VPX, codecs.VPX_FOLDERS, codecs.VPX_INCLUDES, ())):
        try:
            codecs.build_static_lib(name, str(out / f'lib{name}.a'), source, folders, codecs.static_flags(flags, source, includes, defines),
                                    str(parts.clang(cfg)), str(parts.llvm(cfg) / 'llvm-ar.exe'), cfg.jobs, log)
        except RuntimeError as error:
            raise Problem(str(error)) from None


BUILD = {'vkd3d': build_vkd3d, 'media': build_media, 'dxvk': build_dxvk, 'fsr': fsr_build.build}


def run(cfg, log):
    parts.need(cfg)
    common.own(cfg, cfg.library_folder)
    if cfg.dry_run:
        for name, build in BUILD.items():
            log(f'{name}:')
            build(cfg, log)
        return
    have, want = common.read_json(record(cfg)) or {}, versions(cfg)
    for name, build in BUILD.items():
        place = cfg.library_folder / name
        if have.get(name) == want[name] and all(f.is_file() for f in files(cfg)[name]):
            log(f'{name}: up to date')
            continue
        if place.exists():
            common.put_aside(place, log)
        build(cfg, log)
        have[name] = want[name]
        common.write_json(record(cfg), have)
        log(f'{name}: made')
    common.write_json(record(cfg), have)


def check(cfg):
    have = common.read_json(record(cfg)) or {}
    found = [f'{name} has not been compiled' for name in BUILD if name not in have]
    missing = [f for group in files(cfg).values() for f in group if not f.is_file()]
    return found or ([f'{len(missing)} library files are missing, the first is {missing[0]}'] if missing else [])
