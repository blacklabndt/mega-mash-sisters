"""Compile WindowSmash user-space runtime translation units for PS5."""
import argparse
import concurrent.futures
import importlib.util
import os
from pathlib import Path
import re
import subprocess
import sys

root = Path(__file__).resolve().parents[2]
runtime = root / "runtime"
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--deps", type=Path, required=True)
parser.add_argument("--dxvk", type=Path, required=True)
parser.add_argument("--out", type=Path, required=True)
parser.add_argument("--jobs", type=int, default=4)
parser.add_argument("--vkd3d", type=Path, required=True)
args = parser.parse_args()
out = args.out.resolve()
out.mkdir(parents=True, exist_ok=True)
gen = out / "gen"
gen.mkdir(exist_ok=True)
deps = args.deps.resolve()
clang = deps / "windows/llvm/bin/clang.exe"
system = deps / "ps5-payload-sdk/target/include"
dxvk = args.dxvk.resolve() / "include"
spec = importlib.util.spec_from_file_location("ps4build", root / "tools/ps4/build_ps4.py")
ps4 = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ps4)

names = ps4.hle_names()
table = '#include "host.h"\n' + "".join(f"GuestFn hle_{n};\n" for n in names)
table += "const HleEntry hle_table[] = {\n" + "".join(f'    {{"{n}", hle_{n}}},\n' for n in names)
table += f"    {{0, 0}}\n}};\nconst u32 hle_count = {len(names)};\n"
(gen / "hle_table.c").write_text(table, encoding="utf-8")
wrap = '#include "host.h"\nvoid rt_wrap_missing(Cpu *c);\n'
for addr in ps4.hle_wraps():
    wrap += f"__attribute__((weak)) void f_{addr:x}_orig(Cpu *c) {{ rt_wrap_missing(c); }}\n"
(gen / "wrap_missing.c").write_text(wrap, encoding="utf-8")

sources = [s for s in runtime.glob("*.c") if re.fullmatch(r"(host|kernel|gpu\w*|hle\w*|ipc\w*|net\w*|debug_watchdog|debug_perf_session)", s.stem)]
sources += [runtime / "linux" / s for s in ("win32.c", "eh.cpp", "upnp.c")]
font_tool = root / "tools/linux/make_overlay_font.py"
font = Path(os.environ.get("WINDIR", "C:/Windows")) / "Fonts/consolab.ttf"
subprocess.run([sys.executable, font_tool, gen / "overlay_font.h", *([font] if font.exists() else [])], check=True)
sources += [runtime / "ps4" / name for name in ("platform.c", "window.c", "start.c")]
sources += [runtime / "linux/d3dcompile_vkd3d.c"]
sources += [root / "ssbu-recomp/runtime/tex_decode.c"]
nros = sorted(p.stem for p in (root / "dump/nro").glob("*.nro"))
if not nros or any(not re.fullmatch(r"[A-Za-z_]\w*", n) for n in nros):
    raise RuntimeError("Expected extracted NROs with valid module names under dump/nro")
table = '#include "module.h"\n' + "".join(f"extern const RtModule rt_module_{n};\n" for n in nros)
table += "const RtModule *const rt_nro_modules[] = {" + "".join(f"&rt_module_{n}, " for n in nros) + "0};\n"
table += f"const u32 rt_nro_count = {len(nros)};\n"
(gen / "nro_table.c").write_text(table, encoding="utf-8")
sources += [gen / "nro_table.c"]
sources += list((runtime / "ps5").glob("*.c")) + [gen / "hle_table.c", gen / "wrap_missing.c"]
flags = ["-target", "x86_64-sie-ps5", "-fPIC", "-femulated-tls", "-march=znver2",
         "-fno-strict-aliasing", "-ffp-contract=off", "-fms-extensions", "-O2", "-funwind-tables", "-fno-omit-frame-pointer",
         "-D__ORBIS__", "-D_GNU_SOURCE", "-D_REENTRANT", "-DSSBU_PS5", "-isystem", system,
         "-I", runtime, "-I", runtime / "ps5/include", "-I", runtime / "linux/include", "-I", dxvk / "native/windows",
         "-I", dxvk / "native/directx", "-I", dxvk / "vulkan/include", "-I", args.vkd3d / "include", "-I", root / "third_party/libvpx", "-DSSBU_HAVE_VPX", "-DSSBU_HAVE_OPUS", "-I", gen, "-include", runtime / "ps5/compat.h"]

def build(source):
    obj = out / (source.stem + ".o")
    extra = ["-DPS5_RAW_IO"] if source.name == "start.c" else []
    if source == runtime / "host.c":
        extra.append("-Dmain=ssbu_game_main")
    if source.suffix == ".cpp":
        extra.extend(["-std=gnu++20", "-fexceptions", "-nostdinc++", "-isystem", system / "c++/v1"])
    result = subprocess.run([clang, *flags, *extra, "-c", source, "-o", obj],
                            capture_output=True, text=True, errors="replace")
    if result.returncode:
        obj.unlink(missing_ok=True)
    return source.name, obj, result

with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
    results = list(pool.map(build, sorted(sources)))
objects = [str(obj) for _, obj, res in results if not res.returncode]
(out / "runtime.rsp").write_text("".join(f'"{p}"\n' for p in objects), encoding="utf-8")
(out / "compile.log").write_text("".join(f"\n{name}: {res.returncode}\n{res.stderr}" for name, _, res in results), encoding="utf-8")
for name, _, res in results:
    if res.returncode:
        print(name, next((line for line in res.stderr.splitlines() if "error:" in line), res.stderr[:300]))
print(f"{len(objects)}/{len(results)} runtime objects compiled")
sys.exit(len(objects) != len(results))






