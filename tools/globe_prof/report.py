# tools/globe_prof's report: from p4prof.so's output, each function's instructions, the cycles an
# in-order model of the P4 gives them, and the PSRAM traffic of its accesses.
#
#   python3 report.py ELF PROF_OUT            the functions, most costly first
#   STEPS=1 python3 report.py ELF PROF_OUT    the frame's steps (shading, blend, fill, overlay...)
#   DETAIL=NAME python3 report.py ELF OUT     the hottest blocks of functions whose name has NAME
#                                             (TOP=N of them, 40 by default)
#
# The model: single issue, each instruction when its sources are ready, with the latencies the
# Tab5's benches measured (lw/flw 2, mul 2, fadd/fsub 4, fmul/fmadd 3, fdiv 6 with the unit busy
# 4, fsqrt 7 busy 7, fcvt 3, fmin/fmax/fsgnj and the compares 2, the rest 1, PIE 1); a block that
# ends in a branch or jump 1 more (taken). Memory, in PSRAM only (the plugin's range): an L1 miss
# that hits the L2 9 cycles more, an L2 miss (a 64-byte line read from the PSRAM) 231, a dirty
# line written back 137 - a line read and written back ~368, as the sky dome's 11.5 ms for 11,250
# lines measured on the Tab5 has it. Not modelled: the other core (the two cores' PSRAM misses
# don't overlap on the P4, so the memory column is the frame's whatever the split), internal RAM,
# branch mispredictions. At 360 MHz.
import collections
import os
import re
import subprocess
import sys

TC = os.environ.get('TC', os.path.expanduser('~/.platformio/packages/toolchain-riscv32-esp/bin')) + '/riscv32-esp-elf-'
elf, prof = sys.argv[1], sys.argv[2]

dis = subprocess.run([TC + 'objdump', '-d', '-C', '--no-show-raw-insn', elf], capture_output=True, text=True).stdout
ins, func_of = {}, {}
cur = None
for l in dis.split('\n'):
    m = re.match(r'^([0-9a-f]+) <(.*)>:', l)
    if m:
        cur = re.sub(r'\+0x[0-9a-f]+$', '', m.group(2))
        continue
    m = re.match(r'^\s+([0-9a-f]+):\s+(\S+)\s*(.*)$', l)
    if m and cur:
        a = int(m.group(1), 16)
        ins[a] = (m.group(2), m.group(3).split('#')[0].split('<')[0].strip())
        func_of[a] = cur
addrs = sorted(ins)
idx = {a: i for i, a in enumerate(addrs)}


def lat(op):
    if op.startswith('esp.'): return 1
    if op in ('lw', 'lh', 'lhu', 'lb', 'lbu', 'flw', 'c.lw', 'c.flw', 'c.lwsp', 'c.flwsp'): return 2
    if op in ('mul', 'mulh', 'mulhu', 'mulhsu'): return 2
    if op in ('div', 'divu', 'rem', 'remu'): return 20
    if op in ('fadd.s', 'fsub.s'): return 4
    if op in ('fmul.s', 'fmadd.s', 'fmsub.s', 'fnmsub.s', 'fnmadd.s'): return 3
    if op == 'fdiv.s': return 6
    if op == 'fsqrt.s': return 7
    if op.startswith('fcvt'): return 3
    if op.startswith(('fmin', 'fmax', 'fsgnj', 'fabs', 'fneg', 'flt', 'fle', 'feq')): return 2
    return 1


def regs(args):
    return [a.strip() for a in re.split(r'[,()]', args) if a.strip()]


def isreg(r):
    return re.match(r'^(zero|ra|sp|gp|tp|s\d+|a\d+|t\d+|f[tsa]\d+|fs\d+)$', r) is not None


STORES = ('sw', 'sh', 'sb', 'fsw', 'c.sw', 'c.swsp', 'c.fsw', 'c.fswsp')
_sim = {}


def sim(pc, n):
    """The model's cycles for the block of n instructions at pc."""
    if (pc, n) in _sim: return _sim[(pc, n)]
    i = idx[pc]
    blk = [ins[a] for a in addrs[i:i + n]]
    ready = collections.defaultdict(int)
    t = div_free = 0
    for op, args in blk:
        rs = [r for r in regs(args) if isreg(r)]
        if op.startswith(('b', 'j', 'c.b', 'c.j')) or op in STORES or op.startswith('esp.'):
            dst, srcs = None, rs
        else:
            dst, srcs = (rs[0] if rs else None), rs[1:]
        if op.startswith('esp.'): srcs = []
        start = max([t] + [ready[r] for r in srcs if r != 'zero'])
        if op in ('fdiv.s', 'fsqrt.s'):
            start = max(start, div_free)
            div_free = start + (4 if op == 'fdiv.s' else 7)
        t = start + 1
        if dst and dst != 'zero': ready[dst] = start + lat(op)
    if blk[-1][0].startswith(('b', 'j', 'c.b', 'c.j', 'ret', 'c.jr', 'jalr', 'c.jalr')): t += 1
    _sim[(pc, n)] = t
    return t


fi, fc = collections.Counter(), collections.Counter()
mem = collections.defaultdict(lambda: [0, 0, 0, 0])
tex = collections.defaultdict(lambda: [0, 0, 0])  # the texture's accesses, L1 misses, L2 misses
blocks = []
end_dirty = 0
for l in open(prof):
    p = l.split()
    if p[0] == 'B':
        pc, n, e = int(p[1], 16), int(p[2]), int(p[3])
        if pc not in idx: continue
        f = func_of[pc]
        fi[f] += n * e
        fc[f] += sim(pc, n) * e
        blocks.append((pc, n, e, f))
    elif p[0] == 'M':
        f = func_of.get(int(p[1], 16), '?')
        for k in range(4): mem[f][k] += int(p[2 + k])
    elif p[0] == 'T':
        f = func_of.get(int(p[1], 16), '?')
        for k in range(3): tex[f][k] += int(p[2 + k])
    elif p[0] == 'E':
        end_dirty = int(p[1])


def memcyc(m):
    a, l1, l2, wb = m
    return 9 * max(0, l1 - l2) + 231 * l2 + 137 * wb


FLASHX = float(os.environ.get('FLASHX', '2.8'))


def texcyc(t, flash=False):
    """A texture line from the PSRAM costs what a page's does; read in place from the flash,
    FLASHX times that (unmeasured)."""
    a, l1, l2 = t
    return 9 * max(0, l1 - l2) + (231 * FLASHX if flash else 231) * l2


def short(f):
    f = re.sub(r'\((?!anonymous).*', '', f).replace('(anonymous namespace)::', '')
    return f.replace('globe::', '').replace('kernels::', 'k::')[:44]


funcs = set(fi) | set(mem)
ti, tc = sum(fi.values()), sum(fc.values())
tm = sum(memcyc(mem[f]) for f in funcs)
L2, WB = sum(m[2] for m in mem.values()), sum(m[3] for m in mem.values())

if os.environ.get('DETAIL'):
    rows = sorted(((sim(pc, n) * e, pc, n, e) for pc, n, e, f in blocks if os.environ['DETAIL'] in f), reverse=True)
    for c, pc, n, e in rows[:int(os.environ.get("TOP", "40"))]:
        print(f'{pc:8x} {n:4d} instructions {sim(pc, n):4d} cycles x {e:8d} = {c:9d}')
elif os.environ.get('STEPS'):
    groups = [
        ('shading (rays)', ['globe_shade_fpu', 'globe_shade_tex', 'makeK', 'makeTexK', 'shadeSpan', 'shadeK',
                            'shadeTexK']),
        ('texture detail (pixels)', ['globe_detail_asm', 'earthDetail', 'detailBlocks']),
        ('blend: lerp + expand', ['globe_expand4_pie', 'globe_expand2_pie', 'globe_lerp8_pie', 'lerpColumns',
                                  'expandRow565', 'globe_rows4_pie', 'blockRow4', 'expand<']),
        ('space fill', ['globe_fill8_pie', 'fill565', 'fillSides', 'fillSkipping', '__ctzsi2']),
        ('Earth set-up and rows', ['renderEarth', 'earthGrid', 'earthBlocks', 'EarthPass', 'frameCamera',
                                   'makeCamera', 'sphereOutline', 'blockSize']),
        ('overlay geometry', ['overlayInto', 'renderOverlay', 'SphereLiner', 'project', 'lineItem', 'drawLine',
                              'clipLine', 'ceilf', 'floorf', 'drawStars', 'drawSatellite', 'Emitter', 'circleItem',
                              'buildOverlay', 'binOverlay', 'normalize', 'sqrtf', 'acosf', 'atan2f', 'asinf', 'tanf',
                              'sinf', 'cosf']),
        ('overlay pixels', ['globe_line_fpu', 'drawCircle', 'drawDot', 'drawConvex', 'drawItem', 'drawOverlay',
                            'fillConvex', 'lineSpan']),
        ('page memory marks', ['memoryDrawn', 'markDrawn', 'prepareMemory', 'setCovers', 'coverToPaint',
                               'coverPainted']),
        ("the bar's buttons", ['paintButton']),
    ]
    acc = collections.OrderedDict((g, [0, 0, 0, 0, 0]) for g, _ in groups)
    acc['other'] = [0, 0, 0, 0, 0]
    for f in funcs:
        g = next((g for g, pats in groups if any(p in f for p in pats)), 'other')
        r = acc[g]
        r[0] += fi[f]
        r[1] += fc[f]
        r[2] += mem[f][2]
        r[3] += mem[f][3]
        r[4] += memcyc(mem[f])
    print(f'{"step":24s} {"instructions":>12s} {"cycles":>10s} {"lines in":>8s} {"out":>7s} {"memory cyc":>10s}')
    for g, r in acc.items():
        print(f'{g:24s} {r[0]:12d} {r[1]:10d} {r[2]:8d} {r[3]:7d} {r[4]:10d}')
else:
    rows = sorted(((fc[f] + memcyc(mem[f]), f) for f in funcs), reverse=True)
    print(f'{"function":44s} {"instructions":>12s} {"cycles":>10s} {"CPI":>5s} {"accesses":>9s} {"L2 miss":>7s} '
          f'{"wb":>7s} {"memory cyc":>10s}')
    for tot, f in rows[:28]:
        if tot < (tc + tm) * 0.002: continue
        a, l1, l2, wb = mem[f]
        print(f'{short(f):44s} {fi[f]:12d} {fc[f]:10d} {fc[f] / max(1, fi[f]):5.2f} {a:9d} {l2:7d} {wb:7d} '
              f'{memcyc(mem[f]):10d}')
print(f'{"TOTAL":44s} {ti:12d} {tc:10d} {tc / max(1, ti):5.2f} {"":9s} {L2:7d} {WB:7d} {tm:10d}')
print(f'compute {tc / 360e3:.2f} ms, PSRAM {tm / 360e3:.2f} ms (and the flip\'s write-back of {end_dirty} lines '
      f'{end_dirty * 137 / 360e3:.2f} ms), one core at 360 MHz')
texms = 0
if tex:
    T = [sum(t[k] for t in tex.values()) for k in range(3)]
    texms = texcyc(T) / 360e3
    print(f'texture: {T[0]} reads, {T[1]} L1 misses, {T[2]} lines read in: as a PSRAM copy {texcyc(T) / 360e3:.2f} ms, '
          f'read from the flash {texcyc(T, True) / 360e3:.2f} ms (x{FLASHX:g} a line)')
# The two cores share the compute; the PSRAM's misses don't overlap (the model that matched the Tab5's
# 28 Nov 2026 frames to about a millisecond).
print(f'on the Tab5: the Earth and lines about {tc / 360e3 / 2 + tm / 360e3 + texms:.1f} ms (compute / 2 + PSRAM'
      f'{" + texture" if tex else ""})')
