#!/usr/bin/env python3
"""Group-parallel kernels for software-pipelined SPU loops of job module
2025343b09d0 (image 201), with data-dependent addresses.

The module's per-bone leaf functions walk bones a group (four or eight) at a
time; each step of the loop finishes one group and starts the next one (the
loop is software-pipelined). kwide2 runs such a function symbolically on
quads -- every SPU instruction becomes a node; an address is a base node plus
a constant, where the base is any node (an entry register, a pointer computed
once, or data such as a bone index) -- for a trip count of several groups,
and slices out what each group stores. Bases that the loop steps (pointers
increased by the same amount each step) give each access a group; the
leaves of a group's slice are made relative to it. If every group's slice is
the same graph, the function is that per-group graph repeated, and it is
emitted as C that runs four groups at once, one per 128-bit lane of an
AVX-512 register, each node the same SPU instruction with the same operands.

Memory, checked statically:
  * inside a group, every load comes before every store (SPU order), so a
    group never reads what it wrote;
  * stores outside the groups are of entry registers (the saved registers).
Checked at run time, for kernels with data-dependent addresses (gathers,
scatters): each local-store quad carries the number of the group that
stored to it during the call. A store to a quad another group stored to, or
a load (checked once the batch's stores are done) from such a quad, means
the groups are not independent there: the run is undone (journal) and the
instruction-by-instruction kernel runs instead. Kernels whose accesses all
go through stepped or fixed entry-register bases instead check, before
starting, that the ranges they write meet nothing else they touch
("static" mode, no per-access cost).

usage: kwide2.py asm mod.bin out.h config.json
config: {"name", "lo", "hi", "count": "r10", "groups_c": "(N + 3) >> 2",
         "groups": 6, optional "step": {"r3": 192}, "mode": "static"|"tag"}"""
import json
import math
import struct
import sys

sys.path.insert(0, __import__('os').path.dirname(__file__))
from kgen import parse, reg, imm, memop, uses_defs, SKIP, BRANCH  # noqa: E402
from kwide import G, fold, MASK, Emit, sig_eq  # noqa: E402

LIVE_OUT = [0, 1] + list(range(80, 128))


class Sym2:
    def __init__(self, ins, mod):
        self.ins, self.mod = ins, mod
        self.idx = {a: i for i, (a, _, _) in enumerate(ins)}
        self.g = G()
        self.stores = []      # (seq, base, off, value, kind, pc); kind 'q' quad, 'w' word 0 of value
        self.loads = []       # (seq, base, off, node, pc)
        self.mem = {}
        self.seen = {}        # (pc, base) -> offsets in the order the run met them

    def note(self, pc, b, o):
        if b is not None:
            self.seen.setdefault((pc, b), []).append(o)

    def rodata(self, a):
        o = (a & 0x3FFF0) - 0x4000
        if 0 <= o and o + 16 <= len(self.mod):
            return struct.unpack('>4I', self.mod[o:o + 16])
        return None

    def aff(self, x, d):
        if d == 0:
            return x
        k = self.g.nodes[x]
        if k[0] == 'aff':
            return self.aff(k[1], k[2] + d)
        return self.g.mk('aff', x, d)

    def add(self, x, y):
        """the word-wise sum x + y, constants moved out: (X + d) + Y = (X + Y) + d"""
        g = self.g
        kx, ky = g.nodes[x], g.nodes[y]
        d = 0
        if kx[0] == 'aff':
            x, d = kx[1], d + kx[2]
        if ky[0] == 'aff':
            y, d = ky[1], d + ky[2]
        if x > y:
            x, y = y, x                       # one form for both orders
        return self.aff(g.mk('op', 'a', (), (x, y)), d)

    def addr(self, n):
        """word 0 of quad n as (base node or None, offset)"""
        k = self.g.nodes[n]
        if k[0] == 'const':
            return (None, k[1][0])
        if k[0] == 'aff':
            b, o = self.addr(k[1])
            return (b, o + k[2])
        if k[0] == 'op' and k[1] == 'shufb':
            c = self.g.const(k[3][2])
            if c is not None and c[0] == 0x00010203:
                return self.addr(k[3][0])
            if c is not None and c[0] == 0x10111213:
                return self.addr(k[3][1])
        return (n, 0)

    def ea(self, mn, ops, R):
        if mn in ('lqd', 'stqd'):
            off, ra = memop(ops[1]); b, o = self.addr(R[ra]); return (b, o + off)
        if mn in ('lqx', 'stqx'):
            n1, n2 = R[reg(ops[1])], R[reg(ops[2])]
            a1, a2 = self.addr(n1), self.addr(n2)
            if a1[0] is None:
                return (a2[0], a2[1] + a1[1])
            if a2[0] is None:
                return (a1[0], a1[1] + a2[1])
            return (self.g.mk('op', 'a', (), (n1, n2)), 0)
        return (None, imm(ops[1]))

    def run(self, consts):
        g = self.g
        R = {r: (g.mk('const', consts[r]) if r in consts else g.mk('reg', r)) for r in range(128)}
        i = 0; seq = 0
        # the loop head: the target of the last backward branch; the registers each time it is reached
        heads_at = None
        for a_, mn_, ops_ in reversed(self.ins):
            if mn_ in ('brnz', 'brz') and imm(ops_[1]) < a_:
                heads_at = imm(ops_[1]); break
        self.heads = []
        while True:
            seq += 1
            if seq > 400000:
                sys.exit('runaway')
            a, mn, ops = self.ins[i]
            nxt = i + 1
            if a == heads_at:
                self.heads.append(dict(R))
            if mn in SKIP:
                i = nxt; continue
            if mn == 'bi':
                if reg(ops[0]) != 0:
                    sys.exit('%05X: indirect branch' % a)
                self.final = dict(R); return
            if mn in BRANCH:
                if mn == 'br':
                    i = self.idx[imm(ops[0])]; continue
                c = g.const(R[reg(ops[0])])
                if c is None:
                    sys.exit('%05X: the branch depends on data' % a)
                v = c[0] if mn in ('brz', 'brnz') else c[0] & 0xFFFF
                i = self.idx[imm(ops[1])] if (v == 0) == (mn in ('brz', 'brhz')) else nxt
                continue
            if mn in ('heqi', 'hgti', 'hlgti', 'stop', 'brsl', 'bisl', 'brasl'):
                sys.exit('%05X: %s' % (a, mn))
            if mn in ('stqd', 'stqx', 'stqa', 'stqr'):
                b, o = self.ea(mn, ops, R)
                if b is None and not (0 <= o < 0x40000):
                    sys.exit('%05X: store address' % a)
                v = R[reg(ops[0])]
                kind, val = 'q', v
                k = g.nodes[v]
                if k[0] == 'op' and k[1] == 'shufb':
                    ctl = g.nodes[k[3][2]]
                    ld = g.nodes[k[3][1]]
                    if ctl[0] == 'op' and ctl[1] == 'cwd':
                        pb, po = self.addr(ctl[3][0])
                        if (pb, po + int(ctl[2][0], 0)) == (b, o) and ld[0] == 'ld' and (ld[1], ld[2]) == (b, o):
                            kind, val = 'w', k[3][0]
                self.stores.append((seq, b, o, val, kind, a))
                self.note(a, b, o)
                self.mem[(b, o)] = v
                i = nxt; continue
            u, d = uses_defs(mn, ops)
            if mn in ('lqd', 'lqx', 'lqa', 'lqr'):
                b, o = self.ea(mn, ops, R)
                if b is None:
                    c = self.rodata(o)
                    if c is None:
                        sys.exit('%05X: absolute load outside the image' % a)
                    R[d] = g.mk('const', c)
                elif (b, o) in self.mem:
                    R[d] = self.mem[(b, o)]
                else:
                    R[d] = g.mk('ld', b, o)
                    self.loads.append((seq, b, o, R[d], a))
                self.note(a, b, o)
                i = nxt; continue
            c = None
            if mn in ('il', 'ilh', 'ilhu', 'ila', 'fsmbi'):
                v = imm(ops[1])
                if mn == 'il':
                    v &= 0xFFFF; v = (v - 0x10000 if v & 0x8000 else v) & MASK; c = (v,) * 4
                elif mn == 'ilh':
                    v &= 0xFFFF; c = (v << 16 | v,) * 4
                elif mn == 'ilhu':
                    c = ((v & 0xFFFF) << 16,) * 4
                elif mn == 'ila':
                    c = (v & 0x3FFFF,) * 4
                else:
                    c = struct.unpack('>4I', bytes(0xFF if v >> (15 - k) & 1 else 0 for k in range(16)))
                R[d] = g.mk('const', c); i = nxt; continue
            if mn == 'iohl':
                pc = g.const(R[d])
                R[d] = g.mk('const', tuple(x | (imm(ops[1]) & 0xFFFF) for x in pc)) if pc else g.mk('op', 'iohl', (ops[1],), (R[d],))
                i = nxt; continue
            if mn in ('ori', 'shlqbyi', 'rotqbyi', 'ai', 'rotqbii', 'shlqbii') and imm(ops[2]) == 0:
                R[d] = R[u[0]]; i = nxt; continue
            srcs = [R[r] for r in u]
            cs = [g.const(x) for x in srcs]
            if cs and all(x is not None for x in cs):
                f = fold(mn, ops, cs)
                if f is not None:
                    R[d] = g.mk('const', f); i = nxt; continue
            if mn == 'ai':
                R[d] = self.aff(srcs[0], imm(ops[2]))
                k_ = g.nodes[R[d]]
                if k_[0] == 'aff':
                    self.note(a, k_[1], k_[2])
                i = nxt; continue
            if mn == 'a':
                c0, c1 = cs
                if c1 is not None and len(set(c1)) == 1:
                    R[d] = self.aff(srcs[0], c1[0] if c1[0] < 0x80000000 else c1[0] - (1 << 32)); i = nxt; continue
                if c0 is not None and len(set(c0)) == 1:
                    R[d] = self.aff(srcs[1], c0[0] if c0[0] < 0x80000000 else c0[0] - (1 << 32)); i = nxt; continue

            imms = tuple(t for t in ops[1:] if reg(t) is None)
            if mn in ('frest', 'frsqest'):
                imms = ()
            R[d] = g.mk('op', mn, imms, tuple(srcs))
            i = nxt


class Groups:
    """steps of the bases, the group of each store, each group's normalised slice"""

    def __init__(self, s, step_cfg):
        self.s = s
        g = s.g
        # a base steps if one instruction meets it at offsets that change from
        # one loop step to the next: the step is the gcd of those changes
        # (a constant offset, a field of the record, does not count)
        self.step = {}
        for (pc, b), offs in s.seen.items():
            for x, y in zip(offs, offs[1:]):
                if y != x:
                    self.step[b] = math.gcd(self.step.get(b, 0), abs(y - x))
        for name, v in step_cfg.items():
            n = g.key.get(('reg', int(name[1:])))
            if n is not None:
                self.step[n] = v
        self.org = {}
        for _, b, o, _, _, _ in s.stores:
            if b is not None:
                self.org[('s', b)] = min(self.org.get(('s', b), o), o)
        for _, b, o, _, _ in s.loads:
            self.org[('l', b)] = min(self.org.get(('l', b), o), o)
        self.vary = {}

    def varies(self, n):
        """does node n depend on a stepped access or pointer (is it per group)?"""
        if n in self.vary:
            return self.vary[n]
        g = self.s.g; k = g.nodes[n]
        if k[0] == 'ld':
            r = self.step.get(k[1], 0) > 0 or self.varies(k[1])
        elif k[0] == 'aff':
            r = self.step.get(k[1], 0) > 0 or self.varies(k[1])
        elif k[0] == 'op':
            r = any(self.varies(x) for x in k[3])
        else:
            r = False
        self.vary[n] = r
        return r

    def store_group(self, st):
        seq, b, o, v, kind, a = st
        g = self.s.g
        if b is not None and self.step.get(b, 0) > 0:
            return (o - self.org[('s', b)]) // self.step[b]
        if b is None or not self.varies(b):
            return None                                # outside the groups
        # a scatter: the group of the first stepped load its address depends on
        seen = set(); stack = [b]
        best = None
        while stack:
            n = stack.pop()
            if n in seen:
                continue
            seen.add(n)
            k = g.nodes[n]
            if k[0] == 'ld' and self.step.get(k[1], 0) > 0:
                grp = (k[2] - self.org[('l', k[1])]) // self.step[k[1]]
                best = grp if best is None else min(best, grp)
            if k[0] == 'op':
                stack.extend(k[3])
            elif k[0] in ('aff', 'ld'):
                stack.append(k[1])
        return best

    def norm(self, n, grp, memo):
        if n in memo:
            return memo[n]
        co = getattr(self, 'carry_of', None)
        if co and n in co and not getattr(self, 'no_carry', False):
            r_, j_ = co[n]
            memo[n] = ('carry', r_, j_ - grp)
            return memo[n]
        g = self.s.g; k = g.nodes[n]
        if k[0] == 'ld':
            sd = self.step.get(k[1], 0)
            r = ('ld', self.norm(k[1], grp, memo), k[2] - sd * grp)
        elif k[0] == 'aff':
            sd = self.step.get(k[1], 0)
            r = ('aff', self.norm(k[1], grp, memo), k[2] - sd * grp)
        elif k[0] == 'op':
            r = ('op', k[1], k[2], tuple(self.norm(x, grp, memo) for x in k[3]))
        else:
            r = k
        memo[n] = r
        return r

    def signature(self, stores, grp):
        memo = {}
        return tuple((self.norm(b, grp, memo) if b is not None else None,
                      o - self.step.get(b, 0) * grp, kd, self.norm(v, grp, memo))
                     for _, b, o, v, kd, _ in sorted(stores, key=lambda x: x[0]))


class Emit2(Emit):
    """C for the reference group's normalised graph"""

    def __init__(self, rel, name, steps, mode, prefix='n'):
        self.g = rel; self.name = name; self.prefix = prefix
        self.steps = steps            # normalised base key -> step
        self.mode = mode
        self.var = {}; self.hoist = []; self.wm = {}
        self.inv = {}

    def invariant(self, n):
        if n in self.inv:
            return self.inv[n]
        k = self.g.nodes[n]
        if k[0] in ('reg', 'const'):
            r = True
        elif k[0] == 'ld':
            r = self.steps.get(k[1], 0) == 0 and self.invariant(k[1])
        elif k[0] == 'aff':
            r = self.steps.get(k[1], 0) == 0 and self.invariant(k[1])
        else:
            r = all(self.invariant(x) for x in k[3])
        self.inv[n] = r
        return r

    def topo(self, roots):
        order = []; seen = set()
        stack = [(r, 0) for r in reversed(roots)]
        while stack:
            n, st = stack.pop()
            if st == 0:
                if n in seen:
                    continue
                seen.add(n)
                stack.append((n, 1))
                k = self.g.nodes[n]
                kids = k[3] if k[0] == 'op' else (k[1],) if k[0] in ('aff', 'ld') else ()
                for x in reversed(kids):
                    if x not in seen:
                        stack.append((x, 0))
            else:
                order.append(n)
        return order

    def addr_of(self, n):
        """(base node, offset) of node n's word 0, through aff and word-0 shuffles"""
        k = self.g.nodes[n]
        if k[0] == 'aff' and self.steps.get(k[1], 0) == 0:
            b, o = self.addr_of(k[1]); return (b, o + k[2])
        if k[0] == 'op' and k[1] == 'shufb':
            c = self.g.const(k[3][2])
            if c is not None and c[0] == 0x00010203:
                return self.addr_of(k[3][0])
        return (n, 0)

    def gen(self, outs, loads):
        g = self.g
        roots = [v for _, _, v, _ in outs] + [b for b, _, _, _ in outs if b is not None]
        order = self.topo(roots)
        sens = set(v for _, _, v, kd in outs)
        for n in order:
            k = g.nodes[n]
            if k[0] == 'op' and k[1] not in ('fa', 'fs', 'fm', 'fma', 'fms', 'fnms', 'fcgt', 'fceq', 'fcmgt', 'fcmeq', 'cflts', 'cfltu'):
                sens.update(k[3])
        body = []
        ldaddr = []                   # load nodes whose lanes the tag check reads
        for n in order:
            k = g.nodes[n]
            v = '%s%d' % (self.prefix, n)
            inv = self.invariant(n)
            out = self.hoist if inv else body
            ind = '    ' if inv else '        '
            if k[0] == 'const':
                self.hoist.append('    const Z %s = %s;' % (v, self.bconst(k[1]))); self.var[n] = v; continue
            if k[0] == 'reg':
                self.hoist.append('    const Z %s = ZB(GL(%d));' % (v, k[1])); self.var[n] = v; continue
            if k[0] == 'ld':
                b, off = k[1], k[2]
                sd = self.steps.get(b, 0)
                if sd:
                    out.append('%sconst Z %s = zld4(ls, W0L(%s) + %d + g0 * %du, %du);' % (ind, v, self.var[b], off, sd, sd))
                    ldaddr.append(('s', n, b, off, sd))
                elif self.invariant(b):
                    out.append('%sconst Z %s = ZB(KLD(W0L(%s) + %d));' % (ind, v, self.var[b], off))
                    ldaddr.append(('i', n, b, off, 0))
                else:
                    out.append('%sconst Z %s = zldx(ls, %s, %d);' % (ind, v, self.var[b], off))
                    ldaddr.append(('x', n, b, off, 0))
                self.var[n] = v; continue
            if k[0] == 'aff':
                x, d = k[1], k[2]
                sd = self.steps.get(x, 0)
                if sd:
                    out.append('%sconst Z %s = _mm512_add_epi32(%s, zlaneoff(g0, %d, %d));' % (ind, v, self.var[x], sd, d))
                else:
                    out.append('%sconst Z %s = _mm512_add_epi32(%s, _mm512_set1_epi32(%d));' % (ind, v, self.var[x], d))
                self.var[n] = v; continue
            out.append('%sconst Z %s = %s; /* %s */' % (ind, v, self.op_expr(n, sens), k[1]))
            self.var[n] = v
        return body, ldaddr

    def op_expr(self, n, sens):
        g = self.g
        k = g.nodes[n]
        mn, imms, args = k[1], k[2], k[3]
        A = [self.var[x] for x in args]
        if mn in ('fa', 'fs', 'fm', 'fma', 'fms', 'fnms'):
            e = 'z%s(%s)' % (mn, ', '.join(A))
            return 'ZCANON(%s)' % e if n in sens else e
        if mn in ('fcgt', 'fceq', 'fcmgt', 'frest', 'frsqest'):
            return 'z%s(%s)' % (mn, ', '.join(A))
        if mn == 'fi':
            return 'zfi(%s, %s)' % (A[0], A[1])
        if mn in ('cuflt', 'csflt') and 29 <= imm(imms[0]) <= 250:
            return 'z%s(%s, %d)' % (mn, A[0], imm(imms[0]))
        if mn == 'cflts' and 46 <= imm(imms[0]) <= 255:
            return 'zcflts(%s, %d)' % (A[0], imm(imms[0]))
        if mn == 'selb':
            return '_mm512_ternarylogic_epi32(%s, %s, %s, 0xCA)' % (A[2], A[1], A[0])
        if mn == 'shufb':
            c = g.const(args[2])
            ck = g.nodes[args[2]]
            if c is not None:
                return self.shuf_const(A[0], A[1], c, args[0] == args[1])
            if ck[0] == 'op' and ck[1] == 'selb' and g.const(ck[3][0]) is not None and g.const(ck[3][1]) is not None and self.is_wm(ck[3][2]):
                ca, cb = g.const(ck[3][0]), g.const(ck[3][1])
                return '_mm512_mask_blend_epi32(_mm512_cmpeq_epi32_mask(%s, %s), %s, %s)' % (
                    A[2], self.bconst(ca), self.shuf_const(A[0], A[1], cb, args[0] == args[1]), self.shuf_const(A[0], A[1], ca, args[0] == args[1]))
            return 'zshufb(%s, %s, %s)' % tuple(A)
        if mn == 'rotqby':
            return 'zrotqby(%s, %s)' % (A[0], A[1])
        if mn in ('ceqi', 'cgti', 'clgti', 'ceqhi', 'clgthi'):
            iv = imm(imms[0])
            cmp = {'ceqi': '_mm512_cmpeq_epi32_mask', 'cgti': '_mm512_cmpgt_epi32_mask', 'clgti': '_mm512_cmpgt_epu32_mask'}.get(mn)
            if cmp:
                return 'ZM(%s(%s, _mm512_set1_epi32((int)0x%08Xu)))' % (cmp, A[0], iv & MASK)
        if mn in ('ceq', 'cgt', 'clgt'):
            cmp = {'ceq': '_mm512_cmpeq_epi32_mask', 'cgt': '_mm512_cmpgt_epi32_mask', 'clgt': '_mm512_cmpgt_epu32_mask'}[mn]
            return 'ZM(%s(%s, %s))' % (cmp, A[0], A[1])
        if mn in ('and', 'or', 'xor'):
            return '_mm512_%s_si512(%s, %s)' % (mn, A[0], A[1])
        if mn == 'andc':
            return '_mm512_andnot_si512(%s, %s)' % (A[1], A[0])
        if mn == 'orc':
            return '_mm512_ternarylogic_epi32(%s, %s, %s, 0xF3)' % (A[0], A[1], A[1])
        if mn == 'nor':
            return '_mm512_ternarylogic_epi32(%s, %s, %s, 0x03)' % (A[0], A[1], A[1])
        if mn == 'nand':
            return '_mm512_ternarylogic_epi32(%s, %s, %s, 0x3F)' % (A[0], A[1], A[1])
        if mn == 'a':
            return '_mm512_add_epi32(%s, %s)' % (A[0], A[1])
        if mn == 'sf':
            return '_mm512_sub_epi32(%s, %s)' % (A[1], A[0])
        if mn == 'sfi':
            return '_mm512_sub_epi32(_mm512_set1_epi32(%d), %s)' % (imm(imms[0]), A[0])
        if mn == 'andi':
            return '_mm512_and_si512(%s, _mm512_set1_epi32((int)0x%08Xu))' % (A[0], imm(imms[0]) & MASK)
        if mn == 'ori':
            return '_mm512_or_si512(%s, _mm512_set1_epi32((int)0x%08Xu))' % (A[0], imm(imms[0]) & MASK)
        if mn == 'iohl':
            return '_mm512_or_si512(%s, _mm512_set1_epi32(0x%X))' % (A[0], imm(imms[0]) & 0xFFFF)
        if mn == 'shli':
            sh = imm(imms[0]) & 0x3F
            return '_mm512_slli_epi32(%s, %d)' % (A[0], sh) if sh < 32 else '_mm512_setzero_si512()'
        if mn == 'rotmi':
            sh = (-imm(imms[0])) & 0x3F
            return '_mm512_srli_epi32(%s, %d)' % (A[0], sh) if sh < 32 else '_mm512_setzero_si512()'
        if mn == 'rotmai':
            return '_mm512_srai_epi32(%s, %d)' % (A[0], min((-imm(imms[0])) & 0x3F, 31))
        if mn in ('rotqbyi', 'shlqbyi', 'rotqmbyi'):
            sh = imm(imms[0])
            idx = []
            for h in range(16):
                t = h ^ 3                                   # SPU byte of host byte h
                if mn == 'rotqbyi':
                    s_ = (t + sh) & 15
                elif mn == 'shlqbyi':
                    s_ = t + (sh & 31); s_ = s_ if s_ < 16 else None
                else:
                    s_ = t - ((-sh) & 31); s_ = s_ if s_ >= 0 else None
                idx.append(0x80 if s_ is None else s_ ^ 3)
            return '_mm512_shuffle_epi8(%s, ZBYTES(%s))' % (A[0], ', '.join('0x%02X' % x for x in idx))
        hargs = ', '.join(list(A) + list(imms))
        return 'ZH%d(spu_%s, %s)' % (len(A), mn, hargs)


def kids(k):
    return k[3] if k[0] == 'op' else (k[1],) if k[0] in ('aff', 'ld') else ()


def slice_nodes(sym, roots):
    seen = set(); stack = [r for r in roots if r is not None]
    while stack:
        n = stack.pop()
        if n in seen:
            continue
        seen.add(n)
        stack.extend(kids(sym.g.nodes[n]))
    return seen


def subst(key, binds):
    """key with ('carry', j) leaves replaced by binds[j]"""
    if type(key) != tuple:
        return key
    if len(key) == 2 and key[0] == 'carry':
        return binds[key[1]]
    return tuple(subst(x, binds) for x in key)


def unify(a, ref, binds, first):
    """a == ref, binding ref's carry leaves (consistently) to subterms of a"""
    if type(ref) == tuple and len(ref) == 2 and ref[0] == 'carry':
        j = ref[1]
        if j in binds:
            return binds[j] == a
        binds[j] = a
        return True
    if a == ref:
        return True
    if type(a) != tuple or type(ref) != tuple:
        return False
    if first and len(ref) == 3 and ref[0] == 'aff' and ref[2] == 0 and unify(a, ref[1], binds, first):
        return True
    if len(a) != len(ref):
        return False
    return all(unify(x, y, binds, first) for x, y in zip(a, ref))


class Analysis:
    """one symbolic run: groups, the loop's recurrences, normalised slices"""

    def __init__(self, cfg, ins, mod, nb):
        cnt = int(cfg['count'][1:])
        self.name = cfg['name']
        self.s = s = Sym2(ins, mod)
        s.run({cnt: (nb, 0, 0, 0)})
        self.gr = gr = Groups(s, cfg.get('step', {}))
        self.groups = {}; self.glob = []
        for st in s.stores:
            k = gr.store_group(st)
            if k is None:
                self.glob.append(st)
            else:
                self.groups.setdefault(k, []).append(st)
        self.n = len(self.groups)
        G_ = sorted(self.groups)
        if G_ != list(range(len(G_))):
            sys.exit('%s: the stores do not fall in consecutive groups (%s)' % (cfg['name'], G_))
        self.S = {k: slice_nodes(s, [v for _, _, _, v, _, _ in self.groups[k]] + [b for _, b, _, _, _, _ in self.groups[k]]) for k in G_}
        self.find_recurrences()

    def find_recurrences(self):
        """Registers at the loop head whose value in step j is computed from
        the values in step j - 1 of such registers (a bit position, say):
        they cannot be had for any step without the steps before. The kernel
        computes them first, step by step; the groups then take them as
        inputs (('carry', r, step - group))."""
        s = self.s; g = s.g; H = s.heads
        self.rec = []
        self.carry_of = {}            # node -> (reg, step)
        if len(H) < 3:
            return
        cand = []
        for r in range(128):
            vals = [h[r] for h in H]
            if len(set(vals)) == 1:
                continue
            if all(g.nodes[v][0] == 'aff' for v in vals[1:]) and len({g.nodes[v][1] for v in vals[1:]}) == 1:
                continue                                   # a stepped pointer
            cand.append(r)
        # a register the loop updates from its own value (pos = pos + width): a
        # pipeline stage gets a new value each step instead
        self.rec = sorted(r for r in cand if all(H[j][r] in slice_nodes(s, [H[j + 1][r]]) for j in range(len(H) - 1)))
        for j, h in enumerate(H):
            for r in self.rec:
                self.carry_of.setdefault(h[r], (r, j))
        self.gr.carry_of = self.carry_of

    def sig(self, k):
        return self.gr.signature(self.groups[k], k)


def main():
    asm, modp, outp, cfgp = sys.argv[1:5]
    cfg = json.load(open(cfgp))
    mod = open(modp, 'rb').read()
    ins = parse(asm, int(cfg['lo'], 16), int(cfg['hi'], 16))
    name = cfg['name']
    cnt = int(cfg['count'][1:])
    GN = cfg.get('groups', 6)
    per = cfg.get('per_group', 4)
    s = Sym2(ins, mod)
    s.run({cnt: (per * GN, 0, 0, 0)})
    gr = Groups(s, cfg.get('step', {}))
    groups = {}; glob = []
    for st in s.stores:
        grp = gr.store_group(st)
        if grp is None:
            glob.append(st)
        else:
            groups.setdefault(grp, []).append(st)
    print('%s: %d stores in groups %s, %d outside the groups' % (name, sum(len(x) for x in groups.values()), sorted(groups), len(glob)), file=sys.stderr)
    if sorted(groups) != list(range(GN)):
        sys.exit('%s: the stores do not fall in %d groups' % (name, GN))
    sig = {k: gr.signature(groups[k], k) for k in groups}
    ref = GN // 2
    bad = [k for k in sig if not sig_eq(sig[k], sig[ref], k == 0)]
    # the epilogue of a pipelined loop may finish the last group with code of its own
    last = bad == [GN - 1]
    if bad and not last:
        sys.exit('%s: groups %s differ from group %d' % (name, bad, ref))
    for r in LIVE_OUT:
        if s.g.nodes[s.final[r]] != ('reg', r):
            sys.exit('%s: r%d is not the entry value at the return' % (name, r))
    for st in glob:
        if s.g.nodes[st[3]][0] != 'reg' or st[4] != 'q':
            sys.exit('%s: a store outside the groups of something other than an entry register' % name)

    def slice_nodes(sym, roots):
        seen = set(); stack = list(roots)
        while stack:
            n = stack.pop()
            if n in seen:
                continue
            seen.add(n)
            k = sym.g.nodes[n]
            if k[0] == 'op':
                stack.extend(k[3])
            elif k[0] in ('aff', 'ld'):
                stack.append(k[1])
        return seen

    def check_run(sym, grps):
        """inside each group, every load before every store"""
        lseq = {node: seq for seq, b, o, node, a in sym.loads}
        for k in grps:
            nodes = slice_nodes(sym, [v for _, _, _, v, _, _ in grps[k]] + [b for _, b, _, _, _, _ in grps[k] if b is not None])
            last_load = max((lseq[n] for n in nodes if n in lseq), default=0)
            if last_load > min(st[0] for st in grps[k]):
                ll = [(lseq[n], '%05X' % next(a for sq, b, o, nd, a in sym.loads if nd == n)) for n in nodes if n in lseq]
                fs = min(grps[k])
                late.add(k)
    late = set()
    # the SPU order between groups: from which distance d does every store of
    # group t come before every load of group t + d (then a load sees what a
    # group that far back stored); and every load before the stores of later groups
    def group_seqs(sym, grps):
        lseq = {node: seq for seq, b, o, node, a in sym.loads}
        out = {}
        for k in grps:
            nodes = slice_nodes(sym, [v for _, _, _, v, _, _ in grps[k]] + [b for _, b, _, _, _, _ in grps[k] if b is not None])
            ls_ = [lseq[n] for n in nodes if n in lseq]
            out[k] = (min(ls_, default=1 << 30), max(ls_, default=0), min(st[0] for st in grps[k]), max(st[0] for st in grps[k]))
        return out
    gs = group_seqs(s, groups)
    D = None
    for d in range(1, GN):
        if all(gs[t][3] < gs[t + d][0] for t in range(GN - d)):
            D = d; break
    if D is None:
        sys.exit('%s: no distance at which a group sees the stores of an earlier one' % name)
    # F: up to which distance a later group may store before an earlier one is done loading
    F = 0
    for t in range(GN):
        for u in range(t + 1, GN):
            if not gs[t][1] < gs[u][2]:
                F = max(F, u - t)
    if F >= 4:
        sys.exit('%s: groups %d apart overlap loads and stores' % (name, F))
    print('%s: a group sees the stores of the groups %d or more before it%s' % (name, D, ', and may see those of the next %d' % F if F else ''), file=sys.stderr)
    # the same, load by load (a late load sees more than the group's first one)
    lkeys = {}                                # normalised load key -> {group: seq}
    for k in groups:
        nodes = slice_nodes(s, [v for _, _, _, v, _, _ in groups[k]] + [b for _, b, _, _, _, _ in groups[k] if b is not None])
        memo_ = {}
        for seq, b, o, node, a in s.loads:
            if node in nodes:
                lkeys.setdefault(gr.norm(node, k, memo_), {})[k] = seq
    smin = {t: min(st[0] for st in groups[t]) for t in groups}
    smax = {t: max(st[0] for st in groups[t]) for t in groups}
    ldist = {}
    for key, per_g in lkeys.items():
        dl = None
        for d in range(1, GN):
            if all(smax[t] < per_g[t + d] for t in range(GN - d) if t + d in per_g):
                dl = d; break
        fl = 0
        for u, sq in per_g.items():
            for t in range(u + 1, GN):
                if smin[t] < sq:
                    fl = max(fl, t - u)
        ldist[key] = (dl or GN, fl)
    check_run(s, groups)
    if late:
        print('%s: groups %s load after their first store (checked at run time)' % (name, sorted(late)), file=sys.stderr)

    def groups_of(sym):
        grp_ = Groups(sym, cfg.get('step', {}))
        out = {}
        for st in sym.stores:
            k = grp_.store_group(st)
            if k is not None:
                out.setdefault(k, []).append(st)
        return grp_, out
    # other bone counts: the same groups for counts with as many groups; one
    # group more or less moves only the last group's own code
    for n_ in [per * GN - x for x in range(1, per)] + [per * (GN + 1), per * (GN - 1)]:
        s2 = Sym2(ins, mod)
        s2.run({cnt: (n_, 0, 0, 0)})
        gr2, g2 = groups_of(s2)
        ng2 = (n_ + per - 1) // per
        check_run(s2, g2)
        if sorted(g2) != list(range(ng2)):
            sys.exit('%s: %d bones do not make %d groups' % (name, n_, ng2))
        for k in g2:
            sk = gr2.signature(g2[k], k)
            want = sig[GN - 1] if (last and k == ng2 - 1) else sig[ref]
            if not sig_eq(sk, want, k == 0 and not (last and k == ng2 - 1)):
                sys.exit('%s: with %d bones group %d is not the same graph' % (name, n_, k))

    def rel_graph(grp):
        rel = G()
        bmemo = {}

        def build(key):
            if key in bmemo:
                return bmemo[key]
            if key[0] == 'op':
                r = rel.mk('op', key[1], key[2], tuple(build(x) for x in key[3]))
            elif key[0] in ('aff', 'ld'):
                r = rel.mk(key[0], build(key[1]), key[2])
            else:
                r = rel.mk(*key)
            bmemo[key] = r
            return r
        memo = {}
        outs = []
        sseq = []
        for seq, b, o, v, kd, a in sorted(groups[grp], key=lambda x: x[0]):
            bn = build(gr.norm(b, grp, memo)) if b is not None else None
            outs.append((bn, o - gr.step.get(b, 0) * grp, build(gr.norm(v, grp, memo)), kd))
            sseq.append(seq)
        # for each load of the group: how many of its own stores come before it (SPU order)
        before = {}
        dist = {}
        for seq, b, o, node, a in s.loads:
            key = gr.norm(node, grp, memo)
            rn = bmemo.get(key)
            if rn is not None:
                before[rn] = max(before.get(rn, 0), sum(1 for x in sseq if x < seq))
                if key in ldist:
                    dist[rn] = ldist[key]
        steps = {}
        for n0, sd in gr.step.items():
            if sd:
                steps[build(gr.norm(n0, grp, {}))] = sd
        return rel, outs, steps, before, dist
    mode = cfg.get('mode', 'tag')
    if mode != 'tag':
        sys.exit('only tag mode here')

    def block(grp, prefix, ind_hoist):
        rel, outs, steps, before, dist = rel_graph(grp)
        e = Emit2(rel, name, steps, mode, prefix)
        body, ldaddr = e.gen(outs, None)
        B = list(body)
        if len(outs) > 250:
            sys.exit('%s: too many stores per group for the rank byte' % name)
        for rank, (bn, o, v, kd) in enumerate(outs):
            sd = steps.get(bn, 0)
            fn = 'kt_st4' if kd == 'q' else 'kt_stw4'
            if sd:
                B.append('        %s(ls, jr, W0L(%s) + %d + g0 * %du, %du, %s, g0, nl, %d, &bad);' % (fn, e.var[bn], o, sd, sd, e.var[v], rank))
            else:
                B.append('        %sx(ls, jr, %s, %d, %s, g0, nl, %d, &bad);' % (fn, e.var[bn], o, e.var[v], rank))
        for kind, n, b, off, sd in ldaddr:
            rl = before.get(n, 0)
            dl, fl = dist.get(n, (D, F))
            if kind == 's':
                B.append('        kt_chk4(jr, W0L(%s) + %d + g0 * %du, %du, g0, nl, %d, %d, %d, &bad);' % (e.var[b], off, sd, sd, rl, dl, fl))
            elif kind == 'x':
                B.append('        kt_chkx(jr, %s, %d, g0, nl, %d, %d, %d, &bad);' % (e.var[b], off, rl, dl, fl))
            else:
                B.append('        kt_chk1(jr, W0L(%s) + %d, g0, nl, &bad);' % (e.var[b], off))
        return e.hoist, B, len(e.var), len(ldaddr), len(outs)
    L = ['/* %s: SPU function 0x%s, four groups of the loop per register (kwide2.py, %s mode) */' % (name, cfg['lo'], mode),
         'static KNOINL int %s(u128* g, uint8_t* ls, KJournal* jr)' % name, '{', '    (void)jr;']
    L.append('    const uint32_t N = W0(GL(%d));' % cnt)
    L.append('    const uint32_t NG = %s;' % cfg['groups_c'])
    L.append('    const uint32_t SP = W0(GL(1));')
    L.append('    if (NG > 0x3FFFF / 16 || NG < %d) return 0;' % cfg.get('min_groups', 0))
    h, B, nn, nld, nst = block(ref, 'n', '    ')
    L += h
    L.append('    int bad = 0;')
    for seq, b, o, v, kd, a in glob:
        L.append('    kt_stq(ls, jr, SP + (%d), GL(%d), KT_OUTSIDE, &bad);' % (o, s.g.nodes[v][1]))
    L.append('    const uint32_t NW = NG - %d;          /* groups of the loop body */' % (1 if last else 0))
    L.append('    for (uint32_t g0 = 0; g0 < NW && !bad; g0 += 4) {')
    L.append('        const int nl = NW - g0 < 4 ? (int)(NW - g0) : 4;')
    L += B
    L.append('    }')
    if last:
        h2, B2, nn2, _, _ = block(GN - 1, 't', '    ')
        L.append('    if (!bad) {                          /* the last group, as the epilogue does it */')
        L.append('        const uint32_t g0 = NG - 1; const int nl = 1;')
        L += ['    ' + x for x in h2]
        L += B2
        L.append('    }')
    L.append('    return !bad;')
    L.append('}')
    with open(outp, 'a') as out:
        out.write('\n'.join(L) + '\n\n')
    print('%s: %d nodes per group, %d loads, %d stores%s' % (name, nn, nld, nst, ', last group apart' if last else ''), file=sys.stderr)


if __name__ == '__main__':
    main()
