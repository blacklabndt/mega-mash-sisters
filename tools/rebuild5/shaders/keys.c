// SPDX-License-Identifier: GPL-3.0-or-later
/* Lists what the 13.0.5 runtime would call each program of a pack made by tools/shader_aot.py.
 *
 * keys <programs.pack>   one line per program:
 *   <index> <vs|ps> <length> <size> <state> <name before SHADER63> <name with SHADER63> <mask> <tables> <hash of its bytes> <pairs>
 * state: ok, invalid (no end and malformed scheduling words), max (no end within MAX_SIZE), short, untranslated.
 * mask: a vertex program's outputs; a pixel program's inputs. The translator is included, not linked, as shipped. */
#define _CRT_SECURE_NO_WARNINGS
#include <setjmp.h>
#include <windows.h>
#include "gpu_shader.c"
#include "gpu_shader_cache.h"

static jmp_buf on_fatal;
_Noreturn void rt_fatal(const char *fmt, ...) { (void)fmt; longjmp(on_fatal, 1); }
static u32 zero(void *user, u32 bank, u32 offset) { (void)user; (void)bank; (void)offset; return 0; }

/* shader_cache_hash without its last step: what a build without SHADER63 calls the program */
static u64 plain_hash(u64 hash, const u8 *p, u32 size, int stage) {
    if (shader_uses_pixels(p, size, stage)) hash = (hash ^ SHADER_SCALE_SALT) * 1099511628211ull;
    if (shader_uses_stacks(p, size)) hash = (hash ^ SHADER_STACK_SALT) * 1099511628211ull;
    return hash;
}

int main(int argc, char **argv) {
    FILE *f = argc == 2 ? fopen(argv[1], "rb") : NULL;
    if (!f) return 2;
    _fseeki64(f, 0, SEEK_END);
    size_t n = (size_t)_ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);
    u8 *pack = malloc(n);
    if (!pack || fread(pack, 1, n, f) != n || memcmp(pack, "SAOT", 4)) return 1;
    u32 total;
    memcpy(&total, pack + 4, 4);
    const u8 *q = pack + 8;
    for (u32 i = 0; i < total; i++) {
        u32 w[3];
        memcpy(w, q, 12);
        const u8 *p = q + 12 + 4ull * w[2];
        q = p + w[1];
        int stage = w[0] ? SHADER_PIXEL : SHADER_VERTEX, invalid = 0;
        const char *state = "ok";
        u32 size = 0;
        volatile u32 mask = 0, tables = 0;
        u64 a = 0, b = 0, h = 0;
        if (w[1] <= 0x50) state = "short";
        else {
            size = shader_scan_size(p, w[1], &invalid);
            if (invalid) state = "invalid";
            else if (size <= 0x50) state = "short";
            else if (size >= 0x40000) state = "max";
            else {
                h = shader_program_hash(p, size);
                a = plain_hash(h, p, size, stage);
                b = shader_cache_hash(h, p, size, stage);
                if (shader_size(p, w[1]) != size) fprintf(stderr, "program %u: two sizes\n", i);
                ShaderInfo info;
                if (setjmp(on_fatal)) state = "untranslated";
                else {
                    free(shader_hlsl_ex(p, size, stage, stage == SHADER_PIXEL ? 0xFFFFFFFFu : 0, &info, zero, NULL));
                    mask = stage == SHADER_VERTEX ? info.outputs : info.inputs;
                    tables = info.ntables;
                }
            }
        }
        printf("%u %s %u %u %s %016llx %016llx %08x %u %016llx ", i, w[0] ? "ps" : "vs", w[1], size, state,
               (unsigned long long)a, (unsigned long long)b, mask, tables, (unsigned long long)h);
        for (u32 k = 0; k < w[2]; k++) {
            u32 v;
            memcpy(&v, p - 4ull * w[2] + 4 * k, 4);
            printf("%s%u", k ? "," : "", v);
        }
        if (!w[2]) printf("-");
        printf("\n");
    }
    return 0;
}
