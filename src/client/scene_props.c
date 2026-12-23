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
/*Everything that stands on the ground and is not alive: plants, rocks,
 * crystals, doors, stairs, lamps and the buildings of the village. Each
 * prop is a few smooth solids (mesh.h) varied by a seed.*/

#include "scene_props.h"
#include "textures.h"
#include <stdlib.h>

#define WHITE RGBA8(255, 255, 255, 255)

static Mat mat(int layer, uint32_t col, float uvs, int flags) {
    Mat m = matc(layer, col);
    m.uvs = uvs;
    m.flags = flags;
    return m;
}
/*k-th random number of a seed, 0..1*/
static float rnd(uint32_t seed, uint32_t k) { return hash1f(seed * 31u + k * 7919u + 11u); }
static float rnds(uint32_t seed, uint32_t k) { return rnd(seed, k) * 2.0f - 1.0f; }

/* ------------------------------ plants ------------------------------- */

/*Alpha card with its own normal: leaves and grass take the light of the
 * shape they belong to, not of the flat card.*/
static void card(Mesh *m, v3 base, v3 right, v3 up, v3 n0, v3 n1, uint32_t c0, uint32_t c1, int layer, int flags) {
    SVert *s = mesh_alloc(m, 6);
    if (!s) return;
    v3 p[4] = {v3sub(base, right), v3add(base, right), v3add(v3add(base, right), up), v3add(v3sub(base, right), up)};
    static const float uv[4][2] = {{0.02f, 0.02f}, {0.98f, 0.02f}, {0.98f, 0.98f}, {0.02f, 0.98f}};
    static const int q[6] = {0, 1, 2, 0, 2, 3};
    for (int i = 0; i < 6; i++, s++) {
        int k = q[i];
        v3 n = k < 2 ? n0 : n1;
        uint32_t c = k < 2 ? c0 : c1;
        s->pos[0] = p[k].x; s->pos[1] = p[k].y; s->pos[2] = p[k].z;
        s->nrm[0] = n.x; s->nrm[1] = n.y; s->nrm[2] = n.z;
        s->uv[0] = uv[k][0]; s->uv[1] = uv[k][1];
        s->layer = s->layer2 = (float)layer;
        s->blend = 0;
        s->glow = 0;
        s->flags = (float)flags;
        s->col[0] = (uint8_t)c; s->col[1] = (uint8_t)(c >> 8); s->col[2] = (uint8_t)(c >> 16); s->col[3] = 255;
    }
}

/*A crown of leaves: a dark lumpy core inside sprays of leaves that face
 * outwards.*/
static void crown(Mesh *m, v3 c, v3 r, uint32_t seed, uint32_t col, int cards, float leaf) {
    Mat core = mat(MAT_LEAF, col_scale(col, 0.62f), 0.9f, SV_FOLIAGE | SV_FADE);
    mesh_blob(m, c, v3scale(r, 0.80f), m3roty(rnd(seed, 1) * 6.0f), 0.24f, 2.0f, seed, &core, 9, 6);
    for (int i = 0; i < cards; i++) {
        /*evenly over the sphere (golden angle), few underneath*/
        float y = 1.0f - 1.55f * ((float)i + 0.5f) / (float)cards, a = (float)i * 2.39996f + rnd(seed, 2) * 6.0f;
        float q = sqrtf(fmaxf(0, 1.0f - y * y));
        v3 d = v3m(cosf(a) * q, y, sinf(a) * q);
        v3 p = v3add(c, v3m(d.x * r.x * 0.86f, d.y * r.y * 0.86f, d.z * r.z * 0.86f));
        v3 f = v3norm(v3add(d, v3m(rnds(seed, 10u + (uint32_t)i) * 0.5f, 0.35f + rnds(seed, 90u + (uint32_t)i) * 0.4f,
                                   rnds(seed, 170u + (uint32_t)i) * 0.5f)));
        v3 rt = v3norm(v3cross(v3m(0, 1, 0), f));
        v3 up = v3cross(f, rt);
        float s = leaf * (0.8f + 0.45f * rnd(seed, 250u + (uint32_t)i));
        float shade = 0.72f + 0.36f * (d.y * 0.5f + 0.5f) + 0.10f * rnds(seed, 330u + (uint32_t)i);
        uint32_t cc = col_scale(col, shade);
        v3 n = v3norm(v3add(d, v3m(0, 0.35f, 0)));
        card(m, v3sub(p, v3scale(up, s)), v3scale(rt, s), v3scale(up, 2 * s), n, n, cc, cc, MAT_LEAVES, SV_FOLIAGE | SV_FADE);
    }
}

void prop_tree(Mesh *m, float x, float z, uint32_t seed, bool detail) {
    static const uint32_t G[5] = {RGBA8(150, 205, 95, 255), RGBA8(118, 182, 92, 255), RGBA8(186, 208, 88, 255),
                                  RGBA8(226, 176, 78, 255), RGBA8(236, 160, 176, 255)};
    float pick = rnd(seed, 3);
    uint32_t col = G[pick < 0.40f ? 0 : pick < 0.75f ? 1 : pick < 0.90f ? 2 : pick < 0.96f ? 3 : 4];
    float s = 0.85f + 0.45f * rnd(seed, 4), h = 1.75f * s, lean = rnds(seed, 5) * 0.22f, lean2 = rnds(seed, 6) * 0.22f;
    Mat bark = mat(MAT_BARK, WHITE, 1.0f, SV_FADE);
    v3 p[6];
    float r[6];
    for (int i = 0; i < 6; i++) {
        float t = (float)i / 5.0f;
        p[i] = v3m(x + lean * t * t + rnds(seed, 20u + (uint32_t)i) * 0.03f, h * t - 0.06f, z + lean2 * t * t + rnds(seed, 30u + (uint32_t)i) * 0.03f);
        r[i] = s * (0.105f - 0.055f * t + (i == 0 ? 0.075f : i == 1 ? 0.01f : 0));
    }
    mesh_tube(m, p, r, 6, detail ? 9 : 6, v3m(1, 0, 0), 1, &bark, 0);
    v3 top = p[5];
    int nb = 3 + (int)(rnd(seed, 7) * 3.0f);
    int cards = detail ? 26 : 13;
    crown(m, v3add(top, v3m(0, 0.45f * s, 0)), v3scale(v3m(0.85f, 0.68f, 0.85f), s), seed, col, cards + 6, 0.40f * s);
    for (int i = 0; i < nb; i++) {
        float a = ((float)i + rnd(seed, 40u + (uint32_t)i) * 0.7f) / (float)nb * MX_TAU, d = (0.55f + 0.30f * rnd(seed, 50u + (uint32_t)i)) * s;
        v3 e = v3add(top, v3m(cosf(a) * d, (0.02f + 0.40f * rnd(seed, 60u + (uint32_t)i)) * s, sinf(a) * d));
        v3 bp[3] = {p[3 + (i & 1)], v3add(v3lerp(p[3 + (i & 1)], e, 0.5f), v3m(0, 0.05f, 0)), e};
        float br[3] = {0.05f * s, 0.038f * s, 0.02f * s};
        mesh_tube(m, bp, br, 3, 5, v3m(0, 1, 0), 1, &bark, 0);
        float cs = (0.46f + 0.18f * rnd(seed, 70u + (uint32_t)i)) * s;
        crown(m, e, v3m(cs, cs * 0.82f, cs), seed + 13u * (uint32_t)(i + 1), col_scale(col, 0.90f + 0.18f * rnd(seed, 80u + (uint32_t)i)), cards / 2 + 2, 0.33f * s);
    }
}

void prop_pine(Mesh *m, float x, float z, uint32_t seed, bool detail) {
    float s = 0.85f + 0.55f * rnd(seed, 4);
    uint32_t col = col_mix(RGBA8(82, 132, 88, 255), RGBA8(108, 150, 84, 255), rnd(seed, 3));
    Mat bark = mat(MAT_BARK, RGBA8(225, 205, 190, 255), 1.0f, SV_FADE);
    v3 p[2] = {v3m(x, -0.05f, z), v3m(x, 2.4f * s, z)};
    float r[2] = {0.11f * s, 0.03f * s};
    mesh_tube(m, p, r, 2, 7, v3m(1, 0, 0), 1, &bark, 0);
    int tiers = 5;
    for (int t = 0; t < tiers; t++) {
        float k = (float)t / (float)(tiers - 1), rad = (0.86f - 0.66f * k) * s, y = (0.62f + 1.72f * k) * s, a0 = rnd(seed, 9u + (uint32_t)t) * 6.0f;
        Mat core = mat(MAT_LEAF, col_scale(col, 0.55f + 0.12f * k), 1.0f, SV_FOLIAGE | SV_FADE);
        const float prof[4][2] = {{rad * 0.30f, 0.06f * s}, {rad * 0.78f, -0.10f * s}, {rad * 0.42f, 0.30f * s}, {0.02f, 0.72f * s}};
        mesh_lathe(m, v3m(x, y, z), prof, 4, 9, m3roty(a0), 1, &core);
        int n = (detail ? 11 : 7) - t;
        for (int i = 0; i < n; i++) {
            float a = a0 + (float)i / (float)n * MX_TAU;
            v3 d = v3m(cosf(a), 0, sinf(a)), rt = v3m(-d.z, 0, d.x);
            float w = rad * 0.52f;
            uint32_t c0 = col_scale(col, 0.70f + 0.22f * k), c1 = col_scale(col, 1.0f + 0.15f * k);
            card(m, v3add(v3m(x, y + 0.34f * s, z), v3scale(d, rad * 0.10f)), v3scale(rt, w), v3add(v3scale(d, rad * 1.05f), v3m(0, -0.52f * s, 0)),
                 v3norm(v3add(d, v3m(0, 1.0f, 0))), v3norm(v3add(d, v3m(0, 0.6f, 0))), c0, c1, MAT_LEAVES, SV_FOLIAGE | SV_FADE);
        }
    }
}

void prop_bush(Mesh *m, float x, float z, uint32_t seed, uint32_t col) {
    float s = 0.24f + 0.14f * rnd(seed, 1);
    crown(m, v3m(x, s * 0.62f, z), v3m(s, s * 0.8f, s), seed, col, 12, s * 0.62f);
    if (rnd(seed, 2) > 0.4f)
        crown(m, v3m(x + rnds(seed, 3) * s, s * 0.42f, z + rnds(seed, 4) * s), v3m(s * 0.68f, s * 0.58f, s * 0.68f), seed + 5u, col_scale(col, 1.08f), 8, s * 0.5f);
}

void prop_grass(Mesh *m, float x, float z, uint32_t seed, int cards, float height, uint32_t tint) {
    v3 up = v3m(0, 1, 0);
    for (int i = 0; i < cards; i++) {
        uint32_t k = (uint32_t)i * 9u;
        float a = rnd(seed, k) * MX_PI, w = 0.20f + 0.10f * rnd(seed, k + 1), h = height * (0.65f + 0.6f * rnd(seed, k + 2));
        float ox = x + rnds(seed, k + 3) * 0.46f, oz = z + rnds(seed, k + 4) * 0.46f;
        uint32_t c = col_scale(tint, 0.88f + 0.24f * rnd(seed, k + 5));
        card(m, v3m(ox, -0.015f, oz), v3m(cosf(a) * w, 0, sinf(a) * w), v3m(rnds(seed, k + 6) * 0.05f, h, rnds(seed, k + 7) * 0.05f),
             up, up, col_scale(c, 0.86f), c, MAT_BLADES, SV_FOLIAGE);
    }
}

void prop_flowers(Mesh *m, float x, float z, uint32_t seed) {
    static const uint32_t F[6] = {RGBA8(255, 110, 120, 255), RGBA8(255, 225, 110, 255), RGBA8(190, 140, 255, 255),
                                  RGBA8(255, 255, 255, 255), RGBA8(120, 170, 255, 255), RGBA8(255, 160, 80, 255)};
    uint32_t col = F[hash_u32(seed) % 6u];
    int n = 3 + (int)(rnd(seed, 1) * 4.0f);
    Mat stem = mat(MAT_LEAF, RGBA8(120, 170, 80, 255), 1, SV_FOLIAGE);
    for (int i = 0; i < n; i++) {
        uint32_t k = 10u + (uint32_t)i * 7u;
        float ox = x + rnds(seed, k) * 0.38f, oz = z + rnds(seed, k + 1) * 0.38f, h = 0.13f + 0.12f * rnd(seed, k + 2);
        mesh_quad(m, v3m(ox - 0.008f, 0, oz), v3m(ox + 0.008f, 0, oz), v3m(ox + 0.005f, h, oz), v3m(ox - 0.005f, h, oz), v3m(0, 1, 0), &stem, 0, 0, 0.1f, 1);
        v3 f = v3norm(v3m(rnds(seed, k + 3) * 0.5f, 1.0f, rnds(seed, k + 4) * 0.5f + 0.35f));
        v3 rt = v3norm(v3cross(v3m(0.1f, 0, 1), f)), up = v3cross(f, rt);
        float s = 0.05f + 0.02f * rnd(seed, k + 5);
        card(m, v3sub(v3m(ox, h, oz), v3scale(up, s)), v3scale(rt, s), v3scale(up, 2 * s), v3m(0, 1, 0), v3m(0, 1, 0), col, col, MAT_FLOWER, SV_FOLIAGE);
    }
}

void prop_mushrooms(Mesh *m, float x, float z, uint32_t seed) {
    static const float CAP[7][2] = {{0.10f, 0.0f}, {0.62f, -0.10f}, {1.0f, 0.0f}, {0.94f, 0.22f}, {0.70f, 0.46f}, {0.36f, 0.60f}, {0.0f, 0.64f}};
    int n = 3 + (int)(rnd(seed, 1) * 3.0f);
    for (int i = 0; i < n; i++) {
        uint32_t k = 10u + (uint32_t)i * 9u;
        float a = ((float)i + rnd(seed, k)) / (float)n * MX_TAU, d = i ? 0.18f + 0.16f * rnd(seed, k + 1) : 0.03f;
        float s = i ? 0.5f + 0.5f * rnd(seed, k + 2) : 1.2f + 0.4f * rnd(seed, k + 2);
        v3 b = v3m(x + cosf(a) * d, -0.03f, z + sinf(a) * d), t = v3add(b, v3m(cosf(a) * 0.07f * s, 0.34f * s, sinf(a) * 0.07f * s));
        v3 p[4] = {b, v3add(b, v3m(0, 0.12f * s, 0)), v3lerp(v3add(b, v3m(0, 0.22f * s, 0)), t, 0.5f), t};
        float r[4] = {0.055f * s, 0.038f * s, 0.032f * s, 0.036f * s};
        uint32_t cc = rnd(seed, k + 3) > 0.45f ? RGBA8(70, 235, 190, 255) : RGBA8(100, 185, 255, 255);
        Mat stalk = matg(MAT_SKIN, col_mix(RGBA8(225, 220, 200, 255), cc, 0.25f), 0.10f);
        mesh_tube(m, p, r, 4, 7, v3m(1, 0, 0), 1, &stalk, 0);
        Mat cap = matg(MAT_MUSHROOM, cc, 0.42f);
        cap.uvs = 1.6f / s;
        m3 rot = m3mul(m3rotz(-cosf(a) * 0.25f), m3rotx(sinf(a) * 0.25f));
        mesh_lathe(m, t, CAP, 7, 12, rot, 0.17f * s, &cap);
    }
}

/* ------------------------------- stone ------------------------------- */

void prop_rocks(Mesh *m, float x, float z, uint32_t seed, float size, int n, int layer, uint32_t col, bool moss) {
    for (int i = 0; i < n; i++) {
        uint32_t k = (uint32_t)i * 11u;
        float s = size * (i ? 0.30f + 0.40f * rnd(seed, k) : 1.0f), a = rnd(seed, k + 1) * MX_TAU, d = i ? size * (0.8f + 0.7f * rnd(seed, k + 2)) : 0;
        Mat mt = mat(moss && rnd(seed, k + 6) > 0.6f ? MAT_MOSS : layer, col_scale(col, 0.85f + 0.3f * rnd(seed, k + 3)), 0.8f / (0.5f + s), 0);
        mesh_blob(m, v3m(x + cosf(a) * d, s * 0.28f, z + sinf(a) * d), v3m(s, s * (0.55f + 0.3f * rnd(seed, k + 4)), s * (0.7f + 0.3f * rnd(seed, k + 5))),
                  m3roty(a * 3.0f), 0.30f, 1.7f, seed + k, &mt, s > 0.2f ? 9 : 7, s > 0.2f ? 6 : 4);
    }
}

void prop_column(Mesh *m, float x, float z, float h, int layer, uint32_t col, int flags) {
    const float P[12][2] = {{0.40f, -0.02f}, {0.40f, 0.10f}, {0.34f, 0.14f}, {0.34f, 0.22f}, {0.27f, 0.27f}, {0.255f, h * 0.5f},
                            {0.235f, h - 0.30f}, {0.27f, h - 0.27f}, {0.27f, h - 0.23f}, {0.36f, h - 0.13f}, {0.37f, h - 0.01f}, {0.0f, h}};
    Mat mt = mat(layer, col, 0.7f, flags);
    mesh_lathe(m, v3m(x, 0, z), P, 12, 16, m3identity(), 1, &mt);
}

/*One long six-sided gem, wider at the shoulder.*/
static void gem(Mesh *m, v3 b, float r, float h, m3 rot, const Mat *mt) {
    v3 mid = v3add(b, m3apply(rot, v3m(0, h * 0.70f, 0)));
    mesh_prism(m, b, r * 0.72f, r, h * 0.70f, 6, rot, mt, false);
    mesh_prism(m, mid, r, 0.0f, h * 0.30f, 6, rot, mt, false);
}

void prop_crystal(Mesh *m, float x, float z, uint32_t seed, uint32_t col, float size) {
    Mat mt = matg(MAT_CRYSTAL, col, 0.30f), hot = matg(MAT_CRYSTAL, col_mix(col, WHITE, 0.35f), 0.55f);
    mt.uvs = hot.uvs = 1.3f;
    gem(m, v3m(x, -0.06f, z), 0.15f * size, 1.05f * size, m3mul(m3roty(rnd(seed, 1) * 6.0f), m3rotx(rnds(seed, 2) * 0.12f)), &hot);
    int n = 4 + (int)(rnd(seed, 3) * 3.0f);
    for (int i = 0; i < n; i++) {
        uint32_t k = 10u + (uint32_t)i * 5u;
        float a = ((float)i + 0.6f * rnd(seed, k)) / (float)n * MX_TAU, s = (0.42f + 0.38f * rnd(seed, k + 1)) * size;
        m3 r = m3mul(m3roty(-a), m3rotz(-(0.28f + 0.42f * rnd(seed, k + 2))));
        gem(m, v3m(x + cosf(a) * 0.12f * size, -0.05f, z + sinf(a) * 0.12f * size), 0.105f * s + 0.03f, 0.85f * s, r, i & 1 ? &mt : &hot);
    }
    Mat rock = mat(MAT_ROCK, RGBA8(190, 180, 180, 255), 1.0f, 0);
    mesh_blob(m, v3m(x, 0.0f, z), v3m(0.36f, 0.12f, 0.36f), m3identity(), 0.35f, 2.2f, seed, &rock, 9, 4);
}

/* --------------------------- man-made things ------------------------- */

/*A lantern hanging in the air at p.*/
static void lantern(Mesh *m, v3 p, float s, int flags) {
    Mat iron = mat(MAT_IRON, RGBA8(92, 86, 84, 255), 1.5f, flags), glass = matg(MAT_WHITE, RGBA8(255, 206, 120, 255), 0.85f);
    glass.flags = flags;
    static const float G[5][2] = {{0.03f, -0.11f}, {0.075f, -0.09f}, {0.09f, 0.0f}, {0.07f, 0.09f}, {0.03f, 0.11f}};
    static const float T[5][2] = {{0.12f, 0.08f}, {0.115f, 0.10f}, {0.05f, 0.16f}, {0.02f, 0.18f}, {0.0f, 0.22f}};
    static const float B[4][2] = {{0.0f, -0.15f}, {0.06f, -0.14f}, {0.095f, -0.11f}, {0.02f, -0.09f}};
    mesh_lathe(m, p, G, 5, 8, m3identity(), s, &glass);
    mesh_lathe(m, p, T, 5, 8, m3identity(), s, &iron);
    mesh_lathe(m, p, B, 4, 8, m3identity(), s, &iron);
    for (int i = 0; i < 4; i++) {
        float a = MX_PI * 0.25f + (float)i * MX_PI * 0.5f;
        mesh_prism(m, v3add(p, v3m(cosf(a) * 0.092f * s, -0.12f * s, sinf(a) * 0.092f * s)), 0.010f * s, 0.010f * s, 0.22f * s, 4, m3identity(), &iron, false);
    }
}

v3 prop_lamp(Mesh *m, float x, float z, float yaw) {
    static const float P[8][2] = {{0.15f, -0.02f}, {0.15f, 0.06f}, {0.09f, 0.12f}, {0.055f, 0.20f}, {0.045f, 0.9f}, {0.062f, 0.95f}, {0.040f, 1.0f}, {0.032f, 1.95f}};
    Mat iron = mat(MAT_IRON, RGBA8(84, 80, 82, 255), 1.0f, 0);
    mesh_lathe(m, v3m(x, 0, z), P, 8, 10, m3identity(), 1, &iron);
    v3 d = v3m(cosf(yaw), 0, sinf(yaw));
    v3 p[6];
    float r[6];
    for (int i = 0; i < 6; i++) { /*crook of the post*/
        float a = (float)i / 5.0f * 2.6f;
        p[i] = v3add(v3m(x, 1.92f + sinf(a) * 0.17f, z), v3scale(d, 0.17f * (1.0f - cosf(a))));
        r[i] = 0.030f - 0.003f * (float)i;
    }
    mesh_tube(m, p, r, 6, 7, v3m(-d.z, 0, d.x), 1, &iron, 0);
    v3 l = v3add(p[5], v3m(0, -0.24f, 0));
    lantern(m, l, 1.25f, 0);
    return l;
}

v3 prop_torch(Mesh *m, v3 wall, float nx, float nz) {
    Mat iron = mat(MAT_IRON, RGBA8(110, 100, 95, 255), 1.0f, SV_CUT), wood = mat(MAT_TIMBER, RGBA8(235, 205, 175, 255), 1.5f, SV_CUT);
    v3 n = v3m(nx, 0, nz), s = v3m(-nz, 0, nx);
    float yaw = atan2f(nx, nz);
    mesh_rbox(m, v3add(wall, v3add(v3scale(n, 0.02f), v3m(0, 0.98f, 0))), v3m(0.055f, 0.13f, 0.025f), 0.015f, m3roty(yaw), &iron);
    v3 a = v3add(wall, v3add(v3scale(n, 0.05f), v3m(0, 0.92f, 0))), b = v3add(wall, v3add(v3scale(n, 0.20f), v3m(0, 1.24f, 0)));
    v3 p[3] = {a, v3lerp(a, b, 0.5f), b};
    float r[3] = {0.022f, 0.030f, 0.042f};
    mesh_tube(m, p, r, 3, 7, s, 1, &wood, 3);
    v3 q[3] = {v3lerp(a, b, 0.78f), v3lerp(a, b, 0.9f), v3lerp(a, b, 1.04f)};
    float r2[3] = {0.040f, 0.058f, 0.066f};
    mesh_tube(m, q, r2, 3, 8, s, 1, &iron, 0);
    return v3add(b, v3m(0, 0.05f, 0));
}

void prop_banner(Mesh *m, v3 wall, float nx, float nz, uint32_t col, float w, float h, float top, int flags) {
    Mat cloth = mat(MAT_CLOTH, col, 1.0f, flags), rod = mat(MAT_TIMBER, RGBA8(215, 185, 155, 255), 1, flags), gold = mat(MAT_GOLD, RGBA8(230, 200, 140, 255), 2, flags);
    v3 n = v3m(nx, 0, nz), s = v3m(-nz, 0, nx), o = v3add(wall, v3scale(n, 0.05f));
    v3 rp[2] = {v3add(o, v3add(v3scale(s, -w - 0.05f), v3m(0, top, 0))), v3add(o, v3add(v3scale(s, w + 0.05f), v3m(0, top, 0)))};
    float rr[2] = {0.022f, 0.022f};
    mesh_tube(m, rp, rr, 2, 6, v3m(0, 1, 0), 1, &rod, 3);
    enum { C = 6, R = 5 };
    v3 P[R + 1][C + 1];
    for (int j = 0; j <= R; j++)
        for (int i = 0; i <= C; i++) {
            float u = (float)i / C * 2 - 1, v = (float)j / R;
            float len = h * (j == R ? 1.0f - 0.18f * fabsf(u) : 1.0f); /*pointed end*/
            float bulge = sinf(u * 5.0f + wall.x + wall.z) * 0.018f * (0.3f + v) + 0.02f * v;
            P[j][i] = v3add(o, v3add(v3scale(s, u * w), v3add(v3m(0, top - v * len, 0), v3scale(n, bulge))));
        }
    for (int j = 0; j < R; j++)
        for (int i = 0; i < C; i++) {
            float du = cosf(((float)i + 0.5f) / C * 10.0f - 5.0f + wall.x + wall.z) * 0.09f * 5.0f * 0.4f;
            v3 nn = v3norm(v3sub(n, v3scale(s, du)));
            const Mat *mt = (j == 0 || i == 0 || i == C - 1) ? &gold : &cloth;
            mesh_quad(m, P[j + 1][i], P[j + 1][i + 1], P[j][i + 1], P[j][i], nn, mt, (float)i / C * 0.5f, (float)(j + 1) / R, (float)(i + 1) / C * 0.5f, (float)j / R);
        }
    Mat em = mat(MAT_GOLD, WHITE, 3, flags);
    mesh_ellipsoid(m, v3add(o, v3add(v3m(0, top - h * 0.45f, 0), v3scale(n, 0.035f))), v3m(w * 0.42f, w * 0.42f, 0.018f), m3roty(atan2f(nx, nz)), &em, 10, 6);
}

void prop_barrel(Mesh *m, float x, float z, uint32_t seed) {
    static const float P[8][2] = {{0.0f, 0.0f}, {0.17f, 0.0f}, {0.205f, 0.12f}, {0.22f, 0.25f}, {0.205f, 0.38f}, {0.17f, 0.50f}, {0.155f, 0.50f}, {0.150f, 0.46f}};
    float s = 0.95f + 0.2f * rnd(seed, 1);
    Mat w = mat(MAT_PLANK, col_scale(WHITE, 0.85f + 0.15f * rnd(seed, 2)), 1.0f, 0), iron = mat(MAT_IRON, RGBA8(120, 112, 108, 255), 1, 0);
    m3 r = m3roty(rnd(seed, 3) * 6);
    LoftRing lr[8];
    for (int i = 0; i < 8; i++) lr[i] = (LoftRing){v3m(x, P[i][1] * s, z), m3apply(r, v3m(1, 0, 0)), m3apply(r, v3m(0, 0, -1)), P[i][0] * s + 1e-4f, P[i][0] * s + 1e-4f, 0, w.col, 0};
    mesh_loft(m, lr, 8, 14, &w, 2, 2);
    static const float H[2] = {0.13f, 0.37f};
    for (int k = 0; k < 2; k++) {
        const float Q[4][2] = {{0.20f, H[k] - 0.022f}, {0.218f, H[k] - 0.018f}, {0.218f, H[k] + 0.018f}, {0.20f, H[k] + 0.022f}};
        mesh_lathe(m, v3m(x, 0, z), Q, 4, 14, r, s, &iron);
    }
}

void prop_crate(Mesh *m, float x, float y, float z, uint32_t seed) {
    float s = 0.17f + 0.05f * rnd(seed, 1);
    m3 r = m3roty(rnds(seed, 2) * 0.5f);
    Mat w = mat(MAT_PLANK, RGBA8(235, 215, 190, 255), 1.6f, 0), f = mat(MAT_TIMBER, RGBA8(255, 225, 190, 255), 1.4f, 0);
    v3 c = v3m(x, y + s, z);
    mesh_rbox(m, c, v3m(s * 0.93f, s * 0.93f, s * 0.93f), 0.012f, r, &w);
    for (int i = 0; i < 4; i++) {
        float sx = (i & 1) ? 1.0f : -1.0f, sz = (i & 2) ? 1.0f : -1.0f;
        mesh_rbox(m, v3add(c, m3apply(r, v3m(sx * s * 0.9f, 0, sz * s * 0.9f))), v3m(s * 0.13f, s, s * 0.13f), 0.01f, r, &f);
        mesh_rbox(m, v3add(c, m3apply(r, v3m(0, sx * s * 0.9f, sz * s * 0.9f))), v3m(s * 0.96f, s * 0.12f, s * 0.12f), 0.01f, r, &f);
        mesh_rbox(m, v3add(c, m3apply(r, v3m(sx * s * 0.9f, sz * s * 0.9f, 0))), v3m(s * 0.12f, s * 0.12f, s * 0.96f), 0.01f, r, &f);
    }
}

void prop_bench(Mesh *m, float x, float z, float yaw) {
    m3 r = m3roty(yaw);
    Mat w = mat(MAT_TIMBER, RGBA8(255, 225, 185, 255), 1.0f, 0), st = mat(MAT_STAIRS, WHITE, 1.0f, 0);
    v3 c = v3m(x, 0, z);
    for (int i = -1; i <= 1; i++) mesh_rbox(m, v3add(c, m3apply(r, v3m(0, 0.27f, 0.10f * (float)i))), v3m(0.46f, 0.025f, 0.043f), 0.012f, r, &w);
    for (int i = -1; i <= 1; i += 2) mesh_rbox(m, v3add(c, m3apply(r, v3m(0.33f * (float)i, 0.12f, 0))), v3m(0.05f, 0.13f, 0.13f), 0.02f, r, &st);
}

void prop_bones(Mesh *m, float x, float z, uint32_t seed) {
    Mat b = mat(MAT_BONE, RGBA8(235, 228, 208, 255), 1.5f, 0), dark = mat(MAT_WHITE, RGBA8(24, 20, 18, 255), 1, 0);
    float a = rnd(seed, 1) * MX_TAU;
    m3 r = m3mul(m3roty(a), m3rotx(-0.25f));
    v3 c = v3m(x, 0.075f, z);
    mesh_ellipsoid(m, c, v3m(0.075f, 0.075f, 0.09f), r, &b, 9, 7);
    mesh_ellipsoid(m, v3add(c, m3apply(r, v3m(0, -0.05f, 0.055f))), v3m(0.045f, 0.035f, 0.04f), r, &b, 7, 5);
    for (int i = -1; i <= 1; i += 2) mesh_ellipsoid(m, v3add(c, m3apply(r, v3m(0.030f * (float)i, 0.0f, 0.078f))), v3m(0.020f, 0.022f, 0.012f), r, &dark, 6, 4);
    for (int i = 0; i < 3; i++) {
        float q = rnd(seed, 5u + (uint32_t)i) * MX_TAU, ox = x + rnds(seed, 9u + (uint32_t)i) * 0.3f, oz = z + rnds(seed, 14u + (uint32_t)i) * 0.3f;
        v3 d = v3m(cosf(q) * 0.13f, 0, sinf(q) * 0.13f), o = v3m(ox, 0.02f, oz);
        v3 p[5] = {v3sub(o, d), v3sub(o, v3scale(d, 0.75f)), o, v3add(o, v3scale(d, 0.75f)), v3add(o, d)};
        float rr[5] = {0.022f, 0.016f, 0.011f, 0.016f, 0.022f};
        mesh_tube(m, p, rr, 5, 6, v3m(0, 1, 0), 1, &b, 3);
    }
}

/*Door in an arch. ns: one walks through it along z.*/
void prop_door(Mesh *m, float x, float z, bool ns, bool closed, bool arch) {
    m3 r = m3roty(ns ? 0.0f : MX_PI * 0.5f);
    v3 c = v3m(x, 0, z);
#define AT(px, py, pz) v3add(c, m3apply(r, v3m(px, py, pz)))
    Mat st = mat(MAT_STAIRS, RGBA8(225, 214, 200, 255), 0.9f, SV_CUT), wood = mat(MAT_DOOR, WHITE, 1, SV_CUT), iron = mat(MAT_IRON, RGBA8(120, 112, 108, 255), 1, SV_CUT);
    const float W = 0.46f, H = 1.18f;
    if (arch) {
        /*jambs of three blocks each, then the voussoirs of the arch*/
        for (int s = -1; s <= 1; s += 2)
            for (int i = 0; i < 3; i++)
                mesh_rbox(m, AT((float)s * (W + 0.14f + (i & 1 ? 0.02f : 0)), 0.17f + 0.33f * (float)i, 0), v3m(0.17f, 0.168f, 0.26f - (i & 1 ? 0.02f : 0)), 0.03f, r, &st);
        for (int i = 0; i < 7; i++) {
            float a = ((float)i + 0.5f) / 7.0f * MX_PI, k = i == 3 ? 1.12f : 1.0f;
            mesh_rbox(m, AT(-cosf(a) * (W + 0.13f), 0.98f + sinf(a) * 0.46f, 0), v3m(0.15f, 0.145f, 0.25f * k), 0.03f, m3mul(r, m3rotz(MX_PI * 0.5f - a)), &st);
        }
    }
    /*two leaves with an arched top, open against the jambs or shut*/
    for (int s = -1; s <= 1; s += 2) {
        float ang = closed ? 0.0f : (float)s * 1.32f;
        m3 lr = m3mul(r, m3roty(ang));
        v3 hinge = AT((float)s * W, 0, 0.04f);
        enum { K = 5 };
        for (int k = 0; k < K; k++) {
            float u0 = (float)k / K, u1 = (float)(k + 1) / K, um = (u0 + u1) * 0.5f;
            float top = H - 0.17f + 0.28f * sqrtf(fmaxf(0, 1.0f - (1.0f - um) * (1.0f - um) * 0.92f));
            v3 cc = v3add(hinge, m3apply(lr, v3m(-(float)s * W * um, top * 0.5f + 0.01f, 0)));
            v3 h = v3m(W * 0.1f, top * 0.5f, 0.028f);
            /*front and back with the picture of the door running across the leaf*/
            for (int f = -1; f <= 1; f += 2) {
                v3 n = m3apply(lr, v3m(0, 0, (float)f));
                float ax = (float)f * h.x;
                v3 p0 = v3add(cc, m3apply(lr, v3m(-ax, -h.y, (float)f * h.z))), p1 = v3add(cc, m3apply(lr, v3m(ax, -h.y, (float)f * h.z)));
                v3 p2 = v3add(cc, m3apply(lr, v3m(ax, h.y, (float)f * h.z))), p3 = v3add(cc, m3apply(lr, v3m(-ax, h.y, (float)f * h.z)));
                float ua = (s * f > 0) ? u1 : u0, ub = (s * f > 0) ? u0 : u1;
                mesh_quad(m, p0, p1, p2, p3, n, &wood, ua * 0.75f, 0, ub * 0.75f, top / H);
            }
            mesh_box(m, cc, v3m(h.x * 0.99f, h.y * 0.995f, h.z * 0.9f), lr, &wood);
        }
        v3 knob = v3add(hinge, m3apply(lr, v3m(-(float)s * W * 0.86f, 0.55f, 0)));
        mesh_ellipsoid(m, knob, v3m(0.028f, 0.028f, 0.06f), lr, &iron, 7, 5);
    }
#undef AT
}

/*Staircase. dir: the side it is entered from (0 -z, 1 +x, 2 +z, 3 -x).
 * Down: steps into a dark shaft with a stone rim. Up: steps to an arch
 * full of light.*/
void prop_stairs(Mesh *m, float x, float z, int dir, bool down) {
    m3 r = m3roty(-(float)dir * MX_PI * 0.5f);
    v3 c = v3m(x, 0, z);
#define AT(px, py, pz) v3add(c, m3apply(r, v3m(px, py, pz)))
    Mat st = mat(MAT_STAIRS, WHITE, 0.9f, 0);
    if (down) {
        Mat pit = mat(MAT_BRICK, RGBA8(120, 108, 100, 255), 1.0f, 0);
        static const float S[4][4] = {{-0.5f, -0.5f, 0.5f, -0.5f}, {0.5f, -0.5f, 0.5f, 0.5f}, {0.5f, 0.5f, -0.5f, 0.5f}, {-0.5f, 0.5f, -0.5f, -0.5f}};
        static const float N[4][2] = {{0, 1}, {-1, 0}, {0, -1}, {1, 0}};
        const uint32_t lit = RGBA8(170, 150, 130, 255), dark = RGBA8(10, 9, 12, 255);
        for (int d = 0; d < 4; d++) {
            v3 a = AT(S[d][0], 0, S[d][1]), b = AT(S[d][2], 0, S[d][3]), n = m3apply(r, v3m(N[d][0], 0, N[d][1]));
            v3 lo = v3m(0, -1.5f, 0);
            uint32_t cols[4] = {dark, dark, lit, lit};
            mesh_quad_c(m, v3add(a, lo), v3add(b, lo), b, a, n, &pit, 0, 0, 1, 1.5f, cols, NULL);
        }
        for (int i = 0; i < 5; i++) {
            Mat s = st;
            s.col = col_scale(WHITE, 0.95f - 0.17f * (float)i);
            mesh_rbox(m, AT(0, -0.10f - 0.26f * (float)i, -0.41f + 0.2f * (float)i), v3m(0.48f, 0.11f, 0.12f), 0.03f, r, &s);
        }
        /*rim on three sides, two posts with a flame at the entrance*/
        mesh_rbox(m, AT(0, 0.07f, 0.56f), v3m(0.66f, 0.10f, 0.09f), 0.03f, r, &st);
        for (int s = -1; s <= 1; s += 2) {
            mesh_rbox(m, AT((float)s * 0.57f, 0.07f, 0.06f), v3m(0.09f, 0.10f, 0.50f), 0.03f, r, &st);
            static const float P[8][2] = {{0.12f, 0.0f}, {0.12f, 0.10f}, {0.08f, 0.14f}, {0.07f, 0.52f}, {0.12f, 0.58f}, {0.14f, 0.68f}, {0.11f, 0.69f}, {0.06f, 0.62f}};
            mesh_lathe(m, AT((float)s * 0.60f, 0, -0.52f), P, 8, 10, r, 1, &st);
        }
    } else {
        Mat ar = mat(MAT_STAIRS, WHITE, 0.9f, SV_CUT); /*sinks when the hero is behind it*/
        for (int i = 0; i < 5; i++) {
            float h = 0.13f * (float)(i + 1);
            mesh_rbox(m, AT(0, h * 0.5f, -0.40f + 0.19f * (float)i), v3m(0.46f - 0.012f * (float)i, h * 0.5f, 0.12f), 0.025f, r, &st);
        }
        for (int s = -1; s <= 1; s += 2)
            for (int i = 0; i < 3; i++) mesh_rbox(m, AT((float)s * 0.49f, 0.24f + 0.42f * (float)i, 0.42f), v3m(0.10f, 0.215f, 0.13f), 0.03f, r, &ar);
        for (int i = 0; i < 7; i++) {
            float a = ((float)i + 0.5f) / 7.0f * MX_PI;
            mesh_rbox(m, AT(-cosf(a) * 0.49f, 1.30f + sinf(a) * 0.40f, 0.42f), v3m(0.10f, 0.125f, i == 3 ? 0.16f : 0.13f), 0.025f, m3mul(r, m3rotz(MX_PI * 0.5f - a)), &ar);
        }
        Mat glow = matg(MAT_WHITE, RGBA8(90, 190, 235, 255), 0.55f);
        glow.flags |= SV_CUT;
        for (int i = 0; i < 6; i++) { /*the light in the doorway, arched*/
            float x0 = -0.42f + 0.14f * (float)i, x1 = x0 + 0.14f;
            float t0 = 1.26f + 0.34f * sqrtf(fmaxf(0, 1 - x0 * x0 / 0.18f)), t1 = 1.26f + 0.34f * sqrtf(fmaxf(0, 1 - x1 * x1 / 0.18f));
            mesh_quad(m, AT(x1, 0.5f, 0.44f), AT(x0, 0.5f, 0.44f), AT(x0, t0, 0.44f), AT(x1, t1, 0.44f), m3apply(r, v3m(0, 0, -1)), &glow, 0, 0, 1, 1);
        }
    }
#undef AT
}

/* ---------------------------- buildings ------------------------------ */

/*Frame of a building: side d (0 -z, 1 +x, 2 +z, 3 -x) seen from outside,
 * s along the wall, o outwards from the centre.*/
static v3 side_pt(v3 c, int d, float s, float y, float o) {
    static const float N[4][2] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}};
    return v3m(c.x + N[d][0] * o - N[d][1] * s, y, c.z + N[d][1] * o + N[d][0] * s);
}
static v3 side_n(int d) {
    static const float N[4][2] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}};
    return v3m(N[d][0], 0, N[d][1]);
}
/*Yaw that turns local +z to face outwards on side d.*/
static float side_yaw(int d) { v3 n = side_n(d); return atan2f(n.x, n.z); }

static int door_side(const CityBuilding *b) {
    if (b->door_y == b->y) return 0;
    if (b->door_x == b->x + b->size - 1) return 1;
    if (b->door_y == b->y + b->size - 1) return 2;
    return 3;
}

#define EAVE 2.05f

static void window(Mesh *m, v3 c, int d, float s, float out) {
    m3 r = m3roty(side_yaw(d));
    Mat w = mat(MAT_TIMBER, RGBA8(255, 225, 190, 255), 1.2f, SV_FADE), g = matg(MAT_WHITE, RGBA8(255, 190, 96, 255), 0.42f);
    g.flags = SV_FADE;
    v3 p = side_pt(c, d, s, 1.28f, out);
    mesh_box(m, p, v3m(0.26f, 0.29f, 0.03f), r, &g);
#define AT(x, y, z) v3add(p, m3apply(r, v3m(x, y, z)))
    for (int k = -1; k <= 1; k += 2) {
        mesh_rbox(m, AT(0.29f * (float)k, 0, 0.02f), v3m(0.04f, 0.33f, 0.05f), 0.012f, r, &w);
        mesh_rbox(m, AT(0, 0.32f * (float)k, 0.02f), v3m(0.34f, 0.04f, 0.055f), 0.012f, r, &w);
        /*shutters*/
        Mat sh = mat(MAT_PLANK, RGBA8(150, 190, 175, 255), 1.6f, SV_FADE);
        mesh_rbox(m, AT(0.46f * (float)k, 0, 0.03f), v3m(0.12f, 0.29f, 0.018f), 0.01f, r, &sh);
    }
    mesh_box(m, AT(0, 0, 0.035f), v3m(0.014f, 0.29f, 0.012f), r, &w);
    mesh_box(m, AT(0, 0.02f, 0.035f), v3m(0.26f, 0.014f, 0.012f), r, &w);
    /*flower box*/
    mesh_rbox(m, AT(0, -0.42f, 0.10f), v3m(0.30f, 0.055f, 0.07f), 0.015f, r, &w);
#undef AT
}

/*Outer look of a shop: stone footing, plaster between timbers, windows, a
 * sign over the door.*/
static void house(Mesh *m, const CityBuilding *b, uint32_t seed, bool door_closed) {
    const float half = (float)b->size * 0.5f - 0.18f, in = half - 0.42f, q = 0.50f; /*q: half the doorway*/
    v3 c = v3m((float)b->x + (float)(b->size - 1) * 0.5f, 0, (float)b->y + (float)(b->size - 1) * 0.5f);
    int ds = door_side(b);
    static const uint32_t PL[4] = {RGBA8(255, 246, 230, 255), RGBA8(250, 226, 196, 255), RGBA8(226, 236, 236, 255), RGBA8(255, 232, 214, 255)};
    Mat plaster = mat(MAT_PLASTER, PL[seed & 3u], 0.5f, SV_FADE), stone = mat(MAT_BRICK, RGBA8(235, 225, 212, 255), 0.8f, 0);
    Mat timber = mat(MAT_TIMBER, RGBA8(230, 195, 165, 255), 0.8f, SV_FADE), post = timber;
    for (int d = 0; d < 4; d++) {
        m3 r = m3roty(side_yaw(d));
        v3 n = side_n(d);
        bool door = d == ds;
        for (int k = 0; k < (door ? 2 : 1); k++) {
            float s0 = door && k ? q : -half, s1 = door && !k ? -q : half, mid = (s0 + s1) * 0.5f, hw = (s1 - s0) * 0.5f;
            mesh_rbox(m, side_pt(c, d, mid, 0.24f, (half + in) * 0.5f), v3m(hw + 0.03f, 0.26f, (half - in) * 0.5f + 0.05f), 0.03f, r, &stone);
            mesh_quad(m, side_pt(c, d, s1, 0.5f, half), side_pt(c, d, s0, 0.5f, half), side_pt(c, d, s0, EAVE, half), side_pt(c, d, s1, EAVE, half), n, &plaster,
                      s1 * 0.5f, 0.25f, s0 * 0.5f, 1.02f);
            mesh_quad(m, side_pt(c, d, s0, 0.5f, in), side_pt(c, d, s1, 0.5f, in), side_pt(c, d, s1, EAVE, in), side_pt(c, d, s0, EAVE, in), v3scale(n, -1), &plaster,
                      s0 * 0.5f, 0.25f, s1 * 0.5f, 1.02f);
            /*rails*/
            mesh_rbox(m, side_pt(c, d, mid, 0.56f, half - 0.02f), v3m(hw, 0.055f, 0.07f), 0.015f, r, &timber);
            mesh_rbox(m, side_pt(c, d, mid, EAVE - 0.05f, half - 0.02f), v3m(hw, 0.075f, 0.08f), 0.015f, r, &timber);
            /*braces beside the corner posts*/
            float corner = door && k ? s1 : s0, dir = corner < 0 ? 1.0f : -1.0f;
            for (int e = 0; e < (door ? 1 : 2); e++) {
                float cs = e ? s1 : corner, di = e ? -1.0f : dir;
                v3 p0 = side_pt(c, d, cs + di * 0.15f, 0.62f, half), p1 = side_pt(c, d, cs + di * 0.80f, EAVE - 0.10f, half);
                v3 mid2 = v3lerp(p0, p1, 0.5f);
                float L = v3len(v3sub(p1, p0)) * 0.5f, ang = atan2f(EAVE - 0.72f, 0.65f);
                mesh_rbox(m, mid2, v3m(L, 0.05f, 0.045f), 0.012f, m3mul(r, m3rotz(di > 0 ? -ang + MX_PI : ang)), &timber);
            }
            /*posts and windows*/
            if (!door) {
                for (int j = -1; j <= 1; j += 2) mesh_rbox(m, side_pt(c, d, 1.15f * (float)j, 1.25f, half - 0.02f), v3m(0.065f, 0.75f, 0.07f), 0.015f, r, &post);
                window(m, c, d, 0, half);
                window(m, c, d, half * 0.56f, half);
                window(m, c, d, -half * 0.56f, half);
            } else
                window(m, c, d, (s0 + s1) * 0.5f, half);
        }
        /*corner posts, top of the wall inside*/
        mesh_rbox(m, side_pt(c, d, half - 0.03f, 1.02f, half - 0.03f), v3m(0.12f, 1.05f, 0.12f), 0.025f, r, &post);
        if (door) {
            mesh_quad(m, side_pt(c, d, q, 1.5f, half), side_pt(c, d, -q, 1.5f, half), side_pt(c, d, -q, EAVE, half), side_pt(c, d, q, EAVE, half), n, &plaster, 0, 0, 0.5f, 0.3f);
            for (int j = -1; j <= 1; j += 2) mesh_rbox(m, side_pt(c, d, (q + 0.06f) * (float)j, 0.78f, half - 0.02f), v3m(0.075f, 0.80f, 0.12f), 0.02f, r, &post);
            mesh_rbox(m, side_pt(c, d, 0, 1.56f, half - 0.02f), v3m(q + 0.18f, 0.085f, 0.13f), 0.02f, r, &post);
            /*little roof over the door*/
            Mat sh = mat(MAT_ROOF, RGBA8(255, 170, 130, 255), 1.0f, SV_FADE);
            mesh_rbox(m, side_pt(c, d, 0, 1.80f, half + 0.24f), v3m(q + 0.32f, 0.035f, 0.32f), 0.015f, m3mul(r, m3rotx(0.42f)), &sh);
            for (int j = -1; j <= 1; j += 2)
                mesh_rbox(m, side_pt(c, d, (q + 0.16f) * (float)j, 1.62f, half + 0.18f), v3m(0.035f, 0.20f, 0.03f), 0.01f, m3mul(r, m3rotx(0.75f)), &post);
            /*hanging sign*/
            v3 sg = side_pt(c, d, -(q + 0.62f), 1.52f, half + 0.36f);
            v3 ap[2] = {side_pt(c, d, -(q + 0.62f), 1.80f, half), side_pt(c, d, -(q + 0.62f), 1.80f, half + 0.66f)};
            float ar[2] = {0.028f, 0.022f};
            Mat iron = mat(MAT_IRON, RGBA8(100, 95, 92, 255), 1, SV_FADE), plank = mat(MAT_PLANK, RGBA8(255, 235, 205, 255), 1.0f, SV_FADE), em = mat(MAT_GOLD, WHITE, 2, SV_FADE);
            mesh_tube(m, ap, ar, 2, 6, v3m(0, 1, 0), 1, &iron, 3);
            m3 sr = m3mul(r, m3roty(MX_PI * 0.5f));
            mesh_rbox(m, sg, v3m(0.24f, 0.18f, 0.025f), 0.02f, sr, &plank);
            mesh_ellipsoid(m, sg, v3m(0.10f, 0.10f, 0.045f), sr, &em, 10, 6);
            prop_door(m, side_pt(c, d, 0, 0, half - 0.12f).x, side_pt(c, d, 0, 0, half - 0.12f).z, (d & 1) == 0, door_closed, false);
        }
    }
    /*warm light on beams inside is the job of the lamp hung here*/
    lantern(m, v3add(c, v3m(0, 1.75f, 0)), 1.3f, SV_FADE);
}

/*A temple is open to the sky: low walls, columns and a ring of beams, so
 * its crystal shines from afar.*/
static void temple(Mesh *m, const CityBuilding *b, uint32_t col, bool door_closed) {
    const float half = (float)b->size * 0.5f - 0.5f;
    v3 c = v3m((float)b->x + (float)(b->size - 1) * 0.5f, 0, (float)b->y + (float)(b->size - 1) * 0.5f);
    int ds = door_side(b);
    (void)door_closed;
    Mat marble = mat(MAT_MARBLE, WHITE, 0.6f, SV_FADE), trim = mat(MAT_METAL, RGBA8(226, 184, 104, 255), 0.6f, SV_FADE), low = mat(MAT_MARBLE, RGBA8(238, 230, 220, 255), 0.6f, 0);
    const float H = 2.55f;
    for (int d = 0; d < 4; d++) {
        m3 r = m3roty(side_yaw(d));
        bool door = d == ds;
        for (int k = 0; k < (door ? 2 : 1); k++) {
            float s0 = door && k ? 0.62f : -half, s1 = door && !k ? -0.62f : half;
            mesh_rbox(m, side_pt(c, d, (s0 + s1) * 0.5f, 0.36f, half), v3m((s1 - s0) * 0.5f, 0.38f, 0.22f), 0.04f, r, &low);
            mesh_rbox(m, side_pt(c, d, (s0 + s1) * 0.5f, 0.78f, half), v3m((s1 - s0) * 0.5f, 0.055f, 0.29f), 0.03f, r, &low);
        }
        for (int j = 0; j < 5; j++) {
            float s = -half + (float)j * half * 0.5f;
            if (door && j == 2) continue; /*the way in*/
            if (door && (j == 1 || j == 3)) s = j == 1 ? -1.05f : 1.05f;
            v3 p = side_pt(c, d, s, 0, half);
            prop_column(m, p.x, p.z, H, MAT_MARBLE, WHITE, SV_FADE);
            if (door && (j == 1 || j == 3)) {
                v3 o = side_pt(c, d, s, 0, half + 0.30f), n = side_n(d);
                prop_banner(m, o, n.x, n.z, col, 0.20f, 1.25f, 2.05f, SV_FADE);
            }
        }
        mesh_rbox(m, side_pt(c, d, 0, H + 0.13f, half), v3m(half + 0.34f, 0.15f, 0.30f), 0.03f, r, &marble);
        mesh_rbox(m, side_pt(c, d, 0, H + 0.20f, half), v3m(half + 0.355f, 0.022f, 0.315f), 0.01f, r, &trim);
        mesh_rbox(m, side_pt(c, d, 0, H + 0.33f, half), v3m(half + 0.42f, 0.06f, 0.38f), 0.03f, r, &marble);
        if (door) { /*pediment*/
            v3 a = side_pt(c, d, -1.7f, H + 0.39f, half + 0.30f), bb = side_pt(c, d, 1.7f, H + 0.39f, half + 0.30f), t = side_pt(c, d, 0, H + 1.10f, half + 0.30f), n = side_n(d);
            v3 bk = v3scale(n, -0.55f);
            mesh_tri(m, bb, a, t, 0, 0, 1.7f, 0, 0.85f, 0.4f, n, &marble);
            mesh_tri(m, v3add(a, bk), v3add(bb, bk), v3add(t, bk), 0, 0, 1.7f, 0, 0.85f, 0.4f, v3scale(n, -1), &marble);
            v3 up = v3m(0, 1, 0);
            mesh_quad(m, v3add(a, bk), a, t, v3add(t, bk), up, &trim, 0, 0, 1, 1);
            mesh_quad(m, bb, v3add(bb, bk), v3add(t, bk), t, up, &trim, 0, 0, 1, 1);
            Mat gemm = matg(MAT_CRYSTAL, col, 0.7f);
            gemm.flags = SV_FADE;
            mesh_ellipsoid(m, side_pt(c, d, 0, H + 0.66f, half + 0.32f), v3m(0.15f, 0.15f, 0.06f), r, &gemm, 10, 6);
        }
    }
}

void prop_building(Mesh *m, const CityBuilding *b, uint32_t seed, bool door_closed) {
    if (b->is_temple) temple(m, b, crystal_color(b->crystal), door_closed);
    else house(m, b, seed, door_closed);
}

/*Gabled roof of a shop with its gables and chimney; alpha < 1 dissolves it
 * (the hero is inside).*/
void prop_roof(Mesh *m, const CityBuilding *b, uint32_t seed, float alpha) {
    if (b->is_temple || alpha <= 0.02f) return;
    const float half = (float)b->size * 0.5f - 0.18f, ov = 0.42f, rise = 2.05f;
    v3 c = v3m((float)b->x + (float)(b->size - 1) * 0.5f, 0, (float)b->y + (float)(b->size - 1) * 0.5f);
    int ds = door_side(b);
    /*the gable looks at the square on some shops, the slope on others*/
    int g = (seed & 4u) ? ds : (ds + 1) & 3;
    static const uint32_t RC[4] = {RGBA8(255, 132, 100, 255), RGBA8(150, 176, 214, 255), RGBA8(255, 168, 112, 255), RGBA8(178, 204, 160, 255)};
    uint8_t al = (uint8_t)(clampf(alpha, 0, 1) * 255.0f);
    int fl = SV_FADE | (alpha < 0.99f ? SV_DISSOLVE : 0);
    bool thatch = (seed >> 3) % 4u == 0;
    uint32_t rc = thatch ? WHITE : RC[(seed >> 5) & 3u];
#define AL(c) (((c) & 0xFFFFFFu) | ((uint32_t)al << 24))
    Mat tile = mat(thatch ? MAT_THATCH : MAT_ROOF, AL(rc), 0.62f, fl), under = mat(MAT_PLANK, AL(RGBA8(150, 130, 115, 255)), 0.7f, fl);
    Mat timber = mat(MAT_TIMBER, AL(RGBA8(230, 195, 165, 255)), 0.8f, fl), pl = mat(MAT_PLASTER, AL(RGBA8(255, 244, 226, 255)), 0.5f, fl);
    /*slopes: j along the ridge, i from eave to ridge, sagging a little*/
    enum { NI = 5, NJ = 8 };
    float len = half + ov, w = half + ov, thick = thatch ? 0.16f : 0.09f;
    for (int s = -1; s <= 1; s += 2) {
        v3 P[NI + 1][NJ + 1], N[NI + 1][NJ + 1];
        for (int i = 0; i <= NI; i++)
            for (int j = 0; j <= NJ; j++) {
                float t = (float)i / NI, u = (float)j / NJ * 2 - 1;
                float sweep = 0.10f * (1 - t) * (1 - t);          /*bell-cast eaves*/
                float sag = -0.09f * (1 - u * u) * (0.35f + 0.65f * t);
                float y = EAVE - 0.16f + (rise + 0.16f) * t + sweep + sag;
                P[i][j] = side_pt(c, g, (float)s * w * (1 - t), y, u * len);
                v3 sl = v3sub(side_pt(c, g, (float)s * (rise + 0.16f), 0, 0), v3m(c.x, 0, c.z));
                N[i][j] = v3norm(v3add(v3m(sl.x, 0, sl.z), v3m(0, w, 0)));
            }
        for (int i = 0; i < NI; i++)
            for (int j = 0; j < NJ; j++) {
                float L = hypotf(w, rise) * tile.uvs, v0 = (float)i / NI * L, v1 = (float)(i + 1) / NI * L, u0 = (float)j / NJ * 2 * len * tile.uvs, u1 = (float)(j + 1) / NJ * 2 * len * tile.uvs;
                v3 up = v3scale(N[i][j], thick);
                mesh_quad(m, v3add(P[i][j], up), v3add(P[i][j + 1], up), v3add(P[i + 1][j + 1], up), v3add(P[i + 1][j], up), N[i][j], &tile, u0, v0, u1, v1);
                mesh_quad(m, P[i][j + 1], P[i][j], P[i + 1][j], P[i + 1][j + 1], v3scale(N[i][j], -1), &under, u1, v0, u0, v1);
            }
        /*eave edge and bargeboards*/
        for (int j = 0; j < NJ; j++) {
            v3 up = v3scale(N[0][j], thick), n = v3norm(v3sub(side_pt(c, g, (float)s, 0, 0), v3m(c.x, 0, c.z)));
            mesh_quad(m, P[0][j], P[0][j + 1], v3add(P[0][j + 1], up), v3add(P[0][j], up), n, &tile, 0, 0, 0.6f, 0.05f);
        }
        for (int e = 0; e < 2; e++) {
            int j = e ? NJ : 0;
            v3 p[NI + 1];
            float r[NI + 1];
            for (int i = 0; i <= NI; i++) { p[i] = v3add(P[i][j], v3scale(N[i][j], thick * 0.5f)); r[i] = thick * 0.5f + 0.045f; }
            mesh_tube(m, p, r, NI + 1, 6, v3m(0, 1, 0), 1, &timber, 3);
        }
    }
    v3 rp[NJ + 1];
    float rr[NJ + 1];
    for (int j = 0; j <= NJ; j++) {
        float u = (float)j / NJ * 2 - 1;
        rp[j] = side_pt(c, g, 0, EAVE + rise + thick - 0.09f * (1 - u * u), u * (len + 0.04f));
        rr[j] = 0.10f;
    }
    Mat ridge = tile;
    ridge.col = AL(col_scale(rc, 0.85f));
    mesh_tube(m, rp, rr, NJ + 1, 8, v3m(0, 1, 0), 1, &ridge, 3);
    /*gables*/
    for (int e = -1; e <= 1; e += 2) {
        int d = e > 0 ? g : (g + 2) & 3;
        v3 n = side_n(d);
        float base = EAVE - 0.02f, top = EAVE + rise - 0.10f;
        v3 a = side_pt(c, d, -half, base, half), bb = side_pt(c, d, half, base, half), t = side_pt(c, d, 0, top, half);
        mesh_tri(m, bb, a, t, half * 0.5f, 0, -half * 0.5f, 0, 0, 1.0f, n, &pl);
        m3 r = m3roty(side_yaw(d));
        mesh_rbox(m, side_pt(c, d, 0, base + rise * 0.45f, half + 0.01f), v3m(0.07f, rise * 0.45f, 0.05f), 0.015f, r, &timber);
        mesh_rbox(m, side_pt(c, d, 0, base + rise * 0.42f, half + 0.01f), v3m(half * 0.56f, 0.06f, 0.05f), 0.015f, r, &timber);
        for (int k = -1; k <= 1; k += 2) {
            Mat glass = matg(MAT_WHITE, AL(RGBA8(255, 190, 96, 255)), 0.42f);
            glass.flags = fl;
            mesh_box(m, side_pt(c, d, 0.62f * (float)k, base + rise * 0.22f, half + 0.01f), v3m(0.17f, 0.19f, 0.03f), r, &glass);
            mesh_rbox(m, side_pt(c, d, 0.62f * (float)k, base + rise * 0.22f + 0.22f, half + 0.02f), v3m(0.23f, 0.035f, 0.05f), 0.01f, r, &timber);
            mesh_rbox(m, side_pt(c, d, 0.62f * (float)k, base + rise * 0.22f - 0.22f, half + 0.02f), v3m(0.23f, 0.035f, 0.05f), 0.01f, r, &timber);
        }
    }
    /*chimney*/
    Mat brick = mat(MAT_BRICK, AL(RGBA8(255, 215, 190, 255)), 1.1f, fl), cap = mat(MAT_STAIRS, AL(RGBA8(230, 220, 210, 255)), 1, fl);
    v3 ch = side_pt(c, g, half * 0.42f, EAVE + rise * 0.72f + 0.35f, -half * 0.5f);
    mesh_rbox(m, ch, v3m(0.24f, 0.85f, 0.24f), 0.03f, m3identity(), &brick);
    mesh_rbox(m, v3add(ch, v3m(0, 0.88f, 0)), v3m(0.30f, 0.06f, 0.30f), 0.02f, m3identity(), &cap);
#undef AL
}
