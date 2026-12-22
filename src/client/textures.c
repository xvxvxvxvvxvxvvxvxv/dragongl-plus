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

/*Procedural material generator (see textures.h).
 *
 * Every material is written as colour, relief height and roughness; the
 * normal map is derived from the height. All patterns are PERIODIC over
 * the unit square so every layer tiles seamlessly (GL_REPEAT). Building
 * blocks: periodic value noise + fBm, periodic Voronoi (F1/F2 + cell id),
 * and a few hand-written layouts (bricks, planks, shingles). The style is
 * painted rather than photographic: broad shapes, soft gradients, light
 * worn edges. "Body" materials (skin, cloth, metal, scales...) are near
 * white so the vertex colour can tint them per creature.*/

#include "textures.h"
#include "mathx.h"
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define TS MAT_TEX_SIZE

typedef struct { float r, g, b, a; } rgba;

static rgba C(float r, float g, float b) { rgba c = {r, g, b, 1.0f}; return c; }
static rgba mixc(rgba a, rgba b, float t) {
    rgba c = {lerpf(a.r, b.r, t), lerpf(a.g, b.g, t), lerpf(a.b, b.b, t), lerpf(a.a, b.a, t)};
    return c;
}
static rgba mulc(rgba a, float s) { rgba c = {a.r * s, a.g * s, a.b * s, a.a}; return c; }

/* ------------------------------ noise -------------------------------- */

static float lattice(int x, int y, int period, uint32_t seed) {
    x = ((x % period) + period) % period;
    y = ((y % period) + period) % period;
    return hash1f(hash2i(x, y) ^ seed);
}

static float fade(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }

/*Periodic value noise; (u,v) in [0,1), period = lattice cells.*/
static float vnoise(float u, float v, int period, uint32_t seed) {
    float x = u * (float)period, y = v * (float)period;
    int xi = (int)floorf(x), yi = (int)floorf(y);
    float fx = fade(x - (float)xi), fy = fade(y - (float)yi);
    float a = lattice(xi, yi, period, seed), b = lattice(xi + 1, yi, period, seed);
    float c = lattice(xi, yi + 1, period, seed), d = lattice(xi + 1, yi + 1, period, seed);
    return lerpf(lerpf(a, b, fx), lerpf(c, d, fx), fy);
}

static float fbm(float u, float v, int period, int oct, uint32_t seed) {
    float s = 0, amp = 0.5f, norm = 0;
    for (int o = 0; o < oct; o++) {
        s += vnoise(u, v, period, seed + (uint32_t)o * 977u) * amp;
        norm += amp;
        amp *= 0.5f;
        period *= 2;
    }
    return s / norm;
}

/*Periodic Voronoi: returns F1, F2 distances (in cell units) and the id
 * of the nearest cell.*/
static void voronoi(float u, float v, int cells, uint32_t seed, float *f1, float *f2, uint32_t *id) {
    float x = u * (float)cells, y = v * (float)cells;
    int xi = (int)floorf(x), yi = (int)floorf(y);
    float d1 = 1e9f, d2 = 1e9f;
    uint32_t best = 0;
    for (int j = -1; j <= 1; j++)
        for (int i = -1; i <= 1; i++) {
            int cx = xi + i, cy = yi + j;
            int wx = ((cx % cells) + cells) % cells, wy = ((cy % cells) + cells) % cells;
            uint32_t h = hash2i(wx, wy) ^ seed;
            float px = (float)cx + 0.15f + 0.7f * hash1f(h);
            float py = (float)cy + 0.15f + 0.7f * hash1f(h * 7u + 3u);
            float dx = px - x, dy = py - y;
            float d = sqrtf(dx * dx + dy * dy);
            if (d < d1) { d2 = d1; d1 = d; best = h; }
            else if (d < d2) d2 = d;
        }
    if (f1) *f1 = d1;
    if (f2) *f2 = d2;
    if (id) *id = best;
}

/*Ridges: bright thin lines where the noise crosses its middle.*/
static float ridge(float u, float v, int period, int oct, uint32_t seed) {
    return 1.0f - fabsf(fbm(u, v, period, oct, seed) * 2.0f - 1.0f);
}

/* --------------------------- layer helpers ---------------------------- */

static uint8_t *g_buf, *g_surf;
/*per thread: relief and roughness of the layer being made*/
static _Thread_local float *t_h, *t_ro;

/*colour, height 0..1, roughness 0..1 (0.5 = what the material says)*/
static void puth(int layer, int x, int y, rgba c, float h, float rough) {
    uint8_t *p = g_buf + ((size_t)layer * TS * TS + (size_t)y * TS + (size_t)x) * 4;
    p[0] = (uint8_t)(clampf(c.r, 0, 1) * 255.0f + 0.5f);
    p[1] = (uint8_t)(clampf(c.g, 0, 1) * 255.0f + 0.5f);
    p[2] = (uint8_t)(clampf(c.b, 0, 1) * 255.0f + 0.5f);
    p[3] = (uint8_t)(clampf(c.a, 0, 1) * 255.0f + 0.5f);
    t_h[y * TS + x] = clampf(h, 0, 1);
    t_ro[y * TS + x] = clampf(rough, 0, 1);
}
static void put(int layer, int x, int y, rgba c) { puth(layer, x, y, c, 0.7f, 0.5f); }

#define FOR_PIXELS for (int y = 0; y < TS; y++) for (int x = 0; x < TS; x++)
#define UV float u = ((float)x + 0.5f) / TS, v = ((float)y + 0.5f) / TS; (void)u; (void)v

/*Block layout (bricks, flagstones): distance to the nearest joint in units
 * of the texture, and the id of the block. warp bends the joints a little.*/
static float blocks(float u, float v, int cols, int rows, float stagger, float warp, uint32_t seed, uint32_t *bid,
                    float *lx, float *ly) {
    u += (fbm(u, v, 5, 2, seed + 7u) - 0.5f) * warp;
    v += (fbm(u, v, 5, 2, seed + 13u) - 0.5f) * warp;
    float fy = v * (float)rows;
    int row = (int)floorf(fy);
    int wr = ((row % rows) + rows) % rows;
    float fx = u * (float)cols + ((wr & 1) ? stagger : 0.0f);
    int col = (int)floorf(fx);
    int wc = ((col % cols) + cols) % cols;
    float x = fx - (float)col, y = fy - (float)row;
    if (bid) *bid = hash2i(wc + (int)seed, wr * 3 + 1);
    if (lx) *lx = x;
    if (ly) *ly = y;
    float ex = fminf(x, 1.0f - x) / (float)cols, ey = fminf(y, 1.0f - y) / (float)rows;
    /*rounded corners*/
    float r = 0.022f;
    if (ex < r && ey < r) return r - hypotf(r - ex, r - ey);
    return fminf(ex, ey);
}

/* ------------------------------ ground ------------------------------- */

static void gen_white(int L) { FOR_PIXELS put(L, x, y, C(1, 1, 1)); }

static void gen_flagstone(int L) {
    FOR_PIXELS {
        UV;
        uint32_t id;
        float e = blocks(u, v, 3, 3, 0.45f, 0.035f, 11u, &id, NULL, NULL);
        float hv = hash1f(id), hv2 = hash1f(id * 7u);
        float n = fbm(u, v, 6, 4, 12u), g = vnoise(u, v, 48, 13u);
        float face = smoothstepf(0.004f, 0.022f, e);
        rgba st = mixc(C(0.36f, 0.34f, 0.36f), C(0.47f, 0.43f, 0.39f), hv);
        st = mulc(st, 0.80f + 0.30f * n + 0.06f * g + 0.08f * hv2);
        /*light, worn edges*/
        st = mixc(st, C(0.58f, 0.55f, 0.51f), smoothstepf(0.034f, 0.016f, e) * face * 0.45f);
        rgba gap = mulc(C(0.15f, 0.14f, 0.13f), 0.7f + 0.6f * n);
        float moss = smoothstepf(0.58f, 0.74f, fbm(u, v, 4, 3, 14u)) * (1.0f - face * 0.75f);
        gap = mixc(gap, C(0.17f, 0.25f, 0.10f), moss);
        float h = face * (0.62f + 0.12f * hv + 0.16f * n + 0.04f * g);
        puth(L, x, y, mixc(gap, st, face), h, 0.42f + 0.25f * n);
    }
}

static void gen_cobble(int L) {
    FOR_PIXELS {
        UV;
        float f1, f2;
        uint32_t id;
        float wu = u + (vnoise(u, v, 10, 50u) - 0.5f) * 0.02f;
        voronoi(wu, v, 8, 51u, &f1, &f2, &id);
        float edge = f2 - f1, hv = hash1f(id), hv2 = hash1f(id * 5u);
        float face = smoothstepf(0.05f, 0.22f, edge);
        float dome = 1.0f - clampf(f1 * 1.15f, 0, 1);
        float n = fbm(u, v, 12, 3, 52u);
        rgba st = mixc(C(0.44f, 0.39f, 0.34f), C(0.54f, 0.50f, 0.46f), hv);
        if (hv2 > 0.8f) st = mixc(st, C(0.46f, 0.36f, 0.30f), 0.6f);
        st = mulc(st, 0.72f + 0.32f * dome + 0.22f * n);
        rgba gap = mulc(C(0.23f, 0.19f, 0.14f), 0.7f + 0.6f * n);
        puth(L, x, y, mixc(gap, st, face), face * (0.35f + 0.55f * dome) + 0.08f * n, 0.40f + 0.3f * n);
    }
}

static void gen_grass(int L) {
    FOR_PIXELS {
        UV;
        float n = fbm(u, v, 5, 4, 61u);
        /*short strokes leaning in slowly changing directions*/
        float a = fbm(u, v, 3, 2, 62u) * 5.0f;
        float su = u + sinf(a) * 0.012f, sv = v + cosf(a) * 0.012f;
        float bl = vnoise(su, sv, 72, 63u) * 0.6f + vnoise(u, v, 40, 64u) * 0.4f;
        rgba c = mixc(C(0.16f, 0.31f, 0.09f), C(0.36f, 0.52f, 0.17f), clampf(n * 1.3f - 0.15f, 0, 1));
        c = mixc(c, C(0.50f, 0.58f, 0.22f), smoothstepf(0.62f, 0.9f, bl) * 0.55f);
        c = mulc(c, 0.70f + 0.45f * bl);
        puth(L, x, y, c, 0.30f + 0.55f * bl * (0.6f + 0.4f * n), 0.75f);
    }
}

static void gen_dirt(int L) {
    FOR_PIXELS {
        UV;
        float n = fbm(u, v, 6, 5, 331u), f1;
        uint32_t id;
        voronoi(u, v, 14, 332u, &f1, NULL, &id);
        float peb = hash1f(id) > 0.72f ? smoothstepf(0.30f, 0.20f, f1) : 0.0f;
        rgba c = mixc(C(0.24f, 0.17f, 0.11f), C(0.42f, 0.31f, 0.20f), n);
        c = mixc(c, mulc(C(0.48f, 0.43f, 0.37f), 0.8f + 0.4f * hash1f(id * 3u)), peb * 0.8f);
        puth(L, x, y, c, 0.35f + 0.25f * n + 0.35f * peb, 0.70f);
    }
}

static void gen_plank(int L) {
    FOR_PIXELS {
        UV;
        enum { N = 5 };
        float fy = v * N;
        int row = (int)floorf(fy);
        float ly = fy - (float)row, hv = hash1f((uint32_t)row * 13u + 1u);
        float uu = u + hash1f((uint32_t)row * 31u + 7u);
        uu -= floorf(uu);
        float wav = fbm(uu, v, 3, 3, 71u + (uint32_t)row);
        float grain = 0.5f + 0.5f * sinf((ly * 5.0f + wav * 7.0f) * MX_PI);
        float fine = vnoise(uu * 0.25f, v, 96, 72u);
        rgba w = mixc(C(0.38f, 0.24f, 0.13f), C(0.54f, 0.36f, 0.20f), hv * 0.7f + wav * 0.4f);
        w = mulc(w, 0.80f + 0.18f * grain + 0.14f * fine);
        float side = fminf(ly, 1.0f - ly);
        float gap = smoothstepf(0.0f, 0.06f, side);
        float jx = fabsf(uu - 0.5f);
        gap *= smoothstepf(0.0f, 0.008f, fabsf(jx - 0.49f));
        w = mixc(w, C(0.62f, 0.45f, 0.28f), smoothstepf(0.16f, 0.07f, side) * gap * 0.3f);
        w = mulc(w, 0.30f + 0.70f * gap);
        float nail = hypotf((uu - 0.05f) * N, ly - 0.5f);
        if (nail < 0.07f) w = C(0.20f, 0.19f, 0.18f);
        puth(L, x, y, w, gap * (0.65f + 0.12f * hv + 0.10f * grain), 0.45f);
    }
}

/*Water: only its ripples (normals) and the bright net of light (height)
 * are used, see water() in scene.frag.*/
static void gen_water(int L) {
    FOR_PIXELS {
        UV;
        float a = fbm(u, v, 5, 3, 81u), b = fbm(u, v, 9, 3, 82u);
        float net = 1.0f - fabsf(a - b) * 5.0f;
        puth(L, x, y, C(0.5f, 0.8f, 0.9f), clampf(net, 0, 1) * 0.6f + 0.4f * a, 0.5f);
    }
}

static void gen_lava(int L) {
    FOR_PIXELS {
        UV;
        float f1, f2;
        float wu = u + (fbm(u, v, 6, 3, 90u) - 0.5f) * 0.10f, wv = v + (fbm(u, v, 6, 3, 93u) - 0.5f) * 0.10f;
        voronoi(wu, wv, 5, 91u, &f1, &f2, NULL);
        float edge = f2 - f1, n = fbm(u, v, 8, 4, 92u);
        float hot = smoothstepf(0.30f, 0.02f, edge + (n - 0.5f) * 0.25f);
        rgba crust = mulc(C(0.16f, 0.05f, 0.04f), 0.6f + 0.8f * n);
        rgba glow = mixc(C(0.95f, 0.24f, 0.02f), C(1.0f, 0.80f, 0.28f), hot * hot);
        puth(L, x, y, mixc(crust, glow, clampf(hot * 1.3f, 0, 1)), (1.0f - hot) * (0.5f + 0.5f * n), 0.5f);
    }
}

static void gen_ice(int L) {
    FOR_PIXELS {
        UV;
        float f1, f2;
        float wu = u + (fbm(u, v, 5, 3, 100u) - 0.5f) * 0.08f;
        voronoi(wu, v, 4, 101u, &f1, &f2, NULL);
        float n = fbm(u, v, 6, 4, 102u), crack = smoothstepf(0.05f, 0.0f, f2 - f1);
        float vein = smoothstepf(0.93f, 1.0f, ridge(u, v, 5, 4, 103u));
        rgba c = mixc(C(0.42f, 0.66f, 0.82f), C(0.80f, 0.92f, 0.98f), n);
        c = mixc(c, C(0.95f, 1.0f, 1.0f), clampf(crack + vein * 0.6f, 0, 1) * 0.75f);
        puth(L, x, y, c, 0.7f + 0.2f * n - crack * 0.4f, 0.30f + 0.4f * n);
    }
}

static void gen_sand(int L) {
    FOR_PIXELS {
        UV;
        float n = fbm(u, v, 6, 4, 111u);
        float rip = 0.5f + 0.5f * sinf((v * 9.0f + fbm(u, v, 4, 3, 112u) * 3.5f) * MX_TAU);
        rgba c = mixc(C(0.66f, 0.52f, 0.33f), C(0.86f, 0.74f, 0.52f), 0.55f * n + 0.45f * rip);
        c = mulc(c, 0.94f + 0.12f * vnoise(u, v, 110, 113u));
        puth(L, x, y, c, 0.35f + 0.35f * rip + 0.2f * n, 0.72f);
    }
}

static void gen_ash(int L) {
    FOR_PIXELS {
        UV;
        float n = fbm(u, v, 6, 5, 121u), f1;
        uint32_t id;
        voronoi(u, v, 11, 122u, &f1, NULL, &id);
        float coal = hash1f(id) > 0.7f ? smoothstepf(0.34f, 0.18f, f1) : 0.0f;
        rgba c = mixc(C(0.17f, 0.16f, 0.17f), C(0.42f, 0.40f, 0.40f), n);
        c = mixc(c, C(0.09f, 0.08f, 0.08f), coal * 0.8f);
        puth(L, x, y, c, 0.35f + 0.3f * n + 0.3f * coal, 0.8f);
    }
}

static void gen_mud(int L) {
    FOR_PIXELS {
        UV;
        float n = fbm(u, v, 5, 5, 131u);
        float wet = smoothstepf(0.56f, 0.34f, fbm(u, v, 4, 4, 132u));
        rgba c = mixc(C(0.30f, 0.21f, 0.13f), C(0.48f, 0.36f, 0.23f), n);
        c = mixc(c, C(0.27f, 0.20f, 0.14f), wet * 0.45f);
        puth(L, x, y, c, (0.35f + 0.55f * n) * (1.0f - wet * 0.6f), 0.75f - wet * 0.45f);
    }
}

static void gen_marble(int L) {
    FOR_PIXELS {
        UV;
        uint32_t id;
        float e = blocks(u, v, 2, 2, 0.5f, 0.0f, 141u, &id, NULL, NULL);
        float t = fbm(u, v, 4, 5, 142u + (id & 3u));
        float vein = powf(0.5f + 0.5f * sinf((u + v + t * 2.2f) * MX_TAU * 2.0f), 14.0f);
        float face = smoothstepf(0.002f, 0.012f, e);
        rgba c = mixc(C(0.80f, 0.77f, 0.72f), C(0.92f, 0.90f, 0.86f), t);
        c = mixc(c, C(0.56f, 0.54f, 0.56f), vein * 0.45f);
        c = mulc(c, 0.92f + 0.08f * hash1f(id));
        c = mixc(C(0.45f, 0.42f, 0.38f), c, face);
        puth(L, x, y, c, 0.25f + 0.55f * face, 0.35f + 0.3f * t);
    }
}

/* ------------------------------- walls ------------------------------- */

static void gen_brick(int L) {
    FOR_PIXELS {
        UV;
        uint32_t id;
        float e = blocks(u, v, 3, 5, 0.5f, 0.022f, 21u, &id, NULL, NULL);
        float hv = hash1f(id), hv2 = hash1f(id * 11u);
        float n = fbm(u, v, 9, 4, 22u), g = vnoise(u, v, 60, 23u);
        float face = smoothstepf(0.005f, 0.024f, e + (n - 0.5f) * 0.012f);
        rgba st = mixc(C(0.37f, 0.34f, 0.35f), C(0.53f, 0.48f, 0.43f), hv);
        if (hv2 > 0.82f) st = mixc(st, C(0.40f, 0.33f, 0.27f), 0.7f);
        st = mulc(st, 0.74f + 0.40f * n + 0.08f * g);
        st = mixc(st, C(0.66f, 0.61f, 0.55f), smoothstepf(0.036f, 0.016f, e) * face * 0.35f);
        rgba mort = mulc(C(0.20f, 0.18f, 0.17f), 0.7f + 0.6f * n);
        rgba c = mixc(mort, st, face);
        float moss = smoothstepf(0.60f, 0.76f, fbm(u, v, 4, 3, 24u) + (1.0f - face) * 0.07f);
        c = mixc(c, mulc(C(0.24f, 0.33f, 0.14f), 0.7f + 0.6f * n), moss * 0.65f);
        puth(L, x, y, c, face * (0.55f + 0.25f * hv2 + 0.15f * n) + moss * 0.06f, 0.55f + 0.25f * n);
    }
}

static void gen_wall_top(int L) {
    FOR_PIXELS {
        UV;
        float n = fbm(u, v, 6, 4, 31u), g = vnoise(u, v, 40, 32u);
        rgba c = mixc(C(0.20f, 0.19f, 0.21f), C(0.36f, 0.33f, 0.33f), n);
        puth(L, x, y, mulc(c, 0.9f + 0.2f * g), 0.4f + 0.4f * n, 0.8f);
    }
}

static void gen_rock(int L) {
    FOR_PIXELS {
        UV;
        float f1, f2;
        uint32_t id;
        float wu = u + (fbm(u, v, 4, 3, 40u) - 0.5f) * 0.16f, wv = v + (fbm(u, v, 4, 3, 43u) - 0.5f) * 0.16f;
        voronoi(wu, wv, 4, 41u, &f1, &f2, &id);
        float n = fbm(u, v, 6, 5, 42u);
        /*big chiselled facets, each tilted its own way*/
        float facet = hash1f(id) * 0.35f + clampf((f2 - f1) * 1.6f, 0, 1) * 0.35f;
        float crack = smoothstepf(0.09f, 0.0f, f2 - f1);
        rgba c = mixc(C(0.27f, 0.24f, 0.24f), C(0.50f, 0.45f, 0.40f), facet + n * 0.35f);
        c = mulc(c, (0.80f + 0.30f * n) * (1.0f - crack * 0.45f));
        c = mixc(c, C(0.62f, 0.57f, 0.50f), smoothstepf(0.86f, 0.98f, ridge(u, v, 7, 4, 44u)) * 0.18f);
        puth(L, x, y, c, (0.25f + facet + 0.35f * n) * (1.0f - crack * 0.6f), 0.65f);
    }
}

static void gen_obsidian(int L) {
    FOR_PIXELS {
        UV;
        float f1, f2;
        uint32_t id;
        voronoi(u + (fbm(u, v, 4, 2, 150u) - 0.5f) * 0.1f, v, 4, 151u, &f1, &f2, &id);
        float n = fbm(u, v, 6, 4, 152u), facet = hash1f(id);
        rgba c = mixc(C(0.05f, 0.03f, 0.08f), C(0.20f, 0.13f, 0.30f), facet * 0.6f + n * 0.4f);
        c = mixc(c, C(0.46f, 0.34f, 0.62f), smoothstepf(0.10f, 0.02f, f2 - f1) * 0.5f);
        puth(L, x, y, c, 0.3f + 0.5f * facet + 0.2f * clampf((f2 - f1) * 2.0f, 0, 1), 0.20f + 0.3f * n);
    }
}

static void gen_gold_vein(int L) {
    FOR_PIXELS {
        UV;
        float n = fbm(u, v, 6, 5, 161u), vein = ridge(u, v, 4, 4, 162u);
        float g = smoothstepf(0.90f, 0.97f, vein);
        float f1;
        uint32_t id;
        voronoi(u, v, 12, 163u, &f1, NULL, &id);
        if (hash1f(id) > 0.80f) g = fmaxf(g, smoothstepf(0.28f, 0.18f, f1));
        rgba rock = mixc(C(0.25f, 0.22f, 0.21f), C(0.46f, 0.41f, 0.36f), n);
        rgba gold = mixc(C(0.80f, 0.56f, 0.12f), C(1.0f, 0.90f, 0.48f), n);
        puth(L, x, y, mixc(rock, gold, g), 0.35f + 0.3f * n + 0.3f * g, 0.65f - 0.55f * g);
    }
}

static void gen_plaster(int L) {
    FOR_PIXELS {
        UV;
        float n = fbm(u, v, 5, 5, 171u), sm = fbm(u, v, 14, 3, 172u);
        rgba c = mixc(C(0.76f, 0.66f, 0.50f), C(0.92f, 0.85f, 0.70f), n);
        float stain = smoothstepf(0.60f, 0.8f, fbm(u, v, 3, 4, 173u));
        c = mixc(c, C(0.58f, 0.48f, 0.35f), stain * 0.45f);
        puth(L, x, y, mulc(c, 0.94f + 0.1f * sm), 0.5f + 0.25f * sm + 0.15f * n, 0.75f);
    }
}

static void gen_timber(int L) {
    FOR_PIXELS {
        UV;
        float wav = fbm(u, v * 0.5f, 3, 3, 181u);
        float grain = 0.5f + 0.5f * sinf((u * 9.0f + wav * 6.0f) * MX_TAU);
        float fine = vnoise(u, v * 0.125f, 96, 182u);
        rgba c = mixc(C(0.20f, 0.12f, 0.07f), C(0.36f, 0.23f, 0.13f), 0.5f * grain + 0.5f * wav);
        puth(L, x, y, mulc(c, 0.82f + 0.3f * fine), 0.4f + 0.3f * grain + 0.2f * fine, 0.6f);
    }
}

/*Overlapping shingles; v runs up the roof.*/
static void gen_roof(int L) {
    FOR_PIXELS {
        UV;
        enum { ROWS = 6, COLS = 5 };
        float fy = v * ROWS;
        int row = (int)floorf(fy);
        float ly = fy - (float)row; /*0 at the lower, thick edge*/
        float fx = u * COLS + ((row & 1) ? 0.5f : 0.0f);
        int col = (int)floorf(fx);
        float lx = fx - (float)col - 0.5f;
        float hv = hash1f(hash2i(((col % COLS) + COLS) % COLS, row));
        /*rounded tail*/
        float tail = 0.18f * (1.0f - sqrtf(fmaxf(0, 1.0f - lx * lx * 3.4f)));
        float in = smoothstepf(tail, tail + 0.06f, ly);
        float side = smoothstepf(0.5f, 0.44f, fabsf(lx));
        float n = fbm(u, v, 10, 3, 341u);
        rgba c = mixc(C(0.52f, 0.47f, 0.45f), C(0.80f, 0.74f, 0.70f), hv * 0.7f + n * 0.3f);
        c = mulc(c, (0.72f + 0.34f * (1.0f - ly) + 0.15f * n) * (0.45f + 0.55f * in * side));
        puth(L, x, y, c, in * side * (0.95f - 0.55f * ly) + 0.05f * n, 0.6f);
    }
}

static void gen_thatch(int L) {
    FOR_PIXELS {
        UV;
        float w = fbm(u, v, 4, 3, 191u) * 0.06f;
        float s = vnoise(u + w, v * 0.125f, 88, 192u) * 0.6f + vnoise(u + w, v * 0.25f, 40, 193u) * 0.4f;
        float lay = v * 4.0f - floorf(v * 4.0f);
        rgba c = mixc(C(0.46f, 0.34f, 0.17f), C(0.80f, 0.65f, 0.36f), s);
        c = mulc(c, 0.72f + 0.35f * (1.0f - lay) + 0.1f * fbm(u, v, 6, 3, 194u));
        puth(L, x, y, c, 0.2f + 0.45f * s + 0.35f * (1.0f - lay), 0.8f);
    }
}

static void gen_moss(int L) {
    FOR_PIXELS {
        UV;
        float f1, n = fbm(u, v, 6, 4, 201u);
        voronoi(u, v, 13, 202u, &f1, NULL, NULL);
        float tuft = smoothstepf(0.75f, 0.1f, f1);
        rgba c = mixc(C(0.13f, 0.23f, 0.07f), C(0.38f, 0.48f, 0.16f), 0.5f * n + 0.5f * tuft);
        puth(L, x, y, c, 0.2f + 0.5f * tuft + 0.3f * n, 0.85f);
    }
}

/* ------------------------------- things ------------------------------ */

static void gen_crystal(int L) {
    FOR_PIXELS {
        UV;
        float f1, f2;
        uint32_t id;
        voronoi(u, v, 3, 211u, &f1, &f2, &id);
        float n = fbm(u, v, 6, 4, 212u);
        float inner = smoothstepf(0.80f, 0.98f, ridge(u, v, 4, 3, 213u));
        float c = 0.62f + 0.22f * hash1f(id) + 0.18f * n + 0.25f * inner;
        puth(L, x, y, C(c, c, c), 0.6f + 0.2f * hash1f(id) + 0.1f * n, 0.3f);
    }
}

static void gen_mushroom(int L) {
    FOR_PIXELS {
        UV;
        float f1;
        voronoi(u, v, 5, 221u, &f1, NULL, NULL);
        float spot = smoothstepf(0.30f, 0.20f, f1), n = fbm(u, v, 6, 3, 222u), c = 0.66f + 0.26f * n;
        puth(L, x, y, mixc(C(c, c, c), C(1.0f, 1.0f, 0.95f), spot), 0.5f + 0.4f * spot, 0.5f);
    }
}

static void gen_door(int L) {
    FOR_PIXELS {
        UV;
        enum { N = 4 };
        float fx = u * N;
        int col = (int)floorf(fx);
        float lx = fx - (float)col, hv = hash1f((uint32_t)col * 17u + 3u);
        float wav = fbm(u, v, 3, 3, 231u + (uint32_t)col);
        float grain = 0.5f + 0.5f * sinf((lx * 4.0f + wav * 6.0f) * MX_PI);
        rgba w = mixc(C(0.32f, 0.19f, 0.10f), C(0.48f, 0.31f, 0.17f), hv * 0.5f + wav * 0.6f);
        w = mulc(w, 0.80f + 0.22f * grain);
        float gap = smoothstepf(0.0f, 0.07f, fminf(lx, 1.0f - lx));
        w = mulc(w, 0.35f + 0.65f * gap);
        float h = gap * (0.55f + 0.12f * grain), ro = 0.55f;
        float band = fminf(fabsf(v - 0.2f), fabsf(v - 0.8f));
        if (band < 0.055f) {
            float m = 0.20f + 0.12f * fbm(u, v, 16, 2, 232u);
            w = C(m, m, m * 1.08f);
            h = 0.86f;
            ro = 0.25f;
            float rv = hypotf((lx - 0.5f) * 0.25f, band);
            if (rv < 0.024f) { w = C(0.46f, 0.46f, 0.50f); h = 1.0f; }
        }
        puth(L, x, y, w, h, ro);
    }
}

static void gen_iron(int L) {
    FOR_PIXELS {
        UV;
        float n = fbm(u, v, 12, 4, 241u), dents = vnoise(u, v, 20, 242u);
        float rust = smoothstepf(0.62f, 0.76f, fbm(u, v, 4, 4, 243u));
        float c = 0.46f + 0.2f * n;
        rgba col = mixc(C(c, c, c * 1.05f), C(0.42f, 0.22f, 0.12f), rust * 0.6f);
        puth(L, x, y, col, 0.6f + 0.25f * dents, 0.35f + 0.5f * rust);
    }
}

static void gen_trap(int L) {
    FOR_PIXELS {
        UV;
        float n = fbm(u, v, 8, 3, 251u);
        float gx = fmodf(u * 4.0f, 1.0f) - 0.5f, gy = fmodf(v * 4.0f, 1.0f) - 0.5f;
        float hole = smoothstepf(0.17f, 0.12f, hypotf(gx, gy));
        float border = fminf(fminf(u, 1 - u), fminf(v, 1 - v));
        rgba c = mulc(C(0.40f, 0.37f, 0.35f), 0.8f + 0.4f * n);
        c = mixc(c, C(0.03f, 0.02f, 0.02f), hole);
        if (border < 0.045f) c = mulc(C(0.34f, 0.27f, 0.18f), 0.8f + 0.4f * n);
        puth(L, x, y, c, (border < 0.045f ? 0.95f : 0.6f) * (1.0f - hole), 0.4f);
    }
}

static void gen_stairs(int L) {
    FOR_PIXELS {
        UV;
        float n = fbm(u, v, 7, 4, 261u), g = vnoise(u, v, 50, 262u);
        rgba c = mixc(C(0.40f, 0.37f, 0.35f), C(0.62f, 0.58f, 0.52f), n);
        puth(L, x, y, mulc(c, 0.9f + 0.15f * g), 0.5f + 0.35f * n, 0.5f);
    }
}

static void gen_skin(int L) {
    FOR_PIXELS {
        UV;
        float n = fbm(u, v, 5, 3, 271u), p = vnoise(u, v, 80, 272u);
        float c = 0.92f + 0.08f * n;
        puth(L, x, y, C(c, c * (0.985f + 0.015f * p), c * (0.98f + 0.02f * p)), 0.7f + 0.05f * p, 0.5f);
    }
}

static void gen_cloth(int L) {
    FOR_PIXELS {
        UV;
        float wx = 0.5f + 0.5f * sinf(u * 48.0f * MX_TAU), wy = 0.5f + 0.5f * sinf(v * 48.0f * MX_TAU);
        int ck = ((int)floorf(u * 96.0f) + (int)floorf(v * 96.0f)) & 1;
        float weave = ck ? wx : wy, n = fbm(u, v, 5, 4, 281u);
        /*soft folds*/
        float fold = 0.5f + 0.5f * sinf((u * 3.0f + fbm(u, v, 3, 2, 282u) * 1.6f) * MX_TAU);
        float c = 0.76f + 0.08f * weave + 0.10f * n + 0.08f * fold;
        puth(L, x, y, C(c, c, c), 0.4f + 0.15f * weave + 0.40f * fold, 0.75f);
    }
}

static void gen_leather(int L) {
    FOR_PIXELS {
        UV;
        float f1, f2, n = fbm(u, v, 5, 4, 291u);
        voronoi(u, v, 20, 292u, &f1, &f2, NULL);
        float cell = smoothstepf(0.0f, 0.25f, f2 - f1), c = 0.70f + 0.10f * cell + 0.2f * n;
        puth(L, x, y, C(c, c * 0.96f, c * 0.91f), 0.45f + 0.25f * cell + 0.2f * n, 0.45f + 0.2f * n);
    }
}

static void gen_metal(int L) {
    FOR_PIXELS {
        UV;
        float br = vnoise(u * 0.25f, v, 128, 301u), n = fbm(u, v, 6, 4, 302u), d = vnoise(u, v, 14, 303u);
        float c = 0.76f + 0.10f * br + 0.14f * n;
        puth(L, x, y, C(c, c, c * 1.02f), 0.6f + 0.18f * d + 0.05f * br, 0.30f + 0.35f * n);
    }
}

static void gen_bone(int L) {
    FOR_PIXELS {
        UV;
        float n = fbm(u, v * 0.5f, 6, 4, 311u), cr = smoothstepf(0.95f, 1.0f, ridge(u, v, 6, 4, 312u));
        float c = (0.84f + 0.16f * n) * (1.0f - cr * 0.35f);
        puth(L, x, y, C(c, c * 0.96f, c * 0.86f), 0.7f - cr * 0.3f + 0.1f * n, 0.5f);
    }
}

static void gen_scales(int L) {
    FOR_PIXELS {
        UV;
        enum { N = 10 };
        float fy = v * N;
        int row = (int)floorf(fy);
        float fx = u * N + ((row & 1) ? 0.5f : 0.0f);
        float best = 0, lit = 0;
        /*each scale lies over the row above it*/
        for (int k = 0; k <= 1; k++) {
            float ly = fy - (float)row + (float)k;
            float ox = fx + (k ? 0.5f : 0.0f);
            float lx = ox - floorf(ox) - 0.5f;
            float d = hypotf(lx * 1.05f, (ly - 0.35f) * 0.75f);
            float h = 1.0f - d * 1.5f + (k ? 0.0f : 0.08f);
            if (d < 0.56f && h > best) { best = h; lit = 1.0f - ly * 0.4f; }
        }
        float c = 0.52f + 0.42f * clampf(best, 0, 1) * (0.7f + 0.3f * lit);
        puth(L, x, y, C(c, c, c), clampf(best, 0, 1), 0.35f);
    }
}

static void gen_fur(int L) {
    FOR_PIXELS {
        UV;
        float a = fbm(u, v, 4, 2, 321u) * 0.10f;
        float s = vnoise(u + a, v * 0.2f, 100, 322u) * 0.55f + vnoise(u + a, v * 0.25f, 48, 323u) * 0.45f;
        float n = fbm(u, v, 5, 3, 324u), c = 0.58f + 0.30f * s + 0.12f * n;
        puth(L, x, y, C(c, c, c), 0.25f + 0.6f * s, 0.8f);
    }
}

static void gen_slime(int L) {
    FOR_PIXELS {
        UV;
        float f1;
        voronoi(u, v, 6, 361u, &f1, NULL, NULL);
        float b = smoothstepf(0.30f, 0.16f, f1), n = fbm(u, v, 4, 3, 362u), c = 0.66f + 0.22f * n + 0.25f * b;
        puth(L, x, y, C(c, c, c), 0.5f + 0.4f * b + 0.1f * n, 0.2f);
    }
}

static void gen_bark(int L) {
    FOR_PIXELS {
        UV;
        float w = fbm(u, v, 4, 4, 371u);
        float r = fabsf(sinf((u * 7.0f + w * 2.4f) * MX_PI)), f = vnoise(u, v * 0.25f, 48, 372u);
        rgba c = mixc(C(0.17f, 0.11f, 0.07f), C(0.46f, 0.34f, 0.23f), r * 0.75f + f * 0.25f);
        puth(L, x, y, c, 0.15f + 0.65f * r + 0.15f * f, 0.85f);
    }
}

/*Leaves: a dense canopy for bushes and tree crowns.*/
static void gen_leaf(int L) {
    FOR_PIXELS {
        UV;
        float f1, f2, g1;
        uint32_t id;
        voronoi(u, v, 11, 381u, &f1, &f2, &id);
        voronoi(u + 0.31f, v + 0.17f, 7, 382u, &g1, NULL, NULL);
        float leaf = smoothstepf(0.0f, 0.28f, f2 - f1), hv = hash1f(id), n = fbm(u, v, 5, 3, 383u);
        float c = 0.42f + 0.34f * leaf * (0.6f + 0.4f * hv) + 0.24f * n;
        rgba col = C(c * 0.92f, c, c * 0.72f);
        puth(L, x, y, mulc(col, 0.82f + 0.3f * smoothstepf(0.6f, 0.1f, g1)), 0.15f + 0.6f * leaf * (0.5f + 0.5f * hv) + 0.2f * n,
             0.6f);
    }
}

static void gen_gold(int L) {
    FOR_PIXELS {
        UV;
        float f1, f2;
        voronoi(u, v, 7, 391u, &f1, &f2, NULL);
        float coin = smoothstepf(0.02f, 0.14f, f2 - f1), shine = 1.0f - clampf(f1 * 1.5f, 0, 1);
        rgba c = mixc(C(0.52f, 0.33f, 0.06f), C(1.0f, 0.84f, 0.34f), coin * (0.55f + 0.45f * shine));
        puth(L, x, y, c, coin * (0.6f + 0.4f * shine), 0.25f);
    }
}

static void gen_paper(int L) {
    FOR_PIXELS {
        UV;
        float n = fbm(u, v, 5, 4, 401u);
        float line = (fmodf(v * 12.0f, 1.0f) < 0.10f && u > 0.1f && u < 0.9f && vnoise(u, v, 24, 402u) > 0.25f) ? 0.62f : 1.0f;
        float c = (0.82f + 0.16f * n) * line;
        puth(L, x, y, C(c, c * 0.93f, c * 0.78f), 0.7f, 0.8f);
    }
}

/* ------------------------------ sprites ------------------------------ */

static void gen_glow(int L) {
    FOR_PIXELS {
        UV;
        float d = hypotf(u - 0.5f, v - 0.5f) * 2.0f;
        float a = expf(-d * d * 4.0f) * smoothstepf(1.0f, 0.8f, d);
        rgba c = {1, 1, 1, a};
        put(L, x, y, c);
    }
}

static void gen_spark(int L) {
    FOR_PIXELS {
        UV;
        float dx = fabsf(u - 0.5f) * 2.0f, dy = fabsf(v - 0.5f) * 2.0f;
        float star = fmaxf(expf(-dx * 14.0f) * expf(-dy * 2.5f), expf(-dy * 14.0f) * expf(-dx * 2.5f));
        float core = expf(-(dx * dx + dy * dy) * 10.0f);
        float a = clampf(star + core, 0, 1);
        rgba c = {1, 1, 1, a};
        put(L, x, y, c);
    }
}

static void gen_rune(int L) {
    FOR_PIXELS {
        UV;
        float dx = u - 0.5f, dy = v - 0.5f;
        float r = hypotf(dx, dy) * 2.0f;
        float ang = atan2f(dy, dx);
        float a = 0;
        a += smoothstepf(0.03f, 0.0f, fabsf(r - 0.92f));
        a += smoothstepf(0.02f, 0.0f, fabsf(r - 0.80f));
        a += smoothstepf(0.02f, 0.0f, fabsf(r - 0.45f));
        /*runic glyph band between the two outer rings*/
        if (r > 0.82f && r < 0.90f) {
            int seg = (int)floorf((ang + MX_PI) / MX_TAU * 24.0f);
            float local = (ang + MX_PI) / MX_TAU * 24.0f - (float)seg;
            uint32_t h = hash_u32((uint32_t)seg * 977u);
            if ((h & 1u) && local > 0.2f && local < 0.8f) a += 0.8f;
            if ((h & 2u) && fabsf(r - 0.86f) < 0.012f) a += 0.8f;
        }
        /*hexagram*/
        for (int k = 0; k < 6; k++) {
            float t = (float)k / 6.0f * MX_TAU;
            float nx = cosf(t), ny = sinf(t);
            float dline = fabsf(dx * 2.0f * nx + dy * 2.0f * ny - 0.4f);
            if (r < 0.80f) a += smoothstepf(0.02f, 0.0f, dline) * 0.8f;
        }
        rgba c = {1, 1, 1, clampf(a, 0, 1)};
        put(L, x, y, c);
    }
}

static void gen_shadow(int L) {
    FOR_PIXELS {
        UV;
        float d = hypotf(u - 0.5f, v - 0.5f) * 2.0f;
        float a = smoothstepf(1.0f, 0.2f, d) * 0.85f;
        rgba c = {0, 0, 0, a};
        put(L, x, y, c);
    }
}

static void gen_flame(int L) {
    FOR_PIXELS {
        UV;
        float dx = (u - 0.5f) * 2.0f;
        float h = 1.0f - v; /*0 bottom .. 1 top*/
        float width = (1.0f - h) * 0.9f * (0.8f + 0.2f * vnoise(u, v, 8, 361u));
        float core = clampf(1.0f - fabsf(dx) / fmaxf(width, 0.01f), 0, 1);
        float a = core * smoothstepf(1.0f, 0.6f, h) * smoothstepf(0.0f, 0.15f, h);
        rgba c = {1, 1, 1, clampf(a * 1.3f, 0, 1)};
        put(L, x, y, c);
    }
}

/*Leaves of many sizes around the centre, the ones in front lighter.*/
static void gen_leaves(int L) {
    enum { N = 46 };
    float px[N], py[N], ca[N], sa[N], sz[N];
    for (int i = 0; i < N; i++) {
        uint32_t h = hash_u32((uint32_t)i * 991u + 17u);
        float r = sqrtf(hash1f(h)) * 0.36f, a = hash1f(h * 3u) * MX_TAU, t = a + (hash1f(h * 5u) - 0.5f) * 1.8f;
        px[i] = 0.5f + cosf(a) * r;
        py[i] = 0.5f + sinf(a) * r;
        ca[i] = cosf(t);
        sa[i] = sinf(t);
        sz[i] = 0.075f + 0.045f * hash1f(h * 7u);
    }
    FOR_PIXELS {
        UV;
        rgba c = {0.42f, 0.50f, 0.34f, 0};
        float ht = 0.3f;
        for (int i = 0; i < N; i++) {
            float dx = u - px[i], dy = v - py[i];
            float a = (dx * ca[i] + dy * sa[i]) / sz[i], b = (dy * ca[i] - dx * sa[i]) / sz[i];
            if (a < -1 || a > 1) continue;
            float w = 0.46f * (1.0f - a * a) * (1.0f - 0.35f * a); /*pointed oval*/
            if (fabsf(b) > w) continue;
            float k = 0.50f + 0.48f * (float)i / N;
            float vein = smoothstepf(0.07f, 0.0f, fabsf(b)) * 0.14f;
            k *= 0.88f + 0.16f * (b / w) + vein;
            rgba lf = {k * 0.88f, k, k * 0.62f, 1};
            c = lf;
            ht = 0.35f + 0.6f * (float)i / N;
        }
        puth(L, x, y, c, ht, 0.6f);
    }
}

/*Blades growing from the lower edge (v = 0), bending as they rise.*/
static void gen_blades(int L) {
    enum { N = 26 };
    FOR_PIXELS {
        UV;
        rgba c = {0.45f, 0.58f, 0.25f, 0};
        for (int i = 0; i < N; i++) {
            uint32_t h = hash_u32((uint32_t)i * 613u + 5u);
            float hgt = 0.45f + 0.53f * hash1f(h * 3u);
            float t = v / hgt;
            if (t > 1) continue;
            float bx = 0.16f + 0.68f * ((float)i + hash1f(h)) / N, lean = (hash1f(h * 5u) - 0.5f) * 0.42f;
            float mid = bx + lean * t * t, w = 0.027f * (1.0f - t * t * 0.96f);
            float d = fabsf(u - mid);
            if (d > w) continue;
            float k = (0.70f + 0.30f * t) * (0.82f + 0.22f * hash1f(h * 7u)) * (1.0f - 0.15f * d / w);
            rgba bl = {k * 0.80f, k, k * 0.42f, 1};
            c = bl;
        }
        puth(L, x, y, c, 0.7f, 0.7f);
    }
}

static void gen_flower(int L) {
    FOR_PIXELS {
        UV;
        float dx = (u - 0.5f) * 2.0f, dy = (v - 0.5f) * 2.0f, r = hypotf(dx, dy), a = atan2f(dy, dx);
        float pet = 0.55f + 0.38f * fabsf(cosf(a * 2.5f));
        rgba c = {0.9f, 0.9f, 0.9f, r < pet ? 1.0f : 0.0f};
        float k = 0.70f + 0.30f * r / pet;
        c.r = c.g = c.b = k;
        if (r < 0.24f) { c.r = 1.0f; c.g = 0.82f; c.b = 0.25f; }
        puth(L, x, y, c, 0.7f, 0.6f);
    }
}

/* ------------------------------------------------------------------ */

typedef struct { void (*fn)(int); float relief; } Gen;

/*relief: how strongly the height bends the light*/
static const Gen GENS[MAT_COUNT] = {
    [MAT_WHITE] = {gen_white, 0},         [MAT_FLAGSTONE] = {gen_flagstone, 2.4f},
    [MAT_BRICK] = {gen_brick, 3.0f},      [MAT_WALL_TOP] = {gen_wall_top, 1.4f},
    [MAT_ROCK] = {gen_rock, 4.0f},        [MAT_COBBLE] = {gen_cobble, 2.6f},
    [MAT_GRASS] = {gen_grass, 1.6f},      [MAT_PLANK] = {gen_plank, 1.8f},
    [MAT_WATER] = {gen_water, 1.4f},      [MAT_LAVA] = {gen_lava, 3.0f},
    [MAT_ICE] = {gen_ice, 1.2f},          [MAT_SAND] = {gen_sand, 1.8f},
    [MAT_ASH] = {gen_ash, 1.8f},          [MAT_MUD] = {gen_mud, 2.0f},
    [MAT_MARBLE] = {gen_marble, 1.0f},    [MAT_OBSIDIAN] = {gen_obsidian, 2.6f},
    [MAT_GOLD_VEIN] = {gen_gold_vein, 3.0f}, [MAT_CRYSTAL] = {gen_crystal, 1.0f},
    [MAT_MUSHROOM] = {gen_mushroom, 1.0f}, [MAT_DOOR] = {gen_door, 1.8f},
    [MAT_IRON] = {gen_iron, 1.2f},        [MAT_TRAP] = {gen_trap, 2.0f},
    [MAT_STAIRS] = {gen_stairs, 1.4f},    [MAT_SKIN] = {gen_skin, 0.4f},
    [MAT_CLOTH] = {gen_cloth, 1.0f},      [MAT_LEATHER] = {gen_leather, 1.0f},
    [MAT_METAL] = {gen_metal, 0.7f},      [MAT_BONE] = {gen_bone, 1.0f},
    [MAT_SCALES] = {gen_scales, 2.2f},    [MAT_FUR] = {gen_fur, 1.6f},
    [MAT_SLIME] = {gen_slime, 1.4f},      [MAT_BARK] = {gen_bark, 2.6f},
    [MAT_LEAF] = {gen_leaf, 2.4f},        [MAT_GLOW] = {gen_glow, 0},
    [MAT_SPARK] = {gen_spark, 0},         [MAT_RUNE] = {gen_rune, 0},
    [MAT_SHADOW] = {gen_shadow, 0},       [MAT_DIRT] = {gen_dirt, 1.8f},
    [MAT_ROOF] = {gen_roof, 2.6f},        [MAT_GOLD] = {gen_gold, 2.0f},
    [MAT_PAPER] = {gen_paper, 0.4f},      [MAT_FLAME] = {gen_flame, 0},
    [MAT_PLASTER] = {gen_plaster, 1.0f},  [MAT_TIMBER] = {gen_timber, 1.6f},
    [MAT_THATCH] = {gen_thatch, 2.0f},    [MAT_MOSS] = {gen_moss, 2.2f},
    [MAT_LEAVES] = {gen_leaves, 1.6f},    [MAT_BLADES] = {gen_blades, 0},
    [MAT_FLOWER] = {gen_flower, 0},
};

/*Normals from the relief, into the surface array.*/
static void finish_layer(int L, float relief) {
    uint8_t *p = g_surf + (size_t)L * TS * TS * 4;
    for (int y = 0; y < TS; y++)
        for (int x = 0; x < TS; x++, p += 4) {
            int xl = (x + TS - 1) % TS, xr = (x + 1) % TS, yu = (y + TS - 1) % TS, yd = (y + 1) % TS;
            float k = relief * (float)TS / 128.0f;
            float dx = (t_h[y * TS + xl] - t_h[y * TS + xr]) * k, dy = (t_h[yu * TS + x] - t_h[yd * TS + x]) * k;
            float l = 1.0f / sqrtf(dx * dx + dy * dy + 1.0f);
            p[0] = (uint8_t)((dx * l * 0.5f + 0.5f) * 255.0f + 0.5f);
            p[1] = (uint8_t)((dy * l * 0.5f + 0.5f) * 255.0f + 0.5f);
            p[2] = (uint8_t)(t_h[y * TS + x] * 255.0f + 0.5f);
            p[3] = (uint8_t)(t_ro[y * TS + x] * 255.0f + 0.5f);
        }
}

static pthread_mutex_t g_next_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_next;

static void *gen_worker(void *arg) {
    (void)arg;
    t_h = malloc(sizeof(float) * TS * TS);
    t_ro = malloc(sizeof(float) * TS * TS);
    while (t_h && t_ro) {
        pthread_mutex_lock(&g_next_lock);
        int L = g_next < MAT_COUNT ? g_next++ : -1;
        pthread_mutex_unlock(&g_next_lock);
        if (L < 0) break;
        (GENS[L].fn ? GENS[L].fn : gen_white)(L);
        finish_layer(L, GENS[L].relief);
    }
    free(t_h);
    free(t_ro);
    t_h = t_ro = NULL;
    return NULL;
}

uint8_t *textures_generate(uint8_t **surface) {
    size_t bytes = (size_t)MAT_COUNT * TS * TS * 4;
    g_buf = calloc(1, bytes);
    g_surf = calloc(1, bytes);
    *surface = g_surf;
    if (!g_buf || !g_surf) {
        free(g_buf);
        free(g_surf);
        return NULL;
    }
    g_next = 0;
    pthread_t th[7];
    int n = 0;
    while (n < 7 && pthread_create(&th[n], NULL, gen_worker, NULL) == 0) n++;
    gen_worker(NULL);
    for (int i = 0; i < n; i++) pthread_join(th[i], NULL);
    return g_buf;
}

/*How shiny each surface is: specular strength (0 = matte) and roughness
 * (0 = mirror, 1 = rough). Wet, polished and metallic materials stand
 * out under torches; stone, cloth and soil stay matte.*/
void textures_material_params(float *out, int max_materials) {
    static float params[MAT_COUNT][2];
    static int done;
    if (!done) {
        done = 1;
        for (int m = 0; m < MAT_COUNT; m++) {
            params[m][0] = 0.08f;
            params[m][1] = 0.8f;
        }
        static const struct { int m; float spec, rough; } shiny[] = {
            {MAT_WATER, 0.9f, 0.18f},   {MAT_LAVA, 0.3f, 0.45f},    {MAT_ICE, 0.7f, 0.22f},
            {MAT_MARBLE, 0.45f, 0.32f}, {MAT_OBSIDIAN, 0.6f, 0.2f}, {MAT_GOLD_VEIN, 0.5f, 0.35f},
            {MAT_CRYSTAL, 0.8f, 0.2f},  {MAT_IRON, 0.55f, 0.38f},   {MAT_METAL, 0.7f, 0.3f},
            {MAT_GOLD, 0.8f, 0.28f},    {MAT_SLIME, 0.6f, 0.25f},   {MAT_SCALES, 0.35f, 0.4f},
            {MAT_MUD, 0.12f, 0.6f},      {MAT_SKIN, 0.12f, 0.6f},    {MAT_LEATHER, 0.15f, 0.55f},
            {MAT_FLAGSTONE, 0.1f, 0.7f}, {MAT_COBBLE, 0.1f, 0.7f},  {MAT_BONE, 0.12f, 0.6f},
            {MAT_DOOR, 0.1f, 0.65f},    {MAT_PLANK, 0.08f, 0.7f},
            {MAT_GRASS, 0.03f, 0.9f},   {MAT_LEAF, 0.05f, 0.7f},    {MAT_LEAVES, 0.05f, 0.7f},
            {MAT_BLADES, 0.03f, 0.8f},  {MAT_MOSS, 0.03f, 0.9f},    {MAT_PLASTER, 0.05f, 0.8f},
            {MAT_THATCH, 0.03f, 0.9f},  {MAT_CLOTH, 0.04f, 0.85f},  {MAT_FUR, 0.06f, 0.75f},
            {MAT_DIRT, 0.04f, 0.85f},   {MAT_BARK, 0.04f, 0.85f},
        };
        for (size_t i = 0; i < sizeof(shiny) / sizeof(shiny[0]); i++) {
            params[shiny[i].m][0] = shiny[i].spec;
            params[shiny[i].m][1] = shiny[i].rough;
        }
    }
    for (int m = 0; m < max_materials; m++) {
        out[m * 2] = m < MAT_COUNT ? params[m][0] : 0.0f;
        out[m * 2 + 1] = m < MAT_COUNT ? params[m][1] : 1.0f;
    }
}
