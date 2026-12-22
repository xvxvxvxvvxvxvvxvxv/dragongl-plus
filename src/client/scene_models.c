/*
 * DRAGON GL - 3D ARCANE ENGINE
 * Copyright (C) 2026 Nicola Taibi
 * License: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/*Procedural, animated creature models.
 *
 * Every model is put together each frame from smooth solids (mesh.h) on a
 * small skeleton: legs and arms are solved from where the feet and hands
 * are, so feet stay planted while walking and weapons swing in arcs.
 * Colours derive from a stable per-template seed: all "Cave Goblins" look
 * alike while two different creatures never do.
 *
 * Local frame: +Z forward (the facing direction), +Y up, +X right.*/

#include "scene_internal.h"
#include "scene_props.h"
#include "textures.h"
#include "protocol.h"
#include "client_proto.h"
#include "species.h"
#include "classes.h"
#include <string.h>
#include <strings.h>
#include <ctype.h>

typedef struct {
    Mesh *m;      /*opaque target*/
    Mesh *t;      /*translucent target*/
    Mesh *a;      /*additive target*/
    v3 pos;
    m3 R;         /*facing*/
    float s;      /*scale*/
    float flash;  /*hurt flash*/
    float fade;   /*1 = opaque*/
    bool ghost;   /*really translucent, not dissolving*/
    int q;        /*detail 0..2*/
    v3 cr, cu;    /*camera axes for sprites*/
} Rig;

static const m3 ID = {{1, 0, 0, 0, 1, 0, 0, 0, 1}};
#define WHITE RGBA8(255, 255, 255, 255)

static Mat rmat(const Rig *g, int layer, uint32_t col, float glow) {
    Mat m = matg(layer, col, glow);
    if (g->flash > 0) {
        m.col = col_mix(col, RGBA8(255, 90, 70, 255), g->flash * 0.75f);
        m.glow = fmaxf(glow, g->flash * 0.4f);
    }
    m.uvs = 1.6f;
    m.flags = SV_BODY;
    return m;
}
static Mat rmatu(const Rig *g, int layer, uint32_t col, float glow, float uvs) {
    Mat m = rmat(g, layer, col, glow);
    m.uvs = uvs;
    return m;
}

static Mesh *rtarget(const Rig *g) { return g->ghost ? g->t : g->m; }
static Mat rfade(const Rig *g, Mat m) {
    if (g->fade < 0.999f) {
        m.col = (m.col & 0x00FFFFFFu) | ((uint32_t)(clampf(g->fade, 0, 1) * 255.0f) << 24);
        if (!g->ghost) m.flags |= SV_DISSOLVE;
    }
    m.uvs /= g->s; /*the pattern grows with the creature*/
    return m;
}

/*local -> world*/
static v3 rw(const Rig *g, v3 l) { return v3add(g->pos, m3apply(g->R, v3scale(l, g->s))); }
/*A frame inside another one.*/
static Rig rsub(const Rig *g, v3 o, m3 r) {
    Rig k = *g;
    k.pos = rw(g, o);
    k.R = m3mul(g->R, r);
    return k;
}
static int sides(const Rig *g, int hi) { return g->q >= 2 ? hi : g->q == 1 ? (hi * 3 + 3) / 4 : (hi + 2) / 2; }

static void rell(const Rig *g, v3 c, v3 r, m3 rot, Mat mt, int seg) {
    mt = rfade(g, mt);
    seg = sides(g, seg);
    mesh_ellipsoid(rtarget(g), rw(g, c), v3scale(r, g->s), m3mul(g->R, rot), &mt, seg < 5 ? 5 : seg, seg * 2 / 3 < 4 ? 4 : seg * 2 / 3);
}
static void rblob(const Rig *g, v3 c, v3 r, m3 rot, float amp, float freq, uint32_t seed, Mat mt, int seg) {
    mt = rfade(g, mt);
    seg = sides(g, seg);
    mesh_blob(rtarget(g), rw(g, c), v3scale(r, g->s), m3mul(g->R, rot), amp, freq, seed, &mt, seg, seg * 2 / 3);
}
static void rbox(const Rig *g, v3 c, v3 h, float bevel, m3 rot, Mat mt) {
    mt = rfade(g, mt);
    mesh_rbox(rtarget(g), rw(g, c), v3scale(h, g->s), bevel * g->s, m3mul(g->R, rot), &mt);
}
static void rtubef(const Rig *g, const v3 *p, const float *r, int n, int sd, v3 side, float flat, Mat mt) {
    v3 q[LOFT_MAX_RINGS];
    float w[LOFT_MAX_RINGS];
    if (n > LOFT_MAX_RINGS) n = LOFT_MAX_RINGS;
    mt = rfade(g, mt);
    for (int i = 0; i < n; i++) {
        q[i] = rw(g, p[i]);
        w[i] = r[i] * g->s;
    }
    mesh_tube(rtarget(g), q, w, n, sides(g, sd), m3apply(g->R, side), flat, &mt, 3);
}
static void rtube(const Rig *g, const v3 *p, const float *r, int n, int sd, Mat mt) { rtubef(g, p, r, n, sd, v3m(1, 0, 0), 1, mt); }
/*Between two points, with rounded ends and a belly.*/
static void rlimb(const Rig *g, v3 a, v3 b, float ra, float rb, float belly, int sd, Mat mt) {
    v3 p[6];
    float r[6];
    v3 d = v3sub(b, a);
    float L = fmaxf(v3len(d), 1e-4f);
    static const float T[4] = {0.0f, 0.30f, 0.65f, 1.0f};
    p[0] = v3sub(a, v3scale(d, ra * 0.55f / L));
    r[0] = ra * 0.62f;
    for (int i = 0; i < 4; i++) {
        p[i + 1] = v3add(a, v3scale(d, T[i]));
        r[i + 1] = lerpf(ra, rb, T[i]) * (1.0f + belly * (i == 1 ? 1.0f : i == 2 ? 0.5f : 0));
    }
    p[5] = v3add(b, v3scale(d, rb * 0.55f / L));
    r[5] = rb * 0.62f;
    rtube(g, p, r, 6, sd, mt);
}
/*Bent cone: horns, claws, teeth.*/
static void rhorn(const Rig *g, v3 a, v3 dir, v3 bend, float len, float r0, int n, int sd, Mat mt) {
    v3 p[8];
    float r[8];
    if (n > 8) n = 8;
    for (int i = 0; i < n; i++) {
        float t = (float)i / (float)(n - 1);
        p[i] = v3add(a, v3add(v3scale(dir, len * t), v3scale(bend, len * t * t)));
        r[i] = r0 * (1 - t) + 0.002f;
    }
    rtube(g, p, r, n, sd, mt);
}
typedef struct { float y, rx, rz, z; } Sec; /*cross-section of an upright body: height, half sizes, offset forward*/
static void rbody(const Rig *g, const Sec *s, int n, int sd, float sq, Mat mt) {
    LoftRing r[LOFT_MAX_RINGS];
    mt = rfade(g, mt);
    v3 ax = m3apply(g->R, v3m(1, 0, 0)), az = m3apply(g->R, v3m(0, 0, -1));
    for (int i = 0; i < n; i++)
        r[i] = (LoftRing){rw(g, v3m(0, s[i].y, s[i].z)), ax, az, s[i].rx * g->s, s[i].rz * g->s, sq, mt.col, 0};
    mesh_loft(rtarget(g), r, n, sides(g, sd), &mt, 3, 2);
}
/*Shell around a point, open towards dir up to the angle `open` (radians
 * from dir): hoods, hair, helmets.*/
static void rshell(const Rig *g, v3 c, v3 rad, v3 dir, float open, int rings, int sd, Mat mt) {
    LoftRing r[10];
    mt = rfade(g, mt);
    if (rings > 10) rings = 10;
    dir = v3norm(dir);
    v3 ax = v3norm(v3cross(v3m(0, 1, 0), dir)), ay = v3cross(dir, ax);
    /*radii along the shell's own axes*/
    float ry = 1.0f / sqrtf(ay.x * ay.x / (rad.x * rad.x) + ay.y * ay.y / (rad.y * rad.y) + ay.z * ay.z / (rad.z * rad.z));
    float rd = 1.0f / sqrtf(dir.x * dir.x / (rad.x * rad.x) + dir.y * dir.y / (rad.y * rad.y) + dir.z * dir.z / (rad.z * rad.z));
    for (int i = 0; i < rings; i++) {
        float a = lerpf(open, MX_PI, (float)i / (float)(rings - 1)), k = fmaxf(sinf(a), 0.02f);
        r[i] = (LoftRing){rw(g, v3add(c, v3scale(dir, cosf(a) * rd))), m3apply(g->R, ax), m3apply(g->R, ay), k * rad.x * g->s, k * ry * g->s, 0, mt.col, 0};
    }
    mesh_loft(rtarget(g), r, rings, sides(g, sd), &mt, 0, 2);
}
/*Sheet through rows x cols points (row major), smooth.*/
static void rsheet(const Rig *g, const v3 *P, int rows, int cols, Mat mt) {
    mt = rfade(g, mt);
    v3 W[96], N[96];
    if (rows * cols > 96) return;
    for (int i = 0; i < rows * cols; i++) W[i] = rw(g, P[i]);
    for (int j = 0; j < rows; j++)
        for (int i = 0; i < cols; i++) {
            v3 du = v3sub(W[j * cols + (i < cols - 1 ? i + 1 : i)], W[j * cols + (i ? i - 1 : 0)]);
            v3 dv = v3sub(W[(j < rows - 1 ? j + 1 : j) * cols + i], W[(j ? j - 1 : 0) * cols + i]);
            N[j * cols + i] = v3norm(v3cross(du, dv));
        }
    SVert *s = mesh_alloc(rtarget(g), (uint32_t)((rows - 1) * (cols - 1) * 6));
    if (!s) return;
    for (int j = 0; j < rows - 1; j++)
        for (int i = 0; i < cols - 1; i++) {
            int q[6] = {j * cols + i, j * cols + i + 1, (j + 1) * cols + i + 1, j * cols + i, (j + 1) * cols + i + 1, (j + 1) * cols + i};
            for (int k = 0; k < 6; k++, s++) {
                int a = q[k];
                *s = (SVert){{W[a].x, W[a].y, W[a].z}, {N[a].x, N[a].y, N[a].z}, {(float)(a % cols) * 0.18f, (float)(a / cols) * 0.18f},
                             (float)mt.layer, (float)mt.layer, 0, mt.glow, (float)mt.flags,
                             {(uint8_t)mt.col, (uint8_t)(mt.col >> 8), (uint8_t)(mt.col >> 16), (uint8_t)(mt.col >> 24)}};
            }
        }
}

static void rglow_sprite(const Rig *g, v3 lp, float size, uint32_t col) {
    Mat mt = matg(MAT_GLOW, col, 1.0f);
    mesh_billboard(g->a, rw(g, lp), size * g->s, g->cr, g->cu, 0, &mt);
}

/*Two-bone limb: the joint between a and b, bent towards pole. b is pulled
 * in when it is out of reach.*/
static v3 ik(v3 a, v3 *b, float l1, float l2, v3 pole) {
    v3 d = v3sub(*b, a);
    float L = v3len(d), max = (l1 + l2) * 0.998f;
    if (L < 1e-4f) { d = v3m(0, -1, 0); L = 1e-4f; }
    if (L > max) {
        *b = v3add(a, v3scale(d, max / L));
        d = v3sub(*b, a);
        L = max;
    }
    v3 u = v3scale(d, 1.0f / L);
    float x = (l1 * l1 - l2 * l2 + L * L) / (2 * L), h = sqrtf(fmaxf(0, l1 * l1 - x * x));
    v3 p = v3sub(pole, v3scale(u, v3dot(pole, u)));
    return v3add(a, v3add(v3scale(u, x), v3scale(v3norm(p), h)));
}

/*Rotation that takes +Y to dir, +Z as close as possible to fwd.*/
static m3 aim(v3 dir, v3 fwd) {
    v3 y = v3norm(dir), x = v3cross(y, fwd);
    if (v3dot(x, x) < 1e-6f) x = v3cross(y, v3m(1, 0, 0.01f));
    x = v3norm(x);
    v3 z = v3cross(x, y);
    m3 r = {{x.x, y.x, z.x, x.y, y.y, z.y, x.z, y.z, z.z}};
    return r;
}

/*One eye: white, iris, a spark of light; or a glowing slit.*/
static void eye(const Rig *g, v3 c, float r, uint32_t col, bool glow, float open, float side) {
    if (glow) {
        rell(g, c, v3m(r * 1.05f, r * 0.80f, r * 0.55f), m3rotz(side * 0.25f), rmat(g, MAT_WHITE, col, 1.0f), 7);
        rglow_sprite(g, v3add(c, v3m(0, 0, r)), r * 4.2f, col_scale(col, 0.55f));
        return;
    }
    if (open < 0.2f) return; /*blinking*/
    Mat w = rmat(g, MAT_WHITE, RGBA8(250, 248, 244, 255), 0.05f), i = rmat(g, MAT_WHITE, col, 0.02f);
    w.flags = i.flags = SV_BODY;
    rell(g, c, v3m(r, r * 1.15f * open, r * 0.45f), ID, w, 9);
    rell(g, v3add(c, v3m(-side * r * 0.12f, -r * 0.05f, r * 0.22f)), v3m(r * 0.62f, r * 0.80f * open, r * 0.34f), ID, i, 8);
    if (g->q > 0) rell(g, v3add(c, v3m(r * 0.18f, r * 0.34f, r * 0.50f)), v3m(r * 0.18f, r * 0.20f, r * 0.10f), ID, rmat(g, MAT_WHITE, WHITE, 0.7f), 5);
}

static float blink(float t, uint32_t seed) {
    float k = fmodf(t + (float)(seed & 31) * 0.37f, 4.3f);
    return k < 0.14f ? 0.1f : 1.0f;
}

/* ------------------------------------------------------------------ */
/* Colours                                                             */
/* ------------------------------------------------------------------ */

static uint32_t seed_col(uint32_t seed, int k, float h0, float hspan, float s, float v) {
    float h = h0 + hspan * hash1f(seed * 2654435761u + (uint32_t)k * 97u);
    float vv = v * (0.85f + 0.3f * hash1f(seed + (uint32_t)k * 131u));
    return col_hsv(h, s, clampf(vv, 0, 1), 255);
}

static uint32_t class_color(int cls) {
    static const uint32_t C[CLASS_COUNT] = {
        [CLASS_BARBARIAN] = RGBA8(150, 70, 40, 255), [CLASS_BARD] = RGBA8(180, 60, 140, 255),
        [CLASS_CLERIC] = RGBA8(230, 225, 210, 255),  [CLASS_DRUID] = RGBA8(70, 130, 60, 255),
        [CLASS_FIGHTER] = RGBA8(160, 40, 40, 255),   [CLASS_MONK] = RGBA8(230, 150, 40, 255),
        [CLASS_PALADIN] = RGBA8(60, 90, 190, 255),   [CLASS_RANGER] = RGBA8(60, 100, 50, 255),
        [CLASS_ROGUE] = RGBA8(55, 55, 65, 255),      [CLASS_SORCERER] = RGBA8(170, 40, 60, 255),
        [CLASS_WARLOCK] = RGBA8(90, 40, 120, 255),   [CLASS_WIZARD] = RGBA8(40, 60, 160, 255),
    };
    if (cls < 0 || cls >= CLASS_COUNT) return RGBA8(120, 120, 130, 255);
    return C[cls];
}

int weapon_from_name(const char *n) {
    if (!n || !n[0]) return WPN_NONE;
    static const struct { const char *kw; int w; } T[] = {
        {"bow", WPN_BOW}, {"crossbow", WPN_BOW}, {"staff", WPN_STAFF}, {"wand", WPN_STAFF},
        {"rod", WPN_STAFF}, {"axe", WPN_AXE}, {"halberd", WPN_AXE}, {"mace", WPN_MACE},
        {"hammer", WPN_MACE}, {"flail", WPN_MACE}, {"morning", WPN_MACE}, {"dagger", WPN_DAGGER},
        {"knife", WPN_DAGGER}, {"sickle", WPN_DAGGER}, {"spear", WPN_SPEAR}, {"pike", WPN_SPEAR},
        {"trident", WPN_SPEAR}, {"lance", WPN_SPEAR}, {"club", WPN_CLUB}, {"cudgel", WPN_CLUB},
        {"sword", WPN_SWORD}, {"blade", WPN_SWORD}, {"rapier", WPN_SWORD}, {"scimitar", WPN_SWORD},
        {"katana", WPN_SWORD}, {"saber", WPN_SWORD},
    };
    for (size_t i = 0; i < sizeof(T) / sizeof(T[0]); i++)
        if (strcasestr(n, T[i].kw)) return T[i].w;
    if (strcasestr(n, "bare") || strcasestr(n, "unarmed")) return WPN_NONE;
    return WPN_SWORD;
}

/* ------------------------------------------------------------------ */
/* Weapons                                                             */
/* ------------------------------------------------------------------ */

/*A weapon in the hand at h, pointing along dir; edge is the side the blade
 * cuts with.*/
static void weapon(const Rig *g0, int w, v3 h, v3 dir, v3 edge) {
    Rig k = rsub(g0, h, aim(dir, edge));
    const Rig *g = &k;
    Mat steel = rmat(g, MAT_METAL, RGBA8(226, 232, 242, 255), 0.04f), dark = rmat(g, MAT_IRON, RGBA8(150, 146, 150, 255), 0);
    Mat wood = rmat(g, MAT_TIMBER, RGBA8(255, 220, 180, 255), 0), gold = rmat(g, MAT_METAL, RGBA8(240, 196, 96, 255), 0.05f), grip = rmat(g, MAT_LEATHER, RGBA8(110, 74, 50, 255), 0);
#define PT(x, y, z) v3m(x, y, z)
    switch (w) {
    case WPN_SWORD:
    case WPN_DAGGER: {
        float L = w == WPN_SWORD ? 0.62f : 0.30f, W = w == WPN_SWORD ? 0.042f : 0.032f;
        /*blade: a diamond section, wide in the plane of the cut*/
        v3 p[5] = {PT(0, 0.05f, 0), PT(0, 0.10f, 0), PT(0, L * 0.6f, 0), PT(0, L * 0.88f, 0), PT(0, L + 0.03f, 0)};
        float r[5] = {W, W, W * 0.92f, W * 0.72f, 0.002f};
        rtubef(g, p, r, 5, 4, v3m(0, 0, 1), 0.24f, steel);
        v3 gp[3] = {PT(0, 0.05f, -W * 2.6f), PT(0, 0.035f, 0), PT(0, 0.05f, W * 2.6f)};
        float gr[3] = {0.014f, 0.022f, 0.014f};
        rtube(g, gp, gr, 3, 6, gold);
        v3 hp[2] = {PT(0, -0.075f, 0), PT(0, 0.035f, 0)};
        float hr[2] = {0.016f, 0.017f};
        rtube(g, hp, hr, 2, 6, grip);
        rell(g, PT(0, -0.095f, 0), v3m(0.025f, 0.022f, 0.025f), ID, gold, 7);
        break;
    }
    case WPN_AXE: {
        v3 p[2] = {PT(0, -0.18f, 0), PT(0, 0.50f, 0)};
        float r[2] = {0.019f, 0.017f};
        rtube(g, p, r, 2, 6, wood);
        /*the head: a fan from the shaft to a curved edge*/
        v3 P[4 * 5];
        for (int side = 0; side < 2; side++) {
            for (int j = 0; j < 4; j++)
                for (int i = 0; i < 5; i++) {
                    float u = (float)i / 4 * 2 - 1, v = (float)j / 3;
                    float th = 0.022f * (1 - v) * (side ? -1.0f : 1.0f);
                    P[j * 5 + i] = PT(th, 0.40f + u * lerpf(0.045f, 0.135f, v * v) * (side ? -1.0f : 1.0f), 0.01f + v * (0.18f - 0.045f * u * u));
                }
            rsheet(g, P, 4, 5, steel);
        }
        rell(g, PT(0, 0.40f, -0.01f), v3m(0.034f, 0.06f, 0.034f), ID, dark, 7);
        rhorn(g, PT(0, 0.40f, -0.02f), v3m(0, 0, -1), v3m(0, 0, 0), 0.10f, 0.026f, 3, 5, dark);
        break;
    }
    case WPN_MACE:
    case WPN_CLUB: {
        if (w == WPN_CLUB) {
            v3 p[5] = {PT(0, -0.12f, 0), PT(0, 0.10f, 0), PT(0.01f, 0.32f, 0), PT(0, 0.50f, 0.01f), PT(0, 0.58f, 0.01f)};
            float r[5] = {0.024f, 0.028f, 0.052f, 0.075f, 0.040f};
            rtube(g, p, r, 5, 8, wood);
            for (int i = 0; i < 6; i++) {
                float a = (float)i * 2.4f;
                rhorn(g, PT(cosf(a) * 0.05f, 0.34f + 0.035f * (float)i, sinf(a) * 0.05f), v3m(cosf(a), 0.2f, sinf(a)), v3m(0, 0, 0), 0.06f, 0.014f, 2, 5, dark);
            }
        } else {
            v3 p[2] = {PT(0, -0.12f, 0), PT(0, 0.42f, 0)};
            float r[2] = {0.018f, 0.018f};
            rtube(g, p, r, 2, 6, grip);
            rell(g, PT(0, 0.46f, 0), v3m(0.062f, 0.072f, 0.062f), ID, dark, 9);
            for (int i = 0; i < 6; i++) rbox(g, v3m(cosf((float)i * MX_TAU / 6) * 0.062f, 0.46f, sinf((float)i * MX_TAU / 6) * 0.062f), v3m(0.034f, 0.066f, 0.010f), 0.008f, m3roty(-(float)i * MX_TAU / 6), steel);
            rell(g, PT(0, 0.55f, 0), v3m(0.018f, 0.035f, 0.018f), ID, gold, 6);
        }
        break;
    }
    case WPN_STAFF: {
        v3 p[7];
        float r[7];
        for (int i = 0; i < 7; i++) {
            float t = (float)i / 6;
            p[i] = PT(sinf(t * 9) * 0.008f, -0.66f + 1.36f * t, cosf(t * 7) * 0.008f);
            r[i] = 0.020f + 0.006f * t;
        }
        rtube(g, p, r, 7, 7, wood);
        for (int s = 0; s < 3; s++) { /*claws that hold the stone*/
            float a = (float)s / 3 * MX_TAU;
            v3 d = v3m(cosf(a), 0, sinf(a));
            v3 c[4] = {PT(0, 0.66f, 0), v3add(PT(0, 0.74f, 0), v3scale(d, 0.062f)), v3add(PT(0, 0.82f, 0), v3scale(d, 0.060f)), v3add(PT(0, 0.89f, 0), v3scale(d, 0.025f))};
            float cr[4] = {0.020f, 0.016f, 0.012f, 0.003f};
            rtube(g, c, cr, 4, 5, wood);
        }
        rell(g, PT(0, 0.785f, 0), v3m(0.048f, 0.060f, 0.048f), ID, rmat(g, MAT_CRYSTAL, RGBA8(130, 205, 255, 255), 0.8f), 8);
        rglow_sprite(g, PT(0, 0.785f, 0), 0.22f, RGBA8(70, 130, 220, 255));
        break;
    }
    case WPN_SPEAR: {
        v3 p[2] = {PT(0, -0.55f, 0), PT(0, 0.74f, 0)};
        float r[2] = {0.016f, 0.016f};
        rtube(g, p, r, 2, 6, wood);
        v3 q[4] = {PT(0, 0.72f, 0), PT(0, 0.79f, 0), PT(0, 0.86f, 0), PT(0, 1.0f, 0)};
        float qr[4] = {0.020f, 0.048f, 0.038f, 0.002f};
        rtubef(g, q, qr, 4, 4, v3m(0, 0, 1), 0.3f, steel);
        break;
    }
    case WPN_BOW: {
        v3 p[9];
        float r[9];
        for (int i = 0; i < 9; i++) {
            float a = ((float)i / 8 * 2 - 1), c = 1 - a * a;
            p[i] = PT(0, a * 0.42f, 0.13f * c - 0.10f + (fabsf(a) > 0.9f ? 0.02f : 0));
            r[i] = 0.010f + 0.011f * c;
        }
        rtube(g, p, r, 9, 6, wood);
        v3 st[3] = {p[0], PT(0, 0, p[0].z), p[8]};
        float sr[3] = {0.003f, 0.003f, 0.003f};
        rtube(g, st, sr, 3, 4, rmat(g, MAT_WHITE, RGBA8(235, 230, 215, 255), 0));
        break;
    }
    default: break;
    }
#undef PT
}

static void shield(const Rig *g0, v3 c, v3 face, uint32_t col) {
    Rig k = rsub(g0, c, aim(face, v3m(0, 1, 0)));
    static const float P[6][2] = {{0.19f, -0.015f}, {0.205f, 0.005f}, {0.19f, 0.022f}, {0.17f, 0.018f}, {0.10f, 0.045f}, {0.0f, 0.058f}};
    static const float B[4][2] = {{0.062f, 0.040f}, {0.055f, 0.065f}, {0.030f, 0.085f}, {0.0f, 0.092f}};
    Mat rim = rfade(&k, rmat(&k, MAT_METAL, RGBA8(226, 190, 110, 255), 0.03f)), field = rfade(&k, rmat(&k, MAT_METAL, col, 0));
    mesh_lathe(rtarget(&k), k.pos, P, 4, sides(&k, 16), k.R, k.s, &rim);
    mesh_lathe(rtarget(&k), k.pos, P + 3, 3, sides(&k, 16), k.R, k.s, &field);
    mesh_lathe(rtarget(&k), k.pos, B, 4, sides(&k, 10), k.R, k.s, &rim);
}

/* ------------------------------------------------------------------ */
/* Wings                                                               */
/* ------------------------------------------------------------------ */

/*Leathery wing of side s: arm, forearm and three fingers with skin between
 * them. open 0..1 folds it, lift (radians) beats it.*/
static void bat_wing(const Rig *g, v3 root, float s, float span, float open, float lift, uint32_t bone, uint32_t skin) {
    float cl = cosf(lift), sl = sinf(lift);
#define WP(x, y, z) v3add(root, v3m(s * (x) * span * cl, ((y) + (x) * sl) * span, (z) * span))
    float o = 0.35f + 0.65f * open;
    v3 elbow = WP(0.30f * o, 0.18f, -0.10f), wrist = WP(0.62f * o, 0.34f, 0.10f);
    v3 tip[4] = {WP(1.10f * o, 0.16f, -0.05f), WP(0.94f * o, -0.10f, -0.42f), WP(0.62f * o, -0.22f, -0.58f), WP(0.10f, -0.30f, -0.42f)};
    Mat bm = rmat(g, MAT_SKIN, bone, 0), sk = rmatu(g, MAT_LEATHER, skin, 0, 1);
    v3 arm[3] = {root, elbow, wrist};
    float ar[3] = {0.045f * span, 0.034f * span, 0.026f * span};
    rtube(g, arm, ar, 3, 7, bm);
    rhorn(g, wrist, v3m(s * 0.2f, 0.7f, 0.6f), v3m(0, -0.3f, 0.3f), 0.11f * span, 0.02f * span, 4, 5, rmat(g, MAT_BONE, RGBA8(225, 215, 190, 255), 0));
    v3 mids[4];
    for (int i = 0; i < 4; i++) {
        v3 from = i == 3 ? root : wrist;
        mids[i] = v3add(v3lerp(from, tip[i], 0.5f), v3m(0, 0.05f * span, 0));
        if (i == 3) continue;
        v3 f[3] = {from, mids[i], tip[i]};
        float fr[3] = {0.022f * span, 0.015f * span, 0.004f * span};
        rtube(g, f, fr, 3, 5, bm);
    }
    /*skin: from the wrist (or elbow) to a scalloped edge*/
    for (int i = 0; i < 3; i++) {
        v3 A0 = wrist, B0 = i == 2 ? elbow : wrist, P[4 * 5];
        for (int j = 0; j < 4; j++) {
            float v = (float)j / 3;
            for (int c = 0; c < 5; c++) {
                float u = (float)c / 4, sag = sinf(u * MX_PI);
                v3 a = v < 0.5f ? v3lerp(A0, mids[i], v * 2) : v3lerp(mids[i], tip[i], v * 2 - 1);
                v3 b = v < 0.5f ? v3lerp(B0, mids[i + 1], v * 2) : v3lerp(mids[i + 1], tip[i + 1], v * 2 - 1);
                v3 q = v3lerp(a, b, u), hub = v3lerp(A0, B0, u);
                P[j * 5 + c] = v3add(v3lerp(q, hub, 0.20f * sag * v), v3m(0, -0.05f * sag * span * v, 0));
            }
        }
        rsheet(g, P, 4, 5, sk);
    }
#undef WP
}

/*Feathered wing: three overlapping rows of feathers along an arched arm.*/
static void feather_wing(const Rig *g, v3 root, float s, float span, float open, float lift, uint32_t col, uint32_t tipc) {
    float cl = cosf(lift), sl = sinf(lift), o = 0.40f + 0.60f * open;
    Mat top = rmat(g, MAT_FUR, col, 0);
    v3 arm[5];
    float ar[5];
    for (int i = 0; i < 5; i++) {
        float t = (float)i / 4, x = t * 0.80f * o, y = 0.26f * sinf(t * 2.3f);
        arm[i] = v3add(root, v3m(s * x * span * cl, (y + x * sl) * span, (0.05f * t - 0.02f) * span));
        ar[i] = (0.055f - 0.028f * t) * span;
    }
    rtube(g, arm, ar, 5, 7, top);
    int n = g->q >= 2 ? 11 : 7;
    for (int row = 0; row < 2; row++)
        for (int i = 0; i < n; i++) {
            float t = ((float)i + 0.5f) / (float)n, k = t * 4;
            int e = (int)k > 3 ? 3 : (int)k;
            v3 b = v3lerp(arm[e], arm[e + 1], k - (float)e);
            float a = lerpf(-1.55f, -0.35f - 0.5f * (1 - open), t * t), len = (row ? 0.26f : 0.42f + 0.22f * t) * span;
            v3 d = v3norm(v3m(s * cosf(a) * cl * o, sinf(a) * 0.75f + cosf(a) * sl, -0.55f + 0.2f * t));
            Mat f = rmat(g, MAT_FUR, row ? col : col_mix(col, tipc, 0.35f + 0.5f * t), 0);
            v3 p[4] = {b, v3add(b, v3scale(d, len * 0.35f)), v3add(b, v3scale(d, len * 0.8f)), v3add(b, v3scale(d, len))};
            float w = (row ? 0.050f : 0.055f) * span, r[4] = {w * 0.5f, w, w * 0.9f, w * 0.1f};
            rtubef(g, p, r, 4, 6, v3cross(d, v3m(0, 0.3f, 1)), 0.22f, f);
        }
}

/* ------------------------------------------------------------------ */
/* Humanoid                                                            */
/* ------------------------------------------------------------------ */

enum { ARMOR_CLOTH = 0, ARMOR_LEATHER, ARMOR_PLATE, ARMOR_BARE };

typedef struct {
    float height, width;
    uint32_t skin, skin2, cloth, cloth2, trim, hair;
    int skin_mat, cloth_mat, armor;
    bool horns, big_horns, tail, spade_tail, ears_pointy, ears_cat, ears_rabbit, beak, snout, shell, halo, wings, fairy_wings;
    bool skeleton, hood, hat, cap, beard, glow_eyes, apron, crown, robe, quiver, mantle, tusks, stone;
    bool trunk, ears_big, centaur, bald;
    uint32_t eye_col;
    int weapon;
    bool shield, helm, cape;
    float hover;
} HumanoidLook;

/*Monsters: anatomy hinted by the name (players use their race instead).*/
static void name_features(HumanoidLook *L, const char *nm) {
    if (!nm || !nm[0]) return;
    if (strcasestr(nm, "centaur")) L->centaur = true;
    if (strcasestr(nm, "minotaur")) { L->big_horns = true; L->snout = true; L->skin_mat = MAT_FUR; }
    if (strcasestr(nm, "kobold") || strcasestr(nm, "lizard") || strcasestr(nm, "saurian")) { L->snout = true; L->tail = true; }
    if (strcasestr(nm, "elephant")) { L->trunk = true; L->ears_big = true; }
}

/*Hair in one of six cuts, over the head frame.*/
static void hair(const Rig *g, uint32_t seed, uint32_t col, float t, float move) {
    Mat h = rmatu(g, MAT_FUR, col, 0, 2.2f);
    int cut = (int)(hash_u32(seed * 7u) % 6u);
    rshell(g, v3m(0, 0.022f, -0.012f), v3m(0.168f, 0.182f, 0.172f), v3m(0, -0.42f, 1), 1.12f, 7, 12, h);
    /*fringe*/
    for (int i = -2; i <= 2; i++) {
        float x = 0.052f * (float)i + (cut & 1 ? 0.02f : -0.01f);
        v3 p[3] = {v3m(x * 0.8f, 0.168f, 0.075f), v3m(x * 1.12f, 0.140f, 0.146f), v3m(x * 1.35f + (cut & 1 ? 0.02f : -0.02f), 0.082f + 0.012f * fabsf((float)i), 0.152f - 0.014f * fabsf((float)i))};
        float r[3] = {0.044f, 0.036f, 0.006f};
        rtubef(g, p, r, 3, 6, v3m(1, 0, 0), 0.55f, h);
    }
    float sway = sinf(t * 2.1f) * 0.015f, back = 0.05f * move;
    if (cut == 1 || cut == 4) { /*long, down the back*/
        v3 p[5] = {v3m(0, 0.08f, -0.13f), v3m(0, -0.05f, -0.165f), v3m(sway, -0.18f, -0.155f - back), v3m(sway * 2, -0.29f, -0.15f - back * 2), v3m(sway * 2, -0.36f, -0.14f - back * 2)};
        float r[5] = {0.12f, 0.15f, 0.145f, 0.11f, 0.03f};
        rtubef(g, p, r, 5, 10, v3m(1, 0, 0), 0.40f, h);
    } else if (cut == 2) { /*ponytail*/
        v3 p[5] = {v3m(0, 0.10f, -0.15f), v3m(0, 0.115f, -0.215f), v3m(sway, 0.03f, -0.265f - back), v3m(sway * 2, -0.10f, -0.255f - back * 2), v3m(sway * 3, -0.21f, -0.23f - back * 2)};
        float r[5] = {0.035f, 0.040f, 0.058f, 0.045f, 0.006f};
        rtube(g, p, r, 5, 8, h);
    } else if (cut == 3) { /*spikes*/
        for (int i = 0; i < 9; i++) {
            float a = (float)i * 2.4f, q = sqrtf((float)i / 9.0f) * 0.9f;
            v3 d = v3norm(v3m(cosf(a) * q, 1.0f, sinf(a) * q - 0.25f));
            rhorn(g, v3m(d.x * 0.12f, 0.03f + d.y * 0.13f, d.z * 0.12f), d, v3m(0, 0, -0.35f), 0.14f, 0.05f, 4, 6, h);
        }
    } else if (cut == 5) /*bun*/
        rell(g, v3m(0, 0.165f, -0.115f), v3m(0.066f, 0.062f, 0.066f), ID, h, 9);
}

/*The head, in its own frame (origin at the centre of the skull).*/
static void head(const Rig *g, const ModelParams *p, const HumanoidLook *L, float t) {
    int sm = L->skin_mat;
    Mat skin = rmat(g, sm, L->skin, 0), shade = rmat(g, sm, col_scale(L->skin, 0.80f), 0), bone = rmat(g, MAT_BONE, RGBA8(236, 226, 200, 255), 0);
    float bl = blink(t, p->seed);
    if (L->skeleton) {
        Mat pit = rmat(g, MAT_WHITE, RGBA8(18, 14, 16, 255), 0);
        rell(g, v3m(0, 0.03f, -0.01f), v3m(0.138f, 0.142f, 0.152f), ID, skin, 12);
        rell(g, v3m(0, -0.055f, 0.065f), v3m(0.082f, 0.062f, 0.075f), ID, skin, 10);
        rell(g, v3m(0, -0.108f - (p->attack > 0 ? 0.03f : 0), 0.055f), v3m(0.074f, 0.030f, 0.074f), ID, skin, 9);
        for (int s = -1; s <= 1; s += 2) {
            rell(g, v3m(0.055f * (float)s, 0.012f, 0.118f), v3m(0.038f, 0.040f, 0.028f), ID, pit, 9);
            eye(g, v3m(0.055f * (float)s, 0.012f, 0.140f), 0.014f, L->eye_col, true, 1, (float)s);
        }
        rell(g, v3m(0, -0.030f, 0.140f), v3m(0.013f, 0.020f, 0.012f), ID, pit, 6);
        for (int i = -2; i <= 2 && g->q > 0; i++) rbox(g, v3m(0.022f * (float)i, -0.085f, 0.132f - 0.004f * (float)(i * i)), v3m(0.009f, 0.016f, 0.008f), 0.003f, ID, bone);
    } else {
        /*skull, cheeks and chin, neck*/
        rell(g, v3m(0, 0.012f, 0), v3m(0.150f, 0.160f, 0.155f), ID, skin, 14);
        rell(g, v3m(0, -0.072f, 0.028f), v3m(0.112f, 0.088f, 0.112f), ID, skin, 12);
        float ey = -0.004f, ez = 0.140f, ex = 0.060f;
        if (L->snout || L->big_horns) {
            float w = L->big_horns ? 1.25f : 1.0f, lo = L->big_horns ? 0.10f : 0.125f;
            v3 q[4] = {v3m(0, -0.040f, 0.07f), v3m(0, -0.055f, 0.07f + lo * 0.6f), v3m(0, -0.062f, 0.07f + lo * 1.1f), v3m(0, -0.062f, 0.07f + lo * 1.35f)};
            float r[4] = {0.100f * w, 0.078f * w, 0.064f * w, 0.030f * w};
            rtubef(g, q, r, 4, 10, v3m(1, 0, 0), 0.78f, skin);
            for (int s = -1; s <= 1; s += 2) rell(g, v3m(0.026f * w * (float)s, -0.040f, 0.075f + lo * 1.32f), v3m(0.011f, 0.009f, 0.010f), ID, rmat(g, MAT_WHITE, RGBA8(40, 26, 24, 255), 0), 5);
            if (L->big_horns) { /*nose ring*/
                v3 n[7];
                float nr[7];
                for (int i = 0; i < 7; i++) { float a = (float)i / 6 * MX_PI * 1.3f - 0.47f; n[i] = v3m(-cosf(a) * 0.026f, -0.082f - sinf(a) * 0.028f, 0.075f + lo * 1.38f); nr[i] = 0.005f; }
                rtube(g, n, nr, 7, 5, rmat(g, MAT_METAL, RGBA8(236, 196, 90, 255), 0.05f));
            }
            ey = 0.036f; ez = 0.130f; ex = 0.070f;
        } else if (L->beak) {
            Mat bk = rmat(g, MAT_BONE, RGBA8(244, 186, 74, 255), 0);
            v3 q[4] = {v3m(0, -0.020f, 0.11f), v3m(0, -0.030f, 0.19f), v3m(0, -0.055f, 0.245f), v3m(0, -0.090f, 0.265f)};
            float r[4] = {0.058f, 0.044f, 0.024f, 0.003f};
            rtubef(g, q, r, 4, 8, v3m(1, 0, 0), 0.9f, bk);
            ey = 0.022f; ex = 0.075f; ez = 0.128f;
        } else if (L->trunk) {
            float sw = sinf(t * 1.6f) * 0.05f;
            v3 q[6] = {v3m(0, -0.03f, 0.11f), v3m(0, -0.08f, 0.19f), v3m(sw * 0.3f, -0.17f, 0.215f), v3m(sw * 0.7f, -0.27f, 0.205f), v3m(sw, -0.35f, 0.215f), v3m(sw * 1.3f, -0.39f, 0.255f)};
            float r[6] = {0.066f, 0.054f, 0.045f, 0.038f, 0.032f, 0.024f};
            rtube(g, q, r, 6, 9, skin);
            for (int s = -1; s <= 1; s += 2) rhorn(g, v3m(0.065f * (float)s, -0.085f, 0.11f), v3m(0.15f * (float)s, -0.35f, 1), v3m(0, 0.55f, 0), 0.17f, 0.020f, 5, 6, bone);
            ey = 0.030f; ex = 0.078f; ez = 0.122f;
        } else {
            rell(g, v3m(0, -0.036f, 0.152f), v3m(0.018f, 0.022f, 0.022f), ID, shade.layer == MAT_SKIN ? rmat(g, sm, col_scale(L->skin, 0.93f), 0) : skin, 7);
            if (g->q > 0) rell(g, v3m(0, -0.092f, 0.126f), v3m(0.026f, 0.005f, 0.010f), ID, rmat(g, MAT_SKIN, col_mix(col_scale(L->skin, 0.55f), RGBA8(150, 60, 56, 255), 0.4f), 0), 6);
        }
        for (int s = -1; s <= 1; s += 2) {
            float f = (float)s;
            eye(g, v3m(ex * f, ey, ez), 0.030f, L->eye_col, L->glow_eyes, bl, f);
            /*brow*/
            if (!L->glow_eyes && !L->helm && sm == MAT_SKIN && g->q > 0) {
                v3 q[3] = {v3m(0.026f * f, ey + 0.045f, ez + 0.012f), v3m(0.060f * f, ey + 0.056f, ez + 0.006f), v3m(0.092f * f, ey + 0.046f, ez - 0.016f)};
                float r[3] = {0.006f, 0.008f, 0.003f};
                rtube(g, q, r, 3, 5, rmat(g, MAT_FUR, L->hair ? col_scale(L->hair, 0.8f) : col_scale(L->skin, 0.5f), 0));
            }
            if (L->ears_big) rell(g, v3m(0.215f * f, 0.0f, -0.02f), v3m(0.100f, 0.135f, 0.018f), m3mul(m3roty(-0.45f * f), m3rotx(sinf(t * 1.9f) * 0.06f)), skin, 10);
            else if (L->ears_rabbit) {
                v3 q[4] = {v3m(0.055f * f, 0.13f, -0.01f), v3m(0.075f * f, 0.25f, -0.02f), v3m(0.095f * f, 0.37f, -0.04f), v3m(0.110f * f, 0.44f, -0.07f)};
                float r[4] = {0.030f, 0.048f, 0.038f, 0.006f};
                rtubef(g, q, r, 4, 8, v3m(1, 0, 0), 0.45f, skin);
            } else if (L->ears_cat) {
                rhorn(g, v3m(0.092f * f, 0.115f, 0.0f), v3m(0.35f * f, 1, 0), v3m(0, 0, 0), 0.125f, 0.056f, 3, 6, skin);
                rhorn(g, v3m(0.092f * f, 0.115f, 0.022f), v3m(0.35f * f, 1, 0), v3m(0, 0, 0), 0.090f, 0.034f, 3, 6, rmat(g, MAT_SKIN, RGBA8(236, 170, 160, 255), 0));
            } else if (L->ears_pointy) {
                v3 q[3] = {v3m(0.135f * f, -0.012f, -0.005f), v3m(0.185f * f, 0.028f, -0.035f), v3m(0.262f * f, 0.078f, -0.070f)};
                float r[3] = {0.036f, 0.030f, 0.003f};
                rtubef(g, q, r, 3, 7, v3m(0, 1, 0.3f), 0.45f, skin);
            } else if (!L->snout && !L->beak && !L->hood && !L->helm)
                rell(g, v3m(0.150f * f, -0.012f, -0.005f), v3m(0.020f, 0.036f, 0.026f), ID, skin, 7);
            if (L->tusks) rhorn(g, v3m(0.042f * f, -0.098f, 0.115f), v3m(0.1f * f, 1, 0.45f), v3m(0, 0, 0), 0.055f, 0.013f, 3, 5, bone);
        }
    }
    if (L->beard && !L->helm) {
        Mat b = rmatu(g, MAT_FUR, L->hair, 0, 2);
        v3 q[5] = {v3m(0, -0.050f, 0.085f), v3m(0, -0.115f, 0.110f), v3m(0, -0.19f, 0.115f), v3m(0, -0.27f, 0.105f), v3m(0, -0.33f, 0.10f)};
        float r[5] = {0.105f, 0.105f, 0.086f, 0.052f, 0.006f};
        rtubef(g, q, r, 5, 10, v3m(1, 0, 0), 0.55f, b);
        for (int s = -1; s <= 1; s += 2) { /*moustache*/
            v3 u[3] = {v3m(0.004f * (float)s, -0.066f, 0.150f), v3m(0.045f * (float)s, -0.074f, 0.146f), v3m(0.090f * (float)s, -0.110f, 0.122f)};
            float ur[3] = {0.014f, 0.017f, 0.003f};
            rtube(g, u, ur, 3, 6, b);
        }
    }
    if (L->horns || L->big_horns) {
        Mat h = rmat(g, MAT_BONE, L->big_horns ? RGBA8(232, 218, 188, 255) : RGBA8(92, 78, 76, 255), 0);
        for (int s = -1; s <= 1; s += 2) {
            float f = (float)s;
            if (L->big_horns) {
                v3 q[6] = {v3m(0.105f * f, 0.085f, 0), v3m(0.19f * f, 0.11f, 0.01f), v3m(0.27f * f, 0.16f, 0.03f), v3m(0.315f * f, 0.24f, 0.05f), v3m(0.315f * f, 0.33f, 0.06f), v3m(0.29f * f, 0.38f, 0.06f)};
                float r[6] = {0.046f, 0.044f, 0.038f, 0.028f, 0.015f, 0.002f};
                rtube(g, q, r, 6, 8, h);
            } else {
                v3 q[5] = {v3m(0.070f * f, 0.115f, 0.075f), v3m(0.095f * f, 0.185f, 0.065f), v3m(0.118f * f, 0.24f, 0.015f), v3m(0.125f * f, 0.262f, -0.05f), v3m(0.115f * f, 0.262f, -0.11f)};
                float r[5] = {0.030f, 0.027f, 0.021f, 0.013f, 0.002f};
                rtube(g, q, r, 5, 7, h);
            }
        }
    }
    Mat c2 = rmatu(g, MAT_CLOTH, L->cloth2, 0, 1), gold = rmat(g, MAT_METAL, RGBA8(244, 204, 104, 255), 0.08f);
    if (L->helm) {
        Mat steel = rmat(g, MAT_METAL, RGBA8(214, 220, 232, 255), 0.02f);
        rshell(g, v3m(0, 0.022f, -0.005f), v3m(0.182f, 0.192f, 0.186f), v3m(0, -0.55f, 1), 1.02f, 8, 14, steel);
        /*brow band, nose guard, crest*/
        v3 b[9];
        float br[9];
        for (int i = 0; i < 9; i++) { float a = ((float)i / 8 - 0.5f) * 2.7f; b[i] = v3m(sinf(a) * 0.184f, 0.055f, cosf(a) * 0.180f - 0.005f); br[i] = 0.017f; }
        rtube(g, b, br, 9, 6, gold);
        v3 n[2] = {v3m(0, 0.06f, 0.183f), v3m(0, -0.048f, 0.186f)};
        float nr[2] = {0.015f, 0.010f};
        rtube(g, n, nr, 2, 5, steel);
        v3 k[7];
        float kr[7];
        for (int i = 0; i < 7; i++) { float a = 0.35f + (float)i / 6 * 2.1f; k[i] = v3m(0, 0.022f + sinf(a) * 0.225f, cosf(a) * 0.215f - 0.005f); kr[i] = 0.034f * sinf((float)i / 6 * 2.6f + 0.35f); }
        rtubef(g, k, kr, 7, 6, v3m(1, 0, 0), 1.6f, rmatu(g, MAT_FUR, L->cloth, 0, 2));
    } else if (L->hood) {
        rshell(g, v3m(0, 0.020f, -0.010f), v3m(0.192f, 0.205f, 0.200f), v3m(0, -0.30f, 1), 0.98f, 8, 14, c2);
        /*rolled hem and the point behind*/
        v3 b[11];
        float br[11];
        for (int i = 0; i < 11; i++) { float a = (float)i / 10 * MX_TAU; b[i] = v3m(cosf(a) * 0.162f, 0.020f + sinf(a) * 0.180f - 0.030f, 0.098f - sinf(a) * 0.040f); br[i] = 0.017f; }
        rtube(g, b, br, 11, 6, c2);
        rhorn(g, v3m(0, 0.13f, -0.13f), v3m(0, 0.30f, -0.8f), v3m(0, -0.9f, -0.1f), 0.17f, 0.085f, 5, 8, c2);
    } else if (L->hat) {
        static const float BR[7][2] = {{0.150f, 0.0f}, {0.225f, -0.012f}, {0.300f, 0.006f}, {0.303f, 0.016f}, {0.225f, 0.006f}, {0.155f, 0.030f}, {0.150f, 0.034f}};
        Rig k = rsub(g, v3m(0, 0.095f, -0.010f), m3rotx(-0.13f));
        Mat cl = rfade(&k, c2);
        mesh_lathe(rtarget(&k), k.pos, BR, 7, sides(g, 18), k.R, k.s, &cl);
        v3 q[6] = {v3m(0, 0.0f, 0), v3m(0, 0.10f, 0.004f), v3m(0.01f, 0.21f, -0.012f), v3m(0.02f, 0.31f, -0.06f), v3m(0.03f, 0.37f, -0.13f), v3m(0.03f, 0.385f, -0.20f)};
        float r[6] = {0.160f, 0.128f, 0.090f, 0.056f, 0.030f, 0.004f};
        rtube(&k, q, r, 6, 12, c2);
        v3 bp[2] = {v3m(0, 0.020f, 0), v3m(0, 0.060f, 0.002f)};
        float bb[2] = {0.160f, 0.146f};
        rtube(&k, bp, bb, 2, 14, gold);
        rell(&k, v3m(0, 0.043f, 0.155f), v3m(0.026f, 0.026f, 0.014f), ID, rmat(g, MAT_CRYSTAL, RGBA8(120, 210, 255, 255), 0.6f), 7);
        if (!L->bald) hair(g, 1u, L->hair, t, p->move);
    } else if (L->cap) { /*soft cap with a feather*/
        if (L->hair) hair(g, p->seed, L->hair, t, p->move);
        rell(g, v3m(0.02f, 0.135f, -0.02f), v3m(0.195f, 0.062f, 0.195f), m3rotz(-0.18f), c2, 13);
        v3 q[5] = {v3m(0.15f, 0.12f, 0.05f), v3m(0.20f, 0.23f, 0.0f), v3m(0.215f, 0.32f, -0.08f), v3m(0.20f, 0.36f, -0.18f), v3m(0.18f, 0.35f, -0.26f)};
        float r[5] = {0.010f, 0.035f, 0.040f, 0.028f, 0.003f};
        rtubef(g, q, r, 5, 6, v3m(1, 0, 0), 0.25f, rmatu(g, MAT_FUR, RGBA8(255, 236, 170, 255), 0, 3));
    } else if (!L->skeleton && L->hair && !L->bald && L->skin_mat == MAT_SKIN && !L->big_horns && !L->trunk)
        hair(g, p->seed, L->hair, t, p->move);
    if (L->crown) {
        static const float CR[4][2] = {{0.158f, 0.0f}, {0.166f, 0.0f}, {0.172f, 0.052f}, {0.164f, 0.054f}};
        Rig k = rsub(g, v3m(0, 0.105f, -0.005f), m3rotx(-0.10f));
        Mat gm = rfade(&k, gold);
        mesh_lathe(rtarget(&k), k.pos, CR, 4, sides(g, 14), k.R, k.s, &gm);
        for (int i = 0; i < 7; i++) {
            float a = (float)i / 7 * MX_TAU + MX_PI * 0.5f;
            v3 b = v3m(cosf(a) * 0.168f, 0.045f, sinf(a) * 0.168f);
            rhorn(&k, b, v3m(cosf(a) * 0.2f, 1, sinf(a) * 0.2f), v3m(0, 0, 0), 0.085f, 0.028f, 3, 5, gold);
            if (i == 0) rell(&k, v3add(b, v3m(0, -0.015f, 0.008f)), v3m(0.020f, 0.022f, 0.012f), ID, rmat(g, MAT_CRYSTAL, RGBA8(255, 70, 70, 255), 0.5f), 6);
        }
    }
}

/*Key poses of the weapon hand: wind up, strike, recover.*/
static v3 swing(float k, v3 rest, v3 up, v3 hit) {
    if (k <= 0) return rest;
    if (k < 0.26f) return v3lerp(rest, up, smoothstepf(0, 0.26f, k));
    if (k < 0.44f) return v3lerp(up, hit, smoothstepf(0.24f, 0.44f, k));
    if (k < 0.58f) return hit;
    return v3lerp(hit, rest, smoothstepf(0.58f, 1.0f, k));
}

static void humanoid(const Rig *g0, const ModelParams *p, const HumanoidLook *L0, ModelOut *out) {
    HumanoidLook Lv = *L0;
    if (p->kind != KIND_PLAYER) name_features(&Lv, p->name);
    if (Lv.centaur && !Lv.skin2) Lv.skin2 = col_scale(Lv.skin, 0.7f);
    if (!Lv.trim) Lv.trim = RGBA8(236, 196, 104, 255);
    const HumanoidLook *L = &Lv;
    Rig rg = *g0;
    rg.s *= L->height;
    const Rig *g = &rg;
    const float W = L->width, t = p->time, ph = p->walk, mv = p->move;
    const float head_k = L->height < 0.8f ? 1.18f : L->height > 1.15f ? 0.86f : 1.0f; /*small folk have big heads*/
    float breathe = sinf(t * 1.9f + (float)(p->seed & 63)) * 0.007f;
    float bob = -0.020f * mv + 0.030f * mv * fabsf(sinf(ph));
    float hover = L->hover > 0 ? L->hover + sinf(t * 2.0f) * 0.05f : 0;
    float strike = p->attack > 0.24f && p->attack < 0.62f ? sinf((p->attack - 0.24f) / 0.38f * MX_PI) : 0;
    const float HIP = 0.50f;
    float hip = HIP + bob + hover, lean = 0.13f * mv + 0.26f * strike + (L->hover > 0 ? 0.10f : 0), twist = 0.16f * sinf(ph) * mv + 0.35f * strike;
    if (L->centaur) hip += 0.12f;

    bool plate = L->armor == ARMOR_PLATE, leather = L->armor == ARMOR_LEATHER, bare = L->armor == ARMOR_BARE;
    int cm = L->cloth_mat;
    Mat skin = rmat(g, L->skin_mat, L->skin, 0), cloth = rmatu(g, cm, L->cloth, 0, 1.2f), cloth2 = rmatu(g, cm == MAT_METAL ? MAT_CLOTH : cm, L->cloth2, 0, 1.2f);
    Mat hide = rmatu(g, MAT_LEATHER, RGBA8(128, 88, 58, 255), 0, 1.4f), boot = rmatu(g, MAT_LEATHER, col_mix(L->cloth2, RGBA8(84, 58, 42, 255), 0.65f), 0, 1.4f);
    Mat steel = rmat(g, MAT_METAL, RGBA8(212, 218, 230, 255), 0.01f), gold = rmat(g, MAT_METAL, L->trim, 0.04f);
    if (L->stone) { hide = boot = cloth2 = cloth; }

    /*--- torso frame: origin at the hips ---*/
    m3 TR = m3mul(m3roty(twist), m3rotx(lean));
    Rig tr = rsub(g, v3m(0, hip, 0), TR);
#define TP(x, y, z) v3add(v3m(0, hip, 0), m3apply(TR, v3m(x, y, z)))

    /*--- legs ---*/
    if (L->centaur) {
        Mat coat = rmatu(g, MAT_FUR, L->skin2, 0, 1.2f), hoof = rmat(g, MAT_BONE, RGBA8(70, 58, 52, 255), 0), mane = rmatu(g, MAT_FUR, L->hair ? L->hair : col_scale(L->skin2, 0.6f), 0, 2);
        v3 b[6] = {v3m(0, hip + 0.06f, 0.06f), v3m(0, hip - 0.05f, 0.04f), v3m(0, hip - 0.09f, -0.18f), v3m(0, hip - 0.08f, -0.42f), v3m(0, hip - 0.05f, -0.62f), v3m(0, hip - 0.07f, -0.72f)};
        float br[6] = {0.13f, 0.175f, 0.185f, 0.180f, 0.170f, 0.060f};
        rtube(g, b, br, 6, 12, coat);
        for (int i = 0; i < 4; i++) {
            float s = (i & 1) ? 1.0f : -1.0f, back = i >= 2 ? 1.0f : 0.0f, a = ph * 0.9f + ((i == 0 || i == 3) ? 0 : MX_PI);
            v3 h = v3m(0.105f * s, hip - 0.12f, 0.03f - 0.60f * back), f = v3m(0.110f * s, 0.05f + hover + fmaxf(0, -sinf(a)) * 0.11f * mv, h.z + cosf(a) * 0.20f * mv);
            float l = (hip - 0.12f - 0.05f) * 0.52f;
            v3 kn = ik(h, &f, l, l, v3m(0, 0, back > 0 ? -1 : 1));
            rlimb(g, h, kn, 0.075f, 0.042f, 0.05f, 8, coat);
            rlimb(g, kn, f, 0.040f, 0.028f, 0, 7, coat);
            rlimb(g, v3add(f, v3m(0, 0.01f, 0)), v3add(f, v3m(0, -0.045f, 0.012f)), 0.032f, 0.044f, 0, 7, hoof);
        }
        float wag = sinf(t * 2.2f) * 0.07f;
        v3 q[5] = {v3m(0, hip, -0.70f), v3m(wag * 0.4f, hip - 0.03f, -0.82f), v3m(wag, hip - 0.18f, -0.90f), v3m(wag * 1.5f, hip - 0.34f, -0.90f), v3m(wag * 1.6f, hip - 0.44f, -0.87f)};
        float r[5] = {0.030f, 0.050f, 0.056f, 0.042f, 0.005f};
        rtube(g, q, r, 5, 7, mane);
    } else {
        for (int s = -1; s <= 1; s += 2) {
            float f = (float)s, a = ph + (s > 0 ? MX_PI : 0), stride = 0.30f * mv;
            v3 h = v3m(0.078f * W * f, hip - 0.015f, 0);
            v3 an = v3m((0.090f * W + 0.012f) * f, 0.070f + hover + fmaxf(0, -sinf(a)) * 0.125f * mv, cosf(a) * stride - 0.01f);
            float pitch = -sinf(a) * 0.35f * mv + (sinf(a) < 0 ? 0.35f * mv * cosf(a) : 0);
            if (L->hover > 0) { an = v3add(an, v3m(0, 0.02f + 0.02f * f, -0.14f)); pitch = 0.9f; }
            if (s > 0 && strike > 0) an.z -= 0.12f * strike;
            if (s < 0 && strike > 0) an.z += 0.16f * strike;
            v3 kn = ik(h, &an, 0.225f, 0.225f, v3m(0.12f * f, 0, 1));
            m3 fr = m3mul(m3roty(0.16f * f), m3rotx(pitch));
            if (L->skeleton) {
                rlimb(g, h, kn, 0.034f, 0.030f, -0.35f, 7, skin);
                rlimb(g, kn, an, 0.030f, 0.024f, -0.30f, 7, skin);
                rell(g, v3add(an, m3apply(fr, v3m(0, -0.040f, 0.045f))), v3m(0.032f, 0.022f, 0.080f), fr, skin, 7);
                continue;
            }
            if (L->robe && !p->move && L->hover <= 0) {
                rell(g, v3add(an, m3apply(fr, v3m(0, -0.032f, 0.045f))), v3m(0.050f, 0.036f, 0.092f), fr, boot, 8);
                continue;
            }
            Mat th = bare ? skin : cloth2, sh = plate ? steel : boot;
            rlimb(g, h, kn, 0.092f * W, 0.062f * (0.5f + 0.5f * W), 0.02f, 9, th);
            rlimb(g, kn, an, 0.060f * (0.5f + 0.5f * W), 0.046f, 0.12f, 9, sh);
            if (plate) rell(g, v3add(kn, v3m(0, 0, 0.022f)), v3m(0.062f, 0.060f, 0.052f), ID, gold, 8);
            else { /*turned-down cuff*/
                v3 c0 = v3lerp(kn, an, 0.22f), c1 = v3lerp(kn, an, 0.40f);
                rlimb(g, c0, c1, 0.074f, 0.068f, 0, 9, boot);
            }
            rell(g, v3add(an, m3apply(fr, v3m(0, -0.030f, 0.040f))), v3m(0.052f, 0.040f, 0.096f), fr, sh, 9);
        }
    }

    /*--- torso ---*/
    if (L->skeleton) {
        v3 sp[5];
        float r[5];
        for (int i = 0; i < 5; i++) { sp[i] = v3m(0, 0.02f + 0.105f * (float)i, -0.03f + 0.02f * sinf((float)i)); r[i] = 0.024f; }
        rtube(&tr, sp, r, 5, 7, skin);
        rell(&tr, v3m(0, 0.0f, 0), v3m(0.105f, 0.045f, 0.065f), ID, skin, 9);
        for (int i = 0; i < 4; i++) {
            float y = 0.20f + 0.062f * (float)i, w = 0.118f + 0.022f * sinf(((float)i + 0.6f) * 0.9f);
            v3 rb[9];
            float rr[9];
            for (int k = 0; k < 9; k++) { float a = -2.75f + (float)k / 8 * 5.5f; rb[k] = v3m(sinf(a) * w, y - 0.030f * (cosf(a) * 0.5f + 0.5f), cosf(a) * 0.092f + 0.004f); rr[k] = 0.0125f; }
            rtube(&tr, rb, rr, 9, 5, skin);
        }
        v3 cl[3] = {v3m(-0.17f, 0.40f, 0), v3m(0, 0.385f, 0.045f), v3m(0.17f, 0.40f, 0)};
        float cr[3] = {0.017f, 0.014f, 0.017f};
        rtube(&tr, cl, cr, 3, 6, skin);
        if (L->cloth) { /*rags at the waist*/
            Sec s[4] = {{-0.20f, 0.125f, 0.105f, 0.01f}, {-0.10f, 0.125f, 0.098f, 0}, {0.0f, 0.115f, 0.080f, 0}, {0.03f, 0.105f, 0.070f, 0}};
            rbody(&tr, s, 4, 9, 0, cloth);
        }
    } else {
        float b = breathe;
        Sec s[8] = {{-0.055f, 0.105f * W, 0.090f, 0}, {0.0f, 0.140f * W, 0.105f, 0}, {0.09f, 0.130f * W, 0.098f, 0.004f}, {0.19f, 0.152f * W, 0.108f + b, 0.010f},
                    {0.29f, 0.178f * W, 0.118f + b, 0.012f}, {0.365f, 0.180f * W, 0.108f + b, 0.004f}, {0.415f, 0.135f * W, 0.082f, -0.004f}, {0.445f, 0.062f, 0.058f, -0.006f}};
        Mat chest = bare ? skin : plate ? steel : cloth;
        rbody(&tr, s, 8, 14, 0.25f, chest);
        v3 nk[2] = {v3m(0, 0.41f, -0.004f), v3m(0, 0.50f, 0.006f)};
        float nr[2] = {0.058f, 0.052f};
        rtube(&tr, nk, nr, 2, 8, skin);
        if (bare) { /*chest muscles and a strap*/
            for (int k = -1; k <= 1; k += 2) rell(&tr, v3m(0.070f * W * (float)k, 0.300f, 0.082f), v3m(0.075f * W, 0.055f, 0.045f), ID, skin, 9);
            v3 q[5] = {v3m(0.15f * W, 0.40f, 0.05f), v3m(0.075f * W, 0.33f, 0.135f), v3m(0, 0.20f, 0.128f), v3m(-0.07f * W, 0.10f, 0.110f), v3m(-0.13f * W, 0.02f, 0.05f)};
            float r[5] = {0.024f, 0.024f, 0.024f, 0.024f, 0.024f};
            rtubef(&tr, q, r, 5, 6, v3m(0.7f, 0.7f, 0), 0.4f, hide);
        }
        if (plate) { /*breastplate ridge and tabard*/
            rell(&tr, v3m(0, 0.275f, 0.070f), v3m(0.135f * W, 0.105f, 0.070f), ID, steel, 12);
            v3 T[5 * 3];
            for (int j = 0; j < 5; j++)
                for (int i = 0; i < 3; i++) {
                    float v = (float)j / 4;
                    T[j * 3 + i] = v3m(((float)i - 1) * 0.070f * W, 0.20f - 0.47f * v, 0.122f + 0.014f * (i == 1) + (j > 1 ? 0.02f + 0.05f * mv * v * fabsf(sinf(ph)) : 0));
                }
            rsheet(&tr, T, 5, 3, rmatu(g, MAT_CLOTH, L->cloth, 0, 1));
        }
        if (leather) /*jerkin lacing*/
            for (int k = 0; k < 4 && g->q > 0; k++) rbox(&tr, v3m(0, 0.15f + 0.055f * (float)k, 0.117f + 0.004f * (float)k), v3m(0.030f, 0.005f, 0.008f), 0.003f, m3rotz(k & 1 ? 0.4f : -0.4f), rmat(g, MAT_LEATHER, RGBA8(220, 190, 150, 255), 0));
        if (!L->robe && !L->centaur) { /*skirt of the tunic: it opens with the stride*/
            float o = 0.075f * mv;
            Sec k[4] = {{-0.195f, 0.168f * W, 0.135f + o, 0}, {-0.13f, 0.162f * W, 0.125f + o * 0.6f, 0}, {-0.05f, 0.148f * W, 0.112f, 0}, {0.03f, 0.137f * W, 0.102f, 0}};
            rbody(&tr, k, 4, 14, 0.2f, bare ? rmatu(g, MAT_FUR, col_scale(L->cloth, 0.9f), 0, 2) : plate ? cloth2 : cloth);
        }
        /*belt and buckle*/
        if (!L->stone) {
            Sec k[4] = {{0.005f, 0.146f * W, 0.110f, 0}, {0.012f, 0.152f * W, 0.116f, 0}, {0.052f, 0.148f * W, 0.114f, 0}, {0.060f, 0.140f * W, 0.106f, 0}};
            rbody(&tr, k, 4, 14, 0.25f, L->robe ? gold : hide);
            rbox(&tr, v3m(0, 0.032f, 0.118f), v3m(0.032f, 0.027f, 0.010f), 0.007f, ID, gold);
            if (g->q > 0 && !L->robe) rell(&tr, v3m(-0.125f * W, -0.015f, 0.055f), v3m(0.042f, 0.045f, 0.032f), ID, hide, 8); /*pouch*/
        }
    }
    if (L->robe && !L->centaur) {
        float o = 0.10f * mv, sway = sinf(ph) * 0.03f * mv;
        float fl = L->hover > 0 ? hover * 0.4f : 0.025f, tz = L->hover > 0 ? -0.10f : 0;
        LoftRing r[6];
        Mat c = rfade(g, cloth);
        static const float Y[6] = {0.0f, 0.03f, 0.25f, 0.5f, 0.78f, 1.06f}, RX[6] = {0.255f, 0.262f, 0.225f, 0.190f, 0.155f, 0.137f};
        v3 ax = m3apply(g->R, v3m(1, 0, 0)), az = m3apply(g->R, v3m(0, 0, -1));
        for (int i = 0; i < 6; i++) {
            float k = 1 - Y[i] / 1.06f;
            bool hem = i < 2;
            r[i] = (LoftRing){rw(g, v3m(sway * k, fl + (hip + 0.02f - fl) * Y[i] / 1.06f, tz * k + lean * 0.05f)), ax, az, RX[i] * W * g->s * (L->hover > 0 ? 1 - 0.35f * k : 1),
                              (RX[i] * 0.80f + o * k) * g->s * (L->hover > 0 ? 1 - 0.35f * k : 1), 0, hem ? rfade(g, gold).col : c.col, 0};
        }
        mesh_loft(rtarget(g), r, 6, sides(g, 16), &c, 0, 3);
        /*stole down the front*/
        for (int s = -1; s <= 1; s += 2) {
            v3 q[5];
            float qr[5];
            for (int i = 0; i < 5; i++) {
                float v = (float)i / 4;
                q[i] = i < 2 ? TP(0.060f * (float)s * W, 0.40f - 0.20f * v * 4 * 0.5f - 0.02f, 0.085f + 0.035f * (float)i) : v3m(0.062f * (float)s * W, lerpf(hip + 0.10f, 0.14f + hover * 0.5f, (v - 0.25f) / 0.75f), 0.125f + 0.115f * (v - 0.25f) + o * 0.8f * (v - 0.25f) + tz * v);
                qr[i] = 0.032f;
            }
            rtubef(g, q, qr, 5, 6, v3m(1, 0, 0), 0.28f, rmatu(g, MAT_CLOTH, L->trim, 0, 1.4f));
        }
    }
    if (L->apron) {
        v3 T[6 * 4];
        for (int j = 0; j < 6; j++)
            for (int i = 0; i < 4; i++) {
                float v = (float)j / 5, u = (float)i / 3 * 2 - 1;
                T[j * 4 + i] = v3m(u * (0.095f + 0.045f * smoothstepf(0.1f, 0.5f, v)) * W, 0.30f - 0.56f * v, 0.135f - 0.035f * u * u + 0.012f * sinf(v * 5) + 0.03f * v);
            }
        rsheet(&tr, T, 6, 4, rmatu(g, MAT_CLOTH, RGBA8(240, 230, 205, 255), 0, 1));
    }
    if (L->shell) {
        rell(&tr, v3m(0, 0.20f, -0.085f), v3m(0.205f * W, 0.235f, 0.125f), ID, rmatu(g, MAT_SCALES, RGBA8(126, 118, 66, 255), 0, 0.8f), 14);
        rell(&tr, v3m(0, 0.20f, -0.060f), v3m(0.222f * W, 0.252f, 0.060f), ID, rmat(g, MAT_BONE, RGBA8(206, 186, 130, 255), 0), 14);
    }
    if (L->quiver) {
        v3 q[2] = {v3m(-0.07f, 0.12f, -0.155f), v3m(0.085f, 0.43f, -0.165f)};
        float r[2] = {0.042f, 0.052f};
        rtube(&tr, q, r, 2, 8, hide);
        for (int i = 0; i < 4; i++) {
            v3 b = v3add(q[1], v3m(0.014f * (float)(i & 1), 0, 0.018f * (float)(i >> 1) - 0.01f)), e = v3add(b, v3m(0.045f, 0.10f + 0.012f * (float)i, 0));
            rlimb(&tr, b, e, 0.005f, 0.005f, 0, 4, hide);
            rell(&tr, e, v3m(0.015f, 0.032f, 0.006f), m3rotz(-0.4f), rmat(g, MAT_WHITE, i & 1 ? RGBA8(230, 80, 70, 255) : RGBA8(245, 240, 225, 255), 0), 6);
        }
    }
    if (L->mantle) { /*fur over the shoulders*/
        for (int i = 0; i < 7; i++) {
            float a = MX_PI * (0.08f + 0.84f * (float)i / 6);
            rblob(&tr, v3m(cosf(a) * 0.165f * W, 0.405f, -0.045f * sinf(a) - 0.02f), v3m(0.066f, 0.055f, 0.070f), m3roty(a), 0.25f, 2.5f, (uint32_t)i, rmatu(g, MAT_FUR, L->trim, 0, 3), 8);
        }
    }

    /*--- cape: hangs from the shoulders, lags behind the stride ---*/
    if (L->cape && !L->shell) {
        enum { R = 7, C = 7 };
        v3 P[R * C];
        float fly = 0.10f + 0.42f * mv, wv = t * (2.0f + 3.5f * mv);
        for (int j = 0; j < R; j++)
            for (int i = 0; i < C; i++) {
                float v = (float)j / (R - 1), u = (float)i / (C - 1) * 2 - 1;
                float w = lerpf(0.160f * W, 0.235f * W + 0.03f * mv, v), len = L->centaur ? 0.45f : 0.74f;
                float zz = -0.112f - 0.02f * (1 - u * u) - fly * v * v * 0.62f - v * 0.03f + sinf(u * 4.6f + (float)(p->seed & 7)) * 0.020f * v + sinf(wv - v * 4.0f + u * 1.5f) * (0.012f + 0.035f * mv) * v;
                P[j * C + i] = v3m(-u * w, 0.400f - len * v * (1 - 0.16f * mv * v), zz + 0.06f * u * u * (1 - v));
            }
        rsheet(&tr, P, R, C, rmatu(g, MAT_CLOTH, col_scale(L->cloth, 0.92f), 0, 1));
        v3 q[5];
        float r[5];
        for (int i = 0; i < 5; i++) { float a = -1.35f + (float)i / 4 * 2.7f; q[i] = v3m(sinf(a) * 0.150f * W, 0.412f - 0.020f * cosf(a), cosf(a) * 0.100f); r[i] = 0.018f; }
        rtube(&tr, q, r, 5, 6, rmatu(g, MAT_CLOTH, col_scale(L->cloth, 0.85f), 0, 1));
        rell(&tr, v3m(0, 0.392f, 0.112f), v3m(0.024f, 0.024f, 0.012f), ID, gold, 7);
    }

    /*--- arms ---*/
    float k = p->attack;
    bool staff = L->weapon == WPN_STAFF, bow = L->weapon == WPN_BOW, spear = L->weapon == WPN_SPEAR, fist = L->weapon == WPN_NONE;
    for (int s = -1; s <= 1; s += 2) {
        float f = (float)s;
        v3 sh = TP((0.180f * W + 0.012f) * f, 0.365f, -0.004f);
        float sway = -cosf(ph + (s > 0 ? MX_PI : 0)) * 0.17f * mv;
        v3 hd = v3m((0.215f * W + 0.055f) * f, hip + 0.015f + 0.05f * mv + breathe, 0.045f + sway), dir = v3m(0.10f * f, 0.62f, 0.78f), pole = v3m(0.55f * f, -0.25f, -1);
        if (s > 0) {
            if (staff) {
                v3 rest = v3m(0.30f * W, hip + 0.20f, 0.17f + sway * 0.4f);
                hd = swing(k, rest, v3m(0.26f, hip + 0.52f, 0.02f), v3m(0.16f, hip + 0.40f, 0.34f));
                dir = v3norm(swing(k, v3m(0.02f, 1, 0.10f), v3m(0, 1, -0.30f), v3m(-0.05f, 0.80f, 0.75f)));
            } else if (bow) {
                float dr = k > 0 ? (k < 0.40f ? smoothstepf(0, 0.38f, k) : 1 - smoothstepf(0.40f, 0.46f, k)) : 0;
                hd = v3lerp(hd, v3m(0.06f, hip + 0.44f, 0.30f - 0.24f * dr), k > 0 && k < 0.7f ? 1 : 0);
            } else if (spear) {
                hd = swing(k, v3m(0.27f * W, hip + 0.12f, 0.08f + sway * 0.5f), v3m(0.25f, hip + 0.30f, -0.18f), v3m(0.13f, hip + 0.28f, 0.42f));
                dir = v3norm(swing(k, v3m(0.02f, 0.92f, 0.38f), v3m(-0.05f, 0.05f, 1), v3m(-0.10f, 0.0f, 1)));
            } else if (fist) {
                hd = swing(k, hd, v3m(0.20f, hip + 0.28f, -0.08f), v3m(0.02f, hip + 0.33f, 0.44f));
            } else {
                hd = swing(k, v3m((0.225f * W + 0.055f), hip + 0.06f, 0.13f + sway * 0.7f), v3m(0.24f, hip + 0.66f, -0.10f), v3m(-0.04f, hip + 0.10f, 0.40f));
                dir = v3norm(swing(k, v3m(0.10f, 0.66f, 0.74f), v3m(0.10f, 0.45f, -0.88f), v3m(-0.42f, -0.16f, 0.90f)));
            }
        } else {
            if (L->shield) hd = v3m(-0.205f * W - 0.03f, hip + 0.20f + breathe, 0.17f + 0.05f * strike);
            else if (bow) {
                float up = k > 0 && k < 0.75f ? 1.0f : 0.0f;
                hd = v3lerp(v3m(-0.27f * W, hip + 0.08f, 0.10f + sway * 0.5f), v3m(-0.08f, hip + 0.42f, 0.40f), up);
                dir = v3norm(v3lerp(v3m(0, 0.80f, 0.45f), v3m(0.05f, 1, 0), up));
            } else if (fist && k > 0) hd = v3m(-0.13f, hip + 0.32f, 0.20f - 0.12f * strike);
            else if (staff && k > 0) hd = v3m(-0.16f, hip + 0.34f + 0.05f * strike, 0.30f);
        }
        v3 el = ik(sh, &hd, 0.185f, 0.180f, pole);
        if (L->skeleton) {
            rlimb(g, sh, el, 0.026f, 0.023f, -0.32f, 7, skin);
            rlimb(g, el, hd, 0.023f, 0.019f, -0.25f, 7, skin);
            rell(g, hd, v3m(0.030f, 0.028f, 0.034f), ID, skin, 7);
        } else {
            bool sleeve = !bare;
            float w = 0.5f + 0.5f * W;
            rlimb(g, sh, el, 0.066f * w, 0.050f * w, 0.06f, 9, sleeve ? (plate ? cloth2 : cloth) : skin);
            if (L->robe) { /*wide sleeve*/
                v3 q[3] = {v3lerp(sh, el, 0.75f), v3lerp(el, hd, 0.35f), v3lerp(el, hd, 0.80f)};
                float r[3] = {0.056f, 0.066f, 0.086f};
                rtube(g, q, r, 3, 10, cloth);
                rlimb(g, v3lerp(el, hd, 0.6f), hd, 0.036f, 0.032f, 0, 7, skin);
            } else {
                rlimb(g, el, hd, 0.050f * w, 0.036f, 0.08f, 9, plate ? steel : leather ? hide : skin);
                if (!plate && !L->stone) rlimb(g, v3lerp(el, hd, 0.42f), v3lerp(el, hd, 0.82f), 0.051f, 0.046f, 0, 9, hide); /*bracer*/
            }
            Mat hm = plate || leather ? hide : skin;
            rell(g, hd, v3m(0.043f, 0.040f, 0.047f), ID, hm, 9);
            if (plate) { /*pauldron in two plates*/
                m3 pr = m3mul(TR, m3rotz(-0.45f * f));
                rell(g, v3add(sh, v3m(0.018f * f, 0.030f, 0)), v3m(0.105f, 0.072f, 0.105f), pr, steel, 12);
                rell(g, v3add(sh, v3m(0.034f * f, -0.012f, 0)), v3m(0.092f, 0.060f, 0.092f), pr, gold, 11);
            } else if (leather || L->stone)
                rell(g, v3add(sh, v3m(0.014f * f, 0.018f, 0)), v3m(0.088f, 0.062f, 0.090f), m3mul(TR, m3rotz(-0.4f * f)), L->stone ? cloth : hide, 10);
        }
        if (s > 0 && !bow && L->weapon != WPN_NONE) weapon(g, L->weapon, hd, dir, k > 0 ? v3m(0, -1, 0.4f) : v3m(0, -0.7f, 0.7f));
        if (s < 0 && bow) weapon(g, WPN_BOW, hd, dir, v3m(0, 0, 1));
        if (s < 0 && L->shield) shield(g, v3add(hd, v3m(-0.030f, 0.03f, 0.055f)), v3norm(v3m(-0.42f, 0.06f, 1)), col_mix(L->cloth, RGBA8(170, 176, 190, 255), 0.35f));
        if (s > 0 && staff && k > 0.2f && k < 0.7f) rglow_sprite(g, v3add(hd, v3scale(dir, 0.785f)), 0.5f, RGBA8(110, 170, 255, 255));
    }

    /*--- head: keeps looking ahead while the body turns ---*/
    float look = sinf(t * 0.6f + (float)(p->seed & 15)) * 0.10f * (1 - mv);
    v3 hc = TP(0, 0.600f + breathe * 0.5f, 0.018f);
    Rig hr = rsub(g, hc, m3mul(m3roty(look + twist * 0.3f), m3rotx(lean * 0.25f + 0.02f)));
    hr.s *= head_k;
    head(&hr, p, L, t);
    float top = hc.y + 0.20f * head_k;

    if (L->halo) {
        v3 q[17];
        float r[17];
        for (int i = 0; i < 17; i++) { float a = (float)i / 16 * MX_TAU; q[i] = v3m(cosf(a) * 0.150f, hc.y + 0.27f + 0.01f * sinf(t * 2), sinf(a) * 0.150f + 0.0f); r[i] = 0.012f; }
        rtube(g, q, r, 17, 6, rmat(g, MAT_WHITE, RGBA8(255, 226, 130, 255), 0.9f));
        rglow_sprite(g, v3m(0, hc.y + 0.27f, 0), 0.38f, RGBA8(150, 120, 50, 255));
        top += 0.12f;
    }
    if (L->tail && !L->centaur) {
        float wag = sinf(t * 2.4f) * 0.10f;
        bool sp = L->spade_tail, furry = L->skin_mat == MAT_FUR;
        v3 q[6] = {TP(0, -0.02f, -0.085f), v3m(wag * 0.3f, hip - 0.10f, -0.20f), v3m(wag, hip - 0.20f, -0.32f), v3m(wag * 1.8f, hip - 0.22f, -0.45f), v3m(wag * 2.6f, hip - 0.14f, -0.55f), v3m(wag * 3.0f, hip - 0.02f, -0.60f)};
        float r0 = L->snout ? 0.062f : 0.034f;
        float r[6] = {r0, r0 * 0.92f, r0 * 0.75f, r0 * 0.58f, r0 * (furry ? 0.75f : 0.40f), 0.004f};
        rtube(g, q, r, 6, 8, skin);
        if (sp) rhorn(g, q[5], v3m(0, 1, -0.3f), v3m(0, 0, 0), 0.10f, 0.045f, 3, 4, skin);
    }
    if (L->fairy_wings)
        for (int s = -1; s <= 1; s += 2)
            for (int i = 0; i < 2; i++) {
                float fl = sinf(t * 22.0f) * 0.30f, a = (0.55f - 0.95f * (float)i);
                m3 r = m3mul(TR, m3mul(m3roty((float)s * (0.55f + fl)), m3rotz((float)s * a)));
                Mat m = rmat(g, MAT_CRYSTAL, i ? RGBA8(170, 220, 255, 130) : RGBA8(205, 240, 255, 130), 0.35f);
                Rig wg = *g;
                wg.ghost = true;
                rell(&wg, v3add(TP(0, 0.31f, -0.10f), m3apply(r, v3m((float)s * (0.23f - 0.05f * (float)i), 0, 0))), v3m(0.215f - 0.05f * (float)i, 0.085f, 0.006f), r, m, 10);
            }
    if (L->wings) {
        float beat = sinf(t * (L->hover > 0 ? 4.2f : 1.7f)) * (L->hover > 0 ? 0.42f : 0.10f) + 0.18f;
        for (int s = -1; s <= 1; s += 2) {
            v3 root = TP(0.060f * (float)s, 0.33f, -0.100f);
            if (L->halo) feather_wing(g, root, (float)s, 0.95f, 0.75f + 0.25f * mv, beat, RGBA8(252, 250, 244, 255), RGBA8(236, 214, 160, 255));
            else bat_wing(g, root, (float)s, 0.92f, 0.70f + 0.30f * mv, beat, col_scale(L->skin, 0.75f), col_mix(col_scale(L->skin, 0.55f), RGBA8(60, 20, 26, 255), 0.4f));
        }
    }
#undef TP
    out->height = top * g->s + 0.12f;
}

/* ------------------------------------------------------------------ */
/* Beasts                                                              */
/* ------------------------------------------------------------------ */

typedef struct {
    float len, leg, girth, neck, head, muzzle; /*proportions, in units of the shoulder height*/
    float tail, tail_r, ear, belly;
    bool horns, tusks, mane, hoof, bristle, low, round_ear, stag;
    int mat;
    uint32_t col, col2, eye;
} BeastLook;

static void beast(const Rig *g, const ModelParams *p, const BeastLook *B, ModelOut *out) {
    float t = p->time, ph = p->walk * 1.15f, mv = p->move, G = B->girth;
    float lunge = p->attack > 0 ? sinf(p->attack * MX_PI) : 0, br = sinf(t * 2.0f) * 0.006f;
    float by = B->leg + G * 0.72f + 0.022f * mv * fabsf(sinf(ph)), L = B->len;
    Mat m = rmatu(g, B->mat, B->col, 0, 1.3f), lo = rmatu(g, B->mat, B->col2, 0, 1.3f), dark = rmatu(g, B->mat, col_scale(B->col, 0.62f), 0, 1.6f);
    Mat bone = rmat(g, MAT_BONE, RGBA8(236, 226, 200, 255), 0), claw = rmat(g, MAT_BONE, RGBA8(74, 62, 56, 255), 0);
    float zl = lunge * 0.16f;
    /*trunk: rump, loin, ribs, shoulders*/
    v3 b[7] = {v3m(0, by + G * 0.10f, -L * 0.56f), v3m(0, by + G * 0.08f, -L * 0.46f), v3m(0, by + G * 0.04f, -L * 0.26f), v3m(0, by - 0.01f, 0),
               v3m(0, by + 0.01f, L * 0.24f + zl * 0.4f), v3m(0, by + G * 0.18f, L * 0.42f + zl * 0.7f), v3m(0, by + G * 0.30f, L * 0.52f + zl)};
    float r[7] = {G * 0.45f, G * 0.86f, G * 0.88f, G * (0.90f + B->belly) + br, G * 1.04f + br, G * 0.86f, G * 0.52f};
    rtubef(g, b, r, 7, 13, v3m(1, 0, 0), 1.10f, m);
    rell(g, v3m(0, by - G * 0.34f, 0.02f), v3m(G * 0.62f, G * (0.62f + B->belly), L * 0.40f), ID, lo, 11);
    /*legs, a diagonal gait*/
    for (int i = 0; i < 4; i++) {
        float s = (i & 1) ? 1.0f : -1.0f;
        bool back = i >= 2;
        float a = ph + ((i == 0 || i == 3) ? 0 : MX_PI), w = B->low ? 0.34f : 0;
        v3 h = v3m(s * G * 0.62f, by - G * 0.18f, back ? -L * 0.42f : L * 0.32f + zl * 0.5f);
        v3 f = v3m(s * (G * 0.66f + w * 0.5f), 0.035f + fmaxf(0, -sinf(a)) * 0.30f * B->leg * mv, h.z + cosf(a) * 0.40f * B->leg * mv + (back ? 0.02f : 0.01f) + (back ? 0 : 0.10f * lunge));
        float l1 = (h.y - 0.03f) * 0.56f + w * 0.12f;
        v3 k = ik(h, &f, l1, l1, back ? v3m(w * s * 2, w, -1) : v3m(w * s * 2, w, back ? -1 : 0.55f));
        float th = G * (back ? 0.50f : 0.40f);
        rell(g, v3lerp(h, k, 0.18f), v3m(th * 0.80f, th * 1.15f, th * 1.05f), ID, m, 10);
        rlimb(g, h, k, th * 0.80f, G * 0.21f, 0.05f, 8, m);
        rlimb(g, k, f, G * 0.20f, G * 0.13f + 0.008f, 0, 7, B->hoof ? dark : m);
        if (B->hoof) rlimb(g, v3add(f, v3m(0, 0.01f, 0)), v3add(f, v3m(0, -0.028f, 0.014f)), G * 0.15f, G * 0.20f, 0, 7, claw);
        else {
            rell(g, v3add(f, v3m(0, -0.008f, G * 0.10f)), v3m(G * 0.21f, G * 0.13f + 0.006f, G * 0.29f), ID, dark, 8);
            for (int c = -1; c <= 1 && g->q > 1; c++) rhorn(g, v3add(f, v3m(0.075f * G * 1.5f * (float)c, -0.008f, G * 0.32f)), v3m(0, -0.1f, 1), v3m(0, -0.5f, 0), G * 0.16f, G * 0.05f, 3, 4, claw);
        }
    }
    /*neck and head*/
    float nod = 0.020f * sinf(ph * 2) * mv + 0.010f * sinf(t * 1.3f);
    v3 nk = v3m(0, by + G * 0.30f, L * 0.46f + zl), hc = v3m(0, by + G * 0.30f + B->neck * (B->neck > 0.3f ? 0.95f : 0.72f) + nod - 0.05f * lunge, L * 0.50f + B->neck * (B->neck > 0.3f ? 0.36f : 0.62f) + B->head * 0.55f + zl * 1.6f);
    v3 nq[3] = {nk, v3lerp(nk, hc, 0.55f), hc};
    float nr[3] = {G * 0.72f, B->head * 0.92f, B->head * 0.70f};
    rtube(g, nq, nr, 3, 10, m);
    Rig hr = rsub(g, hc, m3mul(m3roty(sinf(t * 0.7f + (float)(p->seed & 7)) * 0.18f * (1 - mv)), m3rotx(0.16f - 0.30f * lunge)));
    float H = B->head, M = B->muzzle;
    rell(&hr, v3m(0, 0, 0), v3m(H * 0.92f, H * 0.90f, H * 1.02f), ID, m, 12);
    v3 mz[4] = {v3m(0, -H * 0.16f, H * 0.45f), v3m(0, -H * 0.24f, H * 0.80f + M * 0.35f), v3m(0, -H * 0.27f, H * 0.80f + M * 0.80f), v3m(0, -H * 0.27f, H * 0.80f + M)};
    float mr[4] = {H * 0.66f, H * 0.46f, H * 0.38f, H * 0.18f};
    rtubef(&hr, mz, mr, 4, 9, v3m(1, 0, 0), 0.82f, B->tusks ? m : lo);
    rell(&hr, v3m(0, -H * 0.14f, H * 0.84f + M), v3m(H * 0.17f, H * 0.12f, H * 0.12f), ID, rmat(g, MAT_WHITE, RGBA8(34, 26, 28, 255), 0), 7); /*nose*/
    { /*jaw, opens to bite*/
        m3 jr = m3rotx(0.12f + 0.55f * lunge);
        v3 jo = v3m(0, -H * 0.36f, H * 0.30f);
        rell(&hr, v3add(jo, m3apply(jr, v3m(0, -H * 0.06f, H * 0.30f + M * 0.45f))), v3m(H * 0.36f, H * 0.14f, H * 0.34f + M * 0.45f), jr, lo, 9);
        if (lunge > 0.1f)
            for (int s = -1; s <= 1; s += 2) rhorn(&hr, v3m(H * 0.20f * (float)s, -H * 0.38f, H * 0.70f + M * 0.7f), v3m(0, -1, 0), v3m(0, 0, 0), H * 0.24f, H * 0.06f, 3, 5, bone);
    }
    for (int s = -1; s <= 1; s += 2) {
        float f = (float)s;
        eye(&hr, v3m(H * 0.52f * f, H * 0.18f, H * 0.80f), H * 0.17f, B->eye, p->archetype >= 0 && (B->eye >> 24) < 255, blink(t, p->seed), f);
        if (B->ear > 0) {
            if (B->round_ear) rell(&hr, v3m(H * 0.62f * f, H * 0.78f, -H * 0.05f), v3m(B->ear, B->ear, B->ear * 0.45f), ID, dark, 9);
            else rhorn(&hr, v3m(H * 0.48f * f, H * 0.60f, -H * 0.08f), v3m(0.30f * f, 1, -0.10f), v3m(0, 0, -0.15f), B->ear, B->ear * 0.42f, 4, 6, dark);
        }
        if (B->stag) { /*antlers*/
            v3 q[5] = {v3m(H * 0.30f * f, H * 0.75f, 0), v3m(H * 0.75f * f, H * 1.5f, -H * 0.5f), v3m(H * 1.15f * f, H * 2.3f, -H * 0.45f), v3m(H * 1.2f * f, H * 3.0f, 0), v3m(H * 1.0f * f, H * 3.4f, H * 0.4f)};
            float qr[5] = {H * 0.17f, H * 0.15f, H * 0.12f, H * 0.08f, 0.002f};
            rtube(&hr, q, qr, 5, 6, bone);
            for (int k = 1; k < 4; k++) rhorn(&hr, q[k], v3m(0.25f * f, 0.65f, 0.75f), v3m(0, 0.25f, 0), H * 0.80f, H * 0.09f, 4, 5, bone);
        } else if (B->horns) rhorn(&hr, v3m(H * 0.55f * f, H * 0.55f, 0), v3m(0.85f * f, 0.35f, 0.15f), v3m(-0.25f * f, 0.75f, 0.35f), H * 1.3f, H * 0.20f, 6, 7, bone);
        if (B->tusks) rhorn(&hr, v3m(H * 0.36f * f, -H * 0.36f, H * 0.72f + M * 0.7f), v3m(0.45f * f, 0.35f, 0.55f), v3m(0, 0.75f, 0), H * 0.60f, H * 0.09f, 5, 6, bone);
    }
    if (B->mane) { /*ruff of fur round the neck*/
        for (int i = 0; i < 9; i++) {
            float a = (float)i / 9 * MX_TAU;
            v3 c = v3lerp(nk, hc, 0.45f);
            rhorn(g, v3add(c, v3m(cosf(a) * H * 0.62f, sinf(a) * H * 0.62f, 0.02f)), v3norm(v3m(cosf(a), sinf(a) * 0.9f, -0.95f)), v3m(0, -0.2f, 0), H * 1.25f, H * 0.48f, 4, 6, dark);
        }
    }
    if (B->bristle)
        for (int i = 0; i < 8; i++) rhorn(g, v3m(0, by + G * (0.86f + 0.10f * sinf((float)i)), L * (0.40f - 0.10f * (float)i)), v3m(0, 1, -0.7f), v3m(0, 0, -0.3f), G * 0.62f, G * 0.18f, 3, 5, dark);
    /*tail*/
    {
        float w = sinf(t * 3.4f) * 0.10f;
        v3 q[6];
        float qr[6];
        for (int i = 0; i < 6; i++) {
            float k = (float)i / 5;
            q[i] = v3m(w * k * k * 2.0f * B->tail + sinf(t * 2.4f - k * 3) * 0.05f * k, by + G * 0.30f + (B->low ? -0.60f * (by) * k : (B->hoof ? -0.45f : 0.10f) * B->tail * k - 0.35f * B->tail * k * (1 - k)), -L * 0.52f - B->tail * k);
            qr[i] = B->tail_r * (k < 0.5f || B->low ? 1 - 0.6f * k : 0.9f - 0.2f * k) + 0.002f;
        }
        qr[5] = 0.003f;
        rtube(g, q, qr, 6, 8, m);
    }
    out->height = fmaxf(hc.y + H * (B->stag ? 3.2f : 1.3f), by + G) * g->s + 0.12f;
}

static void beast_build(Rig *g, const ModelParams *p, const char *nm, uint32_t sd, ModelOut *out) {
    BeastLook B;
    memset(&B, 0, sizeof(B));
    B.mat = MAT_FUR;
    B.col = seed_col(sd, 2, 0.04f, 0.07f, 0.55f, 0.50f);
    B.eye = RGBA8(60, 40, 24, 255);
    B.len = 0.86f; B.leg = 0.34f; B.girth = 0.17f; B.neck = 0.16f; B.head = 0.115f; B.muzzle = 0.10f; B.tail = 0.40f; B.tail_r = 0.045f; B.ear = 0.10f;
#define HAS(x) (strcasestr(nm, x) != NULL)
    if (HAS("bear")) { B.len = 0.92f; B.leg = 0.30f; B.girth = 0.29f; B.head = 0.155f; B.muzzle = 0.10f; B.tail = 0.06f; B.tail_r = 0.06f; B.ear = 0.062f; B.round_ear = true; B.belly = 0.12f; g->s *= 1.18f; if (HAS("polar")) B.col = RGBA8(236, 236, 226, 255); }
    else if (HAS("ape") || HAS("gorilla") || HAS("baboon")) { B.len = 0.62f; B.leg = 0.40f; B.girth = 0.25f; B.head = 0.14f; B.muzzle = 0.03f; B.tail = 0.05f; B.ear = 0.045f; B.round_ear = true; B.neck = 0.20f; B.col = RGBA8(80, 72, 70, 255); g->s *= 1.15f; }
    else if (HAS("rat") || HAS("weasel") || HAS("badger") || HAS("mouse")) { B.len = 0.62f; B.leg = 0.13f; B.girth = 0.145f; B.neck = 0.05f; B.head = 0.095f; B.muzzle = 0.10f; B.tail = 0.52f; B.tail_r = 0.020f; B.ear = 0.062f; B.round_ear = true; B.belly = 0.10f; B.col = RGBA8(128, 108, 94, 255); }
    else if (HAS("boar") || HAS("pig") || HAS("hog")) { B.len = 0.78f; B.leg = 0.24f; B.girth = 0.225f; B.neck = 0.06f; B.head = 0.140f; B.muzzle = 0.15f; B.tail = 0.16f; B.tail_r = 0.016f; B.tusks = B.bristle = B.hoof = true; B.col = RGBA8(118, 84, 62, 255); }
    else if (HAS("stag") || HAS("elk") || HAS("deer")) { B.leg = 0.52f; B.girth = 0.165f; B.neck = 0.42f; B.head = 0.095f; B.muzzle = 0.12f; B.tail = 0.10f; B.stag = B.hoof = true; B.col = RGBA8(176, 122, 76, 255); }
    else if (HAS("horse") || HAS("mule") || HAS("pony") || HAS("camel")) { B.len = 0.96f; B.leg = 0.52f; B.girth = 0.20f; B.neck = 0.42f; B.head = 0.115f; B.muzzle = 0.17f; B.tail = 0.36f; B.tail_r = 0.055f; B.hoof = true; }
    else if (HAS("bull") || HAS("ox") || HAS("aurochs") || HAS("goat") || HAS("ram") || HAS("horn") || HAS("rhino") || HAS("gorgon")) { B.leg = 0.36f; B.girth = 0.25f; B.head = 0.145f; B.muzzle = 0.13f; B.tail = 0.30f; B.tail_r = 0.022f; B.horns = B.hoof = true; B.belly = 0.08f; }
    else if (HAS("lizard") || HAS("crocodile") || HAS("salamander") || HAS("basilisk") || HAS("lizard") || HAS("toad") || HAS("frog")) { B.mat = MAT_SCALES; B.len = 0.88f; B.leg = 0.13f; B.girth = 0.150f; B.neck = 0.07f; B.head = 0.110f; B.muzzle = HAS("croc") ? 0.32f : 0.13f; B.tail = 0.85f; B.tail_r = 0.095f; B.ear = 0; B.low = true; B.col = seed_col(sd, 2, 0.20f, 0.18f, 0.50f, 0.52f); B.eye = RGBA8(220, 170, 40, 255); }
    else if (HAS("lion") || HAS("tiger") || HAS("panther") || HAS("cat") || HAS("leopard") || HAS("jaguar")) { B.girth = 0.175f; B.head = 0.125f; B.muzzle = 0.055f; B.tail = 0.55f; B.tail_r = 0.026f; B.ear = 0.050f; B.round_ear = true; B.mane = HAS("lion"); B.col = HAS("panther") ? RGBA8(60, 56, 70, 255) : RGBA8(222, 164, 92, 255); B.eye = RGBA8(200, 170, 50, 255); }
    else { /*wolves, dogs and everything else on four paws*/
        B.mane = HAS("wolf") || HAS("hell"); B.tail_r = 0.060f;
        if (HAS("wolf") || HAS("hound") || HAS("dog") || HAS("jackal")) B.col = seed_col(sd, 2, 0.58f, 0.08f, 0.10f, 0.58f);
        if (HAS("hell")) { B.col = RGBA8(84, 40, 38, 255); B.eye = RGBA8(255, 150, 40, 254); }
        if (HAS("winter")) B.col = RGBA8(222, 232, 244, 255);
    }
#undef HAS
    if (B.head >= 0.14f || B.leg < 0.2f) B.neck *= 0.9f;
    B.col2 = col_mix(B.col, RGBA8(246, 232, 208, 255), 0.42f);
    beast(g, p, &B, out);
}

/* ------------------------------------------------------------------ */
/* Spiders and insects                                                 */
/* ------------------------------------------------------------------ */

static void spider(const Rig *g, const ModelParams *p, uint32_t body, const char *nm, ModelOut *out) {
    float t = p->time, ph = p->walk * 1.6f, mv = p->move, bite = p->attack > 0 ? sinf(p->attack * MX_PI) : 0;
    bool scorp = strcasestr(nm, "scorp") != NULL, bug = !scorp && !strcasestr(nm, "spider") && !strcasestr(nm, "ettercap") && strcasestr(nm, "beetle");
    float by = 0.30f + 0.012f * sinf(ph * 2) * mv + 0.006f * sinf(t * 2);
    Mat m = rmatu(g, bug || scorp ? MAT_SCALES : MAT_FUR, body, 0, 2), dark = rmatu(g, MAT_SCALES, col_scale(body, 0.55f), 0, 2), mark = rmat(g, MAT_WHITE, col_mix(body, RGBA8(255, 176, 60, 255), 0.75f), 0.12f);
    float z = 0.12f * bite;
    if (scorp) {
        for (int i = 0; i < 4; i++) rell(g, v3m(0, by - 0.01f * (float)i, -0.02f - 0.13f * (float)i), v3m(0.17f - 0.02f * (float)i, 0.085f, 0.10f), ID, m, 11);
        v3 q[7];
        float r[7];
        for (int i = 0; i < 7; i++) {
            float a = -0.35f + (float)i * 0.50f, w = 0.26f;
            q[i] = v3m(0, by + 0.03f + w * (1 - cosf(a + 0.3f)) * 1.15f, -0.46f - w * sinf(a) * 0.95f + 0.30f * bite * (float)i / 6);
            r[i] = 0.060f - 0.005f * (float)i;
        }
        rtube(g, q, r, 7, 9, m);
        rhorn(g, q[6], v3m(0, -0.2f, 1), v3m(0, -0.8f, 0.2f), 0.17f, 0.040f, 5, 7, dark);
    } else {
        rell(g, v3m(0, by + 0.07f, -0.29f), v3m(0.205f, 0.180f, 0.250f), m3rotx(0.22f), m, 16);
        if (bug) rell(g, v3m(0, by + 0.10f, -0.27f), v3m(0.012f, 0.165f, 0.24f), m3rotx(0.22f), dark, 8);
        else for (int i = 0; i < 3; i++) rell(g, v3m(0, by + 0.235f - 0.030f * (float)(i * i), -0.21f - 0.10f * (float)i), v3m(0.050f - 0.010f * (float)i, 0.016f, 0.036f), m3rotx(0.10f - 0.35f * (float)i), mark, 7);
    }
    rell(g, v3m(0, by, 0.05f + z * 0.5f), v3m(0.125f, 0.092f, 0.150f), ID, dark, 13);
    rell(g, v3m(0, by - 0.005f, 0.185f + z), v3m(0.082f, 0.070f, 0.075f), ID, dark, 11);
    int legs = bug ? 3 : 4;
    for (int s = -1; s <= 1; s += 2)
        for (int i = 0; i < legs; i++) {
            float f = (float)s, a = ph + (float)i * MX_PI * 0.5f + (s > 0 ? MX_PI : 0), spread = lerpf(0.95f, -0.95f, ((float)i + 0.5f) / (float)legs);
            v3 h = v3m(0.095f * f, by, 0.11f - 0.055f * (float)i);
            v3 ft = v3m(f * 0.50f * cosf(spread * 0.75f), 0.012f + 0.11f * fmaxf(0, -sinf(a)) * mv, 0.02f + 0.52f * sinf(spread) + 0.12f * cosf(a) * mv);
            if (i == 0 && bite > 0) { ft.y += 0.26f * bite; ft.z += 0.14f * bite; }
            v3 k = ik(h, &ft, 0.31f, 0.40f, v3m(f * 0.35f, 1, 0));
            rlimb(g, h, k, 0.026f, 0.021f, 0.15f, 6, dark);
            v3 q[3] = {k, v3add(v3lerp(k, ft, 0.55f), v3m(f * 0.022f, 0.012f, 0)), ft};
            float r[3] = {0.021f, 0.015f, 0.004f};
            rtube(g, q, r, 3, 6, m);
            rell(g, k, v3m(0.025f, 0.025f, 0.025f), ID, m, 6);
        }
    for (int s = -1; s <= 1; s += 2) {
        float f = (float)s;
        rell(g, v3m(0.034f * f, by + 0.028f, 0.244f + z), v3m(0.021f, 0.022f, 0.014f), ID, rmat(g, MAT_WHITE, RGBA8(255, 70, 50, 255), 0.8f), 7);
        rell(g, v3m(0.062f * f, by + 0.042f, 0.222f + z), v3m(0.013f, 0.014f, 0.010f), ID, rmat(g, MAT_WHITE, RGBA8(255, 110, 60, 255), 0.8f), 6);
        if (scorp) {
            v3 q[4] = {v3m(0.10f * f, by, 0.18f), v3m(0.27f * f, by + 0.05f, 0.30f), v3m(0.25f * f, by + 0.04f, 0.44f + z), v3m(0.20f * f, by + 0.04f, 0.50f + z)};
            float r[4] = {0.026f, 0.030f, 0.036f, 0.050f};
            rtube(g, q, r, 4, 7, m);
            for (int c = -1; c <= 1; c += 2) rhorn(g, q[3], v3m(0.55f * (float)c, 0, 1), v3m(-0.55f * (float)c, 0, 0.1f), 0.17f, 0.036f, 5, 6, dark);
        } else
            rhorn(g, v3m(0.034f * f, by - 0.040f, 0.238f + z), v3m(0.15f * f, -0.75f, 0.45f + bite), v3m(-0.30f * f, -0.10f, -0.35f), 0.115f, 0.021f, 5, 6, rmat(g, MAT_BONE, RGBA8(60, 40, 40, 255), 0));
        if (bug) rhorn(g, v3m(0.04f * f, by + 0.04f, 0.24f), v3m(0.5f * f, 0.5f, 1), v3m(0, -0.5f, 0), 0.24f, 0.010f, 5, 4, dark);
    }
    out->height = (by + (scorp ? 0.62f : 0.30f)) * g->s + 0.12f;
}

/* ------------------------------------------------------------------ */
/* Dragons and serpents                                                */
/* ------------------------------------------------------------------ */

/*Dragon or snake head at the rig's origin, looking along +Z.*/
static void reptile_head(const Rig *g, float H, float jaw, uint32_t col, uint32_t belly, uint32_t eyec, bool horns, float t) {
    Mat sc = rmatu(g, MAT_SCALES, col, 0, 1.6f), be = rmatu(g, MAT_SCALES, belly, 0, 1.6f), bone = rmat(g, MAT_BONE, RGBA8(238, 226, 196, 255), 0);
    rell(g, v3m(0, 0, 0), v3m(H * 0.80f, H * 0.66f, H * 0.95f), ID, sc, 13);
    v3 q[4] = {v3m(0, -H * 0.06f, H * 0.35f), v3m(0, -H * 0.12f, H * 1.00f), v3m(0, -H * 0.16f, H * 1.50f), v3m(0, -H * 0.20f, H * 1.82f)};
    float r[4] = {H * 0.70f, H * 0.54f, H * 0.46f, H * 0.20f};
    rtubef(g, q, r, 4, 10, v3m(1, 0, 0), 0.62f, sc);
    m3 jr = m3rotx(0.05f + 0.55f * jaw);
    v3 jo = v3m(0, -H * 0.30f, H * 0.15f);
#define J(x, y, z) v3add(jo, m3apply(jr, v3m(x, y, z)))
    v3 jq[4] = {J(0, 0, 0), J(0, -H * 0.12f, H * 0.70f), J(0, -H * 0.11f, H * 1.20f), J(0, -H * 0.06f, H * 1.52f)};
    float jq_r[4] = {H * 0.52f, H * 0.44f, H * 0.36f, H * 0.14f};
    rtubef(g, jq, jq_r, 4, 9, v3m(1, 0, 0), 0.42f, be);
    if (jaw > 0.05f || horns) {
        for (int s = -1; s <= 1; s += 2)
            for (int i = 0; i < 4; i++) {
                float z = H * (0.75f + 0.27f * (float)i), w = H * (0.40f - 0.045f * (float)i);
                rhorn(g, v3m(w * (float)s, -H * 0.36f, z), v3m(0, -1, 0.1f), v3m(0, 0, 0), H * (i == 2 ? 0.34f : 0.20f), H * 0.055f, 2, 4, bone);
                if (jaw > 0.05f) rhorn(g, J(w * 0.85f * (float)s, H * 0.02f, z - H * 0.18f), m3apply(jr, v3m(0, 1, 0)), v3m(0, 0, 0), H * 0.18f, H * 0.05f, 2, 4, bone);
            }
        rell(g, J(0, H * 0.03f, H * 0.7f), v3m(H * 0.20f, H * 0.05f, H * 0.55f), jr, rmat(g, MAT_SKIN, RGBA8(214, 74, 84, 255), 0), 8);
    }
    (void)t;
#undef J
    for (int s = -1; s <= 1; s += 2) {
        float f = (float)s;
        eye(g, v3m(H * 0.56f * f, H * 0.20f, H * 0.58f), H * 0.15f, eyec, true, 1, f);
        rell(g, v3m(H * 0.50f * f, H * 0.38f, H * 0.50f), v3m(H * 0.26f, H * 0.11f, H * 0.36f), m3rotz(-0.35f * f), sc, 8); /*brow*/
        rell(g, v3m(H * 0.17f * f, H * 0.10f, H * 1.62f), v3m(H * 0.10f, H * 0.09f, H * 0.14f), ID, sc, 7);
        if (horns) {
            rhorn(g, v3m(H * 0.42f * f, H * 0.40f, -H * 0.25f), v3m(0.30f * f, 0.55f, -1), v3m(0.05f * f, 0.55f, 0), H * 1.75f, H * 0.21f, 7, 8, bone);
            rhorn(g, v3m(H * 0.66f * f, -H * 0.02f, -H * 0.30f), v3m(0.75f * f, 0.10f, -1), v3m(0, 0.2f, 0), H * 0.80f, H * 0.12f, 4, 6, bone);
        }
    }
}

static void dragon(const Rig *g, const ModelParams *p, uint32_t body, ModelOut *out) {
    float t = p->time, ph = p->walk * 0.9f, mv = p->move, k = p->attack, lunge = k > 0 ? sinf(k * MX_PI) : 0;
    uint32_t belly = col_mix(body, RGBA8(252, 224, 160, 255), 0.62f);
    Mat sc = rmatu(g, MAT_SCALES, body, 0, 1.0f), be = rmatu(g, MAT_SCALES, belly, 0, 0.9f), spike = rmat(g, MAT_BONE, col_mix(body, RGBA8(40, 26, 30, 255), 0.55f), 0), claw = rmat(g, MAT_BONE, RGBA8(236, 226, 200, 255), 0);
    float by = 0.66f + 0.02f * fabsf(sinf(ph)) * mv, br = 0.010f * sinf(t * 1.6f);
    /*one spine, from the snout's root to the tip of the tail*/
    enum { N = 17 };
    v3 q[N];
    float r[N];
    for (int i = 0; i < N; i++) {
        float u = (float)i / (N - 1); /*0 tail tip .. 1 head*/
        if (u < 0.45f) { /*tail*/
            float v = 1 - u / 0.45f;
            q[i] = v3m(sinf(t * 1.5f - v * 3.2f) * 0.22f * v * (0.6f + 0.4f * v), by - 0.03f - 0.46f * smoothstepf(0, 0.8f, v) + 0.08f * v * v, -0.46f - 1.18f * v);
            r[i] = 0.175f * (1 - v) * (1 - 0.35f * v) + 0.012f;
        } else if (u < 0.72f) { /*trunk*/
            float v = (u - 0.45f) / 0.27f;
            q[i] = v3m(0, by + 0.03f * sinf(v * MX_PI), -0.46f + 0.86f * v);
            r[i] = 0.18f + 0.115f * sinf(v * 2.5f + 0.15f) + br;
        } else { /*neck: an S that uncoils when it strikes*/
            float v = (u - 0.72f) / 0.28f;
            float c = 1 - 0.75f * lunge;
            q[i] = v3m(sinf(t * 0.8f) * 0.05f * v, by + 0.02f + 0.60f * smoothstepf(0, 1, v) * (0.45f + 0.55f * c), 0.40f + (0.42f + 0.40f * lunge) * v - 0.14f * sinf(v * MX_PI) * c);
            r[i] = lerpf(0.185f, 0.088f, smoothstepf(0, 0.8f, v));
        }
    }
    rtube(g, q, r, N, 14, sc);
    for (int i = 7; i < N - 1; i++) /*belly plates*/
        rell(g, v3add(q[i], v3m(0, -r[i] * 0.30f, i > 11 ? r[i] * 0.32f : 0)), v3m(r[i] * 0.72f, r[i] * 0.80f, 0.080f), m3rotx(i > 11 ? 0.8f : 0), be, 9);
    for (int i = 1; i < N - 1; i++) { /*crest along the back*/
        v3 d = v3norm(v3sub(q[i + 1], q[i - 1])), up = v3norm(v3sub(v3m(0, 1, 0), v3scale(d, d.y)));
        rhorn(g, v3add(q[i], v3scale(up, r[i] * 0.85f)), v3add(up, v3scale(d, -0.6f)), v3m(0, 0, -0.2f), 0.075f + r[i] * 0.42f, 0.032f + r[i] * 0.10f, 3, 5, spike);
    }
    rtubef(g, (v3[3]){q[0], v3add(q[0], v3m(0, 0.01f, -0.09f)), v3add(q[0], v3m(0, 0.02f, -0.22f))}, (float[3]){0.015f, 0.085f, 0.003f}, 3, 6, v3m(1, 0, 0), 0.25f, spike);
    for (int i = 0; i < 4; i++) {
        float s = (i & 1) ? 1.0f : -1.0f, a = ph + ((i == 0 || i == 3) ? 0 : MX_PI);
        bool back = i >= 2;
        v3 h = v3m(0.20f * s, by - 0.03f, back ? -0.36f : 0.32f), f = v3m(0.29f * s, 0.045f + 0.13f * fmaxf(0, -sinf(a)) * mv, h.z + 0.05f + 0.19f * cosf(a) * mv);
        v3 kn = ik(h, &f, 0.34f, 0.36f, v3m(0.55f * s, 0.2f, back ? 1 : -1));
        rell(g, v3lerp(h, kn, 0.30f), v3m(0.105f, 0.165f, 0.150f), ID, sc, 11);
        rlimb(g, h, kn, 0.125f, 0.070f, 0, 9, sc);
        rlimb(g, kn, f, 0.070f, 0.050f, 0.05f, 8, sc);
        rell(g, v3add(f, v3m(0, -0.012f, 0.045f)), v3m(0.080f, 0.038f, 0.100f), ID, sc, 9);
        for (int c = -1; c <= 1; c++) rhorn(g, v3add(f, v3m(0.045f * (float)c, -0.012f, 0.125f)), v3m(0.25f * (float)c, 0.05f, 1), v3m(0, -0.45f, 0), 0.085f, 0.022f, 4, 5, claw);
    }
    float beat = sinf(t * 1.8f) * 0.13f + 0.32f + 0.40f * lunge;
    for (int s = -1; s <= 1; s += 2) bat_wing(g, v3m(0.13f * (float)s, by + 0.20f, 0.18f), (float)s, 1.25f, 0.62f + 0.30f * lunge + 0.08f * sinf(t * 0.9f), beat, col_scale(body, 0.85f), col_mix(body, RGBA8(70, 24, 34, 255), 0.45f));
    Rig hr = rsub(g, v3add(q[N - 1], v3m(0, 0.03f, 0.05f)), m3mul(m3roty(sinf(t * 0.8f) * 0.14f * (1 - lunge)), m3rotx(0.20f - 0.25f * lunge)));
    reptile_head(&hr, 0.155f, fmaxf(lunge, 0.10f + 0.05f * sinf(t * 1.6f)), body, belly, RGBA8(255, 214, 60, 255), true, t);
    if (k > 0.28f && k < 0.80f)
        for (int i = 0; i < 4; i++) rglow_sprite(&hr, v3m(0, -0.06f, 0.32f + 0.15f * (float)i), 0.28f + 0.15f * (float)i, i & 1 ? RGBA8(255, 180, 70, 255) : RGBA8(255, 100, 30, 255));
    out->height = (by + 0.95f) * g->s + 0.12f;
}

static void serpent(const Rig *g, const ModelParams *p, uint32_t body, ModelOut *out) {
    float t = p->time, mv = p->move, lunge = p->attack > 0 ? sinf(p->attack * MX_PI) : 0, w = t * 1.6f + p->walk * 1.3f;
    uint32_t belly = col_mix(body, RGBA8(250, 236, 190, 255), 0.6f);
    Mat sc = rmatu(g, MAT_SCALES, body, 0, 1.4f), be = rmatu(g, MAT_SCALES, belly, 0, 1.4f);
    enum { N = 22 };
    v3 q[N];
    float r[N];
    for (int i = 0; i < N; i++) {
        float u = (float)i / (N - 1), k = 1 - u; /*0 tail .. 1 neck*/
        float rise = smoothstepf(0.62f, 0.96f, u);
        q[i] = v3m(sinf(w * (0.4f + 0.6f * mv) - k * 9.0f) * 0.19f * (0.35f + k) * (1 - 0.8f * rise), 0.012f, 0.34f - 1.10f * k);
        r[i] = 0.095f * smoothstepf(0, 0.45f, u) * (1 - 0.32f * rise) + 0.006f;
        q[i].y += r[i] * 0.92f + 0.38f * rise * (1 - 0.35f * lunge);
        q[i].z += (-0.17f * sinf(rise * MX_PI) + 0.34f * lunge * rise);
    }
    rtube(g, q, r, N, 11, sc);
    for (int i = N * 2 / 3; i < N - 1; i++) rell(g, v3add(q[i], v3m(0, -r[i] * 0.10f, r[i] * 0.30f)), v3m(r[i] * 0.70f, r[i] * 0.72f, r[i] * 0.80f), ID, be, 8);
    if (g->q > 0)
        for (int i = 2; i < N - 5; i++) rell(g, v3add(q[i], v3m(0, r[i] * 0.80f, 0)), v3m(r[i] * 0.52f, r[i] * 0.26f, 0.017f), ID, rmatu(g, MAT_SCALES, col_scale(body, 0.5f), 0, 2), 7);
    Rig hr = rsub(g, v3add(q[N - 1], v3m(0, 0.015f, 0.03f)), m3rotx(0.12f - 0.25f * lunge));
    reptile_head(&hr, 0.100f, lunge, body, belly, RGBA8(255, 226, 70, 255), false, t);
    if (sinf(t * 5.3f) > 0.45f)
        for (int s = -1; s <= 1; s += 2) {
            v3 z[3] = {v3m(0, -0.032f, 0.17f), v3m(0, -0.036f, 0.235f), v3m(0.020f * (float)s, -0.030f, 0.275f)};
            float zr[3] = {0.006f, 0.005f, 0.002f};
            rtube(&hr, z, zr, 3, 4, rmat(g, MAT_SKIN, RGBA8(224, 50, 70, 255), 0.1f));
        }
    out->height = 0.72f * g->s + 0.12f;
}

/* ------------------------------------------------------------------ */
/* Oozes, flyers, spirits, elementals                                  */
/* ------------------------------------------------------------------ */

static void ooze(const Rig *g0, const ModelParams *p, uint32_t body, ModelOut *out) {
    Rig rg = *g0;
    rg.ghost = true; /*jelly: one sees through it*/
    if (rg.fade > 0.86f) rg.fade = 0.86f;
    const Rig *g = &rg;
    float t = p->time, hop = fabsf(sinf(p->walk)) * p->move, at = p->attack > 0 ? sinf(p->attack * MX_PI) : 0;
    float sq = sinf(t * 2.6f) * 0.035f + at * 0.18f - hop * 0.10f, y = 0.10f * hop, R = 0.40f * (1 + sq), H = 0.44f * (1 - sq);
    uint32_t dark = col_scale(body, 0.6f);
    /*things floating in it, drawn first*/
    for (int i = 0; i < 4; i++) {
        float a = (float)i * 1.9f + t * 0.3f;
        v3 c = v3m(cosf(a) * R * 0.42f, y + H * (0.35f + 0.16f * sinf(t + (float)i)), sinf(a) * R * 0.42f);
        if (i == 0) rlimb(g0, v3add(c, v3m(-0.06f, 0, 0)), v3add(c, v3m(0.06f, 0.05f, 0)), 0.018f, 0.018f, -0.3f, 6, rmat(g, MAT_BONE, RGBA8(238, 230, 206, 255), 0));
        else rell(g0, c, v3m(0.030f, 0.030f, 0.030f), ID, rmat(g, MAT_WHITE, col_mix(body, WHITE, 0.4f), 0.4f), 7);
    }
    static const float P[8][2] = {{1.10f, 0}, {1.14f, 0.05f}, {1.02f, 0.22f}, {0.96f, 0.45f}, {0.86f, 0.70f}, {0.62f, 0.90f}, {0.32f, 0.985f}, {0.0f, 1.0f}};
    LoftRing r[8];
    Mat m = rfade(g, rmatu(g, MAT_SLIME, body, 0.10f, 1));
    for (int i = 0; i < 8; i++) {
        float w = sinf(t * 3 + P[i][1] * 5) * 0.012f;
        r[i] = (LoftRing){rw(g, v3m(w, y + P[i][1] * H, w * 0.6f + 0.22f * at * P[i][1])), m3apply(g->R, v3m(1, 0, 0)), m3apply(g->R, v3m(0, 0, -1)), P[i][0] * R * g->s, P[i][0] * R * 0.94f * g->s, 0, m.col, 0.10f};
    }
    mesh_loft(g->t, r, 8, sides(g, 20), &m, 0, 3);
    for (int i = 0; i < 5; i++) { /*drops around the skirt*/
        float a = (float)i * 1.35f + 0.4f;
        rell(g, v3m(cosf(a) * R * 1.12f, 0.030f, sinf(a) * R * 1.05f), v3m(0.10f, 0.045f, 0.10f), ID, rmatu(g, MAT_SLIME, dark, 0.05f, 1), 9);
    }
    for (int s = -1; s <= 1; s += 2) eye(g0, v3m(0.115f * (float)s, y + H * 0.62f, R * 0.84f + 0.13f * at), 0.055f, RGBA8(30, 34, 40, 255), false, blink(t, p->seed), (float)s);
    v3 mo[5];
    float mr[5];
    for (int i = 0; i < 5; i++) { float u = (float)i / 4 * 2 - 1; mo[i] = v3m(u * 0.060f, y + H * 0.44f + 0.016f * u * u, R * 0.93f + 0.10f * at); mr[i] = 0.007f + 0.012f * at; }
    rtube(g0, mo, mr, 5, 5, rmat(g, MAT_WHITE, col_scale(body, 0.25f), 0));
    out->height = (H + y + 0.16f) * g->s;
}

static void flyer(const Rig *g, const ModelParams *p, uint32_t body, const char *nm, ModelOut *out) {
    float t = p->time, at = p->attack > 0 ? sinf(p->attack * MX_PI) : 0;
    bool bat = strcasestr(nm, "bat") || strcasestr(nm, "stirge") || strcasestr(nm, "mephit") || strcasestr(nm, "gargoyle");
    bool owl = strcasestr(nm, "owl") != NULL;
    float w = t * (bat ? 11.0f : 7.5f), beat = sinf(w) * (bat ? 0.75f : 0.60f) + 0.12f, hy = 0.95f + 0.05f * sinf(t * 2.1f) - 0.035f * sinf(w) - 0.30f * at;
    uint32_t belly = col_mix(body, RGBA8(250, 236, 206, 255), 0.55f);
    Mat m = rmatu(g, MAT_FUR, body, 0, 2), lo = rmatu(g, MAT_FUR, belly, 0, 2), dark = rmatu(g, MAT_FUR, col_scale(body, 0.6f), 0, 2);
    Rig b = rsub(g, v3m(0, hy, 0.30f * at), m3rotx(-0.30f + 0.55f * at + 0.18f * p->move));
    v3 q[5] = {v3m(0, -0.02f, -0.26f), v3m(0, -0.01f, -0.16f), v3m(0, 0, 0.0f), v3m(0, 0.04f, 0.13f), v3m(0, 0.085f, 0.20f)};
    float r[5] = {0.030f, 0.085f, 0.122f, 0.098f, 0.070f};
    rtube(&b, q, r, 5, 11, m);
    rell(&b, v3m(0, -0.040f, 0.02f), v3m(0.086f, 0.086f, 0.145f), ID, lo, 10);
    Rig h = rsub(&b, v3m(0, 0.125f, 0.245f), m3rotx(0.25f - 0.40f * at));
    rell(&h, v3m(0, 0, 0), v3m(0.092f, 0.088f, 0.090f), ID, m, 11);
    if (bat) {
        rell(&h, v3m(0, -0.026f, 0.066f), v3m(0.044f, 0.036f, 0.045f), ID, lo, 8);
        for (int s = -1; s <= 1; s += 2) {
            rhorn(&h, v3m(0.052f * (float)s, 0.055f, -0.01f), v3m(0.42f * (float)s, 1, 0), v3m(0, 0, 0), 0.165f, 0.050f, 4, 7, dark);
            rhorn(&h, v3m(0.016f * (float)s, -0.050f, 0.096f), v3m(0, -1, 0), v3m(0, 0, 0), 0.035f, 0.007f, 2, 4, rmat(g, MAT_WHITE, WHITE, 0));
            eye(&h, v3m(0.040f * (float)s, 0.022f, 0.076f), 0.017f, RGBA8(255, 86, 56, 255), true, 1, (float)s);
            bat_wing(&b, v3m(0.055f * (float)s, 0.045f, 0.06f), (float)s, 0.62f, 0.95f, beat, dark.col, col_mix(body, RGBA8(90, 44, 52, 255), 0.55f));
        }
    } else {
        Mat beak = rmat(g, MAT_BONE, RGBA8(246, 184, 66, 255), 0);
        rhorn(&h, v3m(0, -0.012f, 0.070f), v3m(0, -0.12f, 1), v3m(0, -0.55f, 0), owl ? 0.055f : 0.105f, 0.030f, 5, 7, beak);
        for (int s = -1; s <= 1; s += 2) {
            float f = (float)s;
            if (owl) rell(&h, v3m(0.042f * f, 0.010f, 0.062f), v3m(0.045f, 0.050f, 0.022f), ID, lo, 9);
            eye(&h, v3m((owl ? 0.042f : 0.056f) * f, 0.018f, owl ? 0.080f : 0.058f), owl ? 0.028f : 0.019f, owl ? RGBA8(240, 160, 40, 255) : RGBA8(40, 28, 20, 255), false, blink(t, p->seed), f);
            feather_wing(&b, v3m(0.065f * f, 0.050f, 0.07f), f, 0.66f, 0.95f, beat, body, col_scale(body, 0.5f));
            v3 l[3] = {v3m(0.045f * f, -0.07f, -0.04f), v3m(0.050f * f, -0.13f - 0.05f * at, -0.02f + 0.08f * at), v3m(0.050f * f, -0.15f - 0.06f * at, 0.03f + 0.10f * at)};
            float lr[3] = {0.020f, 0.012f, 0.009f};
            rtube(&b, l, lr, 3, 5, beak);
            for (int c = -1; c <= 1; c++) rhorn(&b, l[2], v3m(0.5f * (float)c, -0.2f, 1), v3m(0, -0.6f, 0), 0.045f, 0.008f, 3, 4, beak);
        }
        for (int i = -2; i <= 2; i++) { /*tail fan*/
            v3 d = v3norm(v3m(0.24f * (float)i, 0.02f, -1));
            v3 f[3] = {v3m(0, -0.01f, -0.20f), v3add(v3m(0, -0.01f, -0.22f), v3scale(d, 0.14f)), v3add(v3m(0, -0.01f, -0.22f), v3scale(d, 0.27f))};
            float fr[3] = {0.020f, 0.036f, 0.020f};
            rtubef(&b, f, fr, 3, 6, v3m(1, 0, 0), 0.2f, i & 1 ? dark : m);
        }
    }
    out->height = (hy + 0.42f) * g->s;
}

static void spirit(const Rig *g0, const ModelParams *p, uint32_t body, ModelOut *out) {
    Rig rg = *g0;
    rg.ghost = true;
    rg.fade = fminf(rg.fade, 0.62f);
    const Rig *g = &rg;
    float t = p->time, at = p->attack > 0 ? sinf(p->attack * MX_PI) : 0, hy = 0.34f + 0.06f * sinf(t * 1.6f);
    Mat m = rfade(g, rmatu(g, MAT_CLOTH, body, 0.35f, 1));
    LoftRing r[10];
    v3 ax = m3apply(g->R, v3m(1, 0, 0)), az = m3apply(g->R, v3m(0, 0, -1));
    for (int i = 0; i < 10; i++) { /*a shroud that trails off into mist*/
        float u = (float)i / 9, k = 1 - u;
        static const float W[10] = {0.02f, 0.10f, 0.155f, 0.175f, 0.170f, 0.165f, 0.185f, 0.200f, 0.145f, 0.060f};
        uint32_t c = (m.col & 0x00FFFFFFu) | ((uint32_t)(clampf(u * 2.2f, 0, 1) * (float)(m.col >> 24)) << 24);
        r[i] = (LoftRing){rw(g, v3m(sinf(t * 2.0f + k * 4.5f) * 0.10f * k, hy - 0.26f + u * 0.98f, -0.34f * k * k + 0.20f * at * u)), ax, az, W[i] * g->s, W[i] * 0.80f * g->s, 0, c, 0.30f};
    }
    mesh_loft(g->t, r, 10, sides(g, 14), &m, 0, 2);
    Rig h = rsub(g, v3m(0, hy + 0.84f, 0.03f + 0.22f * at), m3rotx(0.12f));
    rell(g0, v3m(0, hy + 0.835f, 0.035f + 0.22f * at), v3m(0.095f, 0.115f, 0.085f), ID, rmat(g, MAT_WHITE, RGBA8(16, 20, 34, 255), 0), 11); /*darkness in the hood*/
    rshell(&h, v3m(0, 0.0f, -0.010f), v3m(0.170f, 0.190f, 0.180f), v3m(0, -0.25f, 1), 0.95f, 8, 14, rmatu(g, MAT_CLOTH, body, 0.30f, 1));
    for (int s = -1; s <= 1; s += 2) {
        float f = (float)s;
        eye(g0, v3m(0.042f * f, hy + 0.85f, 0.115f + 0.22f * at), 0.017f, RGBA8(170, 250, 255, 255), true, 1, f);
        v3 sh = v3m(0.17f * f, hy + 0.62f, 0.02f), hd = v3m((0.26f - 0.12f * at) * f, hy + 0.36f + 0.22f * at + 0.03f * sinf(t * 2 + f), 0.26f + 0.28f * at);
        v3 q[4] = {sh, v3add(v3lerp(sh, hd, 0.4f), v3m(0.05f * f, -0.04f, 0)), v3lerp(sh, hd, 0.85f), hd};
        float qr[4] = {0.065f, 0.068f, 0.085f, 0.090f};
        rtube(g, q, qr, 4, 9, rmatu(g, MAT_CLOTH, body, 0.28f, 1));
        for (int c = -1; c <= 1; c++) rhorn(g, hd, v3m(0.25f * (float)c, -0.05f, 1), v3m(0, -0.5f, 0), 0.13f, 0.014f, 4, 5, rmat(g, MAT_BONE, col_mix(body, WHITE, 0.5f), 0.4f));
    }
    rglow_sprite(g0, v3m(0, hy + 0.45f, 0), 1.15f, col_scale(body, 0.26f));
    out->height = (hy + 1.10f) * g->s;
}

static void elemental(const Rig *g, const ModelParams *p, uint32_t body, const char *nm, ModelOut *out) {
    float t = p->time, at = p->attack > 0 ? sinf(p->attack * MX_PI) : 0, mv = p->move;
    bool fire = strcasestr(nm, "fire") || strcasestr(nm, "flame") || strcasestr(nm, "magma") || strcasestr(nm, "heat");
    bool water = strcasestr(nm, "water") != NULL, ice = strcasestr(nm, "ice") || strcasestr(nm, "frost");
    bool air = strcasestr(nm, "air") || strcasestr(nm, "wind") || strcasestr(nm, "gale") || strcasestr(nm, "storm");
    bool earth = !fire && !water && !ice && !air;
    float hy = 0.10f + 0.04f * sinf(t * 1.8f);
    if (earth || ice) { /*boulders or shards held together by light*/
        Mat rk = ice ? rmat(g, MAT_ICE, RGBA8(214, 238, 255, 255), 0.12f) : rmatu(g, MAT_ROCK, col_mix(body, RGBA8(170, 160, 150, 255), 0.55f), 0, 1);
        static const float B[9][6] = {{0, 0.72f, 0, 0.25f, 0.22f, 0.20f}, {0, 0.40f, 0, 0.16f, 0.12f, 0.14f}, {0, 1.06f, 0.04f, 0.125f, 0.115f, 0.120f}, {-0.30f, 0.86f, 0, 0.13f, 0.12f, 0.13f}, {0.30f, 0.86f, 0, 0.13f, 0.12f, 0.13f},
                                      {-0.40f, 0.50f, 0.10f, 0.115f, 0.145f, 0.120f}, {0.40f, 0.50f, 0.10f, 0.115f, 0.145f, 0.120f}, {-0.14f, 0.13f, 0, 0.115f, 0.140f, 0.140f}, {0.14f, 0.13f, 0, 0.115f, 0.140f, 0.140f}};
        for (int i = 0; i < 9; i++) {
            v3 c = v3m(B[i][0], B[i][1] + (i < 7 ? hy : 0) + 0.012f * sinf(t * 2 + (float)i), B[i][2]);
            if (i >= 7) { float a = p->walk + (i == 8 ? MX_PI : 0); c.z += 0.18f * cosf(a) * mv; c.y += 0.09f * fmaxf(0, -sinf(a)) * mv; }
            if (i == 6) c = v3add(c, v3m(-0.20f * at, 0.32f * at, 0.42f * at));
            if (ice) { for (int k = 0; k < 3; k++) rhorn(g, c, v3m(hash1f((uint32_t)(i * 7 + k)) - 0.5f, k ? -0.8f : 1.0f, hash1f((uint32_t)(i * 11 + k)) - 0.5f), v3m(0, 0, 0), B[i][4] * 1.45f, B[i][3] * 0.62f, 3, 6, rk); rell(g, c, v3m(B[i][3] * 0.8f, B[i][4] * 0.8f, B[i][5] * 0.8f), ID, rk, 6); }
            else rblob(g, c, v3m(B[i][3], B[i][4], B[i][5]), m3roty((float)i), 0.30f, 1.7f, p->seed + (uint32_t)i, rk, 11);
        }
        rell(g, v3m(0, 0.70f + hy, 0.10f), v3m(0.12f, 0.12f, 0.14f), ID, rmat(g, MAT_CRYSTAL, body, 0.9f), 9);
        for (int s = -1; s <= 1; s += 2) eye(g, v3m(0.048f * (float)s, 1.07f + hy, 0.150f), 0.022f, col_mix(body, WHITE, 0.4f), true, 1, (float)s);
        rglow_sprite(g, v3m(0, 0.70f + hy, 0.16f), 0.75f, col_scale(body, 0.40f));
    } else {
        /*a column that swirls: flames, water or wind*/
        Rig sg = *g;
        if (!fire) { sg.ghost = true; sg.fade = fminf(sg.fade, water ? 0.82f : 0.50f); }
        uint32_t hot = fire ? RGBA8(255, 214, 96, 255) : col_mix(body, WHITE, 0.55f);
        Mat m = rmatu(&sg, fire ? MAT_LAVA : water ? MAT_WATER : MAT_CLOTH, fire ? RGBA8(255, 210, 170, 255) : body, fire ? 0.75f : 0.20f, 1);
        enum { N = 12 };
        v3 q[N];
        float r[N];
        for (int i = 0; i < N; i++) {
            float u = (float)i / (N - 1), a = t * 2.6f - u * 5.5f;
            q[i] = v3m(cosf(a) * 0.055f * (1.2f - u), 0.02f + u * 1.02f + hy * u, sinf(a) * 0.055f * (1.2f - u) + 0.20f * at * u);
            r[i] = (0.045f + 0.19f * smoothstepf(0.0f, 0.60f, u) * (1 - 0.35f * smoothstepf(0.72f, 1, u))) * (1 + 0.05f * sinf(t * 7 + u * 9));
            if (air) r[i] *= 0.65f + 0.35f * u;
        }
        rtube(&sg, q, r, N, 13, m);
        v3 hc = v3add(q[N - 1], v3m(0, 0.02f, 0.03f));
        rell(&sg, hc, v3m(0.150f, 0.160f, 0.145f), ID, m, 12);
        int tongues = g->q > 0 ? 11 : 6;
        for (int i = 0; i < tongues; i++) { /*licks of flame, spray or streamers*/
            float a = (float)i * 2.399f + t * (air ? 3.0f : 0.8f), u = (float)(i % 6) / 6, y = 0.12f + 0.92f * u + hy * u;
            float life = fmodf(t * 1.4f + (float)i * 0.37f, 1.0f), rr = 0.06f + 0.17f * smoothstepf(0, 0.6f, u);
            v3 b = v3m(cosf(a) * rr, y, sinf(a) * rr);
            if (i >= tongues - 3) b = v3add(hc, v3m(cosf(a) * 0.06f, 0.09f, sinf(a) * 0.06f - 0.02f));
            rhorn(&sg, b, v3m(cosf(a) * 0.45f, 1, sinf(a) * 0.45f), v3m(-cosf(a) * 0.5f, 0.35f, -sinf(a) * 0.5f), 0.30f * sinf(life * MX_PI) + 0.05f, 0.055f, 5, 6, rmat(&sg, m.layer, fire ? hot : hot, fire ? 0.95f : 0.35f));
        }
        for (int s = -1; s <= 1; s += 2) { /*arms*/
            float f = (float)s;
            v3 sh = v3m(0.17f * f, 0.80f + hy, 0.02f), hd = v3m((0.38f - (s > 0 ? 0.26f * at : 0)) * f, 0.48f + hy + 0.05f * sinf(t * 2.4f + f) + (s > 0 ? 0.34f * at : 0), 0.22f + (s > 0 ? 0.34f * at : 0));
            v3 z[4] = {sh, v3add(v3lerp(sh, hd, 0.45f), v3m(0.07f * f, 0.02f, -0.02f)), v3lerp(sh, hd, 0.85f), hd};
            float zr[4] = {0.060f, 0.055f, 0.075f, 0.040f};
            rtube(&sg, z, zr, 4, 8, m);
        }
        for (int s = -1; s <= 1; s += 2) eye(g, v3add(hc, v3m(0.056f * (float)s, 0.015f, 0.135f)), 0.026f, fire ? RGBA8(255, 255, 220, 255) : RGBA8(240, 252, 255, 255), true, 1, (float)s);
        rglow_sprite(g, v3m(0, 0.62f + hy, 0), 1.35f, col_scale(body, fire ? 0.45f : 0.22f));
    }
    out->has_light = true;
    out->light.pos[0] = g->pos.x; out->light.pos[1] = g->pos.y + 1.0f * g->s; out->light.pos[2] = g->pos.z; out->light.pos[3] = 4.5f;
    out->light.col[0] = ((body) & 255) / 255.0f; out->light.col[1] = ((body >> 8) & 255) / 255.0f;
    out->light.col[2] = ((body >> 16) & 255) / 255.0f; out->light.col[3] = fire ? 1.3f : 0.8f;
    out->height = (1.34f + hy) * g->s;
}

/* ------------------------------------------------------------------ */
/* Aberrations and plants                                              */
/* ------------------------------------------------------------------ */

static void aberration(const Rig *g, const ModelParams *p, uint32_t body, ModelOut *out) {
    float t = p->time, at = p->attack > 0 ? sinf(p->attack * MX_PI) : 0, hy = 0.92f + 0.05f * sinf(t * 1.5f);
    Mat sk = rmatu(g, MAT_SKIN, body, 0, 1.4f), dk = rmatu(g, MAT_SKIN, col_scale(body, 0.65f), 0, 1.4f);
    float z = 0.16f * at;
    rblob(g, v3m(0, hy, z), v3m(0.33f, 0.31f, 0.32f), ID, 0.10f, 2.6f, p->seed, sk, 18);
    /*the great eye*/
    float lx = sinf(t * 0.8f) * 0.045f, op = blink(t, p->seed);
    rell(g, v3m(0, hy + 0.055f, 0.215f + z), v3m(0.165f, 0.160f * fmaxf(op, 0.25f), 0.140f), ID, rmat(g, MAT_WHITE, RGBA8(252, 246, 228, 255), 0.05f), 14);
    if (op > 0.5f) {
        rell(g, v3m(lx, hy + 0.055f, 0.300f + z), v3m(0.082f, 0.086f, 0.062f), ID, rmat(g, MAT_CRYSTAL, RGBA8(255, 150, 50, 255), 0.65f), 12);
        rell(g, v3m(lx * 1.15f, hy + 0.055f, 0.340f + z), v3m(0.022f, 0.060f, 0.030f), ID, rmat(g, MAT_WHITE, RGBA8(20, 12, 20, 255), 0), 8);
    }
    for (int k = -1; k <= 1; k += 2) { /*lids*/
        v3 q[7];
        float r[7];
        for (int i = 0; i < 7; i++) { float a = MX_PI * (float)i / 6; q[i] = v3m(-cosf(a) * 0.185f, hy + 0.055f + (float)k * sinf(a) * 0.165f, 0.235f + 0.070f * sinf(a) + z); r[i] = 0.022f + 0.016f * sinf(a); }
        rtube(g, q, r, 7, 7, dk);
    }
    { /*wide mouth with teeth*/
        rell(g, v3m(0, hy - 0.165f, 0.225f + z), v3m(0.150f, 0.040f + 0.045f * at, 0.060f), ID, rmat(g, MAT_WHITE, RGBA8(66, 14, 28, 255), 0), 11);
        for (int i = -3; i <= 3; i++) rhorn(g, v3m(0.040f * (float)i, hy - 0.135f, 0.270f - 0.008f * (float)(i * i) + z), v3m(0, -1, 0), v3m(0, 0, 0), 0.050f, 0.013f, 2, 5, rmat(g, MAT_BONE, WHITE, 0));
    }
    for (int i = 0; i < 6; i++) { /*eyes on stalks*/
        float a = MX_PI * (0.10f + 0.80f * (float)i / 5), b = sinf(t * 1.3f + (float)i * 1.7f) * 0.10f;
        v3 d = v3m(cosf(a), 0.45f + sinf(a) * 0.65f, -0.20f + 0.12f * (float)(i & 1)), e = v3add(v3m(0, hy, 0), v3add(v3scale(d, 0.46f), v3m(b, 0.04f, 0.08f)));
        v3 q[4] = {v3add(v3m(0, hy, 0), v3scale(d, 0.24f)), v3add(v3m(0, hy, -0.03f), v3scale(d, 0.36f)), v3add(e, v3m(-b * 0.3f, -0.05f, -0.03f)), e};
        float r[4] = {0.036f, 0.026f, 0.022f, 0.026f};
        rtube(g, q, r, 4, 7, sk);
        rell(g, e, v3m(0.044f, 0.044f, 0.044f), ID, rmat(g, MAT_WHITE, RGBA8(250, 244, 226, 255), 0.05f), 9);
        rell(g, v3add(e, v3m(0, 0, 0.030f)), v3m(0.022f, 0.024f, 0.020f), ID, rmat(g, MAT_CRYSTAL, seed_col(p->seed, 20 + i, 0, 1, 0.8f, 1), 0.7f), 7);
    }
    for (int i = 0; i < 6; i++) { /*tentacles below*/
        float a = (float)i / 6 * MX_TAU + 0.4f;
        v3 q[6];
        float r[6];
        for (int k = 0; k < 6; k++) {
            float u = (float)k / 5, w = sinf(t * 2.2f + (float)i * 1.3f - u * 3.0f) * 0.13f * u;
            q[k] = v3m(cosf(a) * (0.15f + 0.13f * u) + w * sinf(a), hy - 0.20f - 0.56f * u + 0.06f * u * u, sinf(a) * (0.15f + 0.13f * u) - w * cosf(a) + z + 0.45f * at * u * (sinf(a) > 0 ? 1.0f : 0.2f));
            r[k] = 0.048f * (1 - u) + 0.006f;
        }
        rtube(g, q, r, 6, 7, dk);
    }
    out->height = (hy + 0.55f) * g->s;
}

static void plant(const Rig *g, const ModelParams *p, uint32_t body, const char *nm, ModelOut *out) {
    float t = p->time, at = p->attack > 0 ? sinf(p->attack * MX_PI) : 0, sway = sinf(t * 1.2f) * 0.03f + 0.16f * at;
    bool shroom = strcasestr(nm, "fung") || strcasestr(nm, "mush") || strcasestr(nm, "myc") || strcasestr(nm, "shriek") || strcasestr(nm, "spore");
    Mat bark = rmatu(g, MAT_BARK, RGBA8(196, 158, 122, 255), 0, 1), leaf = rmat(g, MAT_LEAVES, body, 0);
    if (shroom) {
        Mat stem = rmatu(g, MAT_SKIN, RGBA8(240, 226, 200, 255), 0, 1);
        v3 q[5] = {v3m(0, 0, 0), v3m(0, 0.10f, 0), v3m(sway * 0.4f, 0.32f, 0), v3m(sway, 0.56f, 0.02f * at), v3m(sway * 1.3f, 0.70f, 0.05f * at)};
        float r[5] = {0.17f, 0.19f, 0.145f, 0.13f, 0.10f};
        rtube(g, q, r, 5, 12, stem);
        static const float C[9][2] = {{0.10f, -0.01f}, {0.30f, -0.045f}, {0.385f, -0.035f}, {0.390f, 0.01f}, {0.345f, 0.11f}, {0.255f, 0.20f}, {0.140f, 0.255f}, {0.05f, 0.27f}, {0, 0.272f}};
        Rig c = rsub(g, q[4], m3mul(m3rotz(-sway * 1.2f), m3rotx(0.35f * at)));
        Mat cap = rfade(&c, rmatu(g, MAT_MUSHROOM, body, 0.04f, 1));
        mesh_lathe(rtarget(&c), c.pos, C, 9, sides(g, 18), c.R, c.s, &cap);
        for (int i = 0; i < 9; i++) { float a = (float)i * 2.4f, k = 0.30f + 0.62f * (float)i / 9, th = k * 1.35f; rell(&c, v3m(cosf(a) * 0.375f * sinf(th), 0.005f + 0.262f * cosf(th), sinf(a) * 0.375f * sinf(th)), v3m(0.042f, 0.016f, 0.042f), m3mul(m3roty(-a), m3rotz(-th)), rmat(g, MAT_WHITE, RGBA8(255, 246, 224, 255), 0.05f), 8); }
        for (int s = -1; s <= 1; s += 2) {
            float f = (float)s;
            eye(g, v3add(q[3], v3m(0.050f * f, -0.02f, 0.125f)), 0.028f, RGBA8(50, 30, 40, 255), false, blink(t, p->seed), f);
            v3 a[4] = {v3m(0.12f * f, 0.42f, 0), v3m(0.25f * f, 0.38f, 0.05f), v3m(0.30f * f, 0.27f + 0.25f * at, 0.13f + 0.16f * at), v3m(0.29f * f, 0.22f + 0.30f * at, 0.19f + 0.24f * at)};
            float ar[4] = {0.050f, 0.046f, 0.048f, 0.030f};
            rtube(g, a, ar, 4, 8, stem);
        }
        out->height = 1.12f * g->s;
        return;
    }
    v3 q[7];
    float r[7];
    static const float TR[7] = {0.205f, 0.150f, 0.135f, 0.150f, 0.158f, 0.135f, 0.070f};
    for (int i = 0; i < 7; i++) { float u = (float)i / 6; q[i] = v3m(sway * u * u + 0.02f * sinf(u * 6), 0.02f + 1.02f * u, 0.22f * at * u * u); r[i] = TR[i]; }
    rtube(g, q, r, 7, 11, bark);
    for (int i = 0; i < 6; i++) { /*roots walk like slow feet*/
        float a = (float)i / 6 * MX_TAU + 0.3f, l = 0.05f * fmaxf(0, sinf(p->walk + (float)i * 2.1f)) * p->move;
        v3 z[4] = {v3m(cosf(a) * 0.10f, 0.13f, sinf(a) * 0.10f), v3m(cosf(a) * 0.24f, 0.075f + l, sinf(a) * 0.24f), v3m(cosf(a) * 0.35f, 0.025f + l, sinf(a) * 0.35f), v3m(cosf(a) * 0.44f, 0.0f, sinf(a) * 0.44f)};
        float zr[4] = {0.070f, 0.050f, 0.032f, 0.010f};
        rtube(g, z, zr, 4, 7, bark);
    }
    v3 top = q[6];
    for (int i = 0; i < 6; i++) { /*crown*/
        float a = (float)i / 6 * MX_TAU, k = i == 5 ? 0 : 0.21f;
        rblob(g, v3add(top, v3m(cosf(a) * k, i == 5 ? 0.20f : 0.04f + 0.05f * sinf((float)i * 2.1f + t * 0.8f), sinf(a) * k - 0.04f)), v3m(0.215f, 0.175f, 0.215f), m3roty(a), 0.30f, 2.4f, p->seed + (uint32_t)i, leaf, 11);
    }
    for (int s = -1; s <= 1; s += 2) {
        float f = (float)s, u = s > 0 ? at : at * 0.4f;
        v3 sh = v3add(q[4], v3m(0.12f * f, 0, 0)), hd = v3m(0.40f * f - 0.18f * u * f, 0.40f + 0.05f * sinf(t * 1.6f + f) + 0.45f * u, 0.16f + 0.36f * u);
        v3 z[4] = {sh, v3add(v3lerp(sh, hd, 0.4f), v3m(0.10f * f, 0.05f, 0)), v3lerp(sh, hd, 0.85f), hd};
        float zr[4] = {0.060f, 0.048f, 0.046f, 0.040f};
        rtube(g, z, zr, 4, 7, bark);
        for (int c = -1; c <= 1; c++) rhorn(g, hd, v3m(0.45f * (float)c, -0.55f + 0.5f * u, 0.7f), v3m(0, -0.4f, 0), 0.15f, 0.020f, 4, 5, bark);
        rblob(g, v3add(z[1], v3m(0, 0.045f, 0)), v3m(0.085f, 0.065f, 0.085f), ID, 0.3f, 3, p->seed + 9, leaf, 8);
        rell(g, v3add(q[4], v3m(0.060f * f, 0.055f, 0.128f)), v3m(0.040f, 0.032f, 0.026f), ID, rmat(g, MAT_WHITE, RGBA8(26, 16, 12, 255), 0), 8);
        eye(g, v3add(q[4], v3m(0.060f * f, 0.055f, 0.148f)), 0.018f, RGBA8(255, 216, 80, 255), true, 1, f);
    }
    rell(g, v3add(q[4], v3m(0, -0.060f, 0.140f)), v3m(0.065f, 0.016f + 0.03f * at, 0.022f), ID, rmat(g, MAT_WHITE, RGBA8(26, 16, 12, 255), 0), 8);
    out->height = 1.52f * g->s;
}

/* ------------------------------------------------------------------ */
/* Things                                                              */
/* ------------------------------------------------------------------ */

static void chest(const Rig *g, const ModelParams *p, ModelOut *out) {
    Mat wood = rmatu(g, MAT_PLANK, RGBA8(222, 164, 108, 255), 0, 1.3f), gold = rmat(g, MAT_METAL, RGBA8(250, 204, 96, 255), 0.05f);
    rbox(g, v3m(0, 0.17f, 0), v3m(0.31f, 0.15f, 0.20f), 0.025f, ID, wood);
    /*barrel lid*/
    LoftRing r[2];
    Mat lid = rfade(g, wood);
    for (int i = 0; i < 2; i++) r[i] = (LoftRing){rw(g, v3m(i ? 0.315f : -0.315f, 0.325f, 0)), m3apply(g->R, v3m(0, 0, -1)), m3apply(g->R, v3m(0, -1, 0)), 0.205f * g->s, 0.165f * g->s, 0.15f, lid.col, 0};
    mesh_loft(rtarget(g), r, 2, sides(g, 16), &lid, 3, 2);
    for (int s = -1; s <= 1; s++) {
        v3 q[11];
        float w[11];
        for (int i = 0; i < 11; i++) { float a = MX_PI * (float)i / 10; q[i] = v3m(0.225f * (float)s, 0.325f + sinf(a) * 0.172f, cosf(a) * 0.212f); w[i] = 0.026f; }
        if (s == 0) continue;
        rtubef(g, q, w, 11, 6, v3m(1, 0, 0), 0.5f, gold);
        rbox(g, v3m(0.225f * (float)s, 0.17f, 0), v3m(0.027f, 0.158f, 0.212f), 0.010f, ID, gold);
    }
    rbox(g, v3m(0, 0.325f, 0.003f), v3m(0.322f, 0.020f, 0.212f), 0.008f, ID, gold);
    rbox(g, v3m(0, 0.300f, 0.212f), v3m(0.050f, 0.060f, 0.016f), 0.012f, ID, gold);
    rell(g, v3m(0, 0.300f, 0.228f), v3m(0.013f, 0.020f, 0.008f), ID, rmat(g, MAT_WHITE, RGBA8(40, 26, 16, 255), 0), 7);
    float tw = 0.5f + 0.5f * sinf(p->time * 2.6f);
    rglow_sprite(g, v3m(0.12f, 0.44f, 0.15f), 0.10f + 0.12f * tw, RGBA8(255, 226, 140, 255));
    out->height = 0.72f * g->s;
}

static void gold_pile(const Rig *g, const ModelParams *p, ModelOut *out) {
    Mat gold = rmat(g, MAT_METAL, RGBA8(255, 208, 88, 255), 0.14f);
    static const float C[6][2] = {{0.050f, 0}, {0.060f, 0.004f}, {0.060f, 0.012f}, {0.050f, 0.016f}, {0.044f, 0.013f}, {0, 0.013f}};
    rell(g, v3m(0, 0.0f, 0), v3m(0.20f, 0.085f, 0.20f), ID, rmatu(g, MAT_GOLD, RGBA8(255, 214, 110, 255), 0.05f, 2), 12);
    int n = g->q > 0 ? 18 : 10;
    for (int i = 0; i < n; i++) {
        uint32_t h = hash_u32(p->seed + (uint32_t)i * 31u);
        float a = hash1f(h) * MX_TAU, r = sqrtf(hash1f(h * 3u)) * (i < 5 ? 0.31f : 0.18f), y = i < 5 ? 0.004f : 0.085f * sqrtf(fmaxf(0, 1 - r * r / 0.040f));
        Rig k = rsub(g, v3m(cosf(a) * r, y, sinf(a) * r), m3mul(m3roty(a), m3rotz(i < 5 ? 0.05f : -r * 2.2f + (hash1f(h * 7u) - 0.5f) * 0.6f)));
        Mat c = rfade(&k, gold);
        mesh_lathe(rtarget(&k), k.pos, C, 6, sides(g, 10), k.R, k.s, &c);
    }
    rell(g, v3m(0.10f, 0.085f, 0.08f), v3m(0.026f, 0.022f, 0.026f), ID, rmat(g, MAT_CRYSTAL, RGBA8(255, 80, 100, 255), 0.5f), 6);
    float tw = 0.5f + 0.5f * sinf(p->time * 3.2f + (float)(p->seed & 7));
    rglow_sprite(g, v3m(0.05f, 0.13f, 0.05f), 0.08f + 0.13f * tw, RGBA8(255, 236, 160, 255));
    out->height = 0.46f * g->s;
}

static void tombstone(const Rig *g, const ModelParams *p, ModelOut *out) {
    Mat stone = rmatu(g, MAT_MARBLE, RGBA8(176, 178, 190, 255), 0, 1);
    rell(g, v3m(0, 0.0f, 0.12f), v3m(0.24f, 0.085f, 0.36f), ID, rmatu(g, MAT_DIRT, RGBA8(200, 170, 140, 255), 0, 1), 13);
    Rig k = rsub(g, v3m(0, 0, -0.20f), m3rotx(-0.07f));
    LoftRing r[2];
    Mat sm = rfade(g, stone);
    rbox(&k, v3m(0, 0.27f, 0), v3m(0.20f, 0.27f, 0.050f), 0.014f, ID, stone);
    for (int i = 0; i < 2; i++) r[i] = (LoftRing){rw(&k, v3m(0, 0.535f, i ? 0.050f : -0.050f)), m3apply(k.R, v3m(1, 0, 0)), m3apply(k.R, v3m(0, 1, 0)), 0.20f * k.s, 0.17f * k.s, 0, sm.col, 0};
    mesh_loft(rtarget(&k), r, 2, sides(g, 18), &sm, 3, 1);
    rbox(&k, v3m(0, 0.04f, 0), v3m(0.25f, 0.05f, 0.09f), 0.015f, ID, stone);
    rbox(&k, v3m(0, 0.47f, 0.050f), v3m(0.018f, 0.095f, 0.010f), 0.005f, ID, rmat(g, MAT_METAL, RGBA8(236, 200, 110, 255), 0.05f));
    rbox(&k, v3m(0, 0.50f, 0.050f), v3m(0.062f, 0.018f, 0.010f), 0.005f, ID, rmat(g, MAT_METAL, RGBA8(236, 200, 110, 255), 0.05f));
    float y = 0.72f + sinf(p->time * 1.3f) * 0.08f;
    rell(g, v3m(sinf(p->time * 0.8f) * 0.14f, y, 0.10f), v3m(0.032f, 0.042f, 0.032f), ID, rmat(g, MAT_WHITE, RGBA8(200, 236, 255, 255), 1), 8);
    rglow_sprite(g, v3m(sinf(p->time * 0.8f) * 0.14f, y, 0.10f), 0.36f, RGBA8(90, 150, 230, 255));
    out->height = 1.0f * g->s;
}

/* ------------------------------------------------------------------ */
/* Dispatcher                                                          */
/* ------------------------------------------------------------------ */

static void race_look(HumanoidLook *L, int race, uint32_t seed) {
    static const uint32_t skins[] = {RGBA8(240, 200, 170, 255), RGBA8(210, 160, 120, 255), RGBA8(160, 110, 80, 255),
                                     RGBA8(110, 75, 55, 255), RGBA8(250, 215, 190, 255)};
    L->skin = skins[hash_u32(seed) % 5];
    L->hair = seed_col(seed, 9, 0.02f, 0.1f, 0.6f, 0.35f);
    switch (race) {
    case RACE_ELF: case RACE_HALF_ELF: case RACE_ASTRAL_ELF: case RACE_VEDALKEN:
        L->height = 1.08f; L->width = 0.9f; L->ears_pointy = true; break;
    case RACE_DWARF: L->height = 0.78f; L->width = 1.25f; L->beard = true; break;
    case RACE_GNOME: case RACE_HALFLING: case RACE_KENDER: case RACE_AUTOGNOME:
        L->height = 0.68f; L->width = 0.95f; L->ears_pointy = race == RACE_GNOME; break;
    case RACE_GOLIATH: case RACE_FIRBOLG: L->height = 1.25f; L->width = 1.2f;
        L->skin = race == RACE_GOLIATH ? RGBA8(150, 150, 160, 255) : RGBA8(140, 160, 200, 255); break;
    case RACE_ORC: case RACE_HALF_ORC: L->height = 1.08f; L->width = 1.2f; L->skin = RGBA8(126, 164, 100, 255); L->tusks = true; L->ears_pointy = true; break;
    case RACE_TIEFLING: case RACE_HEXBLOOD: L->skin = RGBA8(206, 92, 88, 255); L->horns = true; L->tail = L->spade_tail = true; L->ears_pointy = true; break;
    case RACE_AASIMAR: L->halo = true; L->eye_col = RGBA8(255, 240, 180, 255); L->glow_eyes = true; break;
    case RACE_DRAGONBORN: L->skin = seed_col(seed, 3, 0.0f, 1.0f, 0.6f, 0.6f); L->skin_mat = MAT_SCALES; L->snout = true; L->height = 1.08f; break;
    case RACE_TABAXI: case RACE_LEONIN: L->skin = RGBA8(200, 150, 80, 255); L->skin_mat = MAT_FUR; L->ears_cat = true; L->tail = true; break;
    case RACE_AARAKOCRA: case RACE_KENKU: case RACE_OWLIN: L->skin = RGBA8(120, 90, 70, 255); L->skin_mat = MAT_FUR; L->beak = true; break;
    case RACE_TORTLE: L->skin = RGBA8(120, 160, 90, 255); L->shell = true; L->width = 1.2f; break;
    case RACE_GOBLIN: L->height = 0.66f; L->skin = RGBA8(120, 160, 70, 255); L->ears_pointy = true; break;
    case RACE_HOBGOBLIN: L->skin = RGBA8(200, 110, 60, 255); L->ears_pointy = true; break;
    case RACE_BUGBEAR: L->height = 1.2f; L->skin = RGBA8(150, 100, 60, 255); L->skin_mat = MAT_FUR; break;
    case RACE_KOBOLD: L->height = 0.62f; L->skin = RGBA8(150, 80, 60, 255); L->skin_mat = MAT_SCALES; L->snout = true; L->tail = true; break;
    case RACE_MINOTAUR: L->height = 1.25f; L->width = 1.3f; L->skin = RGBA8(110, 70, 50, 255); L->skin_mat = MAT_FUR; L->big_horns = true; L->snout = true; break;
    case RACE_YUAN_TI: case RACE_TRITON: case RACE_LOCATHAH: case RACE_GRUNG:
        L->skin = seed_col(seed, 4, 0.25f, 0.3f, 0.5f, 0.6f); L->skin_mat = MAT_SCALES; break;
    case RACE_GENASI: L->skin = seed_col(seed, 5, 0.0f, 1.0f, 0.5f, 0.8f); L->glow_eyes = true; break;
    case RACE_FAIRY: L->height = 0.6f; L->fairy_wings = true; L->hover = 0.4f; break;
    case RACE_WARFORGED: L->skin = RGBA8(150, 150, 140, 255); L->skin_mat = MAT_METAL; L->glow_eyes = true; L->eye_col = RGBA8(120, 200, 255, 255); break;
    case RACE_SATYR: L->horns = true; break;
    case RACE_HARENGON: L->ears_rabbit = true; L->skin_mat = MAT_FUR; L->skin = RGBA8(230, 220, 210, 255); break;
    case RACE_LOXODON: L->height = 1.2f; L->width = 1.3f; L->skin = RGBA8(150, 150, 150, 255); L->trunk = true; L->ears_big = true; break;
    case RACE_CENTAUR: L->centaur = true; L->skin2 = seed_col(seed, 7, 0.05f, 0.06f, 0.55f, 0.45f); L->hair = col_scale(L->skin2, 0.6f); break;
    case RACE_DHAMPIR: L->skin = RGBA8(230, 225, 230, 255); L->glow_eyes = true; L->eye_col = RGBA8(255, 60, 60, 255); break;
    case RACE_PLASMOID: L->skin = seed_col(seed, 6, 0.3f, 0.5f, 0.6f, 0.8f); L->skin_mat = MAT_SLIME; L->bald = true; break;
    default: break;
    }
}

void model_build(Mesh *opaque, Mesh *trans, Mesh *add, v3 pos, float yaw, const ModelParams *p,
                 v3 cam_right, v3 cam_up, ModelOut *out) {
    Rig g;
    g.m = opaque;
    g.t = trans;
    g.a = add;
    g.pos = pos;
    g.R = m3roty(yaw);
    g.s = p->scale;
    g.flash = p->hurt;
    g.fade = p->fade;
    g.cr = cam_right;
    g.cu = cam_up;
    g.ghost = false;
    g.q = p->lod > 2 ? 0 : 2 - p->lod;
    out->height = 1.6f;
    out->has_light = false;
    uint32_t sd = p->seed;
    const char *nm = p->name ? p->name : "";

    if (p->is_boss) g.s *= 1.45f;
    else if (p->archetype == 3 /*ARCH_BRUTE*/) g.s *= 1.2f;
    else if (p->archetype == 9 /*ARCH_SWARM*/) g.s *= 0.8f;

    HumanoidLook L;
    memset(&L, 0, sizeof(L));
    L.height = 1.0f; L.width = 1.0f;
    L.skin_mat = MAT_SKIN; L.cloth_mat = MAT_CLOTH;
    L.eye_col = RGBA8(30, 30, 40, 255);

    switch (p->kind) {
    case KIND_PLAYER: {
        race_look(&L, p->race_id, sd);
        L.cloth = class_color(p->class_id);
        L.cloth2 = col_scale(L.cloth, 0.55f);
        L.weapon = p->weapon;
        L.shield = p->shield;
        L.helm = p->helm;
        L.cape = p->cape;
        /*every class has its own silhouette*/
        switch (p->class_id) {
        case CLASS_WIZARD: L.robe = true; L.hat = !L.helm; L.trim = RGBA8(240, 206, 110, 255); break;
        case CLASS_SORCERER: L.robe = true; L.trim = RGBA8(255, 190, 90, 255); break;
        case CLASS_WARLOCK: L.robe = true; L.hood = !L.helm; L.trim = RGBA8(190, 130, 255, 255); break;
        case CLASS_CLERIC: L.robe = true; L.trim = RGBA8(240, 190, 90, 255); L.cloth2 = RGBA8(190, 60, 60, 255); break;
        case CLASS_DRUID: L.robe = true; L.mantle = true; L.trim = RGBA8(150, 110, 74, 255); L.cloth2 = RGBA8(120, 86, 56, 255); break;
        case CLASS_ROGUE: L.hood = !L.helm; L.armor = ARMOR_LEATHER; break;
        case CLASS_RANGER: L.hood = !L.helm; L.armor = ARMOR_LEATHER; L.quiver = true; L.cape = false; break;
        case CLASS_BARD: L.cap = !L.helm; L.armor = ARMOR_LEATHER; L.cloth2 = RGBA8(90, 60, 150, 255); break;
        case CLASS_FIGHTER: case CLASS_PALADIN: L.armor = ARMOR_PLATE; break;
        case CLASS_BARBARIAN: L.armor = ARMOR_BARE; L.mantle = true; L.trim = RGBA8(150, 112, 78, 255); L.cape = false; break;
        case CLASS_MONK: L.cape = false; L.cloth2 = RGBA8(190, 90, 40, 255); break;
        default: break;
        }
        humanoid(&g, p, &L, out);
        break;
    }
    case KIND_MERCHANT:
        L.skin = RGBA8(230, 190, 160, 255);
        L.cloth = seed_col(sd, 1, 0.0f, 1.0f, 0.5f, 0.55f);
        L.cloth2 = RGBA8(80, 60, 40, 255);
        L.hair = RGBA8(90, 70, 50, 255);
        L.apron = true;
        L.cap = (sd & 1);
        L.cloth2 = seed_col(sd, 6, 0.0f, 1.0f, 0.45f, 0.50f);
        L.beard = (sd & 2) != 0;
        L.width = 1.15f;
        humanoid(&g, p, &L, out);
        {
            /*floating coin marker*/
            float y = out->height / g.s + 0.12f + sinf(p->time * 2) * 0.05f;
            Mat gold = rmat(&g, MAT_GOLD, RGBA8(255, 215, 80, 255), 0.6f);
            static const float C[6][2] = {{0.080f, -0.014f}, {0.100f, -0.010f}, {0.100f, 0.010f}, {0.080f, 0.014f}, {0.068f, 0.006f}, {0, 0.006f}};
            for (int s = 0; s < 2; s++) {
                Rig k = rsub(&g, v3m(0, y, 0), m3mul(m3roty(p->time * 1.6f + (s ? MX_PI : 0)), m3rotx(1.5708f)));
                mesh_lathe(rtarget(&k), k.pos, C, 6, 14, k.R, k.s, &gold);
            }
            out->height += 0.3f * g.s;
        }
        break;
    case KIND_UNDEAD:
        L.skeleton = !(strcasestr(nm, "zombie") || strcasestr(nm, "ghoul") || strcasestr(nm, "mummy") || strcasestr(nm, "vampire"));
        L.skin = L.skeleton ? RGBA8(225, 220, 195, 255) : RGBA8(140, 160, 130, 255);
        L.skin_mat = L.skeleton ? MAT_BONE : MAT_SKIN;
        L.cloth = seed_col(sd, 1, 0.0f, 1.0f, 0.3f, 0.3f);
        L.cloth2 = col_scale(L.cloth, 0.7f);
        L.glow_eyes = true;
        L.eye_col = strcasestr(nm, "lich") ? RGBA8(80, 220, 255, 255) : RGBA8(255, 60, 40, 255);
        L.crown = strcasestr(nm, "lich") || strcasestr(nm, "lord") || strcasestr(nm, "king");
        L.robe = strcasestr(nm, "lich") || strcasestr(nm, "priest");
        L.weapon = p->archetype == 1 ? WPN_STAFF : WPN_SWORD;
        L.shield = !L.robe && (sd & 1);
        L.helm = L.skeleton && !L.crown && !L.robe && (sd & 2);
        L.cape = L.crown || strcasestr(nm, "vampire");
        L.bald = true;
        if (strcasestr(nm, "vampire")) { L.bald = false; L.hair = RGBA8(40, 34, 44, 255); L.skin = RGBA8(228, 218, 222, 255); L.cloth = RGBA8(120, 24, 40, 255); L.armor = ARMOR_LEATHER; }
        if (strcasestr(nm, "mummy")) { L.skin_mat = L.cloth_mat = MAT_CLOTH; L.skin = L.cloth = L.cloth2 = RGBA8(214, 198, 160, 255); }
        humanoid(&g, p, &L, out);
        break;
    case KIND_GIANT:
        L.height = 1.0f; L.width = 1.35f;
        g.s *= 1.7f;
        L.skin = strcasestr(nm, "troll") ? RGBA8(90, 130, 90, 255) : seed_col(sd, 2, 0.05f, 0.08f, 0.35f, 0.6f);
        L.cloth = RGBA8(110, 80, 50, 255); L.cloth_mat = MAT_LEATHER;
        L.cloth2 = RGBA8(80, 60, 40, 255);
        L.hair = RGBA8(60, 50, 40, 255);
        L.weapon = WPN_CLUB;
        L.armor = ARMOR_BARE;
        L.tusks = strcasestr(nm, "troll") || strcasestr(nm, "ogre");
        L.ears_pointy = L.tusks;
        L.beard = !L.tusks && (sd & 1);
        humanoid(&g, p, &L, out);
        break;
    case KIND_FIEND:
        L.skin = seed_col(sd, 2, 0.95f, 0.1f, 0.75f, 0.6f);
        L.cloth = RGBA8(40, 20, 25, 255); L.cloth2 = RGBA8(30, 15, 20, 255);
        L.horns = true; L.tail = L.spade_tail = true; L.glow_eyes = true; L.armor = ARMOR_BARE; L.eye_col = RGBA8(255, 200, 40, 255);
        L.wings = (sd & 1) != 0;
        L.weapon = (sd & 2) ? WPN_SPEAR : WPN_AXE;
        L.width = 1.15f;
        humanoid(&g, p, &L, out);
        break;
    case KIND_CELESTIAL:
        L.skin = RGBA8(250, 235, 210, 255);
        L.cloth = RGBA8(245, 240, 225, 255); L.cloth2 = RGBA8(220, 190, 110, 255);
        L.halo = true; L.wings = true; L.robe = true; L.glow_eyes = true; L.eye_col = RGBA8(255, 240, 180, 255);
        L.hover = 0.2f; L.trim = RGBA8(244, 206, 110, 255); L.hair = RGBA8(250, 226, 150, 255); L.weapon = WPN_SWORD; L.height = 1.1f;
        humanoid(&g, p, &L, out);
        out->has_light = true;
        out->light.pos[0] = pos.x; out->light.pos[1] = pos.y + 1.5f; out->light.pos[2] = pos.z; out->light.pos[3] = 4.5f;
        out->light.col[0] = 1.0f; out->light.col[1] = 0.9f; out->light.col[2] = 0.6f; out->light.col[3] = 1.0f;
        break;
    case KIND_FEY:
        L.height = 0.75f;
        L.skin = seed_col(sd, 2, 0.25f, 0.5f, 0.35f, 0.85f);
        L.cloth = seed_col(sd, 3, 0.3f, 0.5f, 0.6f, 0.6f); L.cloth2 = col_scale(L.cloth, 0.7f);
        L.ears_pointy = true; L.fairy_wings = (sd & 1) != 0; L.hover = L.fairy_wings ? 0.4f : 0;
        L.weapon = WPN_DAGGER; L.hair = seed_col(sd, 6, 0.0f, 1.0f, 0.5f, 0.9f);
        humanoid(&g, p, &L, out);
        break;
    case KIND_BEAST: beast_build(&g, p, nm, sd, out); break;
    case KIND_INSECT:
        spider(&g, p, seed_col(sd, 2, 0.0f, 1.0f, 0.45f, 0.42f), nm, out);
        break;
    case KIND_DRAGON:
        dragon(&g, p, seed_col(sd, 2, 0.0f, 1.0f, 0.65f, 0.6f), out);
        break;
    case KIND_SERPENT:
        g.s *= 1.2f;
        serpent(&g, p, seed_col(sd, 2, 0.15f, 0.5f, 0.6f, 0.55f), out);
        break;
    case KIND_OOZE: {
        uint32_t c = seed_col(sd, 2, 0.15f, 0.7f, 0.7f, 0.75f);
        c = (c & 0x00FFFFFFu) | (200u << 24);
        ooze(&g, p, c, out);
        break;
    }
    case KIND_FLYER:
        flyer(&g, p, seed_col(sd, 2, 0.02f, 0.15f, 0.4f, 0.45f), nm, out);
        break;
    case KIND_SPIRIT:
        spirit(&g, p, seed_col(sd, 2, 0.5f, 0.25f, 0.35f, 0.9f), out);
        break;
    case KIND_ELEMENTAL: {
        uint32_t c = seed_col(sd, 2, 0.0f, 1.0f, 0.6f, 1.0f);
        if (strcasestr(nm, "fire") || strcasestr(nm, "flame") || strcasestr(nm, "heat") || strcasestr(nm, "magma")) c = RGBA8(255, 120, 30, 255);
        else if (strcasestr(nm, "ice") || strcasestr(nm, "frost")) c = RGBA8(140, 220, 255, 255);
        else if (strcasestr(nm, "air") || strcasestr(nm, "wind") || strcasestr(nm, "gale") || strcasestr(nm, "storm")) c = RGBA8(220, 235, 255, 255);
        else if (strcasestr(nm, "earth") || strcasestr(nm, "stone")) c = RGBA8(200, 150, 90, 255);
        else if (strcasestr(nm, "water")) c = RGBA8(60, 140, 255, 255);
        elemental(&g, p, c, nm, out);
        break;
    }
    case KIND_CONSTRUCT: /*golems: slabs of stone with a fire inside*/
        L.height = 1.18f; L.width = 1.55f; L.stone = L.bald = true;
        L.skin = seed_col(sd, 2, 0.06f, 0.08f, 0.14f, 0.72f);
        L.cloth = col_scale(L.skin, 0.88f); L.cloth2 = L.cloth;
        L.skin_mat = L.cloth_mat = strcasestr(nm, "iron") || strcasestr(nm, "armor") ? MAT_METAL : strcasestr(nm, "wood") ? MAT_BARK : MAT_ROCK;
        L.glow_eyes = true; L.eye_col = RGBA8(255, 176, 70, 255);
        humanoid(&g, p, &L, out);
        break;
    case KIND_ABERRATION:
        aberration(&g, p, seed_col(sd, 2, 0.7f, 0.3f, 0.4f, 0.55f), out);
        break;
    case KIND_PLANT:
        plant(&g, p, seed_col(sd, 2, 0.2f, 0.15f, 0.6f, 0.55f), nm, out);
        break;
    case KIND_CHEST: chest(&g, p, out); break;
    case KIND_GOLD: gold_pile(&g, p, out); break;
    case KIND_TOMBSTONE: tombstone(&g, p, out); break;
    case KIND_HUMANOID:
    default: {
        bool goblin = strcasestr(nm, "goblin") || strcasestr(nm, "kobold") || strcasestr(nm, "imp");
        bool orc = strcasestr(nm, "orc") || strcasestr(nm, "hobgoblin") || strcasestr(nm, "bugbear");
        L.skin = goblin ? RGBA8(120, 160, 70, 255) : (orc ? RGBA8(100, 140, 80, 255) : seed_col(sd, 2, 0.04f, 0.06f, 0.4f, 0.8f));
        L.height = goblin ? 0.72f : (orc ? 1.1f : 1.0f);
        L.width = orc ? 1.2f : 1.0f;
        L.ears_pointy = goblin || orc || strcasestr(nm, "elf");
        L.cloth = seed_col(sd, 3, 0.0f, 1.0f, 0.5f, 0.45f);
        L.cloth2 = seed_col(sd, 4, 0.0f, 1.0f, 0.3f, 0.3f);
        L.hair = seed_col(sd, 5, 0.0f, 0.12f, 0.6f, 0.3f);
        if (p->archetype == 1) { L.robe = true; L.hood = true; L.weapon = WPN_STAFF; L.glow_eyes = true; L.eye_col = RGBA8(170, 120, 255, 255); }
        else if (p->archetype == 2) { L.hood = true; L.armor = ARMOR_LEATHER; L.weapon = WPN_DAGGER; L.cloth = RGBA8(50, 50, 60, 255); }
        else if (p->archetype == 3) { L.weapon = WPN_CLUB; L.width *= 1.2f; L.armor = ARMOR_BARE; }
        else { L.weapon = (sd & 1) ? WPN_SWORD : WPN_SPEAR; L.shield = (sd & 2) != 0; L.helm = (sd & 4) != 0; L.armor = sd & 8 ? ARMOR_LEATHER : sd & 16 ? ARMOR_PLATE : ARMOR_CLOTH; }
        L.tusks = orc; L.bald = goblin || (sd & 32);
        L.crown = p->is_boss;
        if (p->is_boss) { L.helm = L.hood = false; L.cape = true; }
        humanoid(&g, p, &L, out);
        break;
    }
    }
    if (p->is_boss && !out->has_light) {
        out->has_light = true;
        out->light.pos[0] = pos.x; out->light.pos[1] = pos.y + out->height; out->light.pos[2] = pos.z; out->light.pos[3] = 5.0f;
        out->light.col[0] = 1.0f; out->light.col[1] = 0.3f; out->light.col[2] = 0.2f; out->light.col[3] = 0.9f;
    }
}
