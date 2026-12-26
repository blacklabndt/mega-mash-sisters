# SPDX-License-Identifier: GPL-3.0-or-later
"""Cross-fighter source sharing for the statically recompiled lua2cpp fighter modules.

Every translated function is `void f_<guest addr>(Cpu *c) { ... }`. Fighters are generated from
the same templates, so thousands of functions differ only in the constants they embed (return
addresses written to x30, landing-pad addresses, data addresses, immediates) and in which other
functions they call. This tool

  1. tokenizes each body and groups functions whose bodies are identical once callees, hex
     constants and local labels are abstracted (the same key measure-fighter-sharing.py used),
  2. for each group worth sharing emits ONE typed shared body
         GuestFn *S_<n>(Cpu *c, const P_<n> *p)
     whose parameter struct carries the differing callees / constants / per-function statics,
     and returns the tail-call target (or NULL) instead of tail-calling itself, and
  3. replaces each member with a wrapper that keeps the original native entry symbol:
         void f_X(Cpu *c) { GuestFn *t_ = S_n(c, &P_f_X); if (t_) { musttail return t_(c); } }

Constants that are identical across all members stay literal. `ull` constants that sit at a fixed
offset from every member's own guest address (return addresses, landing pads, trap PCs) collapse
into one `base` parameter plus a literal offset. Each `static RtCache k_` keeps one static object per
original function, passed by pointer, so static semantics are unchanged. Anything the tokenizer does
not understand stays literal and must match textually across the group, and every member is
re-rendered from the template and compared with its original text before it is accepted.

Only the generated output directory is written. It is the tool of the 13.0.2 line; only its two folders became arguments.
"""
from __future__ import annotations

import argparse
import collections
import hashlib
import json
import re
import struct
import sys
from pathlib import Path

SRC_NRO = OBJ_NRO = None        # the fighters' C and their objects: --source and --objects

FUNC = re.compile(rb"^void (f_[0-9a-f]+)\(Cpu \*c\) \{\r?\n(.*?)^\}\r?\n", re.M | re.S)
TOKEN = re.compile(
    rb"(?P<hf>0[xX][0-9A-Fa-f]*\.?[0-9A-Fa-f]*[pP][+-]?\d+[fF]?)"
    rb"|(?P<fn>\bf_[0-9a-f]+\b)"
    rb"|(?P<lbl>\bL_[0-9a-f]+\b)"
    rb"|(?P<k>\b0[xX][0-9A-Fa-f]+(?P<suf>ull|ll|u)?\b)"
)
STATIC = re.compile(rb"static RtCache k_;\s*")
TAIL = re.compile(rb"TAIL\((f_[0-9a-f]+)\)")
MUSTTAIL = re.compile(rb"__attribute__\(\(musttail\)\) return t_\(c\);")
RETURN = re.compile(rb"\breturn\b")
ALLOWED_RETURN = re.compile(rb"\breturn;|__attribute__\(\(musttail\)\) return t_\(c\);")
UNSAFE = re.compile(rb"setjmp|SETJMP|\bswitch\b|\bcase_|_orig\b|__asm|\balloca\b|&&L_|goto \*")
CTYPE = {b"ull": "unsigned long long", b"ll": "long long", b"u": "unsigned"}


def elf_symbol_sizes(path: Path) -> dict[bytes, int]:
    """Size of every f_* function symbol in an ELF relocatable object."""
    d = path.read_bytes()
    off = struct.unpack_from("<Q", d, 40)[0]
    width, n, _ = struct.unpack_from("<HHH", d, 58)
    secs = [struct.unpack_from("<IIQQQQIIQQ", d, off + i * width) for i in range(n)]
    sym = next(x for x in secs if x[1] == 2)
    strings = secs[sym[6]]
    table = d[strings[4]:strings[4] + strings[5]]
    ret = {}
    for k in range(sym[4], sym[4] + sym[5], sym[9]):
        name, info, _, _, _, size = struct.unpack_from("<IBBHQQ", d, k)
        if (info & 15) == 2 and table[name:name + 2] == b"f_":
            ret[table[name:table.index(0, name)]] = size
    return ret


class Func:
    __slots__ = ("module", "unit", "name", "addr", "body", "span", "key", "fns", "ks", "ksuf", "statics", "size", "reason")

    def __init__(self, module, unit, name, body, span):
        self.module, self.unit, self.name, self.body, self.span = module, unit, name, body, span
        self.addr = int(name[2:], 16)
        self.key = self.fns = self.ks = self.ksuf = None
        self.statics = 0
        self.size = 0
        self.reason = None


def classify(f: Func):
    """Compute the sharing key, or record why the function is left alone."""
    b = f.body
    if UNSAFE.search(b):
        f.reason = "unsafe construct"
        return
    for m in re.finditer(rb"static\b", b):
        if not b.startswith(b"static RtCache k_;", m.start()):
            f.reason = "static other than RtCache"
            return
    # TAIL expands to a return only after preprocessing. Check it separately
    # so an unsupported return cannot cancel an unrelated macro call.
    if re.search(rb"\bTAIL\b", TAIL.sub(b"", b)) or RETURN.search(ALLOWED_RETURN.sub(b"", b)):
        f.reason = "unexpected return form"
        return
    if b.count(b"static RtCache k_;") != b.count(b"&k_"):
        f.reason = "static cache address count mismatch"
        return
    for s in re.findall(rb'"[^"\n]*"', b):
        if b"0x" in s or b"f_" in s or b"L_" in s:
            f.reason = "string literal with token-like text"
            return
    fns, ks, ksuf, lbls = [], [], [], {}
    fn_index, k_index = {}, {}
    out = []
    pos = 0
    for m in TOKEN.finditer(b):
        out.append(b[pos:m.start()])
        pos = m.end()
        t = m.group(0)
        if m.group("hf"):
            out.append(t)
        elif m.group("fn"):
            if t not in fn_index:
                fn_index[t]=len(fns)
                fns.append(t)
            out.append(b"F%d" % fn_index[t])
        elif m.group("lbl"):
            out.append(lbls.setdefault(t, b"L%d" % len(lbls)))
        else:
            if t not in k_index:
                k_index[t]=len(ks)
                ks.append(t)
                ksuf.append(m.group("suf") or b"")
            out.append(b"K%d%s" % (k_index[t], ksuf[k_index[t]]))
    out.append(b[pos:])
    f.key = hashlib.blake2b(b"".join(out), digest_size=16).digest()
    f.fns, f.ks, f.ksuf = fns, ks, ksuf
    f.statics = b.count(b"static RtCache k_;")


def load_module(name: str, want_sizes=True) -> tuple[dict, list[Func]]:
    d = SRC_NRO / name
    units = {}
    funcs = []
    manifest = {}
    for line in (d / "manifest.tsv").read_text().splitlines():
        if line:
            u, insns, biggest = line.split("\t")
            manifest[u] = (int(insns), int(biggest))
    for unit in sorted(manifest):
        text = (d / unit).read_bytes()
        sizes = elf_symbol_sizes(OBJ_NRO / name / (unit[:-2] + ".o")) if want_sizes else {}
        units[unit] = text
        for m in FUNC.finditer(text):
            f = Func(name, unit, m.group(1), m.group(2), (m.start(), m.end()))
            f.size = sizes.get(f.name, 0)
            classify(f)
            funcs.append(f)
    return {"name": name, "dir": d, "units": units, "manifest": manifest}, funcs


def kvalue(tok: bytes) -> int:
    return int(re.match(rb"0[xX][0-9A-Fa-f]+", tok).group(0), 16)


class Group:
    def __init__(self, gid, members: list[Func]):
        self.gid = gid
        self.members = members
        t = members[0]
        n_f, n_k = len(t.fns), len(t.ks)
        # which callee indices differ across members
        self.fn_param = [any(m.fns[i] != t.fns[i] for m in members) for i in range(n_f)]
        self.k_mode = []  # 'lit' | 'affine' | 'param'
        for j in range(n_k):
            if all(m.ks[j] == t.ks[j] for m in members):
                self.k_mode.append("lit")
            elif t.ksuf[j] == b"ull" and len({kvalue(m.ks[j]) - m.addr for m in members}) == 1:
                self.k_mode.append("affine")
            else:
                self.k_mode.append("param")
        self.uses_base = "affine" in self.k_mode
        self.statics = t.statics
        self.n_params = self.uses_base + sum(self.fn_param) + self.k_mode.count("param") + self.statics

    def struct_decl(self) -> str:
        t = self.members[0]
        fields = []
        if self.uses_base:
            fields.append("unsigned long long base;")
        fields += [f"GuestFn *f{i};" for i in range(len(t.fns)) if self.fn_param[i]]
        fields += [f"RtCache *s{i};" for i in range(self.statics)]
        # 8-byte constants before 4-byte ones to avoid padding
        order = sorted((j for j, m in enumerate(self.k_mode) if m == "param"),
                       key=lambda j: (t.ksuf[j] == b"u", j))
        fields += [f"{CTYPE[t.ksuf[j]]} k{j};" for j in order]
        if not fields:
            fields.append("int unused_;")
        return f"typedef struct P_{self.gid} {{ {' '.join(fields)} }} P_{self.gid};\nGuestFn *S_{self.gid}(Cpu *c, const P_{self.gid} *p);\n"

    def initializer(self, m: Func, callee_name) -> str:
        t = self.members[0]
        vals = []
        if self.uses_base:
            vals.append(f"0x{m.addr:X}ull")
        vals += [callee_name(m.fns[i].decode()) for i in range(len(t.fns)) if self.fn_param[i]]
        vals += [f"&k_{m.name.decode()}_{i}" for i in range(self.statics)]
        order = sorted((j for j, mode in enumerate(self.k_mode) if mode == "param"),
                       key=lambda j: (t.ksuf[j] == b"u", j))
        vals += [m.ks[j].decode() for j in order]
        if not vals:
            vals.append("0")
        return "{ " + ", ".join(vals) + " }"

    def render(self, m: Func, callee_name) -> bytes:
        """Member m's body rendered from the template: must equal m.body exactly (self-check)."""
        return self._emit(m, callee_name, shared=False)

    def shared_body(self, callee_name) -> bytes:
        return self._emit(self.members[0], callee_name, shared=True)

    def _emit(self, m: Func, callee_name, shared: bool) -> bytes:
        t = self.members[0]
        b = t.body
        if shared:
            b = TAIL.sub(rb"{ return \1; }", b)
            b = MUSTTAIL.sub(b"return t_;", b)
            b = re.sub(rb"\breturn;", b"return 0;", b)
        out, pos = [], 0
        # Classification numbers labels in first-use order. Restore the member's
        # original spelling for the round-trip check, including forward jumps.
        labels = {}
        if not shared:
            member_labels = iter(dict.fromkeys(tok.group(0) for tok in TOKEN.finditer(m.body) if tok.group("lbl")))
        # static caches: drop the declaration, point the next &k_ at the parameter
        if shared and self.statics:
            parts = []
            rest = b
            i = 0
            while True:
                sm = STATIC.search(rest)
                if not sm:
                    parts.append(rest)
                    break
                parts.append(rest[:sm.start()])
                after = rest[sm.end():]
                k = after.index(b"&k_")
                parts.append(after[:k] + b"p->s%d" % i)
                rest = after[k + 3:]
                i += 1
            b = b"".join(parts)
        fn_ids = {value:i for i,value in enumerate(t.fns)}
        k_ids = {value:i for i,value in enumerate(t.ks)}
        for tok in TOKEN.finditer(b):
            out.append(b[pos:tok.start()])
            pos = tok.end()
            s = tok.group(0)
            if tok.group("lbl") and not shared:
                if s not in labels:
                    labels[s] = next(member_labels)
                out.append(labels[s])
            elif tok.group("hf") or tok.group("lbl"):
                out.append(s)
            elif tok.group("fn"):
                i = fn_ids[s]
                if shared and self.fn_param[i]:
                    out.append(b"p->f%d" % i)
                else:
                    out.append(callee_name(m.fns[i].decode()).encode())
            else:
                j = k_ids[s]
                mode = self.k_mode[j]
                if not shared or mode == "lit":
                    out.append(m.ks[j])
                elif mode == "affine":
                    d = kvalue(t.ks[j]) - t.addr
                    out.append((b"(p->base + 0x%Xull)" % d) if d >= 0 else (b"(p->base - 0x%Xull)" % -d))
                else:
                    out.append(b"p->k%d" % j)
        out.append(b[pos:])
        return b"".join(out)


def wrapper_text(g: Group, m: Func, callee_name) -> bytes:
    name = m.name.decode()
    lines = [f"static RtCache k_{name}_{i};" for i in range(g.statics)]
    lines.append(f"static const P_{g.gid} P_{name} = {g.initializer(m, callee_name)};")
    lines.append(f"void {name}(Cpu *c) {{ GuestFn *t_ = S_{g.gid}(c, &P_{name}); if (t_) {{ __attribute__((musttail)) return t_(c); }} }}")
    return ("\n".join(lines) + "\n").encode()


def build_groups(funcs: list[Func], min_size: int, wrapper_cost: int, param_cost: int, body_growth: float):
    by_key = collections.defaultdict(list)
    for f in funcs:
        if f.key is not None and f.size >= min_size:
            by_key[f.key].append(f)
    groups, rejected = [], []
    gid = 0
    for key, members in sorted(by_key.items(), key=lambda kv: -sum(m.size for m in kv[1])):
        if len(members) < 2:
            continue
        members.sort(key=lambda m: (m.module, m.unit, m.addr))
        g = Group(gid, members)
        # Keep literal-only types and unsigned widening out of parameter structs.
        if any(mode == "param" and (members[0].ksuf[j] not in CTYPE or
               (members[0].ksuf[j] == b"u" and any(kvalue(m.ks[j]) > 0xffffffff for m in members)) or
               (members[0].ksuf[j] == b"ll" and any(kvalue(m.ks[j]) > 0x7fffffffffffffff for m in members)))
               for j,mode in enumerate(g.k_mode)):
            rejected.append((g,0))
            continue
        n = len(members)
        size = members[0].size
        saving = (n - 1) * size - n * (wrapper_cost + 8 * g.n_params) - body_growth * size
        if saving <= 0:
            rejected.append((g, saving))
            continue
        g.est_saving = saving
        groups.append(g)
        gid += 1
    return groups, rejected


def emit(modules: list[dict], funcs: list[Func], groups: list[Group], out: Path, callee_name=lambda s: s,
         force_param_callees=False, unit_cap=1_200_000):
    out.mkdir(parents=True, exist_ok=True)
    if force_param_callees:
        for g in groups:
            g.fn_param = [True] * len(g.fn_param)
            g.n_params = g.uses_base + len(g.fn_param) + g.k_mode.count("param") + g.statics
    member_of = {}
    if len({m.name for m in funcs}) != len(funcs):
        raise ValueError("Duplicate function addresses in input")
    for g in groups:
        for m in g.members:
            member_of[m.name] = (g,m)
    # self-check: every member renders from its template exactly
    for g in groups:
        for m in g.members:
            r = g.render(m, lambda s: s)
            if r != m.body:
                raise SystemExit(f"self-check failed for {m.name.decode()} in group {g.gid}")
    header = ["#pragma once", "#include \"recomp.h\"", ""]
    for g in groups:
        header.append(g.struct_decl())
    (out / "shared.h").write_text("\n".join(header), newline="\n")
    # rewritten units: original text with each member definition replaced in place
    unit_opt = {}
    for mod in modules:
        mdir = out / mod["name"]
        mdir.mkdir(exist_ok=True)
        for unit, text in mod["units"].items():
            pieces, pos = [], 0
            for m in FUNC.finditer(text):
                pair = member_of.get(m.group(1))
                if not pair:
                    continue
                g,f = pair
                pieces.append(text[pos:m.start()])
                pieces.append(wrapper_text(g, f, callee_name))
                pos = m.end()
            pieces.append(text[pos:])
            new = b"".join(pieces)
            new = new.replace(b'#include "recomp.h"', b'#include "recomp.h"\n#include "shared.h"', 1)
            (mdir / unit).write_bytes(new)
            unit_opt[(mod["name"], unit)] = "-O1" if mod["manifest"][unit][1] > 20000 or unit == "g_module.c" else "-O2"
        # g_module.c and other files are unchanged: copy them so the output is a complete module
        for extra in ("g_module.c", "manifest.tsv", "module.txt"):
            p = mod["dir"] / extra
            if p.exists():
                (mdir / extra).write_bytes(p.read_bytes())
    # shared units, partitioned by the optimisation level their members were built at
    sdir = out / "shared"
    sdir.mkdir(exist_ok=True)
    buckets = collections.defaultdict(list)
    for g in groups:
        opt = "-O1" if any(unit_opt[(m.module, m.unit)] == "-O1" for m in g.members) else "-O2"
        buckets[opt].append(g)
    shared_units = []
    for opt, gs in sorted(buckets.items()):
        cur, cur_len, idx = [], 0, 0
        def flush():
            nonlocal cur, cur_len, idx
            if not cur:
                return
            decls = set()
            bodies = []
            for g in cur:
                body = g.shared_body(callee_name)
                slots = re.findall(rb"\bp->s([0-9]+)\b", body)
                if re.search(rb"\bstatic\b|&k_\b", body) or list(map(int, slots)) != list(range(g.statics)):
                    raise ValueError(f"unexpected shared cache state in group {g.gid}")
                for nm in re.findall(rb"\bf_[0-9a-f]+\b", body):
                    decls.add(nm)
                bodies.append(b"GuestFn *S_%d(Cpu *c, const P_%d *p) {\n" % (g.gid, g.gid) + body + b"\nreturn 0;\n}\n")
            name = f"s{opt[2]}_{idx:04d}.c"
            text = b'#include "recomp.h"\n#include "shared.h"\n\n' + b"".join(b"GuestFn %s;\n" % d for d in sorted(decls)) + b"\n" + b"".join(bodies)
            (sdir / name).write_bytes(text)
            shared_units.append({"unit": name, "opt": opt, "groups": [g.gid for g in cur]})
            cur, cur_len, idx = [], 0, idx + 1
        for g in gs:
            cur.append(g)
            cur_len += len(g.members[0].body)
            if cur_len > unit_cap:
                flush()
        flush()
    manifest = {
        "modules": [m["name"] for m in modules],
        "unit_opt": {f"{k[0]}/{k[1]}": v for k, v in unit_opt.items()},
        "shared_units": shared_units,
        "groups": [{
            "gid": g.gid, "params": g.n_params, "uses_base": g.uses_base, "statics": g.statics,
            "native_size": g.members[0].size, "est_saving": g.est_saving,
            "members": [{"module": m.module, "unit": m.unit, "name": m.name.decode(), "size": m.size} for m in g.members],
        } for g in groups],
    }
    (out / "sharing.json").write_text(json.dumps(manifest, indent=1))
    return manifest


def summarize(funcs, groups, rejected):
    total = sum(f.size for f in funcs)
    shared_members = sum(len(g.members) for g in groups)
    dup_upper = sum((len(g.members) - 1) * g.members[0].size for g in groups) + sum((len(g.members) - 1) * g.members[0].size for g, _ in rejected)
    est = sum(g.est_saving for g in groups)
    reasons = collections.Counter(f.reason for f in funcs if f.reason)
    return {
        "functions": len(funcs), "native_bytes": total, "groups": len(groups), "shared_members": shared_members,
        "duplicate_upper_bound": dup_upper, "estimated_net_saving": int(est), "rejected_groups": len(rejected),
        "skipped_reasons": dict(reasons),
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("modules", nargs="+", help="fighter module names, e.g. lua2cpp_mario lua2cpp_donkey")
    ap.add_argument("--source", type=Path, required=True, help="build/nro of the game tree")
    ap.add_argument("--objects", type=Path, required=True, help="nro-pic of the game's objects")
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--min-size", type=int, default=32)
    ap.add_argument("--wrapper-cost", type=int, default=64, help="estimated native bytes per wrapper excluding parameters")
    ap.add_argument("--body-growth", type=float, default=0.10, help="estimated growth of a shared body over an original")
    ap.add_argument("--param-callees", action="store_true", help="always pass callees as parameters (split-library mode)")
    ap.add_argument("--pairs", action="store_true", help="only rank cross-module duplicate bytes between the given modules")
    ap.add_argument("--batch", type=int, default=0)
    a = ap.parse_args()
    global SRC_NRO, OBJ_NRO
    SRC_NRO, OBJ_NRO = a.source, a.objects
    modules, funcs = [], []
    for name in a.modules:
        mod, fs = load_module(name)
        modules.append(mod)
        funcs += fs
        print(f"{name}: {len(fs)} functions, {sum(f.size for f in fs)} native bytes, {sum(1 for f in fs if f.reason)} skipped", flush=True)
    if a.pairs:
        per = collections.defaultdict(lambda: collections.defaultdict(int))
        for f in funcs:
            if f.key is not None and f.size >= a.min_size:
                per[f.module][f.key] += f.size
        names = sorted(per)
        rows = []
        for i, x in enumerate(names):
            for y in names[i + 1:]:
                common = set(per[x]) & set(per[y])
                rows.append((sum(min(per[x][k], per[y][k]) for k in common), x, y))
        for b, x, y in sorted(rows, reverse=True)[:40]:
            print(f"{b:>10} {x} {y}")
        return
    groups, rejected = build_groups(funcs, a.min_size, a.wrapper_cost, 8, a.body_growth)
    if not 0 <= a.batch < 10000 or len(groups) >= 1000000:
        raise ValueError("Invalid shared group namespace")
    for g in groups:
        g.gid += a.batch * 1000000
    manifest = emit(modules, funcs, groups, a.out, force_param_callees=a.param_callees)
    s = summarize(funcs, groups, rejected)
    print(json.dumps(s, indent=1))
    (a.out / "summary.json").write_text(json.dumps(s, indent=1))


if __name__ == "__main__":
    main()
