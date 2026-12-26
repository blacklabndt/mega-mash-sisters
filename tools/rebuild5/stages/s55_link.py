# SPDX-License-Identifier: GPL-3.0-or-later
"""Links the program and converts it for the PS5: work/link/eboot.elf, not signed yet.

There is one program for every screen: it puts out 3840x2160, at 120 Hz where the screen has it and 60 Hz where not, and has the resolution that
the game draws at, frame generation and Native AA in its settings menu.

What goes in: the game's objects with the shared fighter code, the runtime (some files compiled again here with the options of a finished
build), the single objects of s52, the libraries, the Vulkan driver and the SDK's libraries.

main has to be compiled without the exact NaN checks (-DRT_EXACT_NAN=0): with them the program is too large. That is the reason for
main_objects: it may be another folder than the one of the other modules. The hands-free test and the constants ring are left out on purpose
and have no switch here.

The stage fails if the program needs LOAD_LIMIT bytes or more to load (common.py), and leaves no link.json then, so nothing uses the result.
"""
import collections
import importlib.util
import json
import os
import re
import struct
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import common
import parts
from common import Problem

NAME = 'Link the program'
OPTIONS = ('data_folder', 'deps', 'fsr_sdk', 'objects', 'main_objects', 'sharing', 'runtime')
BATCHES = 19
TEST_MARK = b'[autotest] hands-free test build'         # a text that only the hands-free test build has
# Folders and titles of other builds. A program that names one of them could write into their data.
FOREIGN = (b'SSBU-RosterTest', b'SSBU-MenuTest', b'PPSA99288', b'/data/SSBU/')


def _stage(name):
    known = sys.modules.get('rebuild5_' + name)
    if known:
        return known
    spec = importlib.util.spec_from_file_location('rebuild5_' + name, Path(__file__).with_name(name + '.py'))
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


s50, s52 = _stage('s50_runtime'), _stage('s52_parts')


def inputs(cfg):
    return [cfg.objects, cfg.main_objects / 'main', cfg.sharing, cfg.runtime / 'runtime.rsp', cfg.source_tree / 'runtime', s52.listing(cfg)]


def outputs(cfg):
    return [cfg.link_folder / 'link.json', cfg.link_folder / 'eboot.elf']


# ---- 1. the game's objects --------------------------------------------------------------------------
def symbols(file):
    """(name, info, visibility) of every symbol an object defines."""
    data = file.read_bytes()
    width, count = struct.unpack_from('<HH', data, 58)
    start = struct.unpack_from('<Q', data, 40)[0]
    sections = [struct.unpack_from('<IIQQQQIIQQ', data, start + i * width) for i in range(count)]
    table = next(s for s in sections if s[1] == 2)
    strings = sections[table[6]]
    text = data[strings[4]:strings[4] + strings[5]]
    for at in range(table[4], table[4] + table[5], table[9]):
        name, info, visibility, section, _, _ = struct.unpack_from('<IBBHQQ', data, at)
        if section and name:
            yield text[name:text.index(0, name)].decode(errors='replace'), info, visibility


def with_sharing(cfg, objects):
    """The objects with those of the fighters replaced by the ones that call the shared code, and the shared code itself.

    Every replacement must have the same functions as the object it replaces, and every shared function must be there once."""
    mapped, extra, seen, known = {}, [], set(), set(objects)
    for number in range(1, BATCHES + 1):
        folder = cfg.sharing / f'batch{number:02}'
        verified, spec = common.read_json(folder / 'checked.json'), common.read_json(folder / 'sharing.json')
        if not verified or not spec:
            raise Problem(f'{folder.name} of the shared fighter code is not finished')
        by_unit, expected = collections.defaultdict(set), set()
        for group in spec['groups']:
            name = f'S_{group["gid"]}'
            if name in seen or group['gid'] // 1000000 != number:
                raise Problem(f'{folder.name}: shared function {name} is there twice or in the wrong batch')
            expected.add(name)
            seen.add(name)
            for member in group['members']:
                by_unit[f'{member["module"]}/{member["unit"]}'].add(member['name'])
        if sum(map(len, by_unit.values())) != verified['wrappers']:
            raise Problem(f'{folder.name}: another number of shared functions than was checked')
        for key in spec['unit_opt']:
            place = Path(key).with_suffix('.o')
            new, old = folder / place, cfg.objects / 'nro-pic' / place
            if old not in known or old in mapped:
                raise Problem(f'{folder.name}: {place} replaces nothing, or something for the second time')
            if new.stat().st_mtime_ns < max(p.stat().st_mtime_ns for p in (old, folder / key, folder / 'shared.h')):
                raise Problem(f'{folder.name}: {place} is older than its sources; make the shared code again')

            def functions(file):
                return {n: (i, v) for n, i, v in symbols(file) if n.startswith('f_') and i & 15 == 2}
            now = functions(new)
            if functions(old) != now or not by_unit[key].issubset(now):
                raise Problem(f'{folder.name}: {place} does not have the functions of the object it replaces')
            mapped[old] = new
        for unit in spec['shared_units']:
            file = (folder / 'shared' / unit['unit']).with_suffix('.o')
            for name, info, _ in symbols(file):
                if name.startswith('S_') and info & 15 == 2:
                    if name not in expected:
                        raise Problem(f'{folder.name}: {name} is there twice or not in the plan')
                    expected.remove(name)
            extra.append(file)
        if expected:
            raise Problem(f'{folder.name}: {len(expected)} shared functions are missing')
    return [mapped.get(o, o) for o in objects] + extra


def game_objects(cfg):
    names, build = s50.module_names(cfg), cfg.game_tree / 'build'
    header = (cfg.game_tree / 'runtime/recomp.h').stat().st_mtime_ns
    found = []
    for name in ['main', 'subsdk0', 'sdk', *names]:
        fighter = name in names
        source = build / 'nro' / name if fighter else build / name
        home = cfg.objects / 'nro-pic' if fighter else cfg.main_objects if name == 'main' else cfg.objects
        lines = [l.split('\t')[0] for l in (source / 'manifest.tsv').read_text(encoding='utf-8').splitlines() if l]
        for unit in [*lines, 'g_module.c']:
            file = home / name / Path(unit).with_suffix('.o')
            if not file.is_file():
                raise Problem(f'{file} is missing: compile the game\'s code first')
            if file.stat().st_mtime_ns < max(header, (source / unit).stat().st_mtime_ns):
                raise Problem(f'{file} is older than its source: compile the game\'s code again')
            found.append(file)
    return found


# ---- 2. the runtime files with the options of a finished build ---------------------------------------
def runtime_again(cfg):
    """[(object, source below runtime/, options)]: what s50 made with plain options and what is compiled again here."""
    guard = ['-fstack-protector-strong', '-mstack-protector-guard=global']
    hle, stack = ['-DSSBU_TRACE_HLE_ENTRY'], ['-DSSBU_PS5_SIGNAL_STACK']
    layer = ['-DPS5_FRAME_GEN', '-DPS5_NATIVE_AA']
    return [('start', 'ps4/start.c', ['-DPS5_RAW_IO', f'-DSSBU_START_MARKER="{cfg.data_folder}/startup.log"']),
            ('boot', 'ps5/boot.c', []),
            ('host', 'host.c', ['-Dmain=ssbu_game_main', '-DSSBU_TRACE_MATCH_INPUT', *stack]),
            ('win32', 'linux/win32.c', [*stack, *guard]),
            ('kernel', 'kernel.c', [*stack, *guard]),
            ('gpu_d3d11', 'gpu_d3d11.c', ['-DSSBU_TRACE_FRAME', '-DSSBU_TEST_PACING', '-DSSBU_TEST_COST', *guard, *layer, '-DSSBU_TEST_1440', '-DSSBU_TEST_NATIVE_4K']),
            *[(n, n + '.c', hle) for n in ('hle_fs', 'hle_env', 'hle_applet', 'hle_nv')],
            ('hle_hid', 'hle_hid.c', ['-DSSBU_TRACE_MATCH_INPUT', *hle]),
            ('guest_memory', 'ps5/guest_memory.c', ['-DPS5_RAW_IO']),
            ('profile', 'ps5/profile.c', []),
            *[(n, n + '.c', layer) for n in ('ipc_vi', 'gpu_display', 'gpu_queue', 'hle_latency')],
            ('window', 'ps4/window.c', ['-DSSBU_OUTPUT_4K'])]


def runtime_flags(cfg):
    runtime, dx = cfg.source_tree / 'runtime', parts.dxvk(cfg) / 'include'
    return ['-w', '-target', 'x86_64-sie-ps5', '-fPIC', '-femulated-tls', '-march=znver2', '-fno-strict-aliasing', '-ffp-contract=off', '-fms-extensions', '-O2',
            '-funwind-tables', '-fno-omit-frame-pointer', '-D__ORBIS__', '-D_GNU_SOURCE', '-D_REENTRANT', '-DSSBU_PS5', '-isystem', parts.sdk(cfg) / 'include',
            '-I', runtime, '-I', runtime / 'ps5/include', '-I', runtime / 'linux/include', '-I', dx / 'native/windows', '-I', dx / 'native/directx',
            '-I', dx / 'vulkan/include', '-I', parts.vkd3d(cfg) / 'include', '-I', cfg.source_tree / 'third_party/libvpx', '-DSSBU_HAVE_VPX', '-DSSBU_HAVE_OPUS',
            '-I', cfg.runtime / 'gen', '-include', runtime / 'ps5/compat.h', f'-DSSBU_GAME_DATA_DIRECTORY="{cfg.data_folder}"']


def plain_flags(cfg):
    inc = parts.sdk(cfg) / 'include'
    return ['-target', 'x86_64-sie-ps5', '-isystem', inc / 'c++/v1', '-isystem', inc, '-fPIC', '-fvisibility-nodllstorageclass=default', '-femulated-tls',
            '-fno-stack-protector', '-fno-plt', '-O2']


def compile_all(cfg, log, out):
    """Compiles the runtime files again, the start code and the frame generation layer. Returns ({name: object}, [layer objects])."""
    clang, runtime, dx = parts.clang(cfg), cfg.source_tree / 'runtime', parts.dxvk(cfg) / 'include'
    again = {name: out / f'{name}.o' for name, _, _ in runtime_again(cfg)}
    work = [(name, [clang, *runtime_flags(cfg), *options, '-c', runtime / source, '-o', again[name]]) for name, source, options in runtime_again(cfg)]
    work.append(('crt', [clang, *plain_flags(cfg), '-std=c++20', '-fno-exceptions', '-fno-rtti', '-c', parts.vulkan(cfg) / 'tooling/native/app_crt.cpp', '-o', out / 'crt.o']))
    layer = []
    # SWAP_IMAGES: the driver's swap chain with four images on a 120 Hz output (with the wrap of wsi_CreateSwapchainKHR in wrapped)
    bridge = ['-std=c++17', '-fms-extensions', '-DSWAP_IMAGES', '-I', dx / 'native','-I', dx / 'native/windows', '-I', dx / 'native/directx', '-I', parts.fsr_sdk(cfg) / 'include',
              '-I', dx / 'vulkan/include']
    for source, options in (('fsr31_reproject.c', ['-std=c11']), ('fsr31_coherence.c', ['-std=c11']), ('bridge/classic-bridge.cpp', bridge)):
        layer.append(out / (Path(source).stem + '.o'))
        work.append((Path(source).stem, [clang, '-w', *plain_flags(cfg), *options, '-c', runtime / 'ps5/fg' / source, '-o', layer[-1]]))

    def one(job):
        common.run(cfg, log, job[1], cwd=None if cfg.dry_run else out, name=f'compile-{job[0]}', quiet=True)
    if cfg.dry_run:
        for job in work:
            one(job)
    else:
        with ThreadPoolExecutor(cfg.jobs) as pool:
            list(pool.map(one, work))
        log(f'{len(work)} files compiled for the link')
    return again, layer


# ---- 3. the link ------------------------------------------------------------------------------------
def response(path, values):
    common.write_new(path, ''.join('"' + str(v).replace('\\', '/') + '"\n' for v in values))
    return '@' + str(path)


def wrapped(cfg):
    names = ('pthread_create pthread_join pthread_detach fclose fflush malloc calloc realloc free posix_memalign aligned_alloc memalign malloc_usable_size '
             'reallocf reallocarray getline getdelim exit _exit abort').split()
    runtime = cfg.source_tree / 'runtime'

    def has(file, text):
        """Whether the source replaces the function. A wrap without its replacement would stop the link."""
        if cfg.dry_run and not (runtime / file).is_file():
            return False                # not unpacked yet
        return text in (runtime / file).read_text(encoding='utf-8', errors='replace')
    if has('host.c', '__wrap_fprintf'):                                 # the log is written off the frame threads
        names += 'fprintf vfprintf printf vprintf fputs fputc putc puts putchar fwrite perror'.split()
    if has('gpu_d3d11.c', '#include "ps5/late_write.h"'):                      # the driver's shader cache is written in batches, off the frame threads
        names += 'foz_prepare foz_destroy foz_read_entry foz_write_entry open write pwrite rename fsync'.split()
    names += ['sceVideoOutWaitVblank', 'sceVideoOutConfigureOutput']    # these two are in cs37.o
    if has('ps5/fg/bridge/classic-bridge.inc', '__wrap_wsi_CreateSwapchainKHR'):        # four swap chain images at 120 Hz
        names.append('wsi_CreateSwapchainKHR')
    return names


def stubs(cfg, log, out):
    found = []
    for library, source in (('libSceAgc', 'agc'), ('libSceAgcDriver', 'agc_driver')):
        common.run(cfg, log, [parts.clang(cfg), *plain_flags(cfg), '-c', parts.vulkan(cfg) / f'vendor/ps5/sdk/stubs/{source}_canary_link_stub.c', '-o', out / f'{library}.o'],
                   name='link', quiet=True)
        common.run(cfg, log, [parts.llvm(cfg) / 'ld.lld.exe', '-shared', '-soname', library + '.prx', '-o', out / f'{library}.so', out / f'{library}.o'], name='link', quiet=True)
        found.append(out / f'{library}.so')
    return found


def import_libraries(cfg):
    lib = parts.sdk(cfg) / 'lib'
    return [lib / (n + '.so') for n in ('libkernel libSceLibcInternal libSceVideoOut libScePad libSceAudioOut libSceNet libSceNetCtl libSceUserService '
                                        'libSceSystemService libSceSysmodule libSceRandom').split()]


def linker_line(cfg, out, objects, imports):
    lib, vk = parts.sdk(cfg) / 'lib', parts.vulkan(cfg)
    bind = re.findall(r'^\s*([a-zA-Z_]\w*);$', (vk / 'build/radv-platform-local.map').read_text(encoding='utf-8'), re.M) + ['isatty']
    absent = ['ps4_describe_exception', 'ps4_heap_summary']
    if not cfg.dry_run:
        common.write_new(out / 'local.map', '{ local: ' + '; '.join(bind + absent) + '; };\n')
        common.write_new(out / 'application.ld', 'INCLUDE ps5-pie-unwind.ld\nPROVIDE_HIDDEN(__text_start = ADDR(.text));\n')
    archives = [cfg.library_folder / a for a in [*parts.ARCHIVES, *parts.OTHER_ARCHIVES]]
    return ['-m', 'elf_x86_64', '-pie', '--eh-frame-hdr', '-z', 'max-page-size=0x4000', '-mllvm', '-emulated-tls', '--hash-style=gnu',
            '-L', vk / 'tooling/psbc', '-T', out / 'application.ld', '-L', vk / 'tooling/native', '-L', lib,
            *['--wrap=' + s for s in wrapped(cfg)], *[f'--defsym={s}=ps5_{s}' for s in bind], *[f'--defsym={s}=0' for s in absent],
            '--version-script', out / 'local.map', '--version-script', vk / 'tooling/native/app-symbols.map', '--exclude-libs=ALL',
            '--gc-sections', '--error-limit=0', '-e', '_start', '-o', out / 'application.elf', out / 'crt.o', objects,
            '--start-group', *archives, '--whole-archive', parts.radv(cfg), '--no-whole-archive', lib / 'libc++.a', lib / 'libc++abi.a', lib / 'libunwind.a',
            cfg.deps / 'llvm/lib/clang/18/lib/linux/libclang_rt.builtins-x86_64.a', lib / 'libps5platform.a', '--end-group', '--as-needed', *imports,
            '--icf=safe', '--threads=4']


# ---- 4. checks of the result ------------------------------------------------------------------------
def names_in(cfg, file, *options):
    done = subprocess.run([str(parts.llvm(cfg) / 'llvm-nm.exe'), *options, str(file)], capture_output=True, text=True)
    if done.returncode:
        raise Problem(f'llvm-nm cannot read {file}: {done.stderr.strip()[:200]}')
    return [l.split() for l in done.stdout.splitlines() if l.split()]


def examine(cfg, log, elf, imports):
    table = names_in(cfg, elf, '--defined-only')
    modules = {r[-1] for r in table if r[-1].startswith('rt_module_') and r[-2] in 'dDrR'}
    wanted = {'rt_module_' + n for n in ('main', 'sdk', 'subsdk0', *s50.module_names(cfg))}
    if modules != wanted:
        raise Problem(f'the program has {len(modules)} game modules, not {len(wanted)}')
    at = collections.defaultdict(set)
    for row in table:
        if re.fullmatch(r'f_[0-9a-f]+', row[-1]) and row[-2] in 'Tt':
            at[row[0]].add(row[-1])
    twice = sum(len(v) > 1 for v in at.values())
    log(f'{len(modules)} game modules, {sum(map(len, at.values())):,} game functions, {twice} addresses with two names')
    needed = {r[-1].split('@')[0] for r in names_in(cfg, elf, '-D', '--undefined-only')}
    offered = {r[-1].split('@')[0] for s in imports for r in names_in(cfg, s, '-D', '--defined-only')}
    if needed - offered:
        raise Problem('no PS5 library has: ' + ', '.join(sorted(needed - offered)))
    return sorted(needed)


def look_inside(cfg, program):
    """Problems with the finished program's texts: the data folder, other builds' folders, the test build."""
    data = Path(program).read_bytes()
    found = []
    if cfg.data_folder.encode() + b'/%s\0' not in data:
        found.append(f'the program does not use {cfg.data_folder}')
    found += [f'the program names {text.decode()}, which belongs to another build' for text in FOREIGN if text in data]
    if TEST_MARK in data:
        found.append('this is the hands-free test build, which must never be passed on')
    return found


def data_folder_problem(cfg):
    if not re.fullmatch(r'/data/[A-Za-z0-9][A-Za-z0-9_.-]{0,39}', cfg.data_folder):
        return f'data_folder "{cfg.data_folder}" has to be a folder directly in /data, of letters, digits, "-", "_" and "."'
    if any(text in (cfg.data_folder + '/').encode() for text in FOREIGN):
        return f'data_folder "{cfg.data_folder}" belongs to another build'
    return None


def run(cfg, log):
    parts.need(cfg)
    if wrong := data_folder_problem(cfg):
        raise Problem(wrong)
    out = common.own(cfg, cfg.link_folder)
    if cfg.dry_run:
        log(f'would link the program in {out}')
        compile_all(cfg, log, out)
        imports = stubs(cfg, log, out) + import_libraries(cfg)
        words = linker_line(cfg, out, '@' + str(out / 'objects.rsp'), imports)
        log('would write to link.rsp: ' + common.shown(words))
        common.run(cfg, log, [parts.llvm(cfg) / 'ld.lld.exe', '--rsp-quoting=posix', '@' + str(out / 'link.rsp')])
        common.run(cfg, log, convert(cfg, out, imports))
        log(f'would refuse the result if it needs {common.LOAD_LIMIT:,} bytes or more to load')
        return
    out.mkdir(parents=True, exist_ok=True)
    for name in ('link.json', 'eboot.elf'):
        (out / name).unlink(missing_ok=True)
    objects = game_objects(cfg)
    count = len(objects)
    objects = with_sharing(cfg, objects)
    log(f'{count} objects of the game, {len(objects)} with the shared fighter code')
    again, layer = compile_all(cfg, log, out)
    runtime = s50.objects(cfg)
    if missing := set(again) - {o.stem for o in runtime}:
        raise Problem('the runtime has no ' + ', '.join(sorted(missing)))
    objects += [again.get(o.stem, o) for o in runtime]
    single = s52.objects(cfg)
    objects += [Path(o['file']) for o in single if o['group'] == 'start']
    objects += layer + [Path(o['file']) for o in single if o['group'] == 'fg']
    objects += [Path(o['file']) for o in single if o['group'] == 'cache']
    if lost := [o for o in objects if not Path(o).is_file()]:
        raise Problem(f'{len(lost)} objects are missing, the first is {lost[0]}')
    own_stubs = stubs(cfg, log, out)
    imports = own_stubs + import_libraries(cfg)
    line = linker_line(cfg, out, response(out / 'objects.rsp', objects), imports)
    common.run(cfg, log, [parts.llvm(cfg) / 'ld.lld.exe', '--rsp-quoting=posix', response(out / 'link.rsp', line)], cwd=out, name='link')
    needed = examine(cfg, log, out / 'application.elf', imports)
    common.run(cfg, log, convert(cfg, out, imports), cwd=out, name='link')
    size = common.load_size(out / 'eboot.new')
    if wrong := common.too_large(size):
        raise Problem(wrong)
    if wrong := look_inside(cfg, out / 'eboot.new'):
        raise Problem(wrong[0])
    os.replace(out / 'eboot.new', out / 'eboot.elf')
    log(f'{size:,} bytes to load, {common.LOAD_LIMIT - size:,} under the limit')
    source = common.read_json(cfg.work / 'source.json') or {}
    common.write_json(out / 'link.json', {
        'autotest': False, 'data_folder': cfg.data_folder, 'load_bytes': size, 'limit': common.LOAD_LIMIT,
        'program_bytes': (out / 'eboot.elf').stat().st_size, 'source_commit': source.get('commit'), 'source_date': source.get('date'),
        'imports': needed, 'segments': common.segments(out / 'eboot.elf'), 'single_objects': {o['name']: o['sha256'] for o in single}})


def convert(cfg, out, imports):
    return [parts.native_tool(cfg), 'link', '--in', out / 'application.elf', '--out', out / 'eboot.new', '--stub-dir', parts.sdk(cfg) / 'lib',
            '--stub', imports[0], '--stub', imports[1], '--module-sdk', '0x02000009', '--companion-sdk', '0x08050001', '--file-name', 'eboot.elf']


def check(cfg):
    wrong = data_folder_problem(cfg)
    if wrong:
        return [wrong]
    out, known = cfg.link_folder, common.read_json(cfg.link_folder / 'link.json')
    if not known or not (out / 'eboot.elf').is_file():
        return ['the program has not been linked']
    if known['data_folder'] != cfg.data_folder:
        return [f'the program was linked for {known["data_folder"]}, not for {cfg.data_folder}']
    if (out / 'eboot.elf').stat().st_size != known['program_bytes']:
        return ['eboot.elf is not the file that link.json describes']
    problem = common.too_large(common.load_size(out / 'eboot.elf'))
    return [problem] if problem else []
