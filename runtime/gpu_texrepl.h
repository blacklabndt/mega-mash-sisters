/* TEXREPL: 2x replacements for the game's textures, from a texture pack. Part of gpu_d3d11.c (included before
 * get_texture), on the PS5 only; PS5_NO_TEXREPL leaves it out.
 *
 * The key is a hash of a plain 2D texture's size, format and level 0 (as the pack's maker computes it).
 *  - get_texture makes the guest's texture as ever. The level-0 buffer it was made from goes to one worker thread to
 *    be hashed; small ones are hashed in place, and so are those the renderer would repair (the sRGB BC decode).
 *  - A replacement wins over that repair: where the pack has one, and there is room for it, no decode is started. The
 *    texture draws as stored until the replacement is read; if it cannot be had after all, the texture is made again
 *    with its repair (texrepl46_restore). Every other texture is repaired as without a pack.
 *  - The worker hashes buffers and reads pack files. No guest memory, no write watch, no D3D, no renderer lock. It
 *    talks to the draw thread through two single-producer rings, so neither waits.
 *  - Once a frame, in the first get_texture (draw thread, renderer lock held), texrepl46_pump takes the results,
 *    uploads at most 4 MB / 1.5 ms and, when a replacement is whole, swaps the entry's texture and view.
 *  - Any rebuild of an entry drops its replacement first; the new content is looked up again. One rewritten more than
 *    8 times with under 600 frames between is left alone.
 *  - Only Texture.tex / Texture.srv change, never tic, guest or size. Entries hold a reference on the texture they
 *    expect in the cache, so an entry changed by code elsewhere is recognised by its pointer.
 *  - [texrepl] every 300 frames, three lines, and one line for each of the first 40 textures shown.
 * Without a usable pack nothing is replaced and nothing more is said. */
#pragma once
#define TEXREPL46 1
#ifndef PS5_TEXPACK_DIR
#define PS5_TEXPACK_DIR "/data/SSBU-OS5/texpack"   /* (the only place the folder is named) */
#endif
#ifndef TEXREPL46_BUDGET
#define TEXREPL46_BUDGET (1536ull << 20)       /* replacement bytes resident (budget.txt: another number, in bytes) */
#endif
#define TEXREPL46_FRAME_BYTES (4u << 20)       /* uploaded a frame at most (one level can be a little more) */
#define TEXREPL46_FRAME_NS 1500000ull          /* no new piece is started after this long */
#define TEXREPL46_PIECE (1u << 20)
#define TEXREPL46_AHEAD (64ull << 20)          /* read from disk but not uploaded yet, at most */
#define TEXREPL46_HASHING (256ull << 20)       /* level-0 buffers waiting for the worker, at most */
#define TEXREPL46_HERE 16384u                  /* level 0 of up to so many bytes is hashed on the draw thread (some 16 us) */
#define TEXREPL46_HERE_AGAIN 262144u           /* ... or so many if it showed a replacement: no frame without it if it is the same */
#define TEXREPL46_RING 8192
#define TEXREPL46_BLOBS 256

typedef struct Texrepl46Entry { u64 hash, offset; u32 size, width, height; u16 blob, mips; u32 dxgi, check; } Texrepl46Entry;
_Static_assert(sizeof(Texrepl46Entry) == 40, "texture pack entry");
typedef struct Texrepl46Head { char magic[8]; u32 version, entry_size, count, blobs; u64 id; u32 scale, zero[7]; } Texrepl46Head;
_Static_assert(sizeof(Texrepl46Head) == 64, "texture pack header");
typedef struct Texrepl46Blob { char magic[8]; u32 version, number; u64 id, size; u32 zero[8]; } Texrepl46Blob;
_Static_assert(sizeof(Texrepl46Blob) == 64, "texture pack blob header");

/* A replacement on the host (draw thread only), shared by the cache entries with that content. */
enum { TEXREPL46_WANTED = 1, TEXREPL46_READING, TEXREPL46_READ, TEXREPL46_READY };
typedef struct Texrepl46Rep {
    const Texrepl46Entry *e;
    u32 levels, bytes;           /* the levels used, and their size: what the budget counts */
    int state, refs;
    u64 idle;                    /* the frame its last user went */
    ID3D11Texture2D *tex;
    u8 *data;                    /* (the worker's allocation) */
    u32 level, row, at;          /* upload: the next level, block row, byte */
} Texrepl46Rep;

enum { TEXREPL46_HASH, TEXREPL46_LOAD, TEXREPL46_FREE };
typedef struct Texrepl46Job {
    int kind, ok;
    u32 slot;
    u64 gen, h;
    u8 *data;
    size_t n;
    const Texrepl46Entry *e;
    Texrepl46Rep *rep;
} Texrepl46Job;

/* What is known of textures[i] (draw thread only). */
enum { TEXREPL46_NONE, TEXREPL46_ASKED, TEXREPL46_KNOWN, TEXREPL46_OVER, TEXREPL46_WAIT, TEXREPL46_SHOWN };
typedef struct Texrepl46Rec {
    int state;
    int unrepaired;              /* its repair was left out for the replacement */
    u64 gen, h, rewritten;
    u32 width, height, levels, rewrites;
    DXGI_FORMAT dxgi;
    D3D11_SRV_DIMENSION dim;
    ID3D11Texture2D *expect;     /* (a reference) the texture the entry had when last touched here */
    Texrepl46Rep *rep;
} Texrepl46Rec;
static Texrepl46Rec texrepl46_recs[sizeof textures / sizeof *textures];
static Texrepl46Rep *texrepl46_reps[sizeof textures / sizeof *textures];
static u32 texrepl46_nreps;

/* Rings: the producer writes the slot, then its count (release); the consumer reads the count (acquire). */
typedef struct Texrepl46Ring { Texrepl46Job *job[TEXREPL46_RING]; u32 put, got; } Texrepl46Ring;
static Texrepl46Ring texrepl46_in, texrepl46_out;
static int texrepl46_push(Texrepl46Ring *r, Texrepl46Job *j) {
    u32 put = r->put;
    if (put - __atomic_load_n(&r->got, __ATOMIC_ACQUIRE) >= TEXREPL46_RING) return 0;
    r->job[put % TEXREPL46_RING] = j;
    __atomic_store_n(&r->put, put + 1, __ATOMIC_RELEASE);
    return 1;
}
static Texrepl46Job *texrepl46_pop(Texrepl46Ring *r) {
    u32 got = r->got;
    if (got == __atomic_load_n(&r->put, __ATOMIC_ACQUIRE)) return NULL;
    Texrepl46Job *j = r->job[got % TEXREPL46_RING];
    __atomic_store_n(&r->got, got + 1, __ATOMIC_RELEASE);
    return j;
}

/* Written by the worker before texrepl46_ready is set, read only after it: 0 not yet, 1 a pack, 2 none.
 * (texrepl46_dead: allocated by the worker, then the draw thread's.) */
static int texrepl46_ready;
static Texrepl46Entry *texrepl46_entries;
static u8 *texrepl46_dead;         /* per entry: it could not be read or made, and is not asked for again */
static u32 texrepl46_count, texrepl46_blobs, texrepl46_ndeny;
static u64 texrepl46_id, *texrepl46_deny, texrepl46_budget = TEXREPL46_BUDGET;
static u8 texrepl46_sizes[8192];   /* a bit per (size, format) seen in the pack: most others are never hashed */

static u64 texrepl46_hits, texrepl46_misses, texrepl46_swapped, texrepl46_reverted, texrepl46_denied, texrepl46_over, texrepl46_evicted,
    texrepl46_failed, texrepl46_dynamic, texrepl46_resident, texrepl46_ahead, texrepl46_hashing, texrepl46_inline_bytes, texrepl46_async_bytes,
    texrepl46_worst_swap, texrepl46_worst_pump, texrepl46_worst_hash, texrepl46_worst_upload, texrepl46_loaded, texrepl46_uploaded,
    texrepl46_sent_bytes;
/* The textures the renderer would repair: hashed here before that is decided (what it costs), repairs left out, put back. */
static u64 texrepl46_rep_hashed, texrepl46_rep_bytes, texrepl46_rep_ns, texrepl46_rep_worst, texrepl46_rep_frame, texrepl46_rep_frame_ns,
    texrepl46_rep_frame_worst, texrepl46_rep_skipped, texrepl46_rep_restored;
static u32 texrepl46_jobs;          /* in either ring or with the worker, but for FREE */

/* Failures by reason; one line for each, three times at most. (Each kind is used by one thread only.) */
static const char *const texrepl46_why[7] = {"memory", "read", "checksum", "view", "size", "create", "blob"};
static u32 texrepl46_bad[7];
static void texrepl46_warn(int kind, const char *what, u64 h) {
    if (__atomic_fetch_add(&texrepl46_bad[kind], 1, __ATOMIC_RELAXED) < 3)
        fprintf(stderr, "[texrepl] failed: %s (%016llx): the game's texture stays\n", what, (unsigned long long)h);
}

/* (The pack's keys are made with exactly these: FNV-1a over the size, the format, the layers, then level 0.) */
static u64 texrepl46_fnv(u64 h, const void *data, size_t n) {
    const u8 *p = data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
static u64 texrepl46_fnv32(u64 h, u32 v) {
    u8 b[4] = {(u8)v, (u8)(v >> 8), (u8)(v >> 16), (u8)(v >> 24)};
    return texrepl46_fnv(h, b, 4);
}
static u64 texrepl46_begin_hash(u32 width, u32 height, u32 dxgi, u32 layers) {
    return texrepl46_fnv32(texrepl46_fnv32(texrepl46_fnv32(texrepl46_fnv32(14695981039346656037ull, width), height), dxgi), layers);
}

/* Bytes and texels of a block; 0: a format packs do not hold. */
static u32 texrepl46_unit(DXGI_FORMAT f, u32 *texels) {
    *texels = 4;
    switch (f) {
    case DXGI_FORMAT_BC1_UNORM: case DXGI_FORMAT_BC1_UNORM_SRGB: case DXGI_FORMAT_BC4_UNORM: case DXGI_FORMAT_BC4_SNORM: return 8;
    case DXGI_FORMAT_BC2_UNORM: case DXGI_FORMAT_BC2_UNORM_SRGB: case DXGI_FORMAT_BC3_UNORM: case DXGI_FORMAT_BC3_UNORM_SRGB:
    case DXGI_FORMAT_BC5_UNORM: case DXGI_FORMAT_BC5_SNORM: case DXGI_FORMAT_BC7_UNORM: case DXGI_FORMAT_BC7_UNORM_SRGB: return 16;
    case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: *texels = 1; return 4;
    default: return 0;
    }
}
static u32 texrepl46_dim(u32 v, u32 level) { return v >> level ? v >> level : 1; }
static u64 texrepl46_bytes(u32 w, u32 h, DXGI_FORMAT f, u32 levels) {
    u32 t, unit = texrepl46_unit(f, &t);
    u64 n = 0;
    for (u32 l = 0; l < levels; l++) n += (u64)((texrepl46_dim(w, l) + t - 1) / t) * ((texrepl46_dim(h, l) + t - 1) / t) * unit;
    return n;
}
static u32 texrepl46_size_bit(u32 w, u32 h, u32 dxgi) { return ((w * 0x9E3779B1u ^ h * 0x85EBCA77u ^ dxgi * 0xC2B2AE3Du) >> 7) & 65535; }

/* ---- the worker: pack files and buffers it is handed, nothing else ---- */
static int texrepl46_order(const void *a, const void *b) {
    u64 x = *(const u64 *)a, y = *(const u64 *)b;
    return x < y ? -1 : x > y;
}

static int texrepl46_open_pack(void) {
    FILE *f = fopen(PS5_TEXPACK_DIR "/index.bin", "rb");
    if (!f) { fprintf(stderr, "[texrepl] no pack (" PS5_TEXPACK_DIR "/index.bin): nothing is replaced\n"); return 0; }
    Texrepl46Head head;
    const char *bad = NULL;
    if (fread(&head, sizeof head, 1, f) != 1) bad = "short header";
    else if (memcmp(head.magic, "TXRPL46", 8)) bad = "not a texture pack";
    else if (head.version != 1 || head.entry_size != sizeof(Texrepl46Entry) || head.scale != 2) bad = "a version this build does not know";
    else if (!head.count || head.count > 1000000 || !head.blobs || head.blobs > TEXREPL46_BLOBS) bad = "bad counts";
    else if (!(texrepl46_entries = malloc((size_t)head.count * sizeof *texrepl46_entries)) || !(texrepl46_dead = calloc(head.count, 1))) bad = "no memory";
    else if (fread(texrepl46_entries, sizeof *texrepl46_entries, head.count, f) != head.count) bad = "short index";
    else if (texrepl46_fnv(14695981039346656037ull, texrepl46_entries, (size_t)head.count * sizeof *texrepl46_entries) != head.id) bad = "damaged index";
    fclose(f);
    for (u32 i = 0; !bad && i < head.count; i++) {
        const Texrepl46Entry *e = &texrepl46_entries[i];
        if (i && e[-1].hash >= e->hash) bad = "index not sorted";
        else if (e->blob >= head.blobs) bad = "bad blob number";
        u32 bit = texrepl46_size_bit(e->width / 2, e->height / 2, e->dxgi);
        texrepl46_sizes[bit >> 3] |= (u8)(1u << (bit & 7));
    }
    if (bad) {
        fprintf(stderr, "[texrepl] pack refused: %s; nothing is replaced\n", bad);
        free(texrepl46_entries);
        free(texrepl46_dead);
        texrepl46_entries = NULL;
        texrepl46_dead = NULL;
        return 0;
    }
    texrepl46_count = head.count;
    texrepl46_blobs = head.blobs;
    texrepl46_id = head.id;
    char line[256];
    if ((f = fopen(PS5_TEXPACK_DIR "/deny.txt", "r"))) {
        u32 cap = 0;
        while (fgets(line, sizeof line, f)) {
            char *end;
            u64 h = strtoull(line, &end, 16);
            if (end == line || !h) continue;   /* (comments, empty lines) */
            if (texrepl46_ndeny == cap) {
                u64 *more = realloc(texrepl46_deny, (cap = cap * 2 + 64) * sizeof *more);
                if (!more) break;
                texrepl46_deny = more;
            }
            texrepl46_deny[texrepl46_ndeny++] = h;
        }
        fclose(f);
        if (texrepl46_ndeny) qsort(texrepl46_deny, texrepl46_ndeny, sizeof *texrepl46_deny, texrepl46_order);
    }
    if ((f = fopen(PS5_TEXPACK_DIR "/budget.txt", "r"))) {
        char *end;
        if (fgets(line, sizeof line, f)) {
            u64 n = strtoull(line, &end, 10);
            if (end != line) texrepl46_budget = n;
        }
        fclose(f);
    }
    fprintf(stderr, "[texrepl] pack: %u textures in %u blobs, %u denied, budget %llu bytes\n", texrepl46_count, texrepl46_blobs,
            texrepl46_ndeny, (unsigned long long)texrepl46_budget);
    return 1;
}

static FILE *texrepl46_blob(u32 k) {
    static FILE *files[TEXREPL46_BLOBS];
    static u8 bad[TEXREPL46_BLOBS];
    if (files[k] || bad[k]) return files[k];
    char path[160];
    snprintf(path, sizeof path, PS5_TEXPACK_DIR "/blob%03u.bin", k);
    Texrepl46Blob head;
    FILE *f = fopen(path, "rb");
    if (f) setvbuf(f, NULL, _IONBF, 0);   /* (large reads: straight into the texture's own memory) */
    if (!f || fread(&head, sizeof head, 1, f) != 1 || memcmp(head.magic, "TXRPB46", 8) || head.version != 1 || head.number != k ||
        head.id != texrepl46_id) {
        fprintf(stderr, "[texrepl] %s is missing or of another pack: its textures are not replaced\n", path);
        if (f) fclose(f);
        bad[k] = 1;
        return NULL;
    }
    return files[k] = f;
}

static u32 texrepl46_crc(const u8 *p, size_t n) {   /* (zlib's crc32; the worker only) */
    static u32 table[256];
    if (!table[1])
        for (u32 i = 0; i < 256; i++) {
            u32 c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ c >> 1 : c >> 1;
            table[i] = c;
        }
    u32 c = ~0u;
    for (size_t i = 0; i < n; i++) c = table[(c ^ p[i]) & 255] ^ c >> 8;
    return ~c;
}

static void texrepl46_load(Texrepl46Job *j) {
    const Texrepl46Entry *e = j->e;
    FILE *f = texrepl46_blob(e->blob);
    j->ok = 0;
    if (!f) { texrepl46_warn(6, "its blob is missing or of another pack", e->hash); return; }
    if (!(j->data = malloc(e->size))) { texrepl46_warn(0, "no memory to read a replacement", e->hash); return; }
    /* the whole entry in one read: its checksum covers all levels */
    if (fseek(f, (long)e->offset, SEEK_SET) || fread(j->data, 1, e->size, f) != e->size) texrepl46_warn(1, "short read", e->hash);
    else if (texrepl46_crc(j->data, e->size) != e->check) texrepl46_warn(2, "damaged data", e->hash);
    else j->ok = 1;
    if (!j->ok) { free(j->data); j->data = NULL; }
}

static DWORD WINAPI texrepl46_worker(LPVOID unused) {
    (void)unused;
    SetThreadDescription(GetCurrentThread(), L"texrepl");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    __atomic_store_n(&texrepl46_ready, texrepl46_open_pack() ? 1 : 2, __ATOMIC_RELEASE);
    for (;;) {
        Texrepl46Job *j = texrepl46_pop(&texrepl46_in);
        if (!j) { Sleep(4); continue; }
        if (j->kind == TEXREPL46_FREE) { free(j->data); free(j); continue; }
        if (j->kind == TEXREPL46_HASH) { j->h = texrepl46_fnv(j->h, j->data, j->n); free(j->data); j->data = NULL; }
        else texrepl46_load(j);
        while (!texrepl46_push(&texrepl46_out, j)) Sleep(1);   /* (never full: texrepl46_jobs is below its size) */
        SwitchToThread();
    }
    return 0;
}

/* ---- the draw thread, under the renderer's lock ---- */
static int texrepl46_send(Texrepl46Job *j) {
    if (texrepl46_jobs >= TEXREPL46_RING / 2 || !texrepl46_push(&texrepl46_in, j)) return 0;
    texrepl46_jobs++;
    return 1;
}

/* The worker frees what it allocated (a free of megabytes can unmap memory). */
static void texrepl46_give_back(u8 *data) {
    if (!data) return;
    Texrepl46Job *j = calloc(1, sizeof *j);
    if (j) { j->kind = TEXREPL46_FREE; j->data = data; if (texrepl46_push(&texrepl46_in, j)) return; }
    free(j);
    free(data);
}

static void texrepl46_rep_free(u32 k) {
    Texrepl46Rep *r = texrepl46_reps[k];
    texrepl46_resident -= r->bytes;
    if (r->state == TEXREPL46_READ) texrepl46_ahead -= r->e->size;
    texrepl46_give_back(r->data);
    if (r->tex) bury(r->tex);
    free(r);
    texrepl46_reps[k] = texrepl46_reps[--texrepl46_nreps];
}

/* The entry's replacement is forgotten here (its cache entry is not touched). */
static void texrepl46_forget(Texrepl46Rec *c) {
    if (c->rep && --c->rep->refs == 0) c->rep->idle = gfx_stat_presented;
    if (c->expect) bury(c->expect);
    c->rep = NULL;
    c->expect = NULL;
    c->state = TEXREPL46_NONE;
    c->unrepaired = 0;
    c->gen++;
}

static int texrepl46_same(u32 i) {
    return textures[i].srv && textures[i].tex == texrepl46_recs[i].expect;
}

/* No replacement after all for an entry made without its repair: its next use makes it again. */
static void texrepl46_restore(u32 i) {
    if (texrepl46_recs[i].unrepaired && texrepl46_same(i)) {
        textures[i].stale = 1;
        textures[i].sample_hash = ~textures[i].sample_hash;   /* (memory that is not watched goes by this one) */
        texrepl46_rep_restored++;
    }
    texrepl46_recs[i].unrepaired = 0;
}

/* The renderer swapped the entry's texture for its repaired copy (apply_ready_decode): still the same content. */
static void texrepl46_moved(Texture *t, ID3D11Texture2D *was) {
    Texrepl46Rec *c = &texrepl46_recs[t - textures];
    if (c->state == TEXREPL46_NONE || c->expect != was || t->tex == was) return;
    bury(c->expect);
    c->expect = t->tex;
    ID3D11Texture2D_AddRef(t->tex);
}

static void texrepl46_show(u32 i) {
    Texrepl46Rec *c = &texrepl46_recs[i];
    Texture *t = &textures[i];
    if (!texrepl46_same(i)) { texrepl46_forget(c); return; }
    u64 t0 = rt_clock_ns();
    D3D11_SHADER_RESOURCE_VIEW_DESC sd;
    memset(&sd, 0, sizeof sd);
    sd.Format = c->dxgi;
    sd.ViewDimension = c->dim;
    if (c->dim == D3D11_SRV_DIMENSION_TEXTURE2DARRAY) { sd.Texture2DArray.MipLevels = c->rep->levels; sd.Texture2DArray.ArraySize = 1; }
    else sd.Texture2D.MipLevels = c->rep->levels;
    ID3D11ShaderResourceView *srv = NULL;
    if (FAILED(ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)c->rep->tex, &sd, &srv))) {
        texrepl46_warn(3, "no view of a replacement", c->h);
        texrepl46_failed++;
        texrepl46_dead[c->rep->e - texrepl46_entries] = 1;
        texrepl46_restore(i);
        texrepl46_forget(c);
        return;
    }
    decode_cancel(&t->dec);   /* (a repair begun before the pack was known, or before there was room) */
    bury(t->srv);   /* (may be bound, or already collected for this draw) */
    bury(t->tex);
    bury(c->expect);
    t->srv = srv;
    t->tex = c->expect = c->rep->tex;
    ID3D11Texture2D_AddRef(t->tex);   /* the entry's, released where it always was */
    ID3D11Texture2D_AddRef(t->tex);   /* expect's */
    c->state = TEXREPL46_SHOWN;
    if (texrepl46_swapped++ < 40)   /* (which ones: the pack's contents list has their names) */
        fprintf(stderr, "[texrepl] shown %016llx %ux%u -> %ux%u, %u levels, frame %llu\n", (unsigned long long)c->h, c->width, c->height,
                c->rep->e->width, c->rep->e->height, c->rep->levels, (unsigned long long)gfx_stat_presented);
    u64 ns = rt_clock_ns() - t0;
    if (ns > texrepl46_worst_swap) texrepl46_worst_swap = ns;
}

/* Cache entries showing a replacement that nothing has drawn for 600 frames are given up whole, as the
 * least recently used are: the next draw with one makes it again. */
static u64 texrepl46_ticks[10];   /* the cache's clock, every 60 frames */
static u32 texrepl46_nticks;
static int texrepl46_full(u64 bytes) {
    return texrepl46_resident + bytes > texrepl46_budget || texrepl46_nreps == sizeof texrepl46_reps / sizeof *texrepl46_reps;
}
static int texrepl46_room(u64 bytes) {
    for (int pass = 0; pass < 2; pass++) {
        for (u32 k = 0; k < texrepl46_nreps && texrepl46_full(bytes);)
            if (!texrepl46_reps[k]->refs && texrepl46_reps[k]->state != TEXREPL46_READING) texrepl46_rep_free(k);
            else k++;
        if (!texrepl46_full(bytes)) return 1;
        if (pass || texrepl46_nticks < 10) return 0;
        u64 old = texrepl46_ticks[texrepl46_nticks % 10], freed = 0;
        for (u32 i = 0; i < ntextures && texrepl46_resident + bytes > texrepl46_budget + freed; i++) {
            Texrepl46Rec *c = &texrepl46_recs[i];
            Texture *t = &textures[i];
            if (c->state != TEXREPL46_SHOWN || !texrepl46_same(i) || t->used >= old) continue;
            if (c->rep->refs == 1) freed += c->rep->bytes;
            bury(t->srv);
            bury(t->tex);
            t->srv = NULL;
            t->tex = NULL;
            texrepl46_forget(c);
            texrepl46_evicted++;
        }
    }
    return 0;
}

/* The pack's entry for a fingerprint; NULL: none, or one that could not be had before. */
static const Texrepl46Entry *texrepl46_entry(u64 h) {
    u32 lo = 0, hi = texrepl46_count;
    while (lo < hi) { u32 m = (lo + hi) / 2; if (texrepl46_entries[m].hash < h) lo = m + 1; else hi = m; }
    return lo < texrepl46_count && texrepl46_entries[lo].hash == h && !texrepl46_dead[lo] ? &texrepl46_entries[lo] : NULL;
}
static int texrepl46_is_denied(u64 h) {
    u32 lo = 0, hi = texrepl46_ndeny;
    while (lo < hi) { u32 m = (lo + hi) / 2; if (texrepl46_deny[m] < h) lo = m + 1; else hi = m; }
    return lo < texrepl46_ndeny && texrepl46_deny[lo] == h;
}
static int texrepl46_fits(const Texrepl46Entry *e, u32 width, u32 height, DXGI_FORMAT dxgi) {
    return e->width == width * 2 && e->height == height * 2 && e->dxgi == (u32)dxgi && e->mips && e->mips <= 15 &&
           e->size == texrepl46_bytes(e->width, e->height, dxgi, e->mips);
}
/* The pack has every level; the game's may stop early (a sampler then stays at its last one): the same
 * smallest image is kept, one level further down. */
static u32 texrepl46_levels(const Texrepl46Entry *e, u32 levels) { return levels + 1 < e->mips ? levels + 1 : e->mips; }
static Texrepl46Rep *texrepl46_rep_of(const Texrepl46Entry *e, u32 levels) {
    for (u32 k = 0; k < texrepl46_nreps; k++)
        if (texrepl46_reps[k]->e == e && texrepl46_reps[k]->levels == levels) return texrepl46_reps[k];
    return NULL;
}

/* The fingerprint is known, and so is the pack: is there a replacement, and room for it? */
static void texrepl46_look(u32 i, int again) {
    Texrepl46Rec *c = &texrepl46_recs[i];
    u64 h = c->h;
    if (texrepl46_is_denied(h)) { texrepl46_denied++; texrepl46_forget(c); return; }
    const Texrepl46Entry *e = texrepl46_entry(h);
    if (!e) { texrepl46_misses++; texrepl46_forget(c); return; }
    if (!texrepl46_fits(e, c->width, c->height, c->dxgi)) {
        texrepl46_warn(4, "a replacement of the wrong size or format", h);
        texrepl46_failed++;
        texrepl46_forget(c);
        return;
    }
    if (!again) texrepl46_hits++;
    u32 levels = texrepl46_levels(e, c->levels);
    Texrepl46Rep *r = texrepl46_rep_of(e, levels);
    if (!r) {
        u32 bytes = (u32)texrepl46_bytes(e->width, e->height, c->dxgi, levels);
        if (!texrepl46_room(bytes) || !(r = calloc(1, sizeof *r))) {
            if (!again) texrepl46_over++;
            c->state = TEXREPL46_OVER;   /* (asked again now and then) */
            return;
        }
        r->e = e;
        r->levels = levels;
        r->bytes = bytes;
        r->state = TEXREPL46_WANTED;
        texrepl46_resident += bytes;
        texrepl46_reps[texrepl46_nreps++] = r;
    }
    r->refs++;
    c->rep = r;
    c->state = TEXREPL46_WAIT;
    if (r->state == TEXREPL46_READY) texrepl46_show(i);
}

/* A replacement that cannot be had: its users keep the game's texture, repaired where it needs that. */
static void texrepl46_give_up(Texrepl46Rep *r) {
    texrepl46_failed++;
    texrepl46_dead[r->e - texrepl46_entries] = 1;
    for (u32 i = 0; i < ntextures; i++)
        if (texrepl46_recs[i].rep == r) { texrepl46_restore(i); texrepl46_forget(&texrepl46_recs[i]); }
    for (u32 k = 0; k < texrepl46_nreps; k++) if (texrepl46_reps[k] == r) { texrepl46_rep_free(k); return; }
}

/* A piece of r's data to the GPU: whole block rows of a level, or whole levels. Its bytes; 0: it failed. */
static u32 texrepl46_upload(Texrepl46Rep *r) {
    const Texrepl46Entry *e = r->e;
    u32 texels, unit = texrepl46_unit((DXGI_FORMAT)e->dxgi, &texels);
    if (!r->tex) {
        D3D11_TEXTURE2D_DESC td = {e->width, e->height, r->levels, 1, (DXGI_FORMAT)e->dxgi, {1, 0}, D3D11_USAGE_DEFAULT,
                                   D3D11_BIND_SHADER_RESOURCE, 0, 0};
        if (FAILED(ID3D11Device_CreateTexture2D(dev, &td, NULL, &r->tex))) { r->tex = NULL; return 0; }
    }
    u32 w = texrepl46_dim(e->width, r->level), h = texrepl46_dim(e->height, r->level);
    u32 pitch = (w + texels - 1) / texels * unit, rows = (h + texels - 1) / texels, n = rows - r->row;
    if ((u64)pitch * rows > TEXREPL46_PIECE && !(w % texels) && !(h % texels)) {   /* (a box has to be on whole blocks) */
        u32 most = TEXREPL46_PIECE / pitch ? TEXREPL46_PIECE / pitch : 1;
        if (n > most) n = most;
        D3D11_BOX box = {0, r->row * texels, 0, w, (r->row + n) * texels, 1};
        ID3D11DeviceContext_UpdateSubresource(ctx, (ID3D11Resource *)r->tex, r->level, &box, r->data + r->at, pitch, 0);
    } else ID3D11DeviceContext_UpdateSubresource(ctx, (ID3D11Resource *)r->tex, r->level, NULL, r->data + r->at, pitch, 0);
    r->at += n * pitch;
    r->row += n;
    if (r->row == rows) { r->row = 0; r->level++; }
    return n * pitch;
}

static void texrepl46_pump(void) {
    static u64 frame;   /* + 1 */
    static int started, known;
    if (frame == gfx_stat_presented + 1) return;
    frame = gfx_stat_presented + 1;
    u64 t0 = rt_clock_ns();
    if (!started) {
        started = 1;
        HANDLE t = CreateThread(NULL, 1u << 20, texrepl46_worker, NULL, 0, NULL);
        if (t) CloseHandle(t);
        else { __atomic_store_n(&texrepl46_ready, 2, __ATOMIC_RELEASE); fprintf(stderr, "[texrepl] no thread: nothing is replaced\n"); }
    }
    int ready = __atomic_load_n(&texrepl46_ready, __ATOMIC_ACQUIRE);
    if (ready && !known) {
        known = 1;
        for (u32 i = 0; i < ntextures; i++)
            if (texrepl46_recs[i].state == TEXREPL46_KNOWN) {
                if (ready == 1 && texrepl46_same(i)) texrepl46_look(i, 0); else texrepl46_forget(&texrepl46_recs[i]);
            }
    }
    Texrepl46Job *j;
    for (u32 n = 0; n < 32 && (j = texrepl46_pop(&texrepl46_out)); n++) {
        texrepl46_jobs--;
        if (j->kind == TEXREPL46_HASH) {
            texrepl46_hashing -= j->n;
            free(j->data);
            Texrepl46Rec *c = &texrepl46_recs[j->slot];
            if (c->state == TEXREPL46_ASKED && c->gen == j->gen) {   /* (else rebuilt since: that content is asked about by itself) */
                if (ready == 2 || !texrepl46_same(j->slot)) texrepl46_forget(c);
                else {
                    c->h = j->h ? j->h : 1;
                    c->state = TEXREPL46_KNOWN;
                    if (ready) texrepl46_look(j->slot, 0);   /* (0: at the transition above) */
                }
            }
        } else {
            Texrepl46Rep *r = j->rep;
            r->data = j->data;
            r->state = TEXREPL46_READ;   /* (READING ones are never freed) */
            if (j->ok) texrepl46_loaded++; else texrepl46_give_up(r);
        }
        free(j);
    }
    if (frame % 60 == 0) {
        texrepl46_ticks[texrepl46_nticks++ % 10] = tick;
        for (u32 k = 0; k < texrepl46_nreps;)
            if (!texrepl46_reps[k]->refs && texrepl46_reps[k]->state != TEXREPL46_READING && gfx_stat_presented - texrepl46_reps[k]->idle >= 300)
                texrepl46_rep_free(k);
            else k++;
        for (u32 i = 0; i < ntextures; i++) {
            Texrepl46Rec *c = &texrepl46_recs[i];
            if (c->state == TEXREPL46_NONE) continue;
            if (!texrepl46_same(i)) texrepl46_forget(c);
        }
        static u32 from;
        for (u32 n = 0; n < ntextures; n++) {
            u32 i = (from + n) % ntextures;
            if (texrepl46_recs[i].state != TEXREPL46_OVER || (texrepl46_nticks >= 10 && textures[i].used < texrepl46_ticks[texrepl46_nticks % 10])) continue;
            texrepl46_look(i, 1);
            if (texrepl46_recs[i].state == TEXREPL46_OVER) { from = i + 1; break; }
        }
    }
    u32 sent = 0;
    u64 t1 = 0;
    for (u32 k = 0; k < texrepl46_nreps; k++) {
        Texrepl46Rep *r = texrepl46_reps[k];
        if (r->state == TEXREPL46_WANTED && r->refs && (!texrepl46_ahead || texrepl46_ahead + r->e->size <= TEXREPL46_AHEAD)) {
            if (!(j = calloc(1, sizeof *j))) break;
            j->kind = TEXREPL46_LOAD;
            j->rep = r;
            j->e = r->e;
            if (!texrepl46_send(j)) { free(j); break; }
            r->state = TEXREPL46_READING;
            texrepl46_ahead += r->e->size;
        }
    }
    for (u32 k = 0; k < texrepl46_nreps && sent < TEXREPL46_FRAME_BYTES && rt_clock_ns() - t0 < TEXREPL46_FRAME_NS;) {
        Texrepl46Rep *r = texrepl46_reps[k];
        if (r->state != TEXREPL46_READ) { k++; continue; }
        if (!r->refs) { texrepl46_rep_free(k); continue; }
        if (!t1) t1 = rt_clock_ns();
        u32 n = texrepl46_upload(r);
        if (!n) { texrepl46_warn(5, "no host texture for a replacement", r->e->hash); texrepl46_give_up(r); continue; }
        sent += n;
        if (r->level < r->levels) continue;
        texrepl46_ahead -= r->e->size;
        texrepl46_give_back(r->data);
        r->data = NULL;
        r->state = TEXREPL46_READY;
        texrepl46_uploaded++;
        for (u32 i = 0; i < ntextures; i++) if (texrepl46_recs[i].rep == r) texrepl46_show(i);
        k++;
    }
    texrepl46_sent_bytes += sent;
    u64 now = rt_clock_ns(), ns = now - t0;
    if (ns > texrepl46_worst_pump) texrepl46_worst_pump = ns;
    if (t1 && now - t1 > texrepl46_worst_upload) texrepl46_worst_upload = now - t1;
}

/* get_texture is about to (re)build entry t: `again` when its own content changed. */
static int texrepl46_mode;   /* the texture being made: 0 not looked at, 1 hashed here, 2 by the worker */
static int texrepl46_repairs;   /* the renderer would repair it */
static int texrepl46_skipped;   /* ... and does not, for its replacement */
static int texrepl46_was_shown;   /* the entry showed a replacement until now */
static u64 texrepl46_h;
static size_t texrepl46_n;
static u8 *texrepl46_kept;   /* its level 0, not freed by get_texture */
static void texrepl46_drop(Texture *t, int again) {
    Texrepl46Rec *c = &texrepl46_recs[t - textures];
    texrepl46_mode = texrepl46_repairs = texrepl46_skipped = 0;
    if (c->state == TEXREPL46_SHOWN && texrepl46_same((u32)(t - textures))) { if (again) texrepl46_reverted++; else texrepl46_evicted++; }
    texrepl46_was_shown = c->state == TEXREPL46_SHOWN;
    texrepl46_forget(c);
    if (!again || gfx_stat_presented - c->rewritten > 600) c->rewrites = 0;
    if (again) { c->rewrites++; c->rewritten = gfx_stat_presented; }
}

static void texrepl46_begin(const TextureDesc *d, u32 layers, Texture *t, int repairs) {
    Texrepl46Rec *c = &texrepl46_recs[t - textures];
    int ready = __atomic_load_n(&texrepl46_ready, __ATOMIC_ACQUIRE);
    free(texrepl46_kept);   /* (a texture that could not be made) */
    texrepl46_kept = NULL;
    u32 texels, unit = texrepl46_unit(d->dxgi, &texels);
    if (ready == 2 || d->astc || layers != 1 || (d->type != TIC_2D && d->type != TIC_2D_NO_MIPMAP) || unit != d->bytes || texels != d->bw ||
        texels != d->bh || !d->width || !d->height || d->width > 8192 || d->height > 8192) return;
    if (ready == 1) {
        u32 bit = texrepl46_size_bit(d->width, d->height, (u32)d->dxgi);
        if (!(texrepl46_sizes[bit >> 3] >> (bit & 7) & 1)) return;
    }
    if (c->rewrites > 8) { texrepl46_dynamic++; return; }
    u64 n = texrepl46_bytes(d->width, d->height, d->dxgi, 1);
    /* (a size not of whole blocks is spread to a wider pitch in place: hashed before that; one to be repaired: before
     * the decode is given the buffer, or is not needed) */
    texrepl46_mode = repairs || n <= TEXREPL46_HERE || d->width % texels || d->height % texels || (texrepl46_was_shown && n <= TEXREPL46_HERE_AGAIN) ||
                     texrepl46_hashing + n > TEXREPL46_HASHING || texrepl46_jobs >= TEXREPL46_RING / 2 ? 1 : 2;
    texrepl46_repairs = repairs;
    texrepl46_h = texrepl46_begin_hash(d->width, d->height, (u32)d->dxgi, layers);
}

static void texrepl46_level0(const u8 *data, size_t n) {
    texrepl46_n = n;
    if (texrepl46_mode != 1) return;
    u64 t0 = rt_clock_ns();
    texrepl46_h = texrepl46_fnv(texrepl46_h, data, n);
    texrepl46_inline_bytes += n;
    u64 ns = rt_clock_ns() - t0;
    if (ns > texrepl46_worst_hash) texrepl46_worst_hash = ns;
    if (!texrepl46_repairs) return;
    texrepl46_rep_hashed++;
    texrepl46_rep_bytes += n;
    texrepl46_rep_ns += ns;
    if (ns > texrepl46_rep_worst) texrepl46_rep_worst = ns;
    if (texrepl46_rep_frame != gfx_stat_presented) { texrepl46_rep_frame = gfx_stat_presented; texrepl46_rep_frame_ns = 0; }
    texrepl46_rep_frame_ns += ns;
    if (texrepl46_rep_frame_ns > texrepl46_rep_frame_worst) texrepl46_rep_frame_worst = texrepl46_rep_frame_ns;
}

/* Does the texture being made, which the renderer would repair, get a replacement (1: leave the repair out)? */
static int texrepl46_instead(const TextureDesc *d, u32 levels, u32 shader_type) {
    if (texrepl46_mode != 1 || !texrepl46_repairs || __atomic_load_n(&texrepl46_ready, __ATOMIC_ACQUIRE) != 1) return 0;
    if (shader_type == TEX_CUBE || shader_type == TEX_ARRAY_CUBE) return 0;
    u64 h = texrepl46_h ? texrepl46_h : 1;
    const Texrepl46Entry *e = texrepl46_is_denied(h) ? NULL : texrepl46_entry(h);
    if (!e || !texrepl46_fits(e, d->width, d->height, d->dxgi)) return 0;
    levels = texrepl46_levels(e, levels);
    if (!texrepl46_rep_of(e, levels) && !texrepl46_room(texrepl46_bytes(e->width, e->height, d->dxgi, levels))) return 0;
    texrepl46_skipped = 1;
    texrepl46_rep_skipped++;
    return 1;
}

static void texrepl46_created(Texture *t, const TextureDesc *d, u32 levels, D3D11_SRV_DIMENSION dim) {
    u32 i = (u32)(t - textures);
    Texrepl46Rec *c = &texrepl46_recs[i];
    if (!texrepl46_mode || (dim != D3D11_SRV_DIMENSION_TEXTURE2D && dim != D3D11_SRV_DIMENSION_TEXTURE2DARRAY)) return;
    c->width = d->width;
    c->height = d->height;
    c->levels = levels;
    c->dxgi = d->dxgi;
    c->dim = dim;
    c->unrepaired = texrepl46_skipped;
    c->expect = t->tex;
    ID3D11Texture2D_AddRef(t->tex);
    if (texrepl46_mode == 1) {
        c->h = texrepl46_h ? texrepl46_h : 1;
        c->state = TEXREPL46_KNOWN;
        if (__atomic_load_n(&texrepl46_ready, __ATOMIC_ACQUIRE) == 1) texrepl46_look(i, 0);   /* (0: when the pack is known) */
        if (c->state == TEXREPL46_OVER) texrepl46_restore(i);   /* (memory ran out since texrepl46_instead) */
        return;
    }
    Texrepl46Job *j = calloc(1, sizeof *j);
    c->state = TEXREPL46_ASKED;
    if (j) {
        j->kind = TEXREPL46_HASH;
        j->slot = i;
        j->gen = c->gen;
        j->h = texrepl46_h;
        j->data = texrepl46_kept;
        j->n = texrepl46_n;
    }
    if (!j || !texrepl46_kept || !texrepl46_send(j)) { free(j); texrepl46_forget(c); return; }
    texrepl46_kept = NULL;
    texrepl46_hashing += texrepl46_n;
    texrepl46_async_bytes += texrepl46_n;
}

/* Host texels per game texel, as for render targets: the programs scale texel numbers and offsets by it. */
static float texrepl46_scale(const Texture *t) {
    u32 i = (u32)(t - textures);
    return texrepl46_recs[i].state == TEXREPL46_SHOWN && texrepl46_same(i) ? 2.0f : 1.0f;
}

/* Every 300 frames. Counts are totals since the start, the worst times those of the 300 frames. */
static void texrepl46_report(void) {
    #define N46(x) (unsigned long long)(texrepl46_##x)
    if (__atomic_load_n(&texrepl46_ready, __ATOMIC_ACQUIRE) == 2) return;   /* (said once why) */
    u32 waiting = 0, reading = 0, ready = 0, n = 0;
    for (u32 k = 0; k < texrepl46_nreps; k++) {
        int state = texrepl46_reps[k]->state;
        waiting += state == TEXREPL46_WANTED;
        reading += state == TEXREPL46_READING || state == TEXREPL46_READ;
        ready += state == TEXREPL46_READY;
    }
    char why[160] = "";
    for (u32 k = 0; k < 7; k++) {
        u32 c = __atomic_load_n(&texrepl46_bad[k], __ATOMIC_RELAXED);
        if (c && n < sizeof why) n += (u32)snprintf(why + n, sizeof why - n, " %s=%u", texrepl46_why[k], c);
    }
    fprintf(stderr, "[texrepl] frame=%llu pack=%u looked_up=%llu found=%llu not_found=%llu denied=%llu loaded=%llu uploaded=%llu (%llu MB) shown=%llu "
                    "reverted=%llu evicted=%llu over_budget=%llu failed=%llu (%s ) rewritten_often=%llu\n",
            (unsigned long long)gfx_stat_presented, texrepl46_count, N46(hits) + N46(misses) + N46(denied), N46(hits), N46(misses),
            N46(denied), N46(loaded), N46(uploaded), N46(sent_bytes) >> 20, N46(swapped), N46(reverted), N46(evicted), N46(over), N46(failed), why, N46(dynamic));
    fprintf(stderr, "[texrepl] frame=%llu resident_mb=%llu/%llu ready=%u waiting=%u reading=%u queue=%u hashing_mb=%llu; worst of 300 frames: frame_ms=%.2f "
                    "upload_ms=%.2f swap_ms=%.2f hash_here_ms=%.2f; hashed here_mb=%llu worker_mb=%llu\n",
            (unsigned long long)gfx_stat_presented, N46(resident) >> 20, N46(budget) >> 20, ready, waiting, reading, texrepl46_jobs, N46(hashing) >> 20,
            texrepl46_worst_pump / 1e6, texrepl46_worst_upload / 1e6, texrepl46_worst_swap / 1e6, texrepl46_worst_hash / 1e6, N46(inline_bytes) >> 20,
            N46(async_bytes) >> 20);
    fprintf(stderr, "[texrepl] frame=%llu textures with a repair: hashed=%llu (%llu MB, %.1f ms in all), repair left out=%llu, put back=%llu; worst of 300 frames: "
                    "one_ms=%.2f a_frame_ms=%.2f\n",
            (unsigned long long)gfx_stat_presented, N46(rep_hashed), N46(rep_bytes) >> 20, texrepl46_rep_ns / 1e6, N46(rep_skipped), N46(rep_restored),
            texrepl46_rep_worst / 1e6, texrepl46_rep_frame_worst / 1e6);
    #undef N46
    texrepl46_worst_pump = texrepl46_worst_upload = texrepl46_worst_swap = texrepl46_worst_hash = 0;
    texrepl46_rep_worst = texrepl46_rep_frame_worst = 0;
}
