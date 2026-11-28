/*
 * tools/globe_prof's qemu plugin (written for Overpass): where a globe frame's instructions go,
 * and its PSRAM traffic, under qemu-riscv32 (linux-user):
 *   -plugin p4prof.so,on=ADDR,off=ADDR,lo=ADDR,hi=ADDR[,tlo=ADDR,thi=ADDR],out=FILE
 * Counting runs between the execution of the TB at `on` and the one at `off` (two noinline
 * marker functions in the harness). Out:
 *   B pc ninsns execs           every translated block's executions while counting
 *   M pc acc l1miss l2miss wb   for each memory instruction touching [lo, hi): accesses,
 *                               L1 misses, L2 misses (line fills from PSRAM) and the dirty
 *                               L2 lines its accesses evicted (writebacks to PSRAM)
 *   T pc acc l1miss l2miss      the same for each memory instruction touching [tlo, thi), the
 *                               Earth texture (in the same caches; read only)
 *   E dirty                     dirty L2 lines left at the end (the flip's write-back)
 * Cache model (the Tab5's sdkconfig): L1 64 KB 2-way, L2 128 KB 8-way, 64-byte lines, LRU,
 * write-allocate, write-back; only [lo, hi) (what is in PSRAM on the device: the pages, the
 * overlay's list, the page memories) is modelled. The two cores are one here (one L1).
 */
#include <glib.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <qemu-plugin.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

static uint64_t on_pc, off_pc, lo, hi, tlo, thi;
static const char *out_path = "p4prof.out";
static int counting;

typedef struct {
    uint64_t pc;
    unsigned n;
    uint64_t execs;
} Block;
typedef struct {
    uint64_t pc;
    uint64_t acc, l1m, l2m, wb;
    uint64_t tacc, tl1m, tl2m;  /* the same for the texture's range */
} MemPc;

static GHashTable *blocks, *mems;
static GMutex lock;

/* Caches: tags per set, LRU by age stamp. */
typedef struct {
    int ways, sets;
    uint64_t *tag;     /* sets * ways; ~0 empty */
    uint64_t *stamp;
    uint8_t *dirty;
    uint64_t clock;
} Cache;

static Cache L1, L2;

static void cache_init(Cache *c, int bytes, int ways) {
    c->ways = ways;
    c->sets = bytes / 64 / ways;
    c->tag = malloc(sizeof(uint64_t) * c->sets * ways);
    c->stamp = calloc(c->sets * ways, sizeof(uint64_t));
    c->dirty = calloc(c->sets * ways, 1);
    for (int i = 0; i < c->sets * ways; ++i) c->tag[i] = ~0ull;
    c->clock = 0;
}

/* Access line; returns 1 on hit. On a miss the LRU way is replaced; *evicted_dirty set if it
 * held a dirty line (its tag in *evicted). */
static int cache_access(Cache *c, uint64_t line, int store, int *evicted_dirty, uint64_t *evicted) {
    const int set = (int)(line % (uint64_t)c->sets);
    uint64_t *t = c->tag + set * c->ways;
    uint64_t *s = c->stamp + set * c->ways;
    uint8_t *d = c->dirty + set * c->ways;
    *evicted_dirty = 0;
    for (int w = 0; w < c->ways; ++w)
        if (t[w] == line) {
            s[w] = ++c->clock;
            if (store) d[w] = 1;
            return 1;
        }
    int v = 0;
    for (int w = 1; w < c->ways; ++w)
        if (s[w] < s[v]) v = w;
    if (t[v] != ~0ull && d[v]) *evicted_dirty = 1, *evicted = t[v];
    t[v] = line;
    s[v] = ++c->clock;
    d[v] = store ? 1 : 0;
    return 0;
}

static void mark_dirty(Cache *c, uint64_t line) {
    const int set = (int)(line % (uint64_t)c->sets);
    for (int w = 0; w < c->ways; ++w)
        if (c->tag[set * c->ways + w] == line) {
            c->dirty[set * c->ways + w] = 1;
            return;
        }
}

static void touch(MemPc *m, uint64_t line, int store, int tex) {
    int ed;
    uint64_t ev;
    if (cache_access(&L1, line, store, &ed, &ev)) return;
    if (tex) m->tl1m++; else m->l1m++;
    if (ed) mark_dirty(&L2, ev); /* L1's dirty victim written into L2 (inclusive) */
    int ed2;
    uint64_t ev2;
    if (!cache_access(&L2, line, 0, &ed2, &ev2)) { if (tex) m->tl2m++; else m->l2m++; }
    if (ed2) m->wb++;
}

static void mem_cb(unsigned int vcpu, qemu_plugin_meminfo_t info, uint64_t vaddr, void *ud) {
    if (!counting) return;
    const int tex = vaddr >= tlo && vaddr < thi;
    if (!tex && (vaddr < lo || vaddr >= hi)) return;
    MemPc *m = ud;
    const int store = qemu_plugin_mem_is_store(info);
    const unsigned size = 1u << qemu_plugin_mem_size_shift(info);
    if (tex) m->tacc++; else m->acc++;
    const uint64_t a = vaddr >> 6, b = (vaddr + size - 1) >> 6;
    for (uint64_t l = a; l <= b; ++l) touch(m, l, store, tex);
}

static void tb_exec(unsigned int vcpu, void *ud) {
    Block *b = ud;
    if (b->pc == on_pc) counting = 1;
    if (b->pc == off_pc) counting = 0;
    if (counting) b->execs++;
}

static void tb_trans(struct qemu_plugin_tb *tb, void *ud0) {
    const uint64_t pc = qemu_plugin_tb_vaddr(tb);
    const size_t n = qemu_plugin_tb_n_insns(tb);
    g_mutex_lock(&lock);
    const uint64_t key = pc ^ ((uint64_t)n << 40);
    Block *b = g_hash_table_lookup(blocks, &key);
    if (!b) {
        b = g_new0(Block, 1);
        b->pc = pc, b->n = (unsigned)n;
        uint64_t *k = g_new(uint64_t, 1);
        *k = key;
        g_hash_table_insert(blocks, k, b);
    }
    g_mutex_unlock(&lock);
    qemu_plugin_register_vcpu_tb_exec_cb(tb, tb_exec, QEMU_PLUGIN_CB_NO_REGS, b);
    for (size_t i = 0; i < n; ++i) {
        struct qemu_plugin_insn *insn = qemu_plugin_tb_get_insn(tb, i);
        const uint64_t ipc = qemu_plugin_insn_vaddr(insn);
        g_mutex_lock(&lock);
        MemPc *m = g_hash_table_lookup(mems, &ipc);
        if (!m) {
            m = g_new0(MemPc, 1);
            m->pc = ipc;
            uint64_t *k = g_new(uint64_t, 1);
            *k = ipc;
            g_hash_table_insert(mems, k, m);
        }
        g_mutex_unlock(&lock);
        qemu_plugin_register_vcpu_mem_cb(insn, mem_cb, QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_MEM_RW, m);
    }
}

static void dump_block(gpointer k, gpointer v, gpointer f) {
    Block *b = v;
    if (b->execs) fprintf(f, "B %" PRIx64 " %u %" PRIu64 "\n", b->pc, b->n, b->execs);
}
static void dump_mem(gpointer k, gpointer v, gpointer f) {
    MemPc *m = v;
    if (m->acc)
        fprintf(f, "M %" PRIx64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 "\n", m->pc, m->acc, m->l1m, m->l2m,
                m->wb);
    if (m->tacc)
        fprintf(f, "T %" PRIx64 " %" PRIu64 " %" PRIu64 " %" PRIu64 "\n", m->pc, m->tacc, m->tl1m, m->tl2m);
}

static void at_exit(void *p) {
    FILE *f = fopen(out_path, "w");
    if (!f) return;
    g_hash_table_foreach(blocks, dump_block, f);
    g_hash_table_foreach(mems, dump_mem, f);
    uint64_t dirty = 0;
    for (int i = 0; i < L2.sets * L2.ways; ++i) dirty += L2.tag[i] != ~0ull && L2.dirty[i];
    fprintf(f, "E %" PRIu64 "\n", dirty);
    fclose(f);
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info, int argc, char **argv) {
    for (int i = 0; i < argc; ++i) {
        char *eq = strchr(argv[i], '=');
        if (!eq) continue;
        *eq = 0;
        const char *v = eq + 1;
        if (!strcmp(argv[i], "on")) on_pc = strtoull(v, NULL, 0);
        else if (!strcmp(argv[i], "off")) off_pc = strtoull(v, NULL, 0);
        else if (!strcmp(argv[i], "lo")) lo = strtoull(v, NULL, 0);
        else if (!strcmp(argv[i], "hi")) hi = strtoull(v, NULL, 0);
        else if (!strcmp(argv[i], "tlo")) tlo = strtoull(v, NULL, 0);
        else if (!strcmp(argv[i], "thi")) thi = strtoull(v, NULL, 0);
        else if (!strcmp(argv[i], "out")) out_path = strdup(v);
    }
    blocks = g_hash_table_new(g_int64_hash, g_int64_equal);
    mems = g_hash_table_new(g_int64_hash, g_int64_equal);
    cache_init(&L1, 64 * 1024, 2);
    cache_init(&L2, 128 * 1024, 8);
    qemu_plugin_register_vcpu_tb_trans_cb(id, tb_trans, NULL);
    qemu_plugin_register_atexit_cb(id, at_exit, NULL);
    return 0;
}
