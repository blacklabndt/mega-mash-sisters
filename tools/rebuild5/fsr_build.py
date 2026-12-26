# SPDX-License-Identifier: GPL-3.0-or-later
"""FSR 3.1 (upscaler as Native AA, optical flow, frame generation) of AMD's FidelityFX SDK 1.1.4 as one object for the PS5. Used by s47.

1. AMD's FidelityFX_SC.exe compiles the shaders to headers. It numbers them as its threads finish, another order each time, so the headers are
   put into the order of patches/fsr-shader-order.json: that of the object that was tried on a console. Each shader is named by a hash of its
   content, so a shader that is not the same stops the build.
2. Two files of the SDK are changed by patches/fidelityfx-1.1.4.patch, in a copy.
3. Clang compiles AMD's files and runtime/ps5/fg/fsr/aa.cpp of the port, and the linker makes one object of them.
"""
import json
import re
import shutil
from concurrent.futures import ThreadPoolExecutor

import common
import parts
from common import Problem

ORDER, PATCH = parts.PATCHES / 'fsr-shader-order.json', parts.PATCHES / 'fidelityfx-1.1.4.patch'
END = '_permutations.h'
CHANGED = ['src/backends/vk/ffx_vk.cpp', 'src/components/opticalflow/ffx_opticalflow.cpp']
BASE = ['src/shared/ffx_assert.cpp', 'src/shared/ffx_object_management.cpp', 'src/shared/ffx_message.cpp', 'src/shared/ffx_breadcrumbs_list.cpp',
        'src/components/frameinterpolation/ffx_frameinterpolation.cpp', *CHANGED[::-1],
        'src/backends/shared/blob_accessors/ffx_frameinterpolation_shaderblobs.cpp', 'src/backends/shared/blob_accessors/ffx_opticalflow_shaderblobs.cpp']
UPSCALER = ['src/components/fsr3upscaler/ffx_fsr3upscaler.cpp', 'src/backends/shared/ffx_shader_blobs.cpp',
            'src/backends/shared/blob_accessors/ffx_fsr3upscaler_shaderblobs.cpp']


def sources(cfg):
    return [ORDER, PATCH, cfg.source_tree / 'runtime/ps5/fg/fsr', cfg.source_tree / 'runtime/ps5/fg/bridge/aa.h']


def in_order(name, text, order):
    """A header of FidelityFX_SC with its shaders in the given order: the include lines, the info rows and the numbers in the index table."""
    n = re.escape(name)
    includes = list(re.finditer(rf'^#include "{n}_([0-9a-f]{{32}})\.h"\r?\n', text, re.M))
    index = re.search(rf'g_{n}_IndirectionTable\[\] = \{{\r?\n(.*?)^\}};', text, re.M | re.S)
    info = re.search(rf'g_{n}_PermutationInfo\[\] = \{{\r?\n(.*?)^\}};', text, re.M | re.S)
    if not includes or not index or not info or any(a.end() != b.start() for a, b in zip(includes, includes[1:])):
        raise Problem(f'{name}{END} does not have the expected form')
    lines, rows = {m[1]: m[0] for m in includes}, {}
    for row in info[1].splitlines(keepends=True):
        found = re.match(rf'\s*\{{ g_{n}_([0-9a-f]{{32}})_size,', row)
        if not found or found[1] in rows:
            raise Problem(f'{name}{END} has an unexpected row')
        rows[found[1]] = row
    if set(lines) != set(rows) or set(rows) != set(order['rows']) or set(rows) != set(order['includes']):
        raise Problem(f'{name}: the compiled shaders are not those of the tested build')
    place = {number: order['rows'].index(key) for number, key in enumerate(rows)}
    numbers = re.sub(r'\d+', lambda m: str(place[int(m[0])]), index[1])
    return (text[:includes[0].start()] + ''.join(lines[h] for h in order['includes']) + text[includes[-1].end():index.start(1)] + numbers
            + text[index.end(1):info.start(1)] + ''.join(rows[h] for h in order['rows']) + text[info.end(1):])


def shaders(cfg, log, out):
    sdk, order = parts.fsr_sdk(cfg), json.loads(ORDER.read_text())
    gpu, tools, made = sdk / 'include/FidelityFX/gpu', out / 'compiler', out / 'shaders'
    if not cfg.dry_run:
        made.mkdir(parents=True, exist_ok=True)
        shutil.copytree(sdk / 'tools/binary_store', tools, dirs_exist_ok=True)          # it runs in its own folder; the SDK is only read
    todo = []
    for part in ('frameinterpolation', 'opticalflow', 'fsr3upscaler'):
        options = []
        for file in sorted((gpu / part).glob('CMakeCompile*Shaders.txt'))[:1]:
            options = re.findall(r'-DFFX_\w+=[0-9{},]+', file.read_text())
        for source in sorted((sdk / 'src/backends/vk/shaders' / part).glob('*.glsl')):
            for suffix in ('', '_wave64', '_16bit', '_wave64_16bit'):
                name = source.stem + suffix
                todo.append((name, [tools / 'FidelityFX_SC.exe', '-compiler=glslang', '-e', 'CS', '--target-env', 'vulkan1.2', '-S', 'comp', '-Os', '-DFFX_GLSL=1',
                                    '-reflection', f'-DFFX_HALF={int("16bit" in suffix)}', *options, f'-I{gpu}', f'-I{gpu / part}', f'-name={name}', f'-output={made}', source]))
    if cfg.dry_run:
        log(f'would compile AMD\'s shaders, for example: {common.shown(todo[0][1]) if todo else "(the SDK is not there yet)"}')
        return
    if {n for n, _ in todo} != set(order):
        raise Problem('the SDK has other shaders than the tested build')
    log(f'{len(todo)} shader files, each in many variants; this is the slowest part of FSR')
    for name, command in todo:
        header = made / (name + END)
        header.unlink(missing_ok=True)
        common.run(cfg, log, command, cwd=tools, name='fsr-shaders', quiet=True)
        if not header.is_file():
            raise Problem(f'AMD\'s shader compiler made no {header.name}, see logs/fsr-shaders.log')
        common.write_new(header, in_order(name, header.read_bytes().decode('ascii'), order[name]).encode('ascii'))


def flags(cfg, out):
    sdk, inc, port = parts.fsr_sdk(cfg), parts.sdk(cfg) / 'include', cfg.source_tree / 'runtime/ps5/fg'
    src = sdk / 'src'
    return [parts.clang(cfg), '-target', 'x86_64-sie-ps5', '-isystem', inc / 'c++/v1', '-isystem', inc, '-fPIC', '-fstack-protector-strong',
            '-mstack-protector-guard=global', '-fvisibility-nodllstorageclass=default', '-femulated-tls', '-O2', '-std=c++17', '-I', sdk / 'include', '-I', src / 'shared',
            '-I', src / 'backends/shared', '-I', parts.dxvk(cfg) / 'include/vulkan/include', '-D_countof(x)=(sizeof(x)/sizeof((x)[0]))',
            '-include', port / 'fsr/amd-platform.h', '-DFFX_GCC', '-DFFX_VK', '-ferror-limit=5', '-I', src / 'components/opticalflow', '-DFFX_FI', '-DFFX_OF',
            '-I', src / 'components', '-I', out / 'shaders',
            f'-ffile-prefix-map={sdk}=sdk', f'-ffile-prefix-map={out}=fsr', f'-ffile-prefix-map={port}=fg']      # no place of this PC in the program


def build(cfg, log):
    out, sdk = common.own(cfg, cfg.library_folder / 'fsr'), parts.fsr_sdk(cfg)
    shaders(cfg, log, out)
    if not cfg.dry_run:
        for name in CHANGED:                            # with the line ends of the patch
            common.write_new(out / 'changed/sdk' / name, (sdk / name).read_bytes().replace(b'\r\n', b'\n'))
    common.run(cfg, log, [cfg.git, 'apply', '--whitespace=nowarn', PATCH], cwd=out / 'changed', env={'GIT_CEILING_DIRECTORIES': out}, name='fsr', quiet=True)
    upscaler = ['-DFFX_FSR3UPSCALER', '-I', sdk / 'src/components/fsr3upscaler', '-I', cfg.source_tree / 'runtime/ps5/fg/bridge']
    work, objects = [], []
    for source in [*BASE, *UPSCALER, cfg.source_tree / 'runtime/ps5/fg/fsr/aa.cpp']:
        extra = [] if source in BASE else upscaler
        file = out / 'changed/sdk' / source if source in CHANGED else sdk / source if isinstance(source, str) else source
        if file.stem in ('ffx_vk', 'ffx_opticalflow'):
            extra = ['-O1', '-fno-vectorize', '-fno-slp-vectorize']
            if source in CHANGED:                       # the original's neighbours
                extra += ['-I', (sdk / source).parent]
        if file.stem == 'ffx_message':
            extra = ['-DFFX_UNUSED(x)=((void)(x))']
        objects.append(out / f'{file.stem}.o')
        work.append([*flags(cfg, out), *extra, '-c', file, '-o', objects[-1]])

    def one(command):
        common.run(cfg, log, command, cwd=None if cfg.dry_run else out, name=f'fsr-{command[-3].stem}', quiet=True)
    if cfg.dry_run:
        one(work[0])
        log(f'... and {len(work) - 1} more files in the same way')
    else:
        with ThreadPoolExecutor(cfg.jobs) as pool:
            list(pool.map(one, work))
    result = parts.fsr_object(cfg)
    common.run(cfg, log, [parts.llvm(cfg) / 'ld.lld.exe', '-r', *link_order(objects), '-o', result], name='fsr', quiet=True)
    if not cfg.dry_run:
        left = common.output_of([parts.llvm(cfg) / 'llvm-nm.exe', '-uC', result])
        if lost := [l.split()[-1] for l in left.splitlines() if ' U vk' in l or ' U ffx' in l]:
            result.unlink()
            raise Problem('FSR still needs ' + ', '.join(lost[:5]))


def link_order(objects):
    """The order of the tested object: the frame generation's files, then the upscaler's, then the port's."""
    first = {n.rsplit('/', 1)[-1][:-4] for n in BASE}
    return sorted(objects, key=lambda o: (0 if o.stem in first else 1 if o.stem.startswith('ffx') else 2, o.stem))
