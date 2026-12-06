// gem: one shiny cut gem in the middle of the screen; each note sends a ripple of its outline out to
// the screen's edges. Frozen at the screens lab's final settings (profile can5, 25 Nov 2026); the lab's archive is
// ~/Desktop/xyfwmods/synthlab/ui.
// A flat face stands in the middle, raised off the slopes that run down to the outline on all sides; the face and
// slopes are flat greys edged in black, each slope as light as it faces the light, so it reads as hard, polished metal.
//   cut      which of six gem cuts: trillion, trapeze, emerald, penta, hepta, octa (its name takes the
//            label's place in the header, with no number); a new shape settles in from smaller
//   polish   how shiny: dull close greys at 00, dark grey to white with a glint by 50
//   clang    how fast the light circles the gem, up to a turn a second
//   shine    where the light sits, a full turn by 50: bottom right at 00, top left at 25
// polish, clang and shine each move as the engine moves them: to 50 a held amount (all of it by 50), past
// 50 full at each note and falling away, slowly at 51 and in a blink at 99.
// A note sends a ripple of the gem's outline out to the screen's edges over about 1.5 s, setting off quick
// and slowing to a stop as it arrives, white as it leaves and faded three quarters of the way out.
// Building it: twelve shapes of up to eight slopes, each the part of the shape nearer its edge than any
// other, as a hipped roof's faces meet; the face drawn over them leaves each slope half as wide as the shape
// allows. One face per slot, set in at the lab's depth (it once had forty, a pixel apart, for a depth that
// moved; the depth no longer moves, and the OP-XY was slow drawing 300 nodes; 26 Nov). The tables hold twelve
// shapes; only the six in cut's slots are built. The ripples sit behind, and gem draws its own header bar
// over them (with its text in slots 0..7), since the stock one sits under every node. The shapes are integer
// tables both the artwork and the shading read.
// The OP-XY reads every node's artwork and finds each by name as the page opens, so the node count sets how long it
// takes to open: stock's own pages have 9 to 40. Each ripple is one outline (an extended display's counted path,
// SDK 1.20), not 120 pieces: 63 nodes, not 422 (26 Nov). One ripple at a time: a new note restarts it. Three
// at once tore the screen on the OP-XY (each changed outline seems to redraw most of the screen; 30 Nov).
#include "common.h"

#define BODIES 12                 // shapes in the tables; shape_of() puts six in cut's slots, and only
                                  // those six are built into the artwork
#define SLOTS 6
#define SLOPES 8                   // up to eight slopes round each slot's shape: node slot*SLOPES + i
#define CX 240
#define CY 124
#define STEPS 40                   // the depths a face could sit at, from 2 px to the shape's deepest, under 1 px apart
#define FACES 1                    // faces per slot, at the one depth the lab settled on: node FACE0 + slot
#define WHITE 9                    // palette 0..8 greys K..CD, 9 white; all edged in black
#define RIPPLES 1                  // ripples out at once: one, restarted by each note (three tore the screen; 30 Nov)
// A ripple is the gem's outline grown, cut off at a box 4 px past the screen's edges, so nothing drawn reaches far
// past the screen: drawn whole, the outline ran hundreds of px past it and the OP-XY's renderer crashed on it (a
// null read in stock code at x -334; 26 Nov). The box's own sides, where the cut runs along them, are off screen.
#define RIPPLE_PTS 16              // an outline's points: eight edges cut by the box's four sides make at most 12
#define RIPPLE0 0                  // node 0: the ripple's outline (an extended display's paths come first), behind it all
#define SLOPE0 RIPPLES             // node SLOPE0 + slot * SLOPES + i
#define FACE0 (SLOPE0 + SLOTS * SLOPES)
#define HEAD0 (FACE0 + SLOTS * FACES)    // gem's own header bar, over the ripples: eight grey blocks (text slots 0..7 on top)
#define NODES (HEAD0 + 8)

typedef struct {
    sc_life life;
    i32 fallen[3];                 // polish, clang, sheen: Q10 octaves each has fallen since its last hit
    i32 pop;                       // Q10 scale, settling to 1 after a new body
    i32 body;
    u32 light;                     // how far the light has circled (Q16 turns, wrapping)
    i32 age[RIPPLES];              // ms since each ripple left the gem
    i32 strength[RIPPLES];         // Q10, how bright each ripple set out
    u32 next;                      // the ripple the next note sends
    i32 shape;                     // the shape the outline, normals and ripple reach below are for (-1: none yet)
    u32 nb;                        // its corners
    i32 o[8][2], nrm[8][2];        // its outline (Q4 px) and each slope's outward normal (Q10)
    i32 oct;                       // octaves a ripple zooms to clear the screen (tun_oct)
    u8 painted[NODES];             // each node's shade as last painted, +1 (0: not yet): a shade that hasn't
                                   // changed isn't painted again (painting every node every frame made it lag)
} gem_state;

// the shapes' names as the header shows them: the six in cut's slots by the gem cut each outline is
// (trillion, trapeze, emerald; penta, hepta and octa short for the pentagon, heptagon and octagon cuts)
static const char *const names[BODIES] = {"fork", "bar", "emerald", "chime", "trapeze", "glass", "trillion", "penta", "rhomb", "octa", "square", "hepta"};
// a note's ripple: how bright it sets out (Q10: 0.74, then doubled), how far through its trip it has faded
// (Q10: 0.76), its trip's length (ms) and its pace as it sets off and as it arrives (Q10: 1.57 times the
// trip's average pace, and standing still), paces as they look on screen
#define RIPPLE_SIZE 755
#define RIPPLE_LIT 2048
#define RIPPLE_FADE 782
#define RIPPLE_MS 1494
#define RIPPLE_START 1609
#define RIPPLE_END 0
#define DEPTH 517                  // Q10: how far in the face sits, of the most the shape allows
#define LINE0 10                   // palette 10..14: outlines only, dark grey .. light grey, then white
// the ripple's trip: how far out it is t of the way through (Q10 both: of the distance on screen from the
// gem's edge to the screen's edges, so a steady pace looks steady), and how bright (Q10, from its strength)
static i32 ripple_out(i32 t) {
    if (t <= 0) return 0;
    if (t >= 1024) return 1024;
    // a cubic from 0 to 1 setting off at pace a and arriving at pace b (Hermite), the two eased back
    // together where they would overshoot, so the ripple never turns back
    i32 a = RIPPLE_START, b = RIPPLE_END;
    // 32-bit throughout (the device links no 64-bit helpers): a, b and t are at most a few thousand
    const i32 q = a * a + b * b;
    if (q > 9 << 20) { i32 n = 3072; while (n * n < q) n++; a = a * 3072 / n; b = b * 3072 / n; }
    const i32 t2 = (t * t) >> 10, t3 = (t2 * t) >> 10;
    const i32 y = (((a + b - 2048) * t3) >> 10) + (((3072 - 2 * a - b) * t2) >> 10) + ((a * t) >> 10);
    return (i32)xyd_clamp((i32)y, 0, 1024);
}
static i32 ripple_glow(i32 t, i32 strength) {
    if (t < 0 || t >= RIPPLE_FADE) return 0;
    const i32 g = ((strength * RIPPLE_LIT >> 10) * (RIPPLE_FADE - t)) / RIPPLE_FADE;
    return g > 1024 ? 1024 : g;
}
#define MAX_SPEED 25               // how fast a knob's fall may run on screen: about a fifth of a second at the top
// which shape each of cut's six slots shows (named in the header): trillion, trapeze, emerald, penta,
// hepta, octa
static u32 shape_of(u32 slot) { static const u8 shape[SLOTS] = {6, 4, 2, 7, 11, 9}; return shape[slot < SLOTS ? slot : 0]; }

// each body: a convex outline (px about its centre, clockwise on screen) and how much its corners are cut
static const i16 base[BODIES][8][2] = {
    {{-17, -76}, {17, -76}, {17, 76}, {-17, 76}},                   // fork: a tall narrow tine
    {{-150, -22}, {150, -22}, {150, 22}, {-150, 22}},               // bar: long and low
    {{-76, -66}, {76, -66}, {76, 66}, {-76, 66}},                   // plate
    {{-28, -82}, {28, -82}, {28, 82}, {-28, 82}},                   // chime: a tube
    {{-40, -70}, {40, -70}, {84, 70}, {-84, 70}},                   // bell: narrow top, wide mouth, uncut
    {{-38, -66}, {38, -66}, {76, 0}, {38, 66}, {-38, 66}, {-76, 0}},   // glass: a hexagon
    {{0, -82}, {92, 74}, {-92, 74}},                                // tri: a plain triangle
    {{0, -84}, {80, -26}, {49, 68}, {-49, 68}, {-80, -26}},         // penta: a pentagon
    {{0, -80}, {112, 0}, {0, 80}, {-112, 0}},                       // rhomb: a wide diamond
    {{-31, -74}, {31, -74}, {74, -31}, {74, 31}, {31, 74}, {-31, 74}, {-74, 31}, {-74, -31}},   // octa: an octagon
    {{-72, -72}, {72, -72}, {72, 72}, {-72, 72}},                   // square
    {{0, -80}, {62, -50}, {78, 18}, {35, 72}, {-35, 72}, {-78, 18}, {-62, -50}},   // hepta: a heptagon
};
static const u8 corners[BODIES] = {4, 4, 4, 4, 4, 6, 3, 5, 4, 8, 4, 7};
static const u8 cut[BODIES] = {6, 10, 24, 16, 0, 0, 0, 0, 0, 0, 0, 0};

static i32 isqrt(u32 v) {
    u32 r = 0, bit = 1u << 30;
    while (bit > v) bit >>= 2;
    while (bit) { if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; } else r >>= 1; bit >>= 2; }
    return (i32)r;
}
// a body's outline with its corners cut (Q4 px), returns the number of points (up to 8)
static u32 outline(u32 b, i32 o[8][2]) {
    const u32 m = corners[b];
    if (!cut[b]) {
        for (u32 i = 0; i < m; i++) { o[i][0] = base[b][i][0] << 4; o[i][1] = base[b][i][1] << 4; }
        return m;
    }
    u32 n = 0;
    for (u32 i = 0; i < m; i++) {
        const i16 *p = base[b][(i + m - 1) % m], *v = base[b][i], *q = base[b][(i + 1) % m];
        const i32 ax = p[0] - v[0], ay = p[1] - v[1], bx = q[0] - v[0], by = q[1] - v[1];
        const i32 la = isqrt((u32)(ax * ax + ay * ay)), lb = isqrt((u32)(bx * bx + by * by));
        o[n][0] = (v[0] << 4) + sc_sdiv(ax * cut[b] << 4, la); o[n][1] = (v[1] << 4) + sc_sdiv(ay * cut[b] << 4, la); n++;
        o[n][0] = (v[0] << 4) + sc_sdiv(bx * cut[b] << 4, lb); o[n][1] = (v[1] << 4) + sc_sdiv(by * cut[b] << 4, lb); n++;
    }
    return n;
}
// the outward normal of edge i (Q10)
static void normal(const i32 o[8][2], u32 n, u32 i, i32 *nx, i32 *ny) {
    const i32 dx = o[(i + 1) % n][0] - o[i][0], dy = o[(i + 1) % n][1] - o[i][1];
    const i32 l = isqrt((u32)(dx * dx + dy * dy));
    *nx = sc_sdiv(dy * 1024, l); *ny = sc_sdiv(-dx * 1024, l);   // clockwise on screen: (dy, -dx) points out
}

// the nearest distance from the centre to an edge (px)
static i32 reach(const i32 o[8][2], u32 n) {
    i32 r = 1 << 20;
    for (u32 i = 0; i < n; i++) {
        i32 nx, ny; normal(o, n, i, &nx, &ny);
        const i32 d = ((o[i][0] * nx + o[i][1] * ny) >> 10) >> 4;
        r = d < r ? d : r;
    }
    return r;
}
// how far in the face can sit: three quarters of the way to the centre, at most 40 px
static i32 deepest(u32 b) { i32 o[8][2]; const u32 n = outline(b, o); const i32 r = (reach(o, n) * 3) >> 2; return r < 40 ? r : 40; }
// the ripples: each zooms from the body's size out until even the body's narrowest side clears the
// screen's farthest corner (272 px from the centre, so it covers at any turn): log2 of that (Q10 octaves,
// at least two). One at a time; a note restarts it.
static i32 tun_oct(u32 b) {
    i32 o[8][2];
    const i32 r = reach(o, outline(b, o));
    const i32 f = sc_sdiv(286 << 10, r > 8 ? r : 8);                // Q10 times the body, with 5% spare
    i32 lo = 2 << 10, hi = 6 << 10;
    while (hi - lo > 4) { const i32 m = (lo + hi) >> 1; if (sc_exp2(m) < f) lo = m; else hi = m; }
    return hi;
}
static i32 face_in(u32 b, u32 k) { return (2 << 10) + (((deepest(b) - 2) << 10) * (i32)k) / (STEPS - 1); }   // Q10 px
// the depth the face sits at: of the STEPS depths, the one nearest the lab's (DEPTH of the deepest)
static i32 face_depth(u32 b) {
    const i32 want = face_in(b, 0) + ((face_in(b, STEPS - 1) - face_in(b, 0)) * (DEPTH >> 2) >> 8);
    u32 k = 0;
    while (k < STEPS - 1 && face_in(b, k) + face_in(b, k + 1) < 2 * want) k++;
    return face_in(b, k);
}
// cut a convex outline (Q2 px, within +/-2^14) to the box x0..x1, y0..y1, one side at a time; returns how many
// points are left (each side adds at most one). 32-bit throughout: the fraction along an edge is Q14
static u32 clip_box(i32 q[RIPPLE_PTS][2], u32 n, i32 x0, i32 y0, i32 x1, i32 y1) {
    i32 t[RIPPLE_PTS][2];
    for (u32 side = 0; side < 4 && n; side++) {
        const u32 ax = side < 2 ? 0 : 1;                                // sides 0, 1: x = x0, x1; 2, 3: y = y0, y1
        const i32 edge = side == 0 ? x0 : side == 1 ? x1 : side == 2 ? y0 : y1;
        const int below = side & 1;                                     // keep what is at or below the edge
        u32 m = 0;
        for (u32 i = 0; i < n && m + 2 <= RIPPLE_PTS; i++) {
            const i32 *u = q[i], *v = q[(i + 1) % n];
            const int in_u = below ? u[ax] <= edge : u[ax] >= edge, in_v = below ? v[ax] <= edge : v[ax] >= edge;
            if (in_u) { t[m][0] = u[0]; t[m][1] = u[1]; m++; }
            if (in_u != in_v) {
                const i32 f = sc_sdiv((edge - u[ax]) << 14, v[ax] - u[ax]);
                t[m][ax] = edge; t[m][ax ^ 1] = u[ax ^ 1] + (((v[ax ^ 1] - u[ax ^ 1]) * f) >> 14); m++;
            }
        }
        n = 0;                                                          // back, without repeated points
        for (u32 i = 0; i < m; i++)
            if (!n || t[i][0] != q[n - 1][0] || t[i][1] != q[n - 1][1]) { q[n][0] = t[i][0]; q[n][1] = t[i][1]; n++; }
        while (n > 1 && q[0][0] == q[n - 1][0] && q[0][1] == q[n - 1][1]) n--;
    }
    return n;
}

// artwork geometry (host side): convex polygons clipped by half-planes ax + by <= c
typedef struct { float p[24][2]; u32 n; } poly;
static void clip(poly *q, float ax, float ay, float c) {
    poly r; r.n = 0;
    for (u32 i = 0; i < q->n; i++) {
        const float *u = q->p[i], *v = q->p[(i + 1) % q->n];
        const float du = ax * u[0] + ay * u[1] - c, dv = ax * v[0] + ay * v[1] - c;
        if (du <= 0) { r.p[r.n][0] = u[0]; r.p[r.n][1] = u[1]; r.n++; }
        if ((du < 0 && dv > 0) || (du > 0 && dv < 0)) {
            const float t = du / (du - dv);
            r.p[r.n][0] = u[0] + t * (v[0] - u[0]); r.p[r.n][1] = u[1] + t * (v[1] - u[1]); r.n++;
        }
    }
    u32 m = 0;                                                       // drop points closer than the API allows
    for (u32 i = 0; i < r.n; i++) {
        const float *l = m ? r.p[m - 1] : r.p[r.n - 1];
        if (m && (r.p[i][0] - l[0]) * (r.p[i][0] - l[0]) + (r.p[i][1] - l[1]) * (r.p[i][1] - l[1]) < .09f) continue;
        r.p[m][0] = r.p[i][0]; r.p[m][1] = r.p[i][1]; m++;
    }
    while (m > 1 && (r.p[0][0] - r.p[m - 1][0]) * (r.p[0][0] - r.p[m - 1][0]) + (r.p[0][1] - r.p[m - 1][1]) * (r.p[0][1] - r.p[m - 1][1]) < .09f) m--;
    r.n = m; *q = r;
}
static void art_poly(xyd_art *a, int node, const poly *q) {
    float p[48];
    for (u32 i = 0; i < q->n; i++) { p[2 * i] = q->p[i][0]; p[2 * i + 1] = q->p[i][1]; }
    art_path(a, node, p, q->n, G_64, G_K, .5f);
}

static void art(xyd_art *a) {
    art_begin(a, RIPPLES, RIPPLE_PTS, NODES, LINE0 + 5);
    art_counted(a);
    // The whole canvas (27 Nov): no stock header under gem's own. Cut is a list of named choices, so the stock
    // header wrote the choice's name in its large value text under gem's bar, and its descenders (the p of
    // hepta) showed below it. Without the stock header there is no template background either: gem's own, first.
    art_full_canvas(a);
    {
        float p[8];
        pts_rect(p, 0, 0, 480, 220);
        art_path(a, -1, p, 4, G_K, ART_NONE, 0);
    }
    // the ripples first, so they sit behind the gem: each authored as a small ring under the gem (in screen px; the
    // node stays at the origin), its points distinct, as the SDK wants
    for (u32 r = 0; r < RIPPLES; r++) {
        float p[2 * RIPPLE_PTS];
        pts_ellipse(p, CX, CY, 4, 4, RIPPLE_PTS);
        art_path(a, (int)(RIPPLE0 + r), p, RIPPLE_PTS, ART_NONE, G_K, 1.f);
    }
    // gem's own header bar, as the stock one looks, drawn over the ripples
    static const u32 bar[8] = {G_K, G_32, G_4B, G_64, G_7D, G_96, G_AF, G_CD};
    for (u32 i = 0; i < 8; i++) { float p[8]; const u32 m = pts_rect(p, 60.f * i, 0, 60, 20); art_path(a, (int)(HEAD0 + i), p, m, bar[i], ART_NONE, 0); }
    for (u32 i = 0; i < 8; i++) art_text(a, i, i < 4 ? 10.f : 20.f, (i & 3) < 2 ? 0xCBCBCBu : 0x000000u);
    for (u32 sl = 0; sl < SLOTS; sl++) {
        const u32 b = shape_of(sl);
        i32 o[8][2];
        const u32 n = outline(b, o);
        float nx[8], ny[8], c[8];                                    // each edge: inward distance of p is c - n.p
        poly body; body.n = n;
        for (u32 i = 0; i < n; i++) {
            i32 x, y; normal(o, n, i, &x, &y);
            nx[i] = x / 1024.f; ny[i] = y / 1024.f;
            c[i] = nx[i] * o[i][0] / 16.f + ny[i] * o[i][1] / 16.f;
            body.p[i][0] = o[i][0] / 16.f; body.p[i][1] = o[i][1] / 16.f;
        }
        // slope i: the part of the body nearer edge i than any other, as a hipped roof's faces meet
        for (u32 i = 0; i < n; i++) {
            poly q = body;
            for (u32 j = 0; j < n; j++) if (j != i) clip(&q, nx[j] - nx[i], ny[j] - ny[i], c[j] - c[i]);
            art_poly(a, (int)(SLOPE0 + sl * SLOPES + i), &q);
        }
        // a shape with fewer edges leaves slopes it never shows: the SDK still wants each node authored
        for (u32 i = n; i < SLOPES; i++) { poly q; q.n = 3; q.p[0][0] = 0; q.p[0][1] = 0; q.p[1][0] = 1; q.p[1][1] = 0; q.p[2][0] = 0; q.p[2][1] = 1; art_poly(a, (int)(SLOPE0 + sl * SLOPES + i), &q); }
        // the face: the body with every edge moved in
        {
            poly q = body;
            const float w = face_depth(b) / 1024.f;
            for (u32 j = 0; j < n; j++) clip(&q, nx[j], ny[j], c[j] - w);
            art_poly(a, (int)(FACE0 + sl), &q);
        }
    }
    static const u32 ramp[9] = {G_K, G_19, G_32, G_4B, G_64, G_7D, G_96, G_AF, G_CD};
    for (u32 i = 0; i < 9; i++) art_palette(a, i, ramp[i], G_K, .5f);
    art_palette(a, WHITE, 0xFFFFFFu, G_K, .5f);
    static const u32 lines[5] = {G_32, G_64, G_96, G_CD, 0xFFFFFFu};
    for (u32 i = 0; i < 5; i++) art_palette(a, LINE0 + i, G_K, lines[i], 1.3f);   // lines 1.3 px wide, as the pieces were
}
static void reset(void *s) {
    gem_state *q = (gem_state *)s;
    q->life.ready = 0; xyd_notes_reset(&q->life.notes);
    for (u32 k = 0; k < 3; k++) q->fallen[k] = 0;
    q->pop = 1024; q->body = -1; q->light = 0;
    for (u32 r = 0; r < RIPPLES; r++) { q->age[r] = 1 << 20; q->strength[r] = 0; }
    q->next = 0; q->shape = -1;
    for (u32 i = 0; i < NODES; i++) q->painted[i] = 0;
}
// paint a node only when its shade changes; otherwise keep what it has
static void put(gem_state *s, xyd_frame *f, u32 node, i32 x, i32 y, i32 scale, u32 shade, u32 paint) {
    const int same = s->painted[node] == shade + 1;
    s->painted[node] = (u8)(shade + 1);
    xyd_place(f, node, x, y, scale, shade, same ? XYD_KEEP : paint);
}

static void display(void *sv, const xyd_input *in, xyd_frame *f) {
    gem_state *s = (gem_state *)sv;
    const sc_note n = sc_life_update(&s->life, in, 30);
    const i32 cut = xyd_amount(in->parameters[0]);
    // polish, clang and sheen follow the engine's falls (engines.cpp gem_render): to 50 a held amount, all
    // of it by 50; past 50 full at each note and falling away, 60 dB in 12 s at 51 to about 60 ms at 99
    const i32 dt = xyd_clamp(in->elapsed, 0, 205);
    i32 now[3];
    const i32 span = 8155;                                                 // octaves the falls cover, Q10
    for (u32 k = 0; k < 3; k++) {
        const i32 v = xyd_amount(in->parameters[1 + k]);
        // only a note strikes it, as in the engine: the value moves under a track LFO or p-locks every frame,
        // so a moving value can't stand for a turned knob (it used to strike, and held full under an LFO)
        if (n.fresh) s->fallen[k] = 0;
        if (v <= 512 || in->reduced_motion) { now[k] = v <= 512 ? v * 2 : 1024; continue; }
        // octaves a second: 60 dB (9.97 octaves) over 12 s x 2^-(span (2v - 1)), never faster than the cap
        const i32 e = ((span * (2 * v - 1024)) >> 10) - 3671;
        i32 rate = (10205 * sc_exp2(e)) >> 10;
        const i32 shortest = sc_exp2(-4157 + (99 - MAX_SPEED) * 62);    // Q10 s
        const i32 cap = (i32)sc_udiv(10205u << 10, (u32)shortest);
        if (rate > cap) rate = cap;                                       // Q10 octaves a second
        s->fallen[k] = xyd_clamp(s->fallen[k] + ((dt * rate) >> 10), 0, 16 << 10);
        now[k] = s->fallen[k] >= (16 << 10) ? 0 : sc_exp2(-s->fallen[k]);
    }
    const i32 polish = xyd_clamp(now[0], 0, 1024), clang = xyd_clamp(now[1], 0, 1024), sheen = xyd_clamp(now[2], 0, 1024);
    // six equal sixths of cut, as the engine picks its body: the knob is an enum of 18 choices on the OP-XY, three
    // a cut, so three encoder clicks step to the next cut
    const i32 slot = xyd_clamp((cut * SLOTS) >> 10, 0, SLOTS - 1);
    const i32 body = (i32)shape_of((u32)slot);
    for (u32 i = 0; i < 4; i++) xyd_header(f, i, "");
    // gem's header bar and its text: the shape's name where cut's title would be (at its size, as
    // wavetable shows its table) with no number under it, the other knobs' names and values 00..99
    {
        static const char *const titles[4] = {"cut", "polish", "clang", "shine"};
        for (u32 i = 0; i < 8; i++) xyd_place(f, HEAD0 + i, 0, 0, XYD_UNIT, 0, XYD_KEEP);
        for (u32 i = 0; i < 4; i++) {
            char t[3];
            const i32 v = in->parameters[i] < 0 ? 0 : in->parameters[i];
            i32 pc = (i32)(((((u32)v >> 16) * 100u) + ((((u32)v & 0xffffu) * 100u) >> 16)) >> 15); if (pc > 99) pc = 99;   // v * 100 >> 31 in 32 bits
            t[0] = (char)('0' + pc / 10); t[1] = (char)('0' + pc % 10); t[2] = 0;
            xyd_text_set(f, i, (5 + 120 * (i32)i) << 10, 10 << 10, XYD_UNIT, i ? titles[i] : names[body]);
            xyd_text_set(f, 4 + i, (65 + 120 * (i32)i) << 10, 17859, XYD_UNIT, i ? t : "");   // cut: the name alone
        }
    }
    const int moving = !in->reduced_motion;
    if (slot * BODIES + body != s->body) { s->pop = s->body < 0 || !moving ? 1024 : 900; s->body = slot * BODIES + body; }
    xyd_ease(&s->pop, 1024, in, 120);
    const i32 px = CX << 10, py = CY << 10, scale = s->pop;

    // a note sends a ripple
    if (n.fresh) { const u32 r = s->next++ % RIPPLES; s->age[r] = 0; s->strength[r] = RIPPLE_SIZE; }
    for (u32 r = 0; r < RIPPLES; r++) s->age[r] = xyd_clamp(s->age[r] + dt, 0, 1 << 20);

    // the light: sheen sets where it sits; clang circles it round the gem, up to a turn a second
    if (moving) s->light += (u32)((dt * clang) >> 4);                     // Q10 s x Q10 turns a second -> Q16 turns
    const u32 lph = s->light & 0xffffu;
    i32 at = 450 + ((3600 * sheen) >> 10) + (i32)((lph * 3600u) >> 16);
    at = (at % 3600 + 3600) % 3600;
    const i32 lx = xyd_cosine(at), ly = xyd_sine(at);

    // polish: dull, the greys sit close round mid grey; polished, they spread black to white
    const i32 spread = 1024 + polish * 4;                                 // Q10 greys per unit of facing
    if (s->shape != body) {                                               // worked out once a shape, not every frame
        s->shape = body; s->nb = outline((u32)body, s->o);
        for (u32 i = 0; i < s->nb; i++) normal(s->o, s->nb, i, &s->nrm[i][0], &s->nrm[i][1]);
        s->oct = tun_oct((u32)body);
    }
    const u32 nb = s->nb;
    const i32 (*o)[2] = s->o;
    // each slope's grey from its outward normal: as it faces the light, spread by polish, white where it
    // faces it squarely on a polished gem
    for (u32 b = 0; b < SLOTS; b++)
        for (u32 i = 0; i < SLOPES; i++) {
            const u32 node = SLOPE0 + b * SLOPES + i;
            if (b != (u32)slot || i >= nb) { xyd_hide(f, node); continue; }
            const i32 nx = s->nrm[i][0], ny = s->nrm[i][1];
            const i32 facing = (nx * lx + ny * ly) >> 10;
            i32 g = 4 + (((facing * spread) >> 10) + (facing >= 0 ? 512 : -512)) / 1024;
            if (polish > 600 && facing > 900) g = WHITE;
            g = xyd_clamp(g, 2, g == WHITE ? WHITE : 8);
            put(s, f, node, px, py, scale, (u32)g, XYD_FILL_AND_STROKE);
        }
    for (u32 b = 0; b < SLOTS; b++) {
        const u32 node = FACE0 + b;
        if (b != (u32)slot) { xyd_hide(f, node); continue; }
        put(s, f, node, px, py, scale, 5, XYD_FILL_AND_STROKE);           // the face, toward us: mid grey, a touch up
    }

    // ripples: each note sends the gem's outline out from its edge past the screen's edges, white at the
    // start and fading as it goes, cut off at the box round the screen
    for (u32 r = 0; r < RIPPLES; r++) {
        xyd_path *path = &f->paths[RIPPLE0 + r];
        if (!path->key || path->count < 2) { path->key = 1; path->count = 2; }   // the SDK checks every outline, shown or not
        const i32 tt = (s->age[r] << 10) / RIPPLE_MS;                // Q10 of the way through (age is held to 2^20 ms)
        const i32 glow = ripple_glow(tt, s->strength[r]);
        u32 m = 0;
        i32 q[RIPPLE_PTS][2];
        if (moving && glow >= 60) {
            // out on screen to octaves of zoom: the ripple is 1 + out (2^oct - 1) times the gem
            const i32 oct = s->oct;
            const i32 out = ripple_out(tt);
            const i32 zoom = (i32)(((u32)(1024 + ((out * (sc_exp2(oct) - 1024)) >> 10)) * (u32)s->pop) >> 10);   // Q10
            // Q2 px: the gem's outline (Q4) times the zoom (Q10, under 2^7)
            for (u32 e = 0; e < nb; e++) { q[e][0] = (CX << 2) + ((o[e][0] * zoom) >> 12); q[e][1] = (CY << 2) + ((o[e][1] * zoom) >> 12); }
            m = clip_box(q, nb, -(4 << 2), -(4 << 2), (XYD_W + 4) << 2, (XYD_H + 4) << 2);
        }
        if (m < 3) { xyd_hide(f, RIPPLE0 + r); continue; }
        for (u32 k = 0; k < RIPPLE_PTS; k++) {                            // the rest repeat the last point, unused
            const u32 j = k < m ? k : m - 1;
            path->points[k].x = q[j][0] << 8; path->points[k].y = q[j][1] << 8;
        }
        path->count = m;
        path->key = path->key + 1 ? path->key + 1 : 1;
        put(s, f, RIPPLE0 + r, 0, 0, XYD_UNIT, LINE0 + (u32)xyd_clamp((glow * 5) >> 10, 0, 4), XYD_STROKE);
    }
}

typedef gem_state sc_state;     // the screen's state by one name, so a machine can check it fits its DisplayState
const xyd_screen screen_gem = {"gem", {"cut", "polish", "clang", "shine"}, sizeof(gem_state), art, reset, display};
