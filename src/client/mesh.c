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

#include "mesh.h"
#include <stdlib.h>
#include <string.h>

uint32_t col_scale(uint32_t c, float s) {
    uint32_t r = 0;
    for (int i = 0; i < 3; i++) {
        float v = (float)((c >> (i * 8)) & 255) * s;
        uint32_t u = (uint32_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
        r |= u << (i * 8);
    }
    return r | (c & 0xFF000000u);
}

uint32_t col_mix(uint32_t a, uint32_t b, float t) {
    uint32_t r = 0;
    for (int i = 0; i < 4; i++) {
        float ca = (float)((a >> (i * 8)) & 255), cb = (float)((b >> (i * 8)) & 255);
        float v = ca + (cb - ca) * t;
        uint32_t u = (uint32_t)(v < 0 ? 0 : (v > 255 ? 255 : v + 0.5f));
        r |= u << (i * 8);
    }
    return r;
}

uint32_t col_hsv(float h, float s, float v, uint8_t a) {
    h = h - floorf(h);
    float r, g, b;
    int i = (int)(h * 6.0f);
    float f = h * 6.0f - (float)i;
    float p = v * (1 - s), q = v * (1 - f * s), t = v * (1 - (1 - f) * s);
    switch (i % 6) {
    case 0: r = v; g = t; b = p; break;
    case 1: r = q; g = v; b = p; break;
    case 2: r = p; g = v; b = t; break;
    case 3: r = p; g = q; b = v; break;
    case 4: r = t; g = p; b = v; break;
    default: r = v; g = p; b = q; break;
    }
    return RGBA8((int)(r * 255), (int)(g * 255), (int)(b * 255), a);
}

void mesh_reset(Mesh *m) { m->n = 0; }

void mesh_free(Mesh *m) {
    free(m->v);
    m->v = NULL;
    m->n = m->cap = 0;
}

SVert *mesh_alloc(Mesh *m, uint32_t n) {
    if (m->n + n > m->cap) {
        uint32_t nc = m->cap ? m->cap : 4096;
        while (nc < m->n + n) nc *= 2;
        SVert *nv = realloc(m->v, (size_t)nc * sizeof(SVert));
        if (!nv) return NULL;
        m->v = nv;
        m->cap = nc;
    }
    SVert *r = m->v + m->n;
    m->n += n;
    return r;
}

void mesh_append(Mesh *dst, const Mesh *src) {
    if (!src->n) return;
    SVert *d = mesh_alloc(dst, src->n);
    if (d) memcpy(d, src->v, (size_t)src->n * sizeof(SVert));
}

static inline void sv_set(SVert *s, v3 p, v3 n, float u, float v, const Mat *mt, uint32_t col, float cut) {
    s->pos[0] = p.x; s->pos[1] = p.y; s->pos[2] = p.z;
    s->nrm[0] = n.x; s->nrm[1] = n.y; s->nrm[2] = n.z;
    s->uv[0] = u; s->uv[1] = v;
    s->layer = s->layer2 = (float)mt->layer;
    s->blend = 0;
    s->glow = mt->glow;
    s->flags = (float)(mt->flags | (cut > 0.5f ? SV_CUT : 0));
    memcpy(s->col, &col, 4);
}

void mesh_tri(Mesh *m, v3 a, v3 b, v3 c, float ua, float va, float ub, float vb, float uc, float vc,
              v3 n, const Mat *mt) {
    SVert *s = mesh_alloc(m, 3);
    if (!s) return;
    sv_set(&s[0], a, n, ua, va, mt, mt->col, 0);
    sv_set(&s[1], b, n, ub, vb, mt, mt->col, 0);
    sv_set(&s[2], c, n, uc, vc, mt, mt->col, 0);
}

void mesh_quad_c(Mesh *m, v3 p0, v3 p1, v3 p2, v3 p3, v3 n, const Mat *mt,
                 float u0, float v0, float u1, float v1, const uint32_t cols[4], const float cut[4]) {
    SVert *s = mesh_alloc(m, 6);
    if (!s) return;
    static const float zc[4] = {0, 0, 0, 0};
    if (!cut) cut = zc;
    uint32_t c[4];
    for (int i = 0; i < 4; i++) c[i] = cols ? cols[i] : mt->col;
    sv_set(&s[0], p0, n, u0, v0, mt, c[0], cut[0]);
    sv_set(&s[1], p1, n, u1, v0, mt, c[1], cut[1]);
    sv_set(&s[2], p2, n, u1, v1, mt, c[2], cut[2]);
    sv_set(&s[3], p0, n, u0, v0, mt, c[0], cut[0]);
    sv_set(&s[4], p2, n, u1, v1, mt, c[2], cut[2]);
    sv_set(&s[5], p3, n, u0, v1, mt, c[3], cut[3]);
}

void mesh_quad(Mesh *m, v3 p0, v3 p1, v3 p2, v3 p3, v3 n, const Mat *mt,
               float u0, float v0, float u1, float v1) {
    mesh_quad_c(m, p0, p1, p2, p3, n, mt, u0, v0, u1, v1, NULL, NULL);
}

void mesh_box(Mesh *m, v3 c, v3 h, m3 r, const Mat *mt) {
    /*face: normal, then the 4 corners (CCW from outside)*/
    static const float F[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    static const float C[6][4][3] = {
        {{1, -1, 1}, {1, -1, -1}, {1, 1, -1}, {1, 1, 1}},
        {{-1, -1, -1}, {-1, -1, 1}, {-1, 1, 1}, {-1, 1, -1}},
        {{-1, 1, 1}, {1, 1, 1}, {1, 1, -1}, {-1, 1, -1}},
        {{-1, -1, -1}, {1, -1, -1}, {1, -1, 1}, {-1, -1, 1}},
        {{-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}},
        {{1, -1, -1}, {-1, -1, -1}, {-1, 1, -1}, {1, 1, -1}},
    };
    float us = mt->uvs;
    for (int f = 0; f < 6; f++) {
        v3 p[4];
        for (int k = 0; k < 4; k++) {
            v3 lp = v3m(C[f][k][0] * h.x, C[f][k][1] * h.y, C[f][k][2] * h.z);
            p[k] = v3add(c, m3apply(r, lp));
        }
        v3 n = m3apply(r, v3m(F[f][0], F[f][1], F[f][2]));
        /*UV extent from the face size (texel density)*/
        float sw, sh;
        if (f < 2) { sw = h.z; sh = h.y; }
        else if (f < 4) { sw = h.x; sh = h.z; }
        else { sw = h.x; sh = h.y; }
        mesh_quad(m, p[0], p[1], p[2], p[3], n, mt, 0, 0, 2 * sw * us, 2 * sh * us);
    }
}

void mesh_limb(Mesh *m, v3 pivot, float hx, float len, float hz, m3 r, const Mat *mt) {
    v3 off = m3apply(r, v3m(0, -len * 0.5f, 0));
    mesh_box(m, v3add(pivot, off), v3m(hx, len * 0.5f, hz), r, mt);
}

void mesh_prism(Mesh *m, v3 b, float rb, float rt, float h, int sides, m3 r, const Mat *mt, bool caps) {
    if (sides < 3) sides = 3;
    if (sides > 16) sides = 16;
    v3 top = v3add(b, m3apply(r, v3m(0, h, 0)));
    for (int i = 0; i < sides; i++) {
        float a0 = MX_TAU * (float)i / (float)sides, a1 = MX_TAU * (float)(i + 1) / (float)sides;
        v3 d0 = v3m(cosf(a0), 0, sinf(a0)), d1 = v3m(cosf(a1), 0, sinf(a1));
        v3 b0 = v3add(b, m3apply(r, v3scale(d0, rb))), b1 = v3add(b, m3apply(r, v3scale(d1, rb)));
        float am = (a0 + a1) * 0.5f;
        float slope = (rb - rt) / (h > 1e-4f ? h : 1e-4f);
        v3 n = v3norm(m3apply(r, v3m(cosf(am), slope, sinf(am))));
        float u0 = (float)i / (float)sides, u1 = (float)(i + 1) / (float)sides;
        if (rt <= 1e-4f) {
            mesh_tri(m, b1, b0, top, u1, 0, u0, 0, (u0 + u1) * 0.5f, h * mt->uvs, n, mt);
        } else {
            v3 t0 = v3add(top, m3apply(r, v3scale(d0, rt))), t1 = v3add(top, m3apply(r, v3scale(d1, rt)));
            mesh_quad(m, b1, b0, t0, t1, n, mt, u1, 0, u0, h * mt->uvs);
        }
        if (caps) {
            v3 dn = m3apply(r, v3m(0, -1, 0));
            mesh_tri(m, b0, b1, b, 0, 0, 1, 0, 0.5f, 0.5f, dn, mt);
            if (rt > 1e-4f) {
                v3 t0 = v3add(top, m3apply(r, v3scale(d0, rt))), t1 = v3add(top, m3apply(r, v3scale(d1, rt)));
                v3 up = m3apply(r, v3m(0, 1, 0));
                mesh_tri(m, t1, t0, top, 0, 0, 1, 0, 0.5f, 0.5f, up, mt);
            }
        }
    }
}

/* ------------------------------ smooth ------------------------------- */

static void put_grid(Mesh *m, const v3 *P, const v3 *N, const float *U, const float *V, const uint32_t *C, const float *G,
                     int cols, int rows, const Mat *mt) {
    /*cols+1 x rows+1 points; quads (i, j) .. (i+1, j+1)*/
    SVert *s = mesh_alloc(m, (uint32_t)(cols * rows * 6));
    if (!s) return;
    int w = cols + 1;
    Mat t = *mt;
    for (int j = 0; j < rows; j++)
        for (int i = 0; i < cols; i++) {
            int q[6] = {j * w + i, j * w + i + 1, (j + 1) * w + i + 1, j * w + i, (j + 1) * w + i + 1, (j + 1) * w + i};
            for (int k = 0; k < 6; k++, s++) {
                int a = q[k];
                if (G) t.glow = G[a / w];
                sv_set(s, P[a], N[a], U[a], V[a], &t, C ? C[a / w] : mt->col, 0);
            }
        }
}

void mesh_ellipsoid(Mesh *m, v3 c, v3 r, m3 rot, const Mat *mt, int seg, int rings) {
    if (seg > LOFT_MAX_SIDES) seg = LOFT_MAX_SIDES;
    if (rings > 16) rings = 16;
    v3 P[(LOFT_MAX_SIDES + 1) * 17], N[(LOFT_MAX_SIDES + 1) * 17];
    float U[(LOFT_MAX_SIDES + 1) * 17], V[(LOFT_MAX_SIDES + 1) * 17];
    float us = mt->uvs * 3.0f * (r.x + r.z), vs = mt->uvs * 3.0f * r.y;
    for (int j = 0; j <= rings; j++) {
        float a = MX_PI * (float)j / (float)rings - MX_PI * 0.5f, cy = sinf(a), cr = cosf(a);
        for (int i = 0; i <= seg; i++) {
            float b = MX_TAU * (float)i / (float)seg;
            v3 d = v3m(cosf(b) * cr, cy, -sinf(b) * cr);
            int k = j * (seg + 1) + i;
            P[k] = v3add(c, m3apply(rot, v3m(d.x * r.x, d.y * r.y, d.z * r.z)));
            N[k] = v3norm(m3apply(rot, v3m(d.x / r.x, d.y / r.y, d.z / r.z)));
            U[k] = (float)i / (float)seg * us;
            V[k] = (float)j / (float)rings * vs;
        }
    }
    put_grid(m, P, N, U, V, NULL, NULL, seg, rings, mt);
}

float noise3(float x, float y, float z, uint32_t seed) {
    int xi = (int)floorf(x), yi = (int)floorf(y), zi = (int)floorf(z);
    float f[3] = {x - (float)xi, y - (float)yi, z - (float)zi};
    for (int i = 0; i < 3; i++) f[i] = f[i] * f[i] * (3 - 2 * f[i]);
    float s = 0;
    for (int k = 0; k < 8; k++) {
        int a = k & 1, b = (k >> 1) & 1, c = k >> 2;
        uint32_t h = hash_u32((uint32_t)(xi + a) * 73856093u ^ (uint32_t)(yi + b) * 19349663u ^ (uint32_t)(zi + c) * 83492791u ^ seed);
        s += (float)(h & 0xFFFF) / 32767.5f * (a ? f[0] : 1 - f[0]) * (b ? f[1] : 1 - f[1]) * (c ? f[2] : 1 - f[2]);
    }
    return s - 1.0f;
}

void mesh_blob(Mesh *m, v3 c, v3 r, m3 rot, float amp, float freq, uint32_t seed, const Mat *mt, int seg, int rings) {
    if (seg > LOFT_MAX_SIDES) seg = LOFT_MAX_SIDES;
    if (rings > 16) rings = 16;
    int w = seg + 1;
    v3 P[(LOFT_MAX_SIDES + 1) * 17], N[(LOFT_MAX_SIDES + 1) * 17];
    float U[(LOFT_MAX_SIDES + 1) * 17], V[(LOFT_MAX_SIDES + 1) * 17];
    float so = (float)(seed & 255) * 1.7f;
    float us = roundf(fmaxf(1.0f, mt->uvs * 3.0f * (r.x + r.z))), vs = mt->uvs * 3.0f * r.y;
    for (int j = 0; j <= rings; j++) {
        float a = MX_PI * (float)j / (float)rings - MX_PI * 0.5f, cy = sinf(a), cr = cosf(a);
        for (int i = 0; i <= seg; i++) {
            float b = MX_TAU * (float)(i % seg) / (float)seg;
            v3 d = v3m(cosf(b) * cr, cy, -sinf(b) * cr);
            float k = 1.0f + amp * noise3(d.x * freq + so, d.y * freq, d.z * freq, seed) +
                      amp * 0.4f * noise3(d.x * freq * 2.3f, d.y * freq * 2.3f + so, d.z * freq * 2.3f, seed + 9u);
            int q = j * w + i;
            P[q] = v3add(c, m3apply(rot, v3m(d.x * r.x * k, d.y * r.y * k, d.z * r.z * k)));
            U[q] = (float)i / (float)seg * us;
            V[q] = (float)j / (float)rings * vs;
        }
    }
    for (int j = 0; j <= rings; j++)
        for (int i = 0; i <= seg; i++) {
            v3 out = v3sub(P[j * w + i], c);
            if (j == 0 || j == rings) { N[j * w + i] = v3norm(out); continue; }
            v3 du = v3sub(P[j * w + (i < seg ? i + 1 : 1)], P[j * w + (i ? i - 1 : seg - 1)]);
            v3 dv = v3sub(P[(j + 1) * w + i], P[(j - 1) * w + i]), n = v3norm(v3cross(du, dv));
            N[j * w + i] = v3dot(n, out) < 0 ? v3scale(n, -1.0f) : n;
        }
    put_grid(m, P, N, U, V, NULL, NULL, seg, rings, mt);
}

void mesh_loft(Mesh *m, const LoftRing *r, int n, int sides, const Mat *mt, int caps, float urep) {
    if (n < 2) return;
    if (n > LOFT_MAX_RINGS) n = LOFT_MAX_RINGS;
    if (sides > LOFT_MAX_SIDES) sides = LOFT_MAX_SIDES;
    enum { W = LOFT_MAX_SIDES + 1 };
    static _Thread_local v3 P[W * LOFT_MAX_RINGS], N[W * LOFT_MAX_RINGS];
    static _Thread_local float U[W * LOFT_MAX_RINGS], V[W * LOFT_MAX_RINGS];
    uint32_t C[LOFT_MAX_RINGS];
    float G[LOFT_MAX_RINGS];
    int w = sides + 1;
    float len = 0;
    for (int j = 0; j < n; j++) {
        if (j) len += v3len(v3sub(r[j].c, r[j - 1].c));
        C[j] = r[j].col;
        G[j] = r[j].glow > 0 ? r[j].glow : mt->glow;
        for (int i = 0; i <= sides; i++) {
            float a = MX_TAU * (float)i / (float)sides, x = cosf(a), z = sinf(a);
            if (r[j].sq > 0) { /*towards a rounded square*/
                float k = 1.0f / powf(powf(fabsf(x), 5.0f) + powf(fabsf(z), 5.0f), 0.2f);
                k = 1.0f + (k - 1.0f) * r[j].sq;
                x *= k;
                z *= k;
            }
            P[j * w + i] = v3add(r[j].c, v3add(v3scale(r[j].ax, x * r[j].rx), v3scale(r[j].az, z * r[j].rz)));
            U[j * w + i] = (float)i / (float)sides * urep;
            V[j * w + i] = len * mt->uvs;
        }
    }
    for (int j = 0; j < n; j++) {
        int j0 = j ? j - 1 : 0, j1 = j < n - 1 ? j + 1 : n - 1;
        for (int i = 0; i <= sides; i++) {
            int i0 = i ? i - 1 : sides - 1, i1 = i < sides ? i + 1 : 1;
            v3 du = v3sub(P[j * w + i1], P[j * w + i0]), dv = v3sub(P[j1 * w + i], P[j0 * w + i]);
            v3 nn = v3cross(dv, du), out = v3sub(P[j * w + i], r[j].c);
            if (v3dot(nn, nn) < 1e-14f) nn = v3dot(out, out) > 1e-12f ? out : v3sub(r[j1].c, r[j0].c);
            nn = v3norm(nn);
            N[j * w + i] = v3dot(nn, out) < -1e-5f ? v3scale(nn, -1.0f) : nn;
        }
    }
    put_grid(m, P, N, U, V, C, G, sides, n - 1, mt);
    for (int e = 0; e < 2; e++) {
        if (!(caps & (1 << e))) continue;
        int j = e ? n - 1 : 0;
        v3 nn = v3norm(e ? v3sub(r[n - 1].c, r[n - 2].c) : v3sub(r[0].c, r[1].c));
        Mat t = *mt;
        t.col = C[j];
        t.glow = G[j];
        for (int i = 0; i < sides; i++) {
            v3 a = P[j * w + i], b = P[j * w + i + 1];
            mesh_tri(m, e ? a : b, e ? b : a, r[j].c, 0, 0, 0.3f, 0, 0.15f, 0.3f, nn, &t);
        }
    }
}

void mesh_tube(Mesh *m, const v3 *p, const float *rad, int n, int sides, v3 side, float flat, const Mat *mt, int caps) {
    LoftRing r[LOFT_MAX_RINGS];
    if (n > LOFT_MAX_RINGS) n = LOFT_MAX_RINGS;
    v3 sd = side;
    float rmax = 0;
    for (int i = 0; i < n; i++) {
        v3 t = v3norm(v3sub(p[i < n - 1 ? i + 1 : i], p[i ? i - 1 : 0]));
        sd = v3sub(sd, v3scale(t, v3dot(sd, t)));
        if (v3dot(sd, sd) < 1e-6f) sd = v3cross(t, fabsf(t.y) < 0.9f ? v3m(0, 1, 0) : v3m(1, 0, 0));
        sd = v3norm(sd);
        r[i].c = p[i];
        r[i].ax = sd;
        r[i].az = v3cross(sd, t);
        r[i].rx = rad[i];
        r[i].rz = rad[i] * flat;
        r[i].sq = 0;
        r[i].col = mt->col;
        r[i].glow = 0;
        rmax = fmaxf(rmax, rad[i]);
    }
    float urep = fmaxf(1.0f, roundf(rmax * 6.28f * mt->uvs));
    mesh_loft(m, r, n, sides, mt, caps, urep);
}

void mesh_lathe(Mesh *m, v3 base, const float (*prof)[2], int n, int sides, m3 rot, float s, const Mat *mt) {
    LoftRing r[LOFT_MAX_RINGS];
    if (n > LOFT_MAX_RINGS) n = LOFT_MAX_RINGS;
    v3 ax = m3apply(rot, v3m(1, 0, 0)), az = m3apply(rot, v3m(0, 0, -1));
    float rmax = 0;
    for (int i = 0; i < n; i++) {
        r[i].c = v3add(base, m3apply(rot, v3m(0, prof[i][1] * s, 0)));
        r[i].ax = ax;
        r[i].az = az;
        r[i].rx = r[i].rz = fmaxf(prof[i][0] * s, 1e-4f);
        r[i].sq = 0;
        r[i].col = mt->col;
        r[i].glow = 0;
        rmax = fmaxf(rmax, r[i].rx);
    }
    mesh_loft(m, r, n, sides, mt, 0, fmaxf(1.0f, roundf(rmax * 6.28f * mt->uvs)));
}

void mesh_rbox(Mesh *m, v3 c, v3 h, float b, m3 r, const Mat *mt) {
    /*three slabs' worth of faces, joined by the bevels: 26 facets*/
    b = fminf(b, 0.95f * fminf(h.x, fminf(h.y, h.z)));
    v3 in = v3m(h.x - b, h.y - b, h.z - b);
    static const int F[6][3] = {{0, 1, 2}, {0, -1, 2}, {1, 1, 0}, {1, -1, 0}, {2, 1, 1}, {2, -1, 1}};
    float H[3] = {h.x, h.y, h.z}, I[3] = {in.x, in.y, in.z};
#define PT(x, y, z) v3add(c, m3apply(r, v3m(x, y, z)))
    for (int f = 0; f < 6; f++) {
        int a = F[f][0], sg = F[f][1], u = (a + 1) % 3, w = (a + 2) % 3;
        v3 p[4];
        static const int Q[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
        for (int k = 0; k < 4; k++) {
            float q[3];
            int kk = sg > 0 ? k : 3 - k;
            q[a] = H[a] * (float)sg;
            q[u] = I[u] * (float)Q[kk][0];
            q[w] = I[w] * (float)Q[kk][1];
            p[k] = PT(q[0], q[1], q[2]);
        }
        float nn[3] = {0, 0, 0};
        nn[a] = (float)sg;
        mesh_quad(m, p[0], p[1], p[2], p[3], m3apply(r, v3m(nn[0], nn[1], nn[2])), mt, 0, 0, 2 * I[u] * mt->uvs, 2 * I[w] * mt->uvs);
    }
    /*edges*/
    for (int a = 0; a < 3; a++) {
        int u = (a + 1) % 3, w = (a + 2) % 3;
        for (int k = 0; k < 4; k++) {
            float su = (k & 1) ? 1.0f : -1.0f, sw = (k & 2) ? 1.0f : -1.0f;
            float p[4][3];
            for (int e = 0; e < 2; e++) {
                float t = e ? I[a] : -I[a];
                p[e][a] = t; p[e][u] = H[u] * su; p[e][w] = I[w] * sw;
                p[3 - e][a] = t; p[3 - e][u] = I[u] * su; p[3 - e][w] = H[w] * sw;
            }
            float nu[3] = {0, 0, 0}, nw[3] = {0, 0, 0};
            nu[u] = su;
            nw[w] = sw;
            v3 n0 = m3apply(r, v3m(nu[0], nu[1], nu[2])), n1 = m3apply(r, v3m(nw[0], nw[1], nw[2]));
            SVert *s = mesh_alloc(m, 6);
            if (!s) return;
            v3 q[4];
            for (int e = 0; e < 4; e++) q[e] = PT(p[e][0], p[e][1], p[e][2]);
            float L = 2 * I[a] * mt->uvs;
            sv_set(&s[0], q[0], n0, 0, 0, mt, mt->col, 0);
            sv_set(&s[1], q[1], n0, L, 0, mt, mt->col, 0);
            sv_set(&s[2], q[2], n1, L, b, mt, mt->col, 0);
            s[3] = s[0];
            s[4] = s[2];
            sv_set(&s[5], q[3], n1, 0, b, mt, mt->col, 0);
        }
    }
    /*corners*/
    for (int k = 0; k < 8; k++) {
        float sx = (k & 1) ? 1.0f : -1.0f, sy = (k & 2) ? 1.0f : -1.0f, sz = (k & 4) ? 1.0f : -1.0f;
        mesh_tri(m, PT(h.x * sx, in.y * sy, in.z * sz), PT(in.x * sx, h.y * sy, in.z * sz), PT(in.x * sx, in.y * sy, h.z * sz),
                 0, 0, b, 0, 0, b, v3norm(m3apply(r, v3m(sx, sy, sz))), mt);
    }
#undef PT
}

void mesh_billboard(Mesh *m, v3 c, float size, v3 right, v3 up, float rot, const Mat *mt) {
    float cs = cosf(rot) * size, sn = sinf(rot) * size;
    v3 rr = v3add(v3scale(right, cs), v3scale(up, sn));
    v3 uu = v3add(v3scale(up, cs), v3scale(right, -sn));
    v3 p0 = v3sub(v3sub(c, rr), uu), p1 = v3sub(v3add(c, rr), uu);
    v3 p2 = v3add(v3add(c, rr), uu), p3 = v3add(v3sub(c, rr), uu);
    v3 n = v3norm(v3cross(right, up));
    mesh_quad(m, p0, p1, p2, p3, n, mt, 0, 1, 1, 0);
}

void mesh_decal(Mesh *m, float x, float z, float y, float size, float rot, const Mat *mt) {
    float cs = cosf(rot) * size, sn = sinf(rot) * size;
    v3 a = v3m(x - cs + sn, y, z - sn - cs);
    v3 b = v3m(x + cs + sn, y, z + sn - cs);
    v3 c = v3m(x + cs - sn, y, z + sn + cs);
    v3 d = v3m(x - cs - sn, y, z - sn + cs);
    mesh_quad(m, d, c, b, a, v3m(0, 1, 0), mt, 0, 0, 1, 1);
}
