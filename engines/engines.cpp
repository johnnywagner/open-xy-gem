// Synthlab engines: resonator, additive, barcode, ether, twist, gem (docs/ENGINES.md for what each knob does).
// Each one: a control routine once per 64-sample block (pitch, knob curves, coefficients, all in log2 through
// one exp2 table), then short sample loops with their state in registers, as stock's voices do.
// Change anything here, then run tools/test.sh: the golden test says whether any engine's sound changed.
#include "engines.h"

// Gem's anti-alias taper for an operator at increment inc, 20 (0.5 - f/fs)^4, Q30 (barcode and gem)
static inline q31 fm_nf(u32 inc) {
    if (inc >= 0x80000000u) return 0;
    q31 u = HALF - (q31)(inc >> 1);
    return mul(sq(sq(u)), QF(0.625)) << 4;
}
#define L2_FS Q16(15.428491)            // log2(44100)
#define L2_NYQ Q16(30.728)                    // log2 of ~18.3 kHz as a phase increment, Q16
#define NYQ_CAP 0x6a000000u             // ~18.3 kHz as a phase increment
#define HALF_CAP 0x3a000000u            // ~10 kHz: the half rate's top (resonator)
#define ADDITIVE_CAP 0x33ac0000u  // ~8.9 kHz: additive's, two semitones under (additive_set)

static void zero(void *p, int bytes) {
    u32 *w = (u32 *)p;
    for (int i = 0; i < bytes / 4; ++i) w[i] = 0;
}
// The segment of a knob split into n equal parts, and the fraction inside it (clamped at the top).
INL int seg_of(q31 v, int n, q31 *frac) {
    int i = stepn(v, n);
    if (i >= n) { *frac = Q1; return n - 1; }
    *frac = stepfrac(v, n);
    return i;
}
// sqrt(eps) for a ring time, as eps_t60 gives eps.
INL q31 sqrt_eps_t60(i32 t60) { return (q31)exp2s((Q16(18.36) - t60 + Q16(31)) >> 1, 0); }
// A half-sine mallet: increment and amplitude for a hit lasting 2^l2t seconds, its area held.
INL void mallet(i32 l2t, q31 level, u32 *inc, q31 *amp) {
    *inc = exp2s(Q16(32) - l2t - L2_FS, 0);                  // (at the half rate)
    if (*inc > 0x2aaaaaaau) *inc = 0x2aaaaaaau;              // at least three samples, or the pulse falls between them
    *amp = mul(mul(QF(0.9), (q31)*inc), level);
}

#define NOINL static __attribute__((noinline))
// To the output rate: the half-band's two allpass paths at the half rate (each 2 first-order sections; old Resonator's),
// the even outputs from one, the odd from the other. Worked at half scale, so no state overflows.
static const q31 HB_C[4] = { 291422081, 914074010, 1498467125, 1944787603 };
// (Q4 1: the input is at a quarter scale, as resonator sums it, so it is doubled, saturating, where the others are halved;
// Q4 2: at half scale already, as ether sums it.)
template <int Q4> NOINL q31 half_up(Half *z, const q31 *in, q31 *out) {
    q31 pk = 0;
    q31 h = z->h, a0 = z->a0, a1 = z->a1, b0 = z->b0, b1 = z->b1;
    const q31 c0 = HB_C[0], c1 = HB_C[1], c2 = HB_C[2], c3 = HB_C[3];
    for (int n = HB; n; --n) {
        const q31 s = Q4 == 1 ? adds(in[0], in[0]) : Q4 == 2 ? in[0] : in[0] >> 1; ++in;
        const q31 t0 = adds(mul(c0, subs(s, a0)), h), t1 = adds(mul(c2, subs(t0, a1)), a0);   // (saturating: a full-scale
        const q31 u0 = adds(mul(c1, subs(s, b0)), h), u1 = adds(mul(c3, subs(u0, b1)), b0);   // pulse swings the states past it)
        h = s; a0 = t0; a1 = t1; b0 = u0; b1 = u1;
        if (Q4 == 1) { out[0] = t1; out[1] = u1; out += 2;   // (rounded and doubled after: rs_pass, from the peak)
            const q31 ax = t1 ^ (t1 >> 31), ay = u1 ^ (u1 >> 31); pk = ax > pk ? ax : pk; pk = ay > pk ? ay : pk; continue; }
        out[0] = adds(t1, t1); out[1] = adds(u1, u1); out += 2;
    }
    z->h = h; z->a0 = a0; z->a1 = a1; z->b0 = b0; z->b1 = b1;
    return pk;
}
// ----------------------------------------------------------------------------
// 6. gem: struck metal, two inharmonic modulators. cut, polish, clang, shine.
// ----------------------------------------------------------------------------
// A sine at the note phase-modulated by two sines at once, their ratios taken from real metal bodies:
// cut steps (six equal ranges of the knob), darkest to brightest, through a church bell, a plate, a wine glass, a free bar, a tubular chime and a glass
// rod (the ratios below). Two modulators beat against each other, so the sidebands crowd into a dense, clanging,
// inharmonic shimmer. Polish is how deep they go (a dull, near-pure tone to a bright, roaring metal: 0.1 to 3 radians).
// Clang adds depth as Hollow's scan does. Shine feeds the second modulator from the first and the first from itself:
// from smooth to a hissing, grinding edge. All three work the same way: to 50 a held amount, rising; past 50 it starts
// at the full amount at each hit and falls away (60 dB in 12 s at 51 to about 74 ms at 99, evenly in octaves),
// velocity scaling it. A quiet sine at the note, held a quarter of the way, keeps it centred. Gem's taper
// keeps it from aliasing up high.
// The six bodies' two ratios (log2, Q16), darkest to brightest: trillion, a church bell (1.19, 2.51); trapeze, a plate (1.59, 2.67);
// emerald, a wine glass (2.32, 4.25); penta, a free bar (2.76, 5.40); hepta, a tubular chime (3.46, 5.83); octa, a glass rod
// (4.21, 7.38). Each nudged (tools/measure/gem_nudge.cpp) halfway to where its sidebands' own pitch lands on the note,
// which keeps more of the metal than going all the way: the bell -175, +200 cents, the plate -50, -50, the bar -100, +75, the
// chime 0, +25, the rod -60, -30. The glass is the exception: tuned by ear, brighter, to 2.53, 4.50 (written as +407, +703 cents
// over the tuning fork's 2, 3 it replaced).
#define ALY_C(r, c) (r + (i32)((c) / 1200.0 * 65536))
// ALY_R_CONST is const (ops.h); tools/measure/gem_nudge.cpp makes it writable to try other ratios.
static ALY_R_CONST i32 ALY_R[6][2] = {
    { ALY_C(Q16(0.251), -175), ALY_C(Q16(1.328), 200) }, { ALY_C(Q16(0.672), -50), ALY_C(Q16(1.417), -50) }, { Q16(1) + 22228, Q16(1.585) + 38393 },
    { Q16(1.4635) - 5461, Q16(2.434) + 4096 }, { ALY_C(Q16(1.791), 0), ALY_C(Q16(2.544), 25) }, { Q16(2.074) - 3276, Q16(2.884) - 1638 } };

// A fall that starts at v: the factor a sample, for a knob past 50 (60 dB in 12 s at 51 .. about 74 ms at 99).
INL q31 gem_fall(q31 k, i32 span) { return Q1 - (q31)exp2s(Q16(14.5712) + mul(span, (k - HALF) << 1), 0); }
// J0 of 2 pi c, c in cycles from 0 in 32nds (to 2.53 cycles, 15.9 radians), Q31: the carrier's share under phase modulation
static const q31 J0T[82] = {
    2147483647, 2126835406, 2065485970, 1965202126, 1828865608, 1660380950, 1464550839, 1246923168,
    1013614892, 771118601, 526098248, 285180839, 54750981, -159244933, -351478487, -517397129,
    -653355101, -756713318, -825905144, -860466221, -861027720, -829273649, -767864052, -680327103,
    -570924097, -444492269, -306271047, -161717859, -16319926, 124591487, 256018032, 373456519,
    473041059, 551660527, 607047655, 637837115, 643591066, 624791792, 582802229, 519796290,
    438661932, 342880838, 236389355, 123425938, 8370736, -104416818, -210756579, -306796808,
    -389148633, -455001246, -502214001, -529382449, -535876330, -521848596, -488215575, -436609464,
    -369305296, -289125446, -199325511, -103466009, -5274848, 91494283, 183202298, 266458734,
    338244550, 396019319, 437809078, 462271825, 468738570, 457228713, 428439538, 383710539,
    324964240, 254625995, 175526045, 90787674, 3705834, -82379134, -164207893, -238723911,
    -303186148, -355268537,
};
INL q31 j0_of(i32 c16) {                                      // c16: cycles, Q16
    if (c16 < 0) c16 = -c16;                                  // J0 is even (a depth a hair under 0 read before the table)
    i32 u = c16 << 5; if (u >= Q16(80)) u = Q16(80) - 1;
    int i = u >> 16; q31 f = (u & 0xffff) << 15;
    return J0T[i] + mul(J0T[i + 1] - J0T[i], f);
}
// The note held under the metal (a quarter of the level): the carrier's own part under the two modulators is J0(b1) J0(b2) (the
// feedback aside), so a sine at the note tops it up to that share of the whole, and the level is brought back to what it was. The
// sidebands are left as they are: only the note under them grows.
static void gem_anchor(q31 d, q31 n1, q31 n2, q31 *extra, q31 *norm) {
    *extra = 0; *norm = Q1;
    const i32 sh = Q16(0.25);
    q31 J = mul(j0_of(mul(d, n1) >> 14), j0_of(mul(d, n2) >> 15));
    q31 c0 = mul(J, QF(0.875)) + QF(0.125), sb = mul(QF(0.765625), Q1 - sq(J));   // the note's amplitude, the sidebands' power
    i32 r16 = (i32)(((u32)sh << 15) / (u32)((Q16(1) - sh) >> 1));   // s / (1 - s), Q16, to 1.5
    q31 A = mul(sqrt_q31(sb), sqrt_q31(r16 << 14));            // the note's amplitude wanted, sqrt(r sb), over sqrt 2
    A = A >= QF(0.7071) ? Q1 : mul(A, QF(0.7071)) << 1;       // times sqrt 2 (2 x 0.7071), to 1 at most
    q31 ac = c0 < 0 ? -c0 : c0;
    if (A <= ac) return;
    *extra = c0 < 0 ? -(A - ac) : A - ac;
    q31 T = (sb >> 1) + (sq(ac) >> 1), T2 = (sb >> 1) + (sq(A) >> 1);   // halved: both to 2
    Recip rt = recip(T2 > 0x10000 ? T2 : 0x10000);
    q31 q = sat_shl(mul(T, rt.m), rt.sh + 2 > 15 ? 15 : rt.sh + 2);   // T / T2, under 1
    *norm = sqrt_q31(q);
}
// The two modulators into buffers, the first feeding back on itself and into the second; F their feedback, ramped by dF a sample,
// their increments by di1, di2 when GL (a cut step or a bend glides across the block; else they hold).
template <bool GL> NOINL void gem_mods(Gem *s, u32 i1, u32 i2, i32 di1, i32 di2, q31 F, q31 dF, q31 *o1, q31 *o2) {
    u32 pm = s->pm, pn = s->pn;
    q31 fb = s->fb;
    for (int n = BLOCK; n; --n) {
        const q31 m1 = sin_fast(pm + ((u32)mul(fb, F) << 1));
        fb = (fb >> 1) + (m1 >> 1);
        *o1++ = m1;
        *o2++ = sin_fast(pn + ((u32)mul(m1, F) << 1));       // the first modulator feeds the second
        pm += i1; pn += i2;
        if (GL) { i1 += di1; i2 += di2; }
        F += dF;
    }
    s->pm = pm; s->pn = pn; s->fb = fb;
}
// The carrier's phase: the note's, plus each modulator by its depth (tapered for its own pitch), the depths ramped. In place.
NOINL void gem_phase(q31 *m1p, const q31 *m2p, u32 pc, u32 inc, q31 a, q31 da, q31 b, q31 db) {
    for (int n = BLOCK; n; --n) {
        const q31 pm = ((u32)mul(*m1p, a) << 2) + ((u32)mul(*m2p++, b) << 1);
        *m1p++ = (q31)(pc + (u32)pm);
        pc += inc; a += da; b += db;
    }
}
// The carrier at those phases, its gain ramped.
NOINL void gem_car(const q31 *ph, q31 g, q31 dg, q31 *out) {
    for (int n = BLOCK; n; --n) { *out++ = mul(sin_fast((u32)*ph++), g); g += dg; }
}
// The sine at the note (two-pole, from its first two values, at a quarter scale so a peak can't wrap), its gain ramped, added in.
NOINL void gem_note(q31 y1, q31 y2, q31 c, q31 g, q31 dg, q31 *out) {
    for (int n = BLOCK / 2; n; --n) {
        out[0] += mul(y1, g) << 2; g += dg;
        y2 = (mul(c, y1) << 1) - y2;
        out[1] += mul(y2, g) << 2; g += dg;
        y1 = (mul(c, y2) << 1) - y1;
        out += 2;
    }
}
// What the note and knobs decide, worked out again only when one moves, in four parts: the note's and cut's (the
// increments and their tapers), polish's, clang's and shine's (each its held amount, by velocity, and its fall); one part a
// block, in turn with the note held under the metal (gem_anchor), so a moving knob costs a held note's block plus one.
NOINL void gem_pitch(GemK *k) {
    i32 x = note_log2inc(k->key[0]);
    k->inc = exp2s(x, 0);
    const int mi = stepn(k->key[1], 6);                       // cut: six   equal ranges, one a body (stepn floors: 5 at most),
                                                              // so the screen's 18 choices put three on each
    i32 x1 = x + ALY_R[mi][0], x2 = x + ALY_R[mi][1];
    if (x1 > L2_NYQ) x1 = L2_NYQ;
    if (x2 > L2_NYQ) x2 = L2_NYQ;
    k->i1 = exp2s(x1, 0); k->i2 = exp2s(x2, 0);
    k->n1 = fm_nf(k->i1); k->n2 = fm_nf(k->i2);
}
// polish, clang and shine: to 50 a held amount (by velocity), past 50 full at each hit and falling away, 60 dB in 12 s at 51 to
// about 74 ms at 99, evenly in octaves; each fall a block at a time (its factor a sample to the 64th: six squarings)
NOINL q31 gem_fall64(q31 p) {
    const i32 span = Q16(7.9636) - 16718;                     // the falls' range over the upper half, octaves
    q31 f = p > HALF ? gem_fall(p, span) : Q1;
    for (int i = 0; i < 6; ++i) f = sq(f);
    return f;
}
NOINL void gem_part(GemK *k, int part, q31 vs) {
    if (part == 0) gem_pitch(k);
    else if (part == 1) {                                     // polish: how deep the modulators go, 0.017 .. 0.5 cycles (0.1 .. 3
        k->ki = gem_fall64(k->key[2]);                        // radians), Q31
        k->ie = mul((q31)exp2s(Q16(-5.9) + mul(Q16(5.0), lo2(k->key[2])), 31) - (q31)exp2s(Q16(-5.9), 31), vs);
    } else if (part == 2) {                                   // clang: extra depth, as Hollow's scan
        k->kc = gem_fall64(k->key[3]);
        k->cmax = mul(QF(0.35), vs);
        k->cl = mul(k->cmax, lo2(k->key[3]));                 // (lo2: p << 1 overflowed to -1 at exactly 50)
    } else {                                                  // shine: feedback on the first modulator and the first fed
        k->kf = gem_fall64(k->key[4]);                        // into the second, up to 0.22 cycles
        k->fe = mul(mul(lo2(k->key[4]), QF(0.22)), vs);
    }
}
static void gem_render(Voice *v, const q31 *p, q31 *out) {
    Gem *s = &v->u.gem;
    GemK *k = &s->k;
    const q31 I0 = (q31)exp2s(Q16(-5.9), 31);
    const q31 vs = QF(0.5) + mul(QF(0.5), v->vel);            // (velocity sets how deep: the level is the OP-XY's)
    if (v->first) {
        k->key[0] = v->note; for (int i = 0; i < 4; ++i) k->key[i + 1] = p[i];
        for (int i = 0; i < 4; ++i) gem_part(k, i, vs);
        k->lvl = mul(QF(0.4), QF(0.92));                      // (0.92 the level velocity 0.8 gave before the OP-XY's own took it over)
        s->kw = 0;
    } else {
        if (k->key[0] != v->note || k->key[1] != p[0]) { k->key[0] = v->note; k->key[1] = p[0]; s->kw |= 1; }
        for (int i = 1; i < 4; ++i) if (k->key[i + 1] != p[i]) { k->key[i + 1] = p[i]; s->kw |= 1 << i; }
    }
    if (p[1] <= HALF || v->first) s->ie = k->ie;
    if (p[3] <= HALF || v->first) s->fe = k->fe;
    if (p[2] <= HALF) s->cl = k->cl;
    else if (v->first) s->cl = k->cmax;
    // the note held under the metal, for the depth now: every second block while the depth moves (its ramps then run two),
    // taking its turn with the parts waiting (job 4)
    const q31 dnow = I0 + s->ie + s->cl;
    if (v->first) { gem_anchor(dnow, k->n1, k->n2, &s->ex, &s->nm); s->dk = dnow; }
    else {
        const i32 w = s->kw | (dnow != s->dk && !(s->blk & 1) ? 16 : 0);
        if (w) {                                              // the next job waiting, from kr round
            int job = s->kr;
            while (!(w >> job & 1)) job = job == 4 ? 0 : job + 1;
            s->kr = job == 4 ? 0 : job + 1;
            if (job < 4) { s->kw &= ~(1 << job); gem_part(k, job, vs); s->dk = -1; }     // (the held note worked out again)
            else { gem_anchor(dnow, k->n1, k->n2, &s->ex, &s->nm); s->dk = dnow; }
        }
    }
    const u32 inc = k->inc, i1 = k->i1, i2 = k->i2;
    const q31 n1 = k->n1, n2 = k->n2, lvl = k->lvl;
    s->blk++;
    const q31 ex = s->ex, nm = s->nm;
    if (v->first) {                                           // a note's first block: the setting up only, the sound from the next
        ramp_set(&s->ax, ex); ramp_set(&s->an, nm);           // (1.45 ms later)
        s->dp = dnow; s->fp = s->fe; s->pa = mul(dnow, n1); s->pb = mul(dnow, n2); s->q1 = k->i1; s->q2 = k->i2;
        for (int n = 0; n < BLOCK; ++n) out[n] = 0;
        return;
    }
    // each block from where the last ended (dp, fp), so a knob's jump is a ramp across the block, not a step (a click)
    const q31 fe0 = s->fp, fe1 = mul(s->fe, k->kf);
    s->ie = mul(s->ie, k->ki); s->cl = mul(s->cl, k->kc); s->fe = s->fp = fe1;
    const q31 d1 = s->dp = I0 + s->ie + s->cl;
    // in passes, each with its values in registers: the two modulators, the carrier's phase, the carrier, the note
    q31 b1[BLOCK], b2[BLOCK];
    const u32 q1 = s->q1, q2 = s->q2; s->q1 = i1; s->q2 = i2;   // (from the last block's, so a cut step glides, not a kink)
    if (q1 == i1 && q2 == i2) gem_mods<false>(s, i1, i2, 0, 0, fe0, (fe1 >> 6) - (fe0 >> 6), b1, b2);
    else gem_mods<true>(s, q1, q2, ((i32)(i1 - q1)) >> 6, ((i32)(i2 - q2)) >> 6, fe0, (fe1 >> 6) - (fe0 >> 6), b1, b2);
    // each modulator's depth from where the last block left it, so a cut step (its taper n1, n2 jumps with the body) ramps
    // across the block, not a step in the carrier's phase (a click)
    const q31 a0 = s->pa, b0 = s->pb, a1 = s->pa = mul(d1, n1), b1d = s->pb = mul(d1, n2);
    gem_phase(b1, b2, s->pc, inc, a0, (a1 >> 6) - (a0 >> 6), b0, (b1d >> 6) - (b0 >> 6));
    // out = g (7/8 carrier + (1/8 + held) note) at the level, g the norm while the note is held under the metal, else 1: the
    // block's start and end, joined by a straight line
    const q31 xa0 = s->ax.v, na0 = s->an.v;
    ramp_to(&s->ax, ex); ramp_to(&s->an, nm);
    const q31 xa1 = s->ax.v + (s->ax.d << 6), na1 = s->an.v + (s->an.d << 6);
    s->ax.v = xa1; s->an.v = na1;
    const q31 g0 = xa0 ? mul(na0, lvl) : lvl, g1 = xa1 ? mul(na1, lvl) : lvl;
    const q31 A0 = mul(g0, QF(0.875)), A1 = mul(g1, QF(0.875));
    const q31 B0 = mul(g0, QF(0.125)) + mul(g0, xa0), B1 = mul(g1, QF(0.125)) + mul(g1, xa1);
    gem_car(b1, A0, (A1 >> 6) - (A0 >> 6), out);
    const q31 h2 = sq(sin_hq(inc >> 1)), c = Q1 - h2 - h2;   // cos w = 1 - 2 sin^2(w / 2)
    gem_note(sin_hq(s->pc) >> 2, sin_hq(s->pc - inc) >> 2, c, B0, (B1 >> 6) - (B0 >> 6), out);
    s->pc += inc << 6;
}

// ============================================================================
typedef void (*RenderFn)(Voice *, const q31 *, q31 *);
static const RenderFn RENDER[ENGINE_COUNT] = {
    gem_render, gem_render, gem_render, gem_render, gem_render, gem_render,
};
// Each engine's state: syn_start clears only the voice's header and that (additive's less its tables, the others are under 400 bytes).
static const int STATE_BYTES[ENGINE_COUNT] = {
    (int)sizeof(Gem), (int)sizeof(Gem), (int)sizeof(Gem), (int)sizeof(Gem), (int)sizeof(Gem), (int)sizeof(Gem),
};
SYN_API void syn_start(Voice *v, i32 engine, i32 note_q8, q31 velocity, u32 seed) {
    engine = engine < 0 || engine >= ENGINE_COUNT ? 0 : engine;
    zero(v, (int)((char *)&v->u - (char *)v) + STATE_BYTES[engine]);
    v->engine = engine;
    v->note = note_q8;
    v->vel = clampq(velocity, 0, Q1);
    v->rng = seed ? seed : 0x9e3779b9u;
    v->first = 1;
}

// Which knobs glide (a bit each, knob 1 the lowest): as stock's engines do, each continuous knob follows the host's word through
// a one-pole, a fifth of the way a block (6.5 ms, stock Wavetable's), so an LFO, a turn or a p-lock, which the OP-XY steps once a
// block, moves the sound smoothly. The three that change the sound most a step (barcode's depth and feedback, twist's res;
// KNOB_SLOW) go a tenth of the way (13.8 ms, stock Hardsync's). It takes the word at once on a note's first block, and once within 1/1024 of it, so a
// held knob is exactly the host's (and the engines' change detectors rest). The stepped knobs take it as it is, as stock's do:
// resonator's body, barcode's ratio and color, ether's light, gem's cut. Additive's are all left as they are: it takes its
// knobs once a table round (99 ms) and crossfades.
#define KNOB_SMOOTH 0xefd60eu                                 // four bits an engine, resonator's the lowest: 0xe 0x0 0x6 0xd 0xf 0xe
#define KNOB_SLOW 0x040600u                                   // of those, the slow ones: barcode 0x6, twist 0x4
SYN_API void syn_render(Voice *v, const q31 *params, q31 *out) {
    u32 sm = v->first ? 0 : KNOB_SMOOTH >> (v->engine << 2), sl = KNOB_SLOW >> (v->engine << 2);
    q31 *kp = v->kp;
    for (int i = 4; i; --i, sm >>= 1, sl >>= 1, ++kp) {
        const q31 w = clampq(*params++, 0, Q1), d = w - *kp;
        if (UNLIKELY(d != 0))                                 // (a held knob: nothing to do)
            *kp = sm & 1 && (u32)d + (1u << 21) >= (1u << 22) ? *kp + mul(d, sl & 1 ? QF(0.1) : QF(0.2)) : w;
    }
    RENDER[v->engine](v, v->kp, out);
    v->first = 0;
}

SYN_API i32 syn_voice_size(void) { return (i32)sizeof(Voice); }
// log2 of x > 0, Q16: the top bit by a binary search, then the place in EXP2T (2^(i/256), Q30) by another, and a straight
// line inside that 1/256 octave (good to a unit of Q16).
static i32 log2_q16(u32 x) {
    i32 e = 31;
    if (!(x >> 16)) { x <<= 16; e -= 16; }
    if (!(x >> 24)) { x <<= 8; e -= 8; }
    if (!(x >> 28)) { x <<= 4; e -= 4; }
    if (!(x >> 30)) { x <<= 2; e -= 2; }
    if (!(x >> 31)) { x <<= 1; e -= 1; }
    const u32 m = x >> 1;                                     // 1.0 .. 2.0 in Q30, as EXP2T
    u32 i = 0;
    for (u32 step = 128; step; step >>= 1)
        if (EXP2T[i + step] <= m) i += step;
    const u32 a = EXP2T[i], b = EXP2T[i + 1];
    return (e << 16) + (i32)(i << 8) + (i32)(((m - a) << 8) / (b - a));
}
SYN_API i32 syn_note_q8(u32 inc) {
    if (inc == 0) return 0;
    // Equal temperament (12 x 256 Q8 a Q16 octave), so an in-tune key's increment gives that key exactly, as the player
    // plays it (note_log2inc's own step, 5461 / 256, is 0.006% wider: up to 0.4 cent at the keyboard's ends).
    const i32 d = log2_q16(inc) - LOG2_INC_A4;
    return 69 * 256 + ((d * 3 + 32) >> 6);
}
