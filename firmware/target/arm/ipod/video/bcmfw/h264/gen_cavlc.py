#!/usr/bin/env python3
# This program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public License
# as published by the Free Software Foundation; either version 2
# of the License, or (at your option) any later version.
#
# This software is distributed on an "AS IS" basis, WITHOUT WARRANTY OF ANY
# KIND, either express or implied.
"""Generate bcmfw/h264/cavlc_vc2.S: h264_residual for the VideoCore II core,
the same function as cavlc.c's, which the host and the tests keep as the
reference.  The reader's state, the macroblock's and the block's stay in
registers from the first block to the last, and most levels and every
coeff_token, total_zeros and run_before come from one look into a table.

Registers, the whole macroblock long:
  r7   the stream's next bits, the first at the top
  r8   16 less how many of them are valid: at 0 or more a refill of 16 is due,
       after which there are 17 at least, enough for any word read at once
  r9   the next byte to load; r15 the last place where two are left
  r14  struct h264_mb
  r16  m->coded, r17 m->dconly
  r19  total_zeros' rows, r20 the scan, r21 what scales a DC (0: no DC here),
  r6   the most coefficients: of the blocks at hand
A block (blk): in r5 the rows of its coeff_token's table, r10 its
coefficients, r18 its bit; out r4 TotalCoeff; r0-r5 and r11-r13 are lost.

Usage: gen_cavlc.py [--check]"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gen_tables as G  # noqa: E402

# struct h264_mb (h264_int.h; cavlc.c asserts them)
MB_CBP, MB_QP, MB_QPC, MB_NZ, MB_NZC = 20, 24, 28, 44, 88
MB_COEF, MB_DC, MB_CODED, MB_DCONLY, MB_DQ = 448, 1216, 1248, 1252, 1280
C_SIZE, NZ_NA = 44, 64
# struct h264_bits
B_BUF, B_POS, B_SIZE, B_CACHE, B_N = 0, 4, 8, 12, 16
# the stack: levels (TotalCoeff of an unused word is 63), then
S_LEVEL, S_BP, S_CBP, S_END, FRAME = 0, 136, 140, 144, 148

TOKEN_BAD = 63 << 8 | 1


def cache(x, y):
    return (y + 1) * 8 + x + 4


# ---- Tables ---------------------------------------------------------------

def token_table(cw):
    """32 rows by the position of the top bit set, then the entries, one array:
    row = index of an entry << 5 | shift, index + (bits >> shift) is the
    word's: length | trailing ones << 5 | TotalCoeff << 8."""
    lzmax, rows, entries = G.build(cw)
    out = [rows[min(31 - m, lzmax)] + (32 << 5) for m in range(32)]
    for e in entries:
        n, v = e >> 8, e & 0xff
        out.append(TOKEN_BAD if e == G.INVALID else n | (v & 3) << 5 | (v >> 2) << 8)
    assert max(out[:32]) < 65536
    return out


def token_fixed():
    """nC of 8 and more: six bits, xxxxyy = TotalCoeff - 1, trailing ones"""
    out = [32 << 5 | 26] * 32
    for v in range(64):
        tc, t1 = (v >> 2) + 1, v & 3
        if v == 3:
            tc = t1 = 0
        out.append(TOKEN_BAD & ~31 | 6 if t1 > tc else 6 | t1 << 5 | tc << 8)
    return out


def zeros_table(lens, bits):
    """A row for each TotalCoeff from 0 (there unused), then the entries, the
    same way: length | total_zeros << 8 (255: an unused word)"""
    rows, data, n = [0], [], len(lens) + 1
    for t in range(len(lens)):
        cw = G.codes(lens[t], bits[t], False)
        L = max(len(c) for c, _ in cw)
        tab = [255 << 8 | 1] * (1 << L)
        for c, v in cw:
            pad = L - len(c)
            for k in range(1 << pad):
                tab[int(c, 2) << pad | k] = len(c) | v << 8
        rows.append((n + len(data)) << 5 | (32 - L))
        data += tab
    assert max(rows) < 65536
    return rows + data


def level(code):
    v = (code + 2) >> 1
    return (-v if code & 1 else v) & 0xffff


# One level of a block: level | length << 16 | the next table's offset from
# this one << 21; 0 for a word that isn't here.  A table for each suffixLength
# from 1, by the next 7 bits, and before them the first level's: by the
# position of the top bit set while suffixLength is 0, without and with three
# trailing ones, and by 7 bits for 1.
LEVELS = [('first', 32), ('first3', 32), ('first1', 128)] + \
         [('level%d' % n, 128) for n in range(1, 7)]
OFFSET = {}
for _n, _k in LEVELS:
    OFFSET[_n] = sum(4 * k for n, k in LEVELS[:len(OFFSET)])


def level_entry(name, code, length, sl):
    """sl: suffixLength once it is not 0"""
    to = 'level%d' % min(6, sl + (code >= 3 << sl))
    off = OFFSET[to] - OFFSET[name]
    assert 0 <= off < 2048 and length < 32
    return level(code) | length << 16 | off << 21


def level_tables():
    out = []
    for name, n in LEVELS:
        for i in range(n):
            e = 0
            if n == 32:
                lz = 31 - i
                if lz < 14:
                    e = level_entry(name, lz + (0 if name == 'first3' else 2), lz + 1, 1)
            elif i:
                sl = 1 if name == 'first1' else int(name[5:])
                lz = 7 - i.bit_length()
                length = lz + 1 + sl
                if length <= 7:
                    suffix = (i >> (7 - length)) & ((1 << sl) - 1)
                    e = level_entry(name, (lz << sl) + suffix + 2 * (name == 'first1'),
                                    length, sl)
            out.append(e)
    return out


def ones_table():
    """The three next bits as trailing ones' signs: three levels, four apart"""
    out = []
    for i in range(8):
        out += [0xffff if i >> (2 - k) & 1 else 1 for k in range(3)] + [0]
    return out


def runs_table():
    """run_before by 8 * zerosLeft + the next three bits: length << 4 | run"""
    out = [0] * 8
    for zl in range(6):
        for i in range(8):
            for c, v in G.codes(G.RB_LEN[zl], G.RB_BITS[zl], False):
                if format(i, '03b').startswith(c):
                    out.append(len(c) << 4 | v)
    assert len(out) == 56
    return out


def tables():
    t = ['', '    .section .rodata']

    def data(name, kind, v, align, glob=False):
        t.append('    .align %d' % align)
        t.append('%s:' % name)
        for i in range(0, len(v), 8):
            t.append('    .%s %s' % (kind, ', '.join(str(x) for x in v[i:i + 8])))

    toks = []
    for k in range(3):
        data('cv_token%d' % k, 'short', token_table(G.codes(G.CT_LEN[k], G.CT_BITS[k])), 2)
    data('cv_token3', 'short', token_fixed(), 2)
    data('cv_token_cdc', 'short', token_table(G.codes(G.CDC_LEN, G.CDC_BITS)), 2)
    # by the left and upper blocks' TotalCoeff added up (9.2.1)
    for s in range(2 * NZ_NA + 1):
        nc = (s + 1) >> 1 if s < NZ_NA else s - NZ_NA if s < 2 * NZ_NA else 0
        toks.append('cv_token%d' % (0 if nc < 2 else 1 if nc < 4 else 2 if nc < 8 else 3))
    data('cv_tokens', 'word', toks, 2)
    data('cv_zeros', 'short', zeros_table(G.TZ_LEN, G.TZ_BITS), 2)
    data('cv_zeros_cdc', 'short', zeros_table(G.TZC_LEN, G.TZC_BITS), 2)
    data('cv_levels', 'word', level_tables(), 2)
    data('cv_ones', 'short', ones_table(), 2)
    data('cv_runs', 'byte', runs_table(), 2)
    data('cv_scan_cdc', 'byte', [0, 1, 2, 3], 2)
    return t


# ---- Code -----------------------------------------------------------------

class Code:
    def __init__(self):
        self.out, self.late, self.n = [], [], 0

    def __call__(self, text):
        for l in text.strip('\n').split('\n'):
            l = l.split(';')[0].rstrip()
            if l.strip():
                self.out.append(l if l.endswith(':') else '    ' + l.strip())

    def refill(self, a, b, back):
        """At r8 >= 0: 16 bits more, by way of a and b; elsewhere, for the
        branch not to be taken where none are due."""
        self.n += 1
        l, main = 'cv_fill%d' % self.n, self.out
        self.out = self.late
        self('''
%(l)s:
    addcmpbgt r9, #0, r15, %(l)s_end
    ldb %(a)s, (r9)++
    ldb %(b)s, (r9)++
    lsl %(a)s, #8
    or %(a)s, %(b)s
%(l)s_have:
    lsl %(a)s, r8
    or r7, %(a)s
    add r8, #-16
    b %(back)s
%(l)s_end:                              ; one byte left or none: zeros
    sub %(b)s, r15, r9
    mov %(a)s, #0
    addcmpbne %(b)s, #1, #0, %(l)s_past
    ldb %(a)s, (r9)
    lsl %(a)s, #8
%(l)s_past:
    add r9, #2
    b %(l)s_have
''' % dict(l=l, a=a, b=b, back=back))
        self.out = main
        return l

    def flush(self):
        """What is elsewhere, here: a compare with a constant branches 256
        bytes at most"""
        self.out += self.late
        self.late = []


def block(c):
    """blk"""
    before = (c.refill('r2', 'r3', 'cv_token_done'), c.refill('r0', 'r2', 'cv_ones_done'),
              c.refill('r0', 'r2', 'cv_first_done'))
    c.flush()
    c('''
cv_first_3:
    add r5, #%d
    b cv_first_top
cv_first_1:
    add r5, r5, #%d
    lsr r0, r7, #25
    b cv_first_look
cv_first_long_near:
    b cv_first_long
cv_long_near:
    b cv_long
cv_none:
    rts
    .align 4
cv_blk:
    or r0, r7, #1
    msb r0, r0
    ldh r1, (r5+r0)
    lsr r0, r7, r1
    lsr r1, #5
    add r0, r1
    ldh r1, (r5+r0)
    lsr r4, r1, #8                      ; TotalCoeff
    bmask r2, r1, #5
    lsl r7, r2
    addcmpbge r8, r2, #0, %s
cv_token_done:
    addcmpbeq r4, #0, #0, cv_none
    lsr r1, #5
    bmask r1, #2                        ; trailing ones
    mov r11, sp
    sub r3, r4, r1                      ; the other levels
    addcmpbeq r1, #0, #0, cv_first
    lsr r0, r7, #29
    mov r2, #cv_ones
    adds8 r2, r0
    ld r0, (r2)
    st r0, (r11)
    ld r0, (r2+4)
    st r0, (r11+4)
    adds2 r11, r1
    lsl r7, r1
    addcmpbge r8, r1, #0, %s
cv_ones_done:
    addcmpbeq r3, #0, #0, cv_zero
cv_first:
    mov r5, #cv_levels
    addcmpbeq r1, #0, #3, cv_first_3
    addcmpbgt r4, #0, #10, cv_first_1
cv_first_top:
    or r0, r7, #1
    msb r0, r0
cv_first_look:
    ld r0, (r5+r0)
    addcmpbeq r0, #0, #0, cv_first_long_near
    sth r0, (r11)++
    lsr r2, r0, #16
    bmask r2, #5
    lsl r7, r2
    lsr r0, #21
    add r12, r5, r0
    addcmpbge r8, r2, #0, %s
cv_first_done:
    addcmpbeq r3, #-1, #0, cv_zero
cv_level:
    lsr r0, r7, #25
    ld r0, (r12+r0)
    addcmpbeq r0, #0, #0, cv_long_near
    sth r0, (r11)++
    lsr r2, r0, #16
    bmask r2, #5
    lsl r7, r2
    lsr r0, #21
    add r12, r0
    addcmpbge r8, r2, #0, %s
cv_level_done:
    addcmpbne r3, #-1, #0, cv_level
cv_zero:
    mov r12, #0                         ; total_zeros
    addcmpbge r4, #0, r6, cv_zero_done
    mov r2, r19
    ldh r0, (r2+r4)
    lsr r1, r7, r0
    lsr r0, #5
    add r0, r1
    ldh r0, (r2+r0)
    bmask r1, r0, #5
    lsl r7, r1
    lsr r12, r0, #8
    addcmpbge r8, r1, #0, %s
cv_zero_done:
    add r0, r12, r4
    addcmpbgt r0, #0, r6, cv_blk_bad
    mov r11, sp
    addcmpbeq r4, #0, #1, cv_one
    or r16, r16, r18
    bic r17, r17, r18
    add r13, r20, r0                    ; past the last one's place
    mov r3, r4
    addcmpbeq r12, #0, #0, cv_rest
    mov r5, #cv_runs
cv_run:
    add r13, #-1
    ldb r0, (r13)
    ldh r1, (r11)++
    sth r1, (r10+r0)
    addcmpbeq r3, #-1, #0, cv_ret
    addcmpbgt r12, #0, #6, cv_run_long
    lsr r0, r7, #29
    adds8 r0, r12
    ldb r0, (r5+r0)
    bmask r1, r0, #4
    lsr r0, #4
cv_run_got:
    lsl r7, r0
    sub r13, r1
    sub r12, r1
    addcmpbge r8, r0, #0, %s
cv_run_done:
    addcmpbgt r12, #0, #0, cv_run
    addcmpblt r12, #0, #0, cv_blk_bad
cv_rest:
    add r13, #-1
    ldb r0, (r13)
    ldh r1, (r11)++
    sth r1, (r10+r0)
    addcmpbne r3, #-1, #0, cv_rest
cv_ret:
    rts
''' % ((OFFSET['first3'], OFFSET['first1']) + before + (c.refill('r0', 'r2', 'cv_level_done'),
                 c.refill('r0', 'r1', 'cv_zero_done'), c.refill('r0', 'r1', 'cv_run_done'))))
    c.flush()
    c('''
cv_blk_bad:
    b cv_bad

cv_one:                                 ; one coefficient, often the DC
    or r16, r16, r18
    bic r17, r17, r18
    add r13, r20, r12
    ldb r0, (r13)
    ldh r1, (r11)
    sth r1, (r10+r0)
    addcmpbne r12, #0, #0, cv_ret
    mov r0, r21
    addcmpbeq r0, #0, #0, cv_ret
    mul r1, r0
    sth r1, (r10)
    or r17, r17, r18
    rts

cv_run_long:                            ; more than 6 zeros left
    lsr r0, r7, #29
    addcmpbeq r0, #0, #0, cv_run_longer
    rsub r1, r0, #7
    mov r0, #3
    b cv_run_got
cv_run_longer:
    or r0, r7, #1
    msb r0, r0
    rsub r0, r0, #31
    add r1, r0, #4
    add r0, #1
    addcmpbgt r1, #0, r12, cv_blk_bad       ; every word longer than 11 bits too
    b cv_run_got
''')
    # a level the tables haven't, in two steps: the prefix, then the suffix
    c('''
cv_long:
    mov r5, r12
    mov r0, #cv_levels+%d
    sub r5, r0
    lsr r5, #9
    add r5, #1                          ; suffixLength
    mov r13, #0
    b cv_long_any
cv_first_long:
    mov r0, #cv_levels+%d
    mov r13, #2                         ; fewer than three trailing ones
    mov r1, #0
    addcmpblt r5, #0, r0, cv_first_long_got
    mov r13, #0
    addcmpbeq r5, #0, r0, cv_first_long_got
    mov r13, #2
    mov r1, #1
cv_first_long_got:
    mov r5, r1
    mov r12, #cv_levels+%d
cv_long_any:
    or r0, r7, #1
    msb r0, r0
    rsub r0, r0, #31                    ; level_prefix
    addcmpbgt r0, #0, #15, cv_long_bad       ; not Baseline
    lsl r7, r0
    lsl r7, #1
    add r8, r0
    addcmpbge r8, #1, #0, %s
cv_prefix_done:
    mov r1, r5                          ; the suffix's bits
    mov r2, r0
    lsl r2, r5
    addcmpblt r0, #0, #14, cv_suffix
    addcmpbeq r0, #0, #15, cv_prefix_15
    addcmpbne r5, #0, #0, cv_suffix
    mov r1, #4
    b cv_suffix
cv_prefix_15:
    mov r1, #12
    addcmpbne r5, #0, #0, cv_suffix
    add r2, #15
cv_suffix:
    addcmpbeq r1, #0, #0, cv_suffix_done
    rsub r0, r1, #31
    lsr r0, r7, r0
    lsr r0, #1
    add r2, r0
    lsl r7, r1
    addcmpbge r8, r1, #0, %s
cv_suffix_done:
    add r2, r13                         ; levelCode
    add r0, r2, #2
    lsr r0, #1
    btst r2, #0
    beq cv_long_sign
    neg r0, r0
cv_long_sign:
    sth r0, (r11)++
    addcmpbne r5, #0, #0, cv_long_next
    mov r5, #1
cv_long_next:
    mov r0, #3
    lsl r0, r5
    addcmpblt r2, #0, r0, cv_level_done
    addcmpbeq r5, #0, #6, cv_long_done
    add r12, r12, #512
cv_long_done:
    b cv_level_done
cv_long_bad:
    b cv_bad
''' % (OFFSET['level1'], OFFSET['first3'], OFFSET['level1'],
       c.refill('r1', 'r2', 'cv_prefix_done'), c.refill('r0', 'r1', 'cv_suffix_done')))
    c.flush()


def site(c, nz, blk, bit=True):
    """The block blk, whose TotalCoeff goes to offset nz"""
    c('''
    ldb r0, (r14+%d)
    ldb r1, (r14+%d)
    add r0, r1
    mov r2, #cv_tokens
    ld r5, (r2+r0)
    add r10, r14, #%d
    mov r18, #%d
    bl cv_blk
    stb r4, (r14+%d)
''' % (nz - 1, nz - 8, MB_COEF + 32 * blk, 1 << blk, nz))


def chroma_dc(c, k):
    c('''
    mov r5, #cv_token_cdc
    add r10, r14, #%d
    bl cv_blk
    addcmpbeq r4, #0, #0, cv_cdc%d_done
    ldsh r0, (r10)
    ldsh r1, (r10+2)
    ldsh r2, (r10+4)
    ldsh r3, (r10+6)
    mov r4, #0
    st r4, (r10)
    st r4, (r10+4)
    add r4, r0, r1
    sub r0, r1
    add r1, r2, r3
    sub r2, r3
    sub r3, r4, r1
    add r4, r1
    sub r1, r0, r2
    add r0, r2
    ld r5, (r14+%d)                     ; QP'C
    lsl r5, #6
    add r5, r14
    ldh r5, (r5+%d)
    mov r12, #32767
    mov r13, #-32768
''' % (MB_DC, k, MB_QPC, MB_DQ))
    for i, reg in enumerate(('r4', 'r0', 'r3', 'r1')):
        b = 16 + 4 * k + i
        c('''
    mul %(r)s, r5
    asr %(r)s, #1
    addcmpbeq %(r)s, #0, #0, cv_cdc%(k)d_%(i)d
    min %(r)s, r12
    max %(r)s, %(r)s, r13
    sth %(r)s, (r14+%(o)d)
    mov r2, #%(bit)d
    or r16, r16, r2
    or r17, r17, r2
cv_cdc%(k)d_%(i)d:
''' % dict(r=reg, k=k, i=i, o=MB_COEF + 32 * b, bit=1 << b))
    c('cv_cdc%d_done:' % k)


def residual(c):
    c('''
    .align 4
    .global h264_residual
h264_residual:
    push r6-r14, lr
    add sp, #-%(FRAME)d
    mov r14, r1
    mov r16, #0
    mov r17, #0
    ld r3, (r14+%(MB_CBP)d)
    or r1, r3, r2
    cmp r1, #0
    beq cv_nothing
    st r0, (sp+%(S_BP)d)
    st r3, (sp+%(S_CBP)d)
    ld r1, (r0)
    ld r9, (r0+%(B_POS)d)
    add r9, r1
    ld r15, (r0+%(B_SIZE)d)
    add r15, r1
    add r15, #-2
    ld r7, (r0+%(B_CACHE)d)
    ld r8, (r0+%(B_N)d)
    rsub r8, r8, #16
    ld r0, (r14+%(MB_QP)d)
    lsl r0, #6
    add r0, r14
    ldh r0, (r0+%(MB_DQ)d)
    mov r21, r0
    mov r19, #cv_zeros
    mov r20, #h264_zigzag4x4
    mov r6, #16
    addcmpblt r8, #0, #0, cv_ready
''' % globals())
    # the C readers leave any number of bits: 17 at least from here on
    c('    b %s' % c.refill('r0', 'r1', 'cv_ready_again'))
    c('''
cv_ready_again:
    addcmpblt r8, #0, #0, cv_ready
    b %s
cv_ready:
    addcmpbeq r2, #0, #0, cv_luma
''' % c.refill('r0', 'r1', 'cv_ready'))
    nz0 = MB_NZ + cache(0, 0)
    c('''
    st r15, (sp+%d)                     ; Intra_16x16: its DC first
    ldb r0, (r14+%d)
    ldb r1, (r14+%d)
    add r0, r1
    mov r2, #cv_tokens
    ld r5, (r2+r0)
    add r10, r14, #%d
    mov r18, #0
    mov r21, #0
    bl cv_blk
    mov r6, #15
    add r20, r20, #1
    addcmpbeq r4, #0, #0, cv_luma
    mov r0, r14
    bl h264_luma_dc
    mov r16, r0
    mov r17, r0
    ld r15, (sp+%d)
cv_luma:
''' % (S_END, nz0 - 1, nz0 - 8, MB_DC, S_END))
    for k in range(4):
        r0 = (k & 1) * 2 + (k & 2) * 4
        n = [MB_NZ + cache((r0 & 3) + i, (r0 >> 2) + j) for j in (0, 1) for i in (0, 1)]
        c('''
    ld r3, (sp+%d)
    btst r3, #%d
    beq cv_empty%d
''' % (S_CBP, k, k))
        for b4 in range(4):
            site(c, n[b4], r0 + (b4 & 1) + (b4 & 2) * 2)
        main, c.out = c.out, []
        c('''
cv_empty%d:
    mov r0, #0
    sth r0, (r14+%d)
    sth r0, (r14+%d)
    b cv_after%d
''' % (k, n[0], n[2], k))
        c.late, c.out = c.late + c.out, main
        c('cv_after%d:' % k)
    nzc = [[MB_NZC + C_SIZE * k + cache(i & 1, i >> 1) for i in range(4)] for k in (0, 1)]
    c('''
    ld r3, (sp+%d)
    lsr r3, #4
    cmp r3, #0
    beq cv_no_chroma_ac
    mov r6, #4
    mov r18, #0
    mov r21, #0
    mov r19, #cv_zeros_cdc
    mov r20, #cv_scan_cdc
''' % S_CBP)
    chroma_dc(c, 0)
    chroma_dc(c, 1)
    c('''
    ld r3, (sp+%d)
    btst r3, #5
    beq cv_no_chroma_ac
    mov r6, #15
    mov r19, #cv_zeros
    mov r20, #h264_zigzag4x4+1
''' % S_CBP)
    for k in range(2):
        for i in range(4):
            site(c, nzc[k][i], 16 + 4 * k + i)
    c('''
cv_end:
    mov r0, r16                         ; a store of r16 has yet to run on the chip
    st r0, (r14+%(MB_CODED)d)
    mov r0, r17
    st r0, (r14+%(MB_DCONLY)d)
    ld r3, (sp+%(S_BP)d)
    st r7, (r3+%(B_CACHE)d)
    rsub r8, r8, #16
    st r8, (r3+%(B_N)d)
    ld r0, (r3)
    sub r9, r0
    st r9, (r3+%(B_POS)d)
    lsl r9, #3
    sub r9, r8                          ; bs_overrun()
    ld r1, (r3+%(B_SIZE)d)
    lsl r1, #3
    mov r0, #0
    addcmpble r9, #0, r1, cv_leave
cv_bad:
    mov r0, #-1
cv_leave:
    add sp, #%(FRAME)d
    pop r6-r14, pc
cv_no_chroma_ac:
    mov r0, #0
''' % globals())
    for k in range(2):
        c('''
    sth r0, (r14+%d)
    sth r0, (r14+%d)
''' % (nzc[k][0], nzc[k][2]))
    c('    b cv_end')
    c('''
cv_nothing:                             ; every TotalCoeff is 0
    mov r0, #0
    st r0, (r14+%d)
    st r0, (r14+%d)
''' % (MB_CODED, MB_DCONLY))
    for y in range(4):
        c('    st r0, (r14+%d)' % (MB_NZ + cache(0, y)))
    for k in range(2):
        c('''
    sth r0, (r14+%d)
    sth r0, (r14+%d)
''' % (nzc[k][0], nzc[k][2]))
    c('    b cv_leave')


HEADER = '''/* GENERATED by bcmfw/h264/gen_cavlc.py, which explains it: do not edit.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This software is distributed on an "AS IS" basis, WITHOUT WARRANTY OF ANY
 * KIND, either express or implied.
 */

    .syntax vc2
    .text'''


def main(argv):
    c = Code()
    residual(c)
    c.flush()
    block(c)
    text = '\n'.join([HEADER] + c.out + tables() + ['    .text', ''])
    path = os.path.join(HERE, 'cavlc_vc2.S')
    if '--check' in argv:
        ok = os.path.exists(path) and open(path).read() == text
        print('gen_cavlc: %s' % ('up to date' if ok else 'stale'))
        return not ok
    with open(path, 'w') as f:
        f.write(text)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
