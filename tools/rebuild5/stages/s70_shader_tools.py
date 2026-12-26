# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the three PC programs of the shader stages from the port's own source, with its translator.

work/shaders/tools: aot.exe (tools/shaderaot.c: a program of the game to a finished shader), aot-plain.exe (the same without the
translator's newest rule, for the names of a build without it), keys.exe (shaders/keys.c: what the port calls each program).
"""
import subprocess

import parts
import shader_common as S
from common import Problem

NAME = 'Build the PC tools for the shaders'
PLAIN = ['/DPS5_NO_SHADER63A', '/DPS5_NO_SHADER63B', '/DPS5_NO_SHADER63C']


def programs(p):
    """{name: (sources, more options)}"""
    aot = [p.tree / 'tools/shaderaot.c', p.tree / 'runtime/gpu_shader.c', p.tree / 'runtime/gpu_spirv.c']
    return {'aot': (aot, []), 'aot-plain': (aot, PLAIN), 'keys': ([S.HERE / 'shaders/keys.c'], [])}


def inputs(cfg):
    p = S.Places(cfg)
    return [*p.deciding(), p.tree / 'runtime/gpu_spirv.c', p.tree / 'runtime/gpu_spirv.h', S.HERE / 'shaders/keys.c']


def outputs(cfg):
    p = S.Places(cfg)
    return [p.tool(name) for name in programs(p)]


def run(cfg, log):
    cfg.need('deps')
    p = S.Places(cfg)
    if not cfg.dry_run:
        S.need(inputs(cfg))
    vcvars = S.find_vcvars(cfg)
    log(f'Visual Studio Build Tools: {vcvars or "not found"}')
    if not vcvars:
        raise Problem('vcvars64.bat was not found. Install the Visual Studio Build Tools with the C++ tools and a Windows SDK, '
                      'or name the file as vcvars in the settings')
    env = None if cfg.dry_run else S.build_environment(vcvars)
    flags = ['--driver-mode=cl', '/nologo', '/O2', '-march=x86-64-v3', '-fno-strict-aliasing', '/clang:-ffp-contract=off', '-w',
             '/I', p.tree / 'runtime', '/USSBU_HAVE_VKD3D']
    for name, (sources, more) in programs(p).items():
        folder = p.tools / name                 # the object files go here
        command = [parts.clang(cfg), *flags, *more, *sources, f'/Fe{p.tool(name)}', '/link', 'd3dcompiler.lib']
        if cfg.dry_run:
            log('would run: ' + subprocess.list2cmdline(map(str, command)))
            continue
        folder.mkdir(parents=True, exist_ok=True)
        S.run_logged(command, log, cwd=folder, env=env)
        log(f'built {name}.exe')
    if not cfg.dry_run:
        S.write_record(p.record('s70'), inputs(cfg), sources=S.digest_of(p.deciding()), sizes=S.sizes(*outputs(cfg)))


def check(cfg):
    return S.record_problems(S.Places(cfg).record('s70'), inputs(cfg), outputs(cfg))
