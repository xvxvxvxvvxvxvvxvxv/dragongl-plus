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
/*World mesh: the tile map turned into a continuous landscape.
 *
 * Tiles are samples, not blocks. "How solid", "how much water" and "which
 * ground" are read between the tiles with a quadratic B-spline, so walls
 * run in curves, pools have shores and one ground melts into the next. A
 * straight wall still stands exactly on the edge of its tiles: what looks
 * free can be walked on.
 *
 *   ground   a quad per tile, 4x4 where something changes, with two
 *            materials blended by their relief (scene.frag)
 *   walls    marching triangles over the 4x4 grid: every piece of contour
 *            is raised along a profile (footing, wall, coping), rock is
 *            pushed about by noise
 *   props    scene_props.c, chosen by a hash of the tile
 *
 * The 300x300 map is split in 16x16 chunks. A chunk is built only when one
 * of its tiles (or a neighbour's) changed, and has a version that tells the
 * backend when to upload it again. Each chunk also records its lights and
 * particle emitters, gathered every frame near the player.*/

#include "scene_internal.h"
#include "scene_props.h"
#include "textures.h"
#include <stdlib.h>
#include <string.h>

#define CH 16
#define NCX ((MAP_WIDTH + CH - 1) / CH)
#define NCY ((MAP_HEIGHT + CH - 1) / CH)
_Static_assert(NCX * NCY <= GFX_MAX_CHUNKS, "one GfxChunk per map chunk");
#define MAX_CHUNK_LIGHTS 48
#define MAX_CHUNK_EMIT 96
#define SURF_Y (-0.07f)   /*surface of water and lava*/

typedef struct {
    Mesh opaque;
    Mesh trans;
    WorldEmitter emit[MAX_CHUNK_EMIT];
    int nemit;
    GfxLight lights[MAX_CHUNK_LIGHTS];
    int nlights;
    bool built;
    bool dirty;
    uint32_t version;
    float x0, z0, x1, z1, y1; /*bounds of the opaque mesh*/
} Chunk;

static Chunk g_chunks[NCY][NCX];
static TileType g_built_map[MAP_HEIGHT][MAP_WIDTH];
static uint32_t g_built_version;
static bool g_town;
static int g_quality = 2;
static uint32_t g_version;
static GfxChunk g_list[NCX * NCY];
static uint32_t g_nlist;
static int g_vis_cx0 = -1, g_vis_cy0, g_vis_cx1, g_vis_cy1;

static const TileType (*M)[MAP_WIDTH];

/*--- The buildings of the village (map_city.c) ---*/
#define MAX_BLD 32
static uint8_t g_bld[MAP_HEIGHT][MAP_WIDTH]; /*index + 1*/
static float g_roof_alpha[MAX_BLD];
static bool g_bld_init;

static void init_buildings(void) {
    if (g_bld_init) return;
    g_bld_init = true;
    for (int i = 0; i < city_building_count() && i < MAX_BLD; i++) {
        CityBuilding b = city_building(i);
        g_roof_alpha[i] = 1;
        for (int y = b.y; y < b.y + b.size; y++)
            for (int x = b.x; x < b.x + b.size; x++)
                if (x >= 0 && y >= 0 && x < MAP_WIDTH && y < MAP_HEIGHT) g_bld[y][x] = (uint8_t)(i + 1);
    }
}

/*Building i stands on this map: its ring of rock is there.*/
static bool building_here(int i) {
    if (!g_town) return false;
    CityBuilding b = city_building(i);
    int e = b.size - 1;
    return M[b.y][b.x] == VOXEL_ROCK && M[b.y + e][b.x] == VOXEL_ROCK && M[b.y][b.x + e] == VOXEL_ROCK && M[b.y + e][b.x + e] == VOXEL_ROCK;
}

bool tile_is_block(TileType t) {
    return t == VOXEL_WALL || t == VOXEL_OBSIDIAN || t == VOXEL_GOLD_VEIN || t == VOXEL_ROCK;
}

bool tile_walkable(TileType t) {
    return !tile_is_block(t);
}

uint32_t crystal_color(TileType t) {
    switch (t) {
    case VOXEL_CRYSTAL_BLUE: return RGBA8(80, 150, 255, 255);
    case VOXEL_CRYSTAL_PURPLE: return RGBA8(190, 80, 255, 255);
    case VOXEL_CRYSTAL_RED: return RGBA8(255, 60, 60, 255);
    case VOXEL_CRYSTAL_GREEN: return RGBA8(60, 255, 110, 255);
    case VOXEL_CRYSTAL_YELLOW: return RGBA8(255, 230, 70, 255);
    case VOXEL_CRYSTAL_ORANGE: return RGBA8(255, 140, 30, 255);
    case VOXEL_CRYSTAL_CYAN: return RGBA8(40, 240, 255, 255);
    case VOXEL_CRYSTAL_WHITE: return RGBA8(235, 240, 255, 255);
    default: return RGBA8(255, 255, 255, 255);
    }
}

/*--- The tile as it is drawn ---*/

/*The village dresses its map up: buildings are models, so the rock they
 * are made of counts as floor; causeways of marble lead over the water to
 * the stairs; the icy rims of the fountains are stone.*/
static TileType T(int x, int y) {
    if (x < 0 || y < 0 || x >= MAP_WIDTH || y >= MAP_HEIGHT) return VOXEL_ROCK;
    TileType t = M[y][x];
    if (!g_town) return t;
    if (g_bld[y][x] && building_here(g_bld[y][x] - 1)) {
        CityBuilding b = city_building(g_bld[y][x] - 1);
        bool ring = x == b.x || y == b.y || x == b.x + b.size - 1 || y == b.y + b.size - 1;
        if (ring) return M[b.y + 1][b.x + 1];
        if (!b.is_temple && t == VOXEL_ASH) return VOXEL_WOOD;
        return t;
    }
    if (t == VOXEL_WATER) {
        int dx = abs(x - MAP_CENTER_X), dy = abs(y - MAP_CENTER_Y);
        if ((dx <= 1 && dy <= 9) || (dy <= 1 && dx <= 9)) return VOXEL_MARBLE;
    }
    if (t == VOXEL_ICE) return VOXEL_MARBLE;
    if (t == VOXEL_MARBLE || t == VOXEL_COBBLE) { /*the square: one paved ring round the fountain, one at the edge*/
        float dx = (float)(x - MAP_CENTER_X), dy = (float)(y - MAP_CENTER_Y), r = sqrtf(dx * dx + dy * dy);
        if (r <= 34.0f && r > 3) return r <= 13.5f ? VOXEL_MARBLE : VOXEL_COBBLE;
    }
    return t;
}

static bool open_at(int x, int y) { return !tile_is_block(T(x, y)); }

/*A block with open ground all around is a column or a boulder.*/
static bool free_standing(int x, int y) {
    if (open_at(x, y)) return false;
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++)
            if ((dx || dy) && !open_at(x + dx, y + dy)) return false;
    return true;
}

static int own_material(TileType t) {
    switch (t) {
    case VOXEL_FLOOR: return MAT_FLAGSTONE;
    case VOXEL_GRASS: return MAT_GRASS;
    case VOXEL_WOOD: return MAT_PLANK;
    case VOXEL_COBBLE: return MAT_COBBLE;
    case VOXEL_ICE: return MAT_ICE;
    case VOXEL_SAND: return MAT_SAND;
    case VOXEL_ASH: return MAT_ASH;
    case VOXEL_MUD: return MAT_MUD;
    case VOXEL_MARBLE: return MAT_MARBLE;
    case VOXEL_MUSHROOM_GLOW: return MAT_MOSS;
    case VOXEL_LAVA: return MAT_OBSIDIAN;
    case VOXEL_WATER: return g_town ? MAT_COBBLE : MAT_SAND;
    default: return -1; /*doors, stairs, traps, crystals: like around them*/
    }
}

static int ground_material(int x, int y) {
    int m = own_material(T(x, y));
    if (m >= 0) return m;
    static const int O[8][2] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}, {-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
    for (int k = 0; k < 8; k++) {
        TileType t = T(x + O[k][0], y + O[k][1]);
        if (t == VOXEL_WATER || t == VOXEL_LAVA) continue;
        m = own_material(t);
        if (m >= 0) return m;
    }
    return MAT_FLAGSTONE;
}

/* ------------------------------ fields ------------------------------- */

/*Laid by hand: such floors meet along a clean line.*/
static bool made_floor(int m) {
    return m == MAT_FLAGSTONE || m == MAT_PLANK || m == MAT_COBBLE || m == MAT_MARBLE;
}

/*What the 3x3 tiles around one tile say.*/
enum { K_BRICK = 0, K_ROCK, K_OBSIDIAN, K_GOLD, NKIND };
typedef struct {
    int x, y;
    uint8_t solid[9], kind[9], water[9], lava[9];
    uint8_t mat[9];     /*ground material, 255 under a wall*/
    int nsolid, nwater, nlava;
    bool one_mat, one_kind;
    uint8_t bridge;     /*corners (bit x + 2 z) where two blocks touch only diagonally*/
} Cell;

/*Per chunk (with a margin): the tiles as drawn, so nothing is asked twice.*/
enum { PAD = 2, CW = CH + 2 * PAD };
typedef struct { uint8_t solid, kind, liquid, mat, tile, lone; } TileInfo;
static TileInfo g_ti[CW][CW];

static void read_tiles(int x0, int y0) {
    for (int j = 0; j < CW; j++)
        for (int i = 0; i < CW; i++) {
            int x = x0 - PAD + i, y = y0 - PAD + j;
            TileInfo *t = &g_ti[j][i];
            TileType v = T(x, y);
            t->tile = v;
            t->lone = free_standing(x, y);
            t->solid = tile_is_block(v) && !t->lone;
            t->kind = v == VOXEL_ROCK ? K_ROCK : v == VOXEL_OBSIDIAN ? K_OBSIDIAN : v == VOXEL_GOLD_VEIN ? K_GOLD : K_BRICK;
            t->liquid = v == VOXEL_WATER ? 1 : v == VOXEL_LAVA ? 2 : 0;
            t->mat = t->solid ? 255 : (uint8_t)ground_material(x, y);
        }
}

static void read_cell(Cell *c, int x, int y, int x0, int y0) {
    memset(c, 0, sizeof(*c));
    c->x = x;
    c->y = y;
    c->one_mat = c->one_kind = true;
    int m0 = -1, k0 = -1;
    for (int k = 0; k < 9; k++) {
        const TileInfo *t = &g_ti[y - y0 + PAD + k / 3 - 1][x - x0 + PAD + k % 3 - 1];
        c->solid[k] = t->solid;
        c->kind[k] = t->kind;
        c->water[k] = t->liquid == 1;
        c->lava[k] = t->liquid == 2;
        c->mat[k] = t->mat;
        c->nsolid += t->solid;
        c->nwater += t->liquid == 1;
        c->nlava += t->liquid == 2;
        if (!t->solid) {
            if (m0 < 0) m0 = t->mat;
            else if (m0 != t->mat) c->one_mat = false;
        } else {
            if (k0 < 0) k0 = t->kind;
            else if (k0 != t->kind) c->one_kind = false;
        }
    }
    for (int k = 0; k < 4; k++) {
        int i = k & 1, j = k >> 1, a = j * 3 + i;
        if ((c->solid[a] && c->solid[a + 4] && !c->solid[a + 1] && !c->solid[a + 3]) ||
            (!c->solid[a] && !c->solid[a + 4] && c->solid[a + 1] && c->solid[a + 3]))
            c->bridge |= (uint8_t)(1 << k);
    }
}

/*Spline weights of the three tiles at f in -0.5 .. 0.5 from the middle one,
 * and their slopes.*/
static inline void spline(float f, float w[3]) {
    w[0] = 0.5f * (0.5f - f) * (0.5f - f);
    w[1] = 0.75f - f * f;
    w[2] = 0.5f * (0.5f + f) * (0.5f + f);
}
static inline void spline_d(float f, float w[3]) {
    w[0] = f - 0.5f;
    w[1] = -2.0f * f;
    w[2] = f + 0.5f;
}
static inline float sample(const uint8_t v[9], const float wx[3], const float wz[3]) {
    float s = 0;
    for (int k = 0; k < 9; k++)
        if (v[k]) s += wx[k % 3] * wz[k / 3];
    return s;
}

/*How solid: the spline, plus a lump where blocks touch only at a corner, so
 * a wall that runs diagonally stays in one piece. The slope goes to g.*/
static float solid_at(const Cell *c, float fx, float fz, const float wx[3], const float wz[3], v3 *g) {
    float s = sample(c->solid, wx, wz);
    for (int k = 0; c->bridge && k < 4; k++) {
        if (!(c->bridge & (1 << k))) continue;
        float dx = fx - ((k & 1) ? 0.5f : -0.5f), dz = fz - ((k & 2) ? 0.5f : -0.5f);
        float q = 1.0f - (dx * dx + dz * dz) / (0.62f * 0.62f);
        if (q <= 0) continue;
        s += 0.20f * q * q;
        if (g) {
            g->x += 0.20f * 2 * q * -2 * dx / (0.62f * 0.62f);
            g->z += 0.20f * 2 * q * -2 * dz / (0.62f * 0.62f);
        }
    }
    return s;
}

/*--- colour of the ground ---*/

static uint32_t ground_tint(int layer, float x, float z) {
    float n = noise3(x * 0.13f, 0.5f, z * 0.13f, 77u), k = noise3(x * 0.45f, 3.5f, z * 0.45f, 78u);
    float b = 0.93f + 0.09f * n + 0.05f * k;
    float r = b, g = b, bl = b;
    if (layer == MAT_GRASS || layer == MAT_MOSS) { /*sunny and lush patches*/
        r = b * (1.0f + 0.16f * n);
        bl = b * (1.0f - 0.10f * n);
    }
    return RGBA8((int)(clampf(r, 0, 1) * 255), (int)(clampf(g, 0, 1) * 255), (int)(clampf(bl, 0, 1) * 255), 255);
}

static void add_light(Chunk *c, v3 p, float r, float g, float b, float radius, float intensity) {
    if (c->nlights >= MAX_CHUNK_LIGHTS) return;
    GfxLight *l = &c->lights[c->nlights++];
    l->pos[0] = p.x; l->pos[1] = p.y; l->pos[2] = p.z; l->pos[3] = radius;
    l->col[0] = r; l->col[1] = g; l->col[2] = b; l->col[3] = intensity;
}

static void add_emit(Chunk *c, int type, v3 p, uint32_t col, float phase) {
    if (c->nemit >= MAX_CHUNK_EMIT) return;
    c->emit[c->nemit++] = (WorldEmitter){type, p, col, phase};
}

static inline void vert(SVert *s, v3 p, v3 n, float u, float v, int l1, int l2, float blend, float glow, int flags, uint32_t c) {
    s->pos[0] = p.x; s->pos[1] = p.y; s->pos[2] = p.z;
    s->nrm[0] = n.x; s->nrm[1] = n.y; s->nrm[2] = n.z;
    s->uv[0] = u; s->uv[1] = v;
    s->layer = (float)l1;
    s->layer2 = (float)l2;
    s->blend = blend;
    s->glow = glow;
    s->flags = (float)flags;
    s->col[0] = (uint8_t)c; s->col[1] = (uint8_t)(c >> 8); s->col[2] = (uint8_t)(c >> 16); s->col[3] = (uint8_t)(c >> 24);
}

/* ------------------------------ ground ------------------------------- */

#define N 4 /*pieces of a tile's side*/
static const float g_uvk[2] = {0.5f, 0.75f};
/*texture repeats per tile: broad patterns for made floors*/
static float ground_uv(int layer) {
    switch (layer) {
    case MAT_COBBLE: case MAT_PLANK: return g_uvk[1];
    default: return g_uvk[0];
    }
}

static float bed_y(float water, float lava) {
    return -0.42f * smoothstepf(0.28f, 0.90f, water) - 0.34f * smoothstepf(0.28f, 0.90f, lava);
}

/*Part of each ground at a point, in w[MAT_COUNT]. Natural grounds meet
 * along wandering borders: the point itself is pushed about by noise, not
 * where one ground fills everything around.*/
static void ground_weights(int cx0, int cy0, float x, float z, float w[MAT_COUNT]) {
    for (int pass = 0; pass < 2; pass++) {
        int tx = (int)floorf(x + 0.5f), ty = (int)floorf(z + 0.5f);
        float wx[3], wz[3], sum = 0, most = 0, wild = 0;
        spline(x - (float)tx, wx);
        spline(z - (float)ty, wz);
        memset(w, 0, sizeof(float) * MAT_COUNT);
        for (int k = 0; k < 9; k++) {
            int i = tx - cx0 + PAD + k % 3 - 1, j = ty - cy0 + PAD + k / 3 - 1;
            if (i < 0 || j < 0 || i >= CW || j >= CW) continue;
            int m = g_ti[j][i].mat;
            if (m != 255) { w[m] += wx[k % 3] * wz[k / 3]; sum += wx[k % 3] * wz[k / 3]; }
        }
        if (sum < 1e-6f) return;
        for (int m = 0; m < MAT_COUNT; m++) {
            if (w[m] <= 0) continue;
            w[m] /= sum;
            most = fmaxf(most, w[m]);
            if (!made_floor(m)) wild += w[m];
        }
        if (pass || most > 0.999f) return;
        float a = 0.42f * fminf(1.0f, wild * 2.0f) * fminf(1.0f, (1.0f - most) * 3.0f);
        if (a < 0.004f) return;
        float ox = noise3(x * 1.3f, 9.5f, z * 1.3f, 31u) + 0.5f * noise3(x * 3.4f, 2.5f, z * 3.4f, 32u);
        float oz = noise3(x * 1.3f, 19.5f, z * 1.3f, 33u) + 0.5f * noise3(x * 3.4f, 12.5f, z * 3.4f, 34u);
        x += ox * a;
        z += oz * a;
    }
}

static void build_ground(Chunk *ck, const Cell *c) {
    float bx = (float)c->x, bz = (float)c->y;
    if (c->nsolid == 9) return;
    if (c->nsolid == 0 && c->one_mat && !c->nwater && !c->nlava) {
        int l = c->mat[4];
        float k = ground_uv(l);
        SVert *s = mesh_alloc(&ck->opaque, 6);
        if (!s) return;
        static const float Q[6][2] = {{-0.5f, 0.5f}, {0.5f, 0.5f}, {0.5f, -0.5f}, {-0.5f, 0.5f}, {0.5f, -0.5f}, {-0.5f, -0.5f}};
        for (int i = 0; i < 6; i++) {
            float x = bx + Q[i][0], z = bz + Q[i][1];
            vert(&s[i], v3m(x, 0, z), v3m(0, 1, 0), x * k, z * k, l, l, 0, 0, 0, ground_tint(l, x, z));
        }
        return;
    }
    float S[N + 1][N + 1], WA[N + 1][N + 1], LA[N + 1][N + 1], Y[N + 1][N + 1], WX[N + 1][3];
    for (int i = 0; i <= N; i++) spline((float)i / N - 0.5f, WX[i]);
    for (int j = 0; j <= N; j++)
        for (int i = 0; i <= N; i++) {
            S[j][i] = c->nsolid ? solid_at(c, (float)i / N - 0.5f, (float)j / N - 0.5f, WX[i], WX[j], NULL) : 0;
            WA[j][i] = c->nwater ? sample(c->water, WX[i], WX[j]) : 0;
            LA[j][i] = c->nlava ? sample(c->lava, WX[i], WX[j]) : 0;
            Y[j][i] = bed_y(WA[j][i], LA[j][i]);
        }
    bool pools = c->nwater || c->nlava, mixed = !c->one_mat || c->mat[4] == 255;
    static float GW[N + 1][N + 1][MAT_COUNT];
    if (mixed)
        for (int j = 0; j <= N; j++)
            for (int i = 0; i <= N; i++)
                ground_weights(c->x / CH * CH, c->y / CH * CH, bx + (float)i / N - 0.5f, bz + (float)j / N - 0.5f, GW[j][i]);
    for (int j = 0; j < N; j++)
        for (int i = 0; i < N; i++) {
            if (S[j][i] > 0.62f && S[j + 1][i] > 0.62f && S[j][i + 1] > 0.62f && S[j + 1][i + 1] > 0.62f) continue;
            /*the two grounds that count most here, always in the same order*/
            int l1 = c->mat[4], l2 = l1;
            if (mixed) {
                float *w[4] = {GW[j][i], GW[j][i + 1], GW[j + 1][i], GW[j + 1][i + 1]};
                float b1 = -1, b2 = 0;
                l1 = l2 = 0;
                for (int m = 0; m < MAT_COUNT; m++) {
                    float t = w[0][m] + w[1][m] + w[2][m] + w[3][m];
                    if (t > b1) { b2 = b1; l2 = l1; b1 = t; l1 = m; }
                    else if (t > b2) { b2 = t; l2 = m; }
                }
                if (b2 <= 0) l2 = l1;
                if (l1 > l2) { int t = l1; l1 = l2; l2 = t; }
            }
            static const int Q[6][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 1}, {1, 0}, {0, 0}};
            SVert *s = mesh_alloc(&ck->opaque, 6);
            if (!s) return;
            float uk = ground_uv(l1);
            for (int q = 0; q < 6; q++) {
                int a = i + Q[q][0], b = j + Q[q][1];
                float x = bx + (float)a / N - 0.5f, z = bz + (float)b / N - 0.5f, blend = 0;
                if (l1 != l2) {
                    float w1 = GW[b][a][l1], w2 = GW[b][a][l2];
                    w1 *= w1 * w1;
                    w2 *= w2 * w2;
                    if (w1 + w2 > 1e-9f) blend = smoothstepf(0.10f, 0.90f, w2 / (w1 + w2));
                }
                uint32_t col = col_mix(ground_tint(l1, x, z), ground_tint(l2, x, z), blend);
                /*darker in the corners and under water*/
                float ao = 1.0f - 0.40f * smoothstepf(0.04f, 0.55f, S[b][a]);
                if (pools) ao *= 1.0f - 0.35f * smoothstepf(0.0f, 0.3f, -Y[b][a]);
                v3 n = v3m(0, 1, 0);
                if (pools) {
                    int a0 = a ? a - 1 : 0, a1 = a < N ? a + 1 : N, b0 = b ? b - 1 : 0, b1 = b < N ? b + 1 : N;
                    n = v3norm(v3m((Y[b][a0] - Y[b][a1]) * N / (float)(a1 - a0), 1, (Y[b0][a] - Y[b1][a]) * N / (float)(b1 - b0)));
                }
                vert(&s[q], v3m(x, Y[b][a], z), n, x * uk, z * uk, l1, l2, blend, 0, 0, col_scale(col, ao));
            }
        }
    if (!pools) return;
    /*the surface*/
    for (int kind = 0; kind < 2; kind++) {
        if (!(kind ? c->nlava : c->nwater)) continue;
        float (*F)[N + 1] = kind ? LA : WA;
        Mesh *m = kind ? &ck->opaque : &ck->trans;
        int step = (kind ? c->nlava : c->nwater) == 9 ? N : 1; /*open water: one quad*/
        for (int j = 0; j < N; j += step)
            for (int i = 0; i < N; i += step) {
                if (fmaxf(fmaxf(F[j][i], F[j + step][i]), fmaxf(F[j][i + step], F[j + step][i + step])) < 0.28f) continue;
                static const int Q[6][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 1}, {1, 0}, {0, 0}};
                SVert *s = mesh_alloc(m, 6);
                if (!s) return;
                for (int q = 0; q < 6; q++) {
                    int a = i + Q[q][0] * step, b = j + Q[q][1] * step;
                    float x = bx + (float)a / N - 0.5f, z = bz + (float)b / N - 0.5f, depth = clampf((SURF_Y - Y[b][a]) / 0.35f, 0, 1);
                    if (kind) {
                        float hot = 0.55f + 0.45f * smoothstepf(0.35f, 0.8f, F[b][a]);
                        vert(&s[q], v3m(x, SURF_Y - 0.02f, z), v3m(0, 1, 0), x * 0.42f, z * 0.42f, MAT_LAVA, MAT_LAVA, 0, 0.75f * hot, SV_LAVA,
                             col_scale(RGBA8(255, 235, 220, 255), hot));
                    } else
                        vert(&s[q], v3m(x, SURF_Y, z), v3m(0, 1, 0), x * 0.3f, z * 0.3f, MAT_WATER, MAT_WATER, 0, 0, SV_WATER,
                             RGBA8(196, 228, 236, (int)(depth * 255.0f)));
                }
            }
    }
}

/* ------------------------------- walls ------------------------------- */

#define LV 8
static const float BRICK_P[LV][2] = {{0.0f, 0.075f}, {0.15f, 0.075f}, {0.20f, 0.0f}, {0.72f, 0.0f}, {1.26f, 0.0f}, {1.31f, 0.065f}, {1.45f, 0.065f}, {1.50f, 0.01f}};
static const float ROCK_P[LV][2] = {{-0.03f, 0.13f}, {0.20f, 0.06f}, {0.46f, 0.02f}, {0.80f, -0.01f}, {1.12f, 0.01f}, {1.38f, 0.0f}, {1.58f, -0.06f}, {1.70f, -0.20f}};
static const int WALL_MAT[NKIND] = {MAT_BRICK, MAT_ROCK, MAT_OBSIDIAN, MAT_GOLD_VEIN};
static const int TOP_MAT[NKIND] = {MAT_WALL_TOP, MAT_ROCK, MAT_OBSIDIAN, MAT_ROCK};

typedef struct {
    v3 p[LV], n[LV];
    float kw[NKIND];
    float u, shade;
    v3 out;
} Ring;

static float rock_noise(float x, float y, float z) {
    return 0.115f * noise3(x * 1.35f, y * 1.25f, z * 1.35f, 401u) + 0.050f * noise3(x * 3.3f, y * 2.9f, z * 3.3f, 402u);
}

static void kinds_at(const Cell *c, const float wx[3], const float wz[3], float kw[NKIND]) {
    float s = 0;
    for (int k = 0; k < NKIND; k++) kw[k] = 0;
    for (int k = 0; k < 9; k++)
        if (c->solid[k]) {
            float w = wx[k % 3] * wz[k / 3];
            kw[c->kind[k]] += w;
            s += w;
        }
    if (s > 0)
        for (int k = 0; k < NKIND; k++) kw[k] /= s;
}

static float top_height(const float kw[NKIND], float s, float x, float z) {
    float rough = 1.0f - kw[K_BRICK];
    /*no bumps deep inside, where a tile is a single quad*/
    return lerpf(BRICK_P[LV - 1][0], ROCK_P[LV - 1][0], rough) + rough * 0.16f * noise3(x * 1.1f, 7.7f, z * 1.1f, 403u) * (1.0f - smoothstepf(0.6f, 0.98f, s));
}

/*The wall over the contour point (fx, fz), given from the tile's centre.*/
static void make_ring(const Cell *c, float fx, float fz, Ring *r) {
    float wx[3], wz[3], dx[3], dz[3];
    spline(fx, wx); spline(fz, wz);
    spline_d(fx, dx); spline_d(fz, dz);
    v3 g = v3m(sample(c->solid, dx, wz), 0, sample(c->solid, wx, dz));
    solid_at(c, fx, fz, wx, wz, &g);
    g = v3scale(g, -1);
    r->out = v3dot(g, g) > 1e-8f ? v3norm(g) : v3m(0, 0, 1);
    kinds_at(c, wx, wz, r->kw);
    float x = (float)c->x + fx, z = (float)c->y + fz, rough = 1.0f - r->kw[K_BRICK];
    float topd = top_height(r->kw, 0.5f, x, z) - lerpf(BRICK_P[LV - 1][0], ROCK_P[LV - 1][0], rough);
    v3 t = v3m(-r->out.z, 0, r->out.x);
    float off[LV], y[LV];
    for (int i = 0; i < LV; i++) {
        y[i] = lerpf(BRICK_P[i][0], ROCK_P[i][0], rough) + topd * (float)i / (LV - 1);
        off[i] = lerpf(BRICK_P[i][1], ROCK_P[i][1], rough);
        if (rough > 0.01f) off[i] += rough * rock_noise(x, y[i], z);
        r->p[i] = v3m(x + r->out.x * off[i], y[i], z + r->out.z * off[i]);
    }
    for (int i = 0; i < LV; i++) {
        int a = i ? i - 1 : 0, b = i < LV - 1 ? i + 1 : i;
        float slope = (off[a] - off[b]) / fmaxf(y[b] - y[a], 1e-3f);
        v3 n = v3add(r->out, v3m(0, clampf(slope, -1.5f, 1.5f), 0));
        if (rough > 0.01f) {
            float e = 0.12f, k = (rock_noise(x + t.x * e, y[i], z + t.z * e) - rock_noise(x - t.x * e, y[i], z - t.z * e)) / (2 * e) * rough;
            n = v3sub(n, v3scale(t, k));
        }
        r->n[i] = v3norm(n);
    }
    r->shade = 0.93f + 0.10f * noise3(x * 0.6f, 1.5f, z * 0.6f, 404u);
}

static void top_two(const float a[NKIND], const float b[NKIND], int *k1, int *k2) {
    int f = 0, s = -1;
    for (int k = 1; k < NKIND; k++)
        if (a[k] + b[k] > a[f] + b[f]) f = k;
    for (int k = 0; k < NKIND; k++)
        if (k != f && a[k] + b[k] > 1e-3f && (s < 0 || a[k] + b[k] > a[s] + b[s])) s = k;
    if (s < 0) s = f;
    *k1 = f < s ? f : s;
    *k2 = f < s ? s : f;
}
static float kind_blend(const float kw[NKIND], int k1, int k2) {
    if (k1 == k2) return 0;
    float s = kw[k1] + kw[k2];
    return s > 0 ? smoothstepf(0.2f, 0.8f, kw[k2] / s) : 0;
}

static void wall_strip(Mesh *m, Ring *a, Ring *b) {
    int k1, k2;
    top_two(a->kw, b->kw, &k1, &k2);
    float ba = kind_blend(a->kw, k1, k2), bb = kind_blend(b->kw, k1, k2);
    /*texture along the axis the wall mostly follows*/
    v3 o = v3add(a->out, b->out);
    bool along_z = fabsf(o.x) > fabsf(o.z);
    const float K = 0.72f;
    float ua = (along_z ? a->p[3].z : a->p[3].x) * K, ub = (along_z ? b->p[3].z : b->p[3].x) * K;
    SVert *s = mesh_alloc(m, 6 * (LV - 1));
    if (!s) return;
    for (int i = 0; i < LV - 1; i++, s += 6) {
        float d0 = 0.52f + 0.48f * smoothstepf(-0.1f, 0.7f, a->p[i].y), d1 = 0.52f + 0.48f * smoothstepf(-0.1f, 0.7f, a->p[i + 1].y);
        uint32_t W = RGBA8(255, 250, 244, 255);
        uint32_t ca0 = col_scale(W, d0 * a->shade), ca1 = col_scale(W, d1 * a->shade), cb0 = col_scale(W, d0 * b->shade), cb1 = col_scale(W, d1 * b->shade);
        int l1 = WALL_MAT[k1], l2 = WALL_MAT[k2];
        vert(&s[0], a->p[i], a->n[i], ua, a->p[i].y * K, l1, l2, ba, 0, SV_CUT, ca0);
        vert(&s[1], b->p[i], b->n[i], ub, b->p[i].y * K, l1, l2, bb, 0, SV_CUT, cb0);
        vert(&s[2], b->p[i + 1], b->n[i + 1], ub, b->p[i + 1].y * K, l1, l2, bb, 0, SV_CUT, cb1);
        s[3] = s[0];
        s[4] = s[2];
        vert(&s[5], a->p[i + 1], a->n[i + 1], ua, a->p[i + 1].y * K, l1, l2, ba, 0, SV_CUT, ca1);
    }
}

typedef struct { v3 p; float s; float kw[NKIND]; } TopV;

static void top_tri(Mesh *m, const TopV *a, const TopV *b, const TopV *c) {
    const TopV *t[3] = {a, b, c};
    float sum[NKIND], zero[NKIND] = {0};
    for (int k = 0; k < NKIND; k++) sum[k] = a->kw[k] + b->kw[k] + c->kw[k];
    int k1, k2;
    top_two(sum, zero, &k1, &k2);
    v3 n = v3cross(v3sub(b->p, a->p), v3sub(c->p, a->p));
    n = v3dot(n, n) > 1e-12f ? v3norm(n) : v3m(0, 1, 0);
    if (n.y < 0) n = v3scale(n, -1);
    n = v3norm(v3add(n, v3m(0, 0.6f, 0)));
    SVert *s = mesh_alloc(m, 3);
    if (!s) return;
    for (int i = 0; i < 3; i++) {
        /*the mass of the rock fades into the dark*/
        float k = lerpf(1.0f, 0.30f, smoothstepf(0.55f, 0.98f, t[i]->s));
        vert(&s[i], t[i]->p, n, t[i]->p.x * 0.6f, t[i]->p.z * 0.6f, TOP_MAT[k1], TOP_MAT[k2], kind_blend(t[i]->kw, k1, k2), 0, SV_CUT,
             col_scale(RGBA8(255, 250, 246, 255), k));
    }
}

static void build_walls(Chunk *ck, const Cell *c) {
    if (!c->nsolid) return;
    Mesh *m = &ck->opaque;
    if (c->nsolid == 9 && c->one_kind) {
        TopV q[4];
        for (int i = 0; i < 4; i++) {
            memset(&q[i], 0, sizeof(q[i]));
            q[i].s = 1;
            q[i].kw[c->kind[4]] = 1;
            float x = (float)c->x + ((i & 1) ? 0.5f : -0.5f), z = (float)c->y + ((i & 2) ? 0.5f : -0.5f);
            q[i].p = v3m(x, top_height(q[i].kw, 1, x, z), z);
        }
        top_tri(m, &q[2], &q[3], &q[1]);
        top_tri(m, &q[2], &q[1], &q[0]);
        return;
    }
    TopV P[N + 1][N + 1];
    float w[N + 1][3];
    for (int i = 0; i <= N; i++) spline((float)i / N - 0.5f, w[i]);
    for (int j = 0; j <= N; j++)
        for (int i = 0; i <= N; i++) {
            TopV *t = &P[j][i];
            t->s = solid_at(c, (float)i / N - 0.5f, (float)j / N - 0.5f, w[i], w[j], NULL);
            if (t->s < 1e-4f) { t->p = v3m(0, 0, 0); continue; }
            kinds_at(c, w[i], w[j], t->kw);
            float x = (float)c->x + (float)i / N - 0.5f, z = (float)c->y + (float)j / N - 0.5f;
            t->p = v3m(x, top_height(t->kw, t->s, x, z), z);
        }
    for (int j = 0; j < N; j++)
        for (int i = 0; i < N; i++)
            for (int h = 0; h < 2; h++) {
                /*corners of the triangle, as steps from (i, j)*/
                static const int TR[2][3][2] = {{{0, 0}, {1, 1}, {1, 0}}, {{0, 0}, {0, 1}, {1, 1}}};
                int in = 0;
                const TopV *v[3];
                float fx[3], fz[3];
                for (int k = 0; k < 3; k++) {
                    int a = i + TR[h][k][0], b = j + TR[h][k][1];
                    v[k] = &P[b][a];
                    fx[k] = (float)a / N - 0.5f;
                    fz[k] = (float)b / N - 0.5f;
                    if (v[k]->s > 0.5f) in |= 1 << k;
                }
                if (!in) continue;
                if (in == 7) { top_tri(m, v[0], v[1], v[2]); continue; }
                /*the corner that is alone on its side, and the contour through its two edges*/
                int alone = (in == 1 || in == 6) ? 0 : (in == 2 || in == 5) ? 1 : 2;
                bool solid_alone = (in >> alone) & 1;
                int e1 = (alone + 1) % 3, e2 = (alone + 2) % 3;
                Ring r1, r2;
                TopV t1, t2;
                for (int k = 0; k < 2; k++) {
                    int e = k ? e2 : e1;
                    float t = (0.5f - v[alone]->s) / (v[e]->s - v[alone]->s);
                    Ring *r = k ? &r2 : &r1;
                    make_ring(c, lerpf(fx[alone], fx[e], t), lerpf(fz[alone], fz[e], t), r);
                    TopV *tv = k ? &t2 : &t1;
                    tv->p = r->p[LV - 1];
                    tv->s = 0.5f;
                    memcpy(tv->kw, r->kw, sizeof(tv->kw));
                }
                wall_strip(m, &r1, &r2);
                if (solid_alone) top_tri(m, v[alone], &t1, &t2);
                else {
                    top_tri(m, &t1, v[e1], v[e2]);
                    top_tri(m, &t1, v[e2], &t2);
                }
            }
}

/* ------------------------------- props ------------------------------- */

static const int DX[4] = {0, 1, 0, -1}, DY[4] = {-1, 0, 1, 0};
static inline float hs(int x, int y, int salt) { return hash2f(x * 7 + salt * 131, y * 13 - salt * 57); }

/*Way through a door: open ground before and behind, walls beside.*/
static bool door_ns(int x, int y) {
    int ns = open_at(x, y - 1) + open_at(x, y + 1) + !open_at(x - 1, y) + !open_at(x + 1, y);
    int ew = open_at(x - 1, y) + open_at(x + 1, y) + !open_at(x, y - 1) + !open_at(x, y + 1);
    return ns >= ew;
}

static void wall_props(Chunk *c, int x, int y) {
    if (g_town || M[y][x] != VOXEL_WALL) return;
    for (int d = 0; d < 4; d++) {
        int ox = DX[d], oy = DY[d], tx = -oy, ty = ox;
        /*a straight piece of wall*/
        if (!open_at(x + ox, y + oy) || open_at(x + tx, y + ty) || open_at(x - tx, y - ty) || !open_at(x + ox + tx, y + oy + ty) || !open_at(x + ox - tx, y + oy - ty)) continue;
        uint32_t h = hash2i(x * 5 + d, y * 11 + 3) % 1000u;
        v3 w = v3m((float)x + (float)ox * 0.5f, 0, (float)y + (float)oy * 0.5f);
        if (h < 60) {
            v3 f = prop_torch(&c->opaque, w, (float)ox, (float)oy);
            add_emit(c, EMIT_TORCH, v3add(f, v3m(0, 0.06f, 0)), RGBA8(255, 170, 60, 255), hash2f(x, y) * 10);
            add_light(c, v3add(f, v3m((float)ox * 0.25f, 0.12f, (float)oy * 0.25f)), 1.0f, 0.60f, 0.27f, 6.8f, 1.35f);
            return;
        }
        if (h < 88) {
            static const uint32_t B[4] = {RGBA8(150, 40, 44, 255), RGBA8(48, 74, 140, 255), RGBA8(96, 52, 128, 255), RGBA8(44, 104, 78, 255)};
            prop_banner(&c->opaque, w, (float)ox, (float)oy, B[hash2i(x, y) & 3u], 0.24f, 0.86f, 1.18f, SV_CUT);
            return;
        }
    }
}

/*Towards the nearest wall: where rubble gathers. False in open ground.*/
static bool to_wall(int x, int y, float *ox, float *oz) {
    float sx = 0, sz = 0;
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++)
            if (!open_at(x + dx, y + dy)) { sx += (float)dx; sz += (float)dy; }
    float l = hypotf(sx, sz);
    if (l < 0.5f) return false;
    *ox = sx / l;
    *oz = sz / l;
    return true;
}

static int detail(int low, int mid, int high) { return g_quality <= 0 ? low : g_quality == 1 ? mid : high; }

static uint32_t blade_tint(float x, float z, bool lush) {
    uint32_t g = ground_tint(MAT_GRASS, x, z);
    uint32_t b = lush ? RGBA8(196, 214, 190, 255) : RGBA8(178, 192, 160, 255);
    return RGBA8((g & 255) * (b & 255) / 255, ((g >> 8) & 255) * ((b >> 8) & 255) / 255, ((g >> 16) & 255) * ((b >> 16) & 255) / 255, 255);
}

static void town_grass(Chunk *c, int x, int y) {
    float fx = (float)x, fz = (float)y;
    float lush = noise3(fx * 0.17f, 0.3f, fz * 0.17f, 501u);
    int n = detail(0, 1, 3);
    if (lush > 0.15f) n += detail(0, 1, 2);
    if (n) prop_grass(&c->opaque, fx, fz, hash2i(x * 31, y * 17), n, 0.14f + 0.09f * clampf(lush + 0.4f, 0, 1.2f), blade_tint(fx, fz, true));
    if (hs(x, y, 1) < 0.05f + 0.10f * smoothstepf(0.1f, 0.6f, noise3(fx * 0.21f, 5.3f, fz * 0.21f, 502u))) prop_flowers(&c->opaque, fx, fz, hash2i(x * 3, y * 5));
    /*trees and bushes stand where four grass tiles meet, beside the paths
     * of whoever walks from tile to tile*/
    int cx = MAP_CENTER_X, cy = MAP_CENTER_Y;
    bool free = true;
    int margin = 0;
    for (int dy = -1; dy <= 2; dy++)
        for (int dx = -1; dx <= 2; dx++)
            if (T(x + dx, y + dy) != VOXEL_GRASS || (x + dx < MAP_WIDTH && y + dy < MAP_HEIGHT && x + dx >= 0 && y + dy >= 0 && g_bld[y + dy][x + dx])) {
                margin++;
                if (dx >= 0 && dy >= 0 && dx <= 1 && dy <= 1) free = false;
            }
    if (!free) return;
    float r = hypotf(fx - (float)cx, fz - (float)cy), wood = noise3(fx * 0.075f, 1.7f, fz * 0.075f, 503u);
    float dens = 0.030f + 0.075f * smoothstepf(-0.05f, 0.45f, wood) + 0.05f * smoothstepf(110.0f, 145.0f, r);
    uint32_t seed = hash2i(x * 17 + 3, y * 23 + 9);
    float k = hs(x, y, 2);
    if (margin == 0 && k < dens) {
        bool pine = noise3(fx * 0.05f, 8.1f, fz * 0.05f, 504u) + 0.5f * (hash1f(seed) - 0.5f) > 0.12f;
        if (pine) prop_pine(&c->opaque, fx + 0.5f, fz + 0.5f, seed, g_quality > 1);
        else prop_tree(&c->opaque, fx + 0.5f, fz + 0.5f, seed, g_quality > 1);
    } else if (k < dens + 0.030f) {
        static const uint32_t B[3] = {RGBA8(120, 176, 88, 255), RGBA8(148, 190, 96, 255), RGBA8(100, 158, 96, 255)};
        prop_bush(&c->opaque, fx + 0.5f, fz + 0.5f, seed, B[seed % 3u]);
    } else if (k < dens + 0.040f)
        prop_rocks(&c->opaque, fx + 0.5f, fz + 0.5f, seed, 0.20f + 0.14f * hash1f(seed * 3u), 3, MAT_ROCK, RGBA8(235, 228, 220, 255), true);
}

/*Lamps and benches along the roads and round the square, barrels and
 * crates against the shops.*/
static void town_furniture(Chunk *c, int x, int y) {
    int cx = MAP_CENTER_X, cy = MAP_CENTER_Y, dx = x - cx, dy = y - cy;
    float r = hypotf((float)dx, (float)dy);
    TileType t = T(x, y);
    bool lamp = false;
    float yaw = 0;
    if (r > 39 && t == VOXEL_GRASS) {
        if (abs(dx) == 4 && (dy + 1000) % 9 == 0) { lamp = true; yaw = dx < 0 ? 0.0f : MX_PI; }
        else if (abs(dy) == 4 && (dx + 1000) % 9 == 0) { lamp = true; yaw = dy < 0 ? MX_PI * 0.5f : -MX_PI * 0.5f; }
    }
    /*twelve round the fountain, looking at it*/
    if (r > 11 && r < 15)
        for (int i = 0; i < 8; i++) {
            float a = ((float)i + 0.5f) * MX_TAU / 8.0f;
            int lx = cx + (int)lroundf(cosf(a) * 13.0f), ly = cy + (int)lroundf(sinf(a) * 13.0f);
            if (lx == x && ly == y) { lamp = true; yaw = a + MX_PI; }
            float b = a + MX_TAU / 16.0f;
            if ((i & 1) == 0 && cx + (int)lroundf(cosf(b) * 14.0f) == x && cy + (int)lroundf(sinf(b) * 14.0f) == y)
                prop_bench(&c->opaque, (float)x, (float)y, MX_PI * 0.5f - b);
        }
    if (lamp) {
        v3 l = prop_lamp(&c->opaque, (float)x, (float)y, yaw);
        add_light(c, l, 1.0f, 0.76f, 0.42f, 7.5f, 1.3f);
        add_emit(c, EMIT_LAMP, l, RGBA8(255, 210, 140, 255), hash2f(x, y) * 10);
    }
    /*against the walls of a shop, not at its door*/
    if (!g_bld[y][x] && t != VOXEL_WATER)
        for (int d = 0; d < 4; d++) {
            int nx = x + DX[d], ny = y + DY[d];
            if (nx < 0 || ny < 0 || nx >= MAP_WIDTH || ny >= MAP_HEIGHT || !g_bld[ny][nx] || !building_here(g_bld[ny][nx] - 1)) continue;
            CityBuilding b = city_building(g_bld[ny][nx] - 1);
            if (b.is_temple || abs(x - b.door_x) + abs(y - b.door_y) < 4) continue;
            float h = hs(x, y, 5), px = (float)x + (float)DX[d] * 0.30f, pz = (float)y + (float)DY[d] * 0.30f;
            uint32_t seed = hash2i(x * 5, y * 3);
            if (h < 0.13f) prop_barrel(&c->opaque, px, pz, seed);
            else if (h < 0.24f) {
                prop_crate(&c->opaque, px, 0, pz, seed);
                if (seed & 1u) prop_crate(&c->opaque, px + 0.02f, 0.40f, pz, seed + 7u);
            } else if (h < 0.42f)
                prop_bush(&c->opaque, px, pz, seed, RGBA8(128, 178, 92, 255));
            break;
        }
}

static void dungeon_scatter(Chunk *c, int x, int y, TileType t) {
    float fx = (float)x, fz = (float)y, ox = 0, oz = 0, h = hs(x, y, 3);
    uint32_t seed = hash2i(x * 41, y * 37);
    bool wall = to_wall(x, y, &ox, &oz);
    Mesh *m = &c->opaque;
    if (t == VOXEL_GRASS) {
        int n = detail(0, 1, 3);
        if (n) prop_grass(m, fx, fz, seed, n, 0.24f, blade_tint(fx, fz, false));
        if (h < 0.05f) prop_flowers(m, fx, fz, seed);
        else if (wall && h < 0.22f) prop_bush(m, fx + ox * 0.34f, fz + oz * 0.34f, seed, RGBA8(96, 140, 84, 255));
        return;
    }
    if (t == VOXEL_WOOD || t == VOXEL_MARBLE || t == VOXEL_DOOR) return;
    /*rubble at the foot of the walls*/
    if (wall && h < 0.26f) {
        int l = t == VOXEL_ICE ? MAT_ICE : t == VOXEL_ASH ? MAT_OBSIDIAN : MAT_ROCK;
        prop_rocks(m, fx + ox * 0.38f, fz + oz * 0.38f, seed, 0.09f + 0.11f * hash1f(seed), 3, l, RGBA8(225, 215, 205, 255), t == VOXEL_FLOOR || t == VOXEL_MUD);
    } else if (wall && h < 0.36f && (t == VOXEL_FLOOR || t == VOXEL_MUD || t == VOXEL_COBBLE) && g_quality > 0)
        prop_grass(m, fx + ox * 0.30f, fz + oz * 0.30f, seed, 2, 0.20f, RGBA8(120, 134, 92, 255));
    else if (h > 0.988f && (t == VOXEL_FLOOR || t == VOXEL_COBBLE || t == VOXEL_ASH || t == VOXEL_SAND))
        prop_bones(m, fx + 0.3f, fz + 0.3f, seed);
    else if (h > 0.965f) prop_rocks(m, fx + 0.42f, fz - 0.42f, seed, 0.05f + 0.04f * hash1f(seed), 3, MAT_ROCK, RGBA8(225, 215, 205, 255), false);
}

static void tile_props(Chunk *c, int x, int y, const TileInfo *ti) {
    float fx = (float)x, fz = (float)y;
    TileType t = (TileType)ti->tile;
    uint32_t seed = hash2i(x, y);
    Mesh *m = &c->opaque;
    if (ti->lone) {
        if (t == VOXEL_WALL) prop_column(m, fx, fz, 1.95f, MAT_STAIRS, RGBA8(240, 230, 218, 255), SV_FADE);
        else {
            int l = t == VOXEL_OBSIDIAN ? MAT_OBSIDIAN : t == VOXEL_GOLD_VEIN ? MAT_GOLD_VEIN : MAT_ROCK;
            Mat mt = matc(l, RGBA8(240, 232, 226, 255));
            mt.uvs = 0.6f;
            float s = 0.52f + 0.10f * hash1f(seed);
            mesh_blob(m, v3m(fx, 0.34f, fz), v3m(s, s * 1.25f, s), m3roty(hash1f(seed) * 6), 0.26f, 1.5f, seed, &mt, 14, 9);
            prop_rocks(m, fx + 0.42f, fz + 0.3f, seed, 0.14f, 3, l, RGBA8(230, 222, 215, 255), false);
        }
    }
    if (ti->solid || ti->lone) {
        if (t == VOXEL_GOLD_VEIN && (seed & 3u) == 0)
            for (int d = 0; d < 4; d++)
                if (open_at(x + DX[d], y + DY[d])) {
                    add_emit(c, EMIT_SPARKLE, v3m(fx + (float)DX[d] * 0.58f, 0.8f, fz + (float)DY[d] * 0.58f), RGBA8(255, 220, 90, 255), hash2f(y, x) * 10);
                    break;
                }
        return;
    }
    switch (t) {
    case VOXEL_STAIRS_DOWN:
    case VOXEL_STAIRS_UP: {
        bool down = t == VOXEL_STAIRS_DOWN;
        /*entered from the most open side*/
        int dir = 0, best = -1;
        for (int d = 0; d < 4; d++) {
            int k = 0;
            for (int i = 1; i <= 3 && open_at(x + DX[d] * i, y + DY[d] * i); i++) k++;
            if (g_town && d == 2) k += 4; /*in the village it faces the camera*/
            if (k > best) { best = k; dir = d; }
        }
        prop_stairs(m, fx, fz, dir, down);
        if (down) {
            for (int s = -1; s <= 1; s += 2) {
                v3 p = v3m(fx + (float)DX[dir] * 0.52f - (float)DY[dir] * 0.60f * (float)s, 0.70f, fz + (float)DY[dir] * 0.52f + (float)DX[dir] * 0.60f * (float)s);
                add_emit(c, EMIT_TORCH, p, RGBA8(255, 190, 90, 255), (float)s * 2 + 3);
            }
            add_light(c, v3m(fx + (float)DX[dir] * 0.4f, 1.0f, fz + (float)DY[dir] * 0.4f), 1.0f, 0.72f, 0.32f, 5.5f, 1.3f);
            add_emit(c, EMIT_RUNE_DOWN, v3m(fx, 0.10f, fz), RGBA8(255, 190, 60, 255), 0);
        } else {
            add_light(c, v3m(fx + (float)DX[dir] * 0.2f, 1.2f, fz + (float)DY[dir] * 0.2f), 0.4f, 0.85f, 1.0f, 5.0f, 1.2f);
            add_emit(c, EMIT_RUNE_UP, v3m(fx + (float)DX[dir] * 0.75f, 0.03f, fz + (float)DY[dir] * 0.75f), RGBA8(90, 220, 255, 255), 0);
        }
        return;
    }
    case VOXEL_DOOR:
        if (!(g_town && g_bld[y][x])) prop_door(m, fx, fz, door_ns(x, y), false, true);
        return;
    case VOXEL_MUSHROOM_GLOW:
        prop_mushrooms(m, fx, fz, seed);
        if (((x * 3 + y) % 3) == 0) add_light(c, v3m(fx, 0.6f, fz), 0.25f, 1.0f, 0.75f, 3.8f, 0.9f);
        add_emit(c, EMIT_SPORE, v3m(fx, 0.4f, fz), RGBA8(120, 255, 190, 255), hash1f(seed) * 10);
        return;
    case VOXEL_TRAP: {
        Mat plate = matc(MAT_TRAP, RGBA8(255, 236, 224, 255));
        mesh_rbox(m, v3m(fx, -0.015f, fz), v3m(0.40f, 0.035f, 0.40f), 0.02f, m3identity(), &plate);
        add_emit(c, EMIT_TRAP, v3m(fx, 0.04f, fz), RGBA8(255, 60, 40, 255), 0);
        return;
    }
    case VOXEL_LAVA:
        if ((x % 3) == 0 && (y % 3) == 0) add_light(c, v3m(fx, 0.5f, fz), 1.0f, 0.42f, 0.08f, 5.5f, 1.4f);
        if ((seed & 7u) == 0) add_emit(c, EMIT_EMBER, v3m(fx, SURF_Y, fz), RGBA8(255, 140, 40, 255), hash2f(x, y) * 10);
        return;
    default: break;
    }
    if (voxel_is_crystal(t)) {
        /*the more of its kind around it, the taller*/
        int n = 0;
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) n += T(x + dx, y + dy) == t;
        uint32_t col = crystal_color(t);
        prop_crystal(m, fx, fz, seed, col, 0.72f + 0.10f * (float)n);
        if (((x + y) & 1) == 0)
            add_light(c, v3m(fx, 0.9f, fz), (float)(col & 255) / 255.0f, (float)((col >> 8) & 255) / 255.0f, (float)((col >> 16) & 255) / 255.0f, 4.2f, 0.62f);
        add_emit(c, EMIT_SPARKLE, v3m(fx, 0.7f, fz), col, hash1f(seed) * 10);
        return;
    }
    if (g_town) {
        town_furniture(c, x, y);
        if (t == VOXEL_GRASS && !g_bld[y][x]) town_grass(c, x, y);
    } else if (t != VOXEL_WATER)
        dungeon_scatter(c, x, y, t);
}

/* ------------------------------- chunks ------------------------------ */

static void build_chunk(int cx, int cy) {
    Chunk *c = &g_chunks[cy][cx];
    mesh_reset(&c->opaque);
    mesh_reset(&c->trans);
    c->nlights = c->nemit = 0;
    c->built = true;
    c->dirty = false;
    c->version = ++g_version;
    int x0 = cx * CH, y0 = cy * CH;
    read_tiles(x0, y0);
    for (int y = y0; y < y0 + CH && y < MAP_HEIGHT; y++)
        for (int x = x0; x < x0 + CH && x < MAP_WIDTH; x++) {
            Cell cell;
            const TileInfo *ti = &g_ti[y - y0 + PAD][x - x0 + PAD];
            read_cell(&cell, x, y, x0, y0);
            if (ti->tile != VOXEL_STAIRS_DOWN) build_ground(c, &cell); /*the shaft needs its hole*/
            build_walls(c, &cell);
            if (ti->solid) wall_props(c, x, y);
            tile_props(c, x, y, ti);
        }
    if (g_town)
        for (int i = 0; i < city_building_count() && i < MAX_BLD; i++) {
            CityBuilding b = city_building(i);
            int mx = b.x + b.size / 2, my = b.y + b.size / 2;
            if (mx / CH != cx || my / CH != cy || !building_here(i)) continue;
            prop_building(&c->opaque, &b, hash_u32((uint32_t)i * 77u + 5u), M[b.door_y][b.door_x] != VOXEL_DOOR);
            if (!b.is_temple) add_light(c, v3m((float)mx, 1.55f, (float)my), 1.0f, 0.74f, 0.42f, 6.5f, 1.2f);
        }
    c->x0 = c->z0 = 1e9f;
    c->x1 = c->z1 = c->y1 = -1e9f;
    for (uint32_t i = 0; i < c->opaque.n; i++) {
        const float *p = c->opaque.v[i].pos;
        c->x0 = fminf(c->x0, p[0]);
        c->x1 = fmaxf(c->x1, p[0]);
        c->z0 = fminf(c->z0, p[2]);
        c->z1 = fmaxf(c->z1, p[2]);
        c->y1 = fmaxf(c->y1, p[1]);
    }
}

void world_reset(bool town) {
    g_town = town;
    init_buildings();
    for (int y = 0; y < NCY; y++)
        for (int x = 0; x < NCX; x++) {
            g_chunks[y][x].built = false;
            g_chunks[y][x].dirty = true;
        }
    memset(g_built_map, 0xFF, sizeof(g_built_map));
    g_built_version = 0;
    g_vis_cx0 = -1;
}

bool world_is_town(void) { return g_town; }

/*Mark the chunks whose tiles changed, and those that see the tile: shapes
 * depend on the tiles around, a column on those two away.*/
static void diff_map(const TileType map[MAP_HEIGHT][MAP_WIDTH]) {
    for (int y = 0; y < MAP_HEIGHT; y++) {
        const TileType *a = map[y];
        TileType *b = g_built_map[y];
        if (memcmp(a, b, MAP_WIDTH) == 0) continue;
        for (int x = 0; x < MAP_WIDTH; x++) {
            if (a[x] == b[x]) continue;
            for (int dy = -2; dy <= 2; dy += 2)
                for (int dx = -2; dx <= 2; dx += 2) {
                    int nx = x + dx, ny = y + dy;
                    if (nx < 0 || ny < 0 || nx >= MAP_WIDTH || ny >= MAP_HEIGHT) continue;
                    g_chunks[ny / CH][nx / CH].dirty = true;
                }
            if (g_town && g_bld[y][x]) { /*a shop opens or closes*/
                CityBuilding bl = city_building(g_bld[y][x] - 1);
                g_chunks[(bl.y + bl.size / 2) / CH][(bl.x + bl.size / 2) / CH].dirty = true;
            }
        }
        memcpy(b, a, MAP_WIDTH);
    }
}

void world_update(const TileType map[MAP_HEIGHT][MAP_WIDTH], uint32_t map_version, float fx, float fz, int radius, int quality) {
    M = map;
    if (map_version != g_built_version) {
        diff_map(map);
        g_built_version = map_version;
    }
    if (quality != g_quality) {
        g_quality = quality;
        for (int i = 0; i < NCX * NCY; i++) g_chunks[i / NCX][i % NCX].dirty = true;
    }
    int cx0 = (int)floorf((fx - (float)radius) / CH), cx1 = (int)floorf((fx + (float)radius) / CH);
    int cy0 = (int)floorf((fz - (float)radius) / CH), cy1 = (int)floorf((fz + (float)radius) / CH);
    if (cx0 < 0) cx0 = 0;
    if (cy0 < 0) cy0 = 0;
    if (cx1 >= NCX) cx1 = NCX - 1;
    if (cy1 >= NCY) cy1 = NCY - 1;
    /*nearest chunk first; what stands around the player is built at once,
     * the horizon one chunk per frame*/
    for (int done = 0;;) {
        int bx = -1, by = -1;
        float bd = 1e9f;
        for (int cy = cy0; cy <= cy1; cy++)
            for (int cx = cx0; cx <= cx1; cx++) {
                Chunk *c = &g_chunks[cy][cx];
                if (!c->dirty && c->built) continue;
                float dx = (float)(cx * CH + CH / 2) - fx, dz = (float)(cy * CH + CH / 2) - fz, d = dx * dx + dz * dz;
                if (d < bd) { bd = d; bx = cx; by = cy; }
            }
        if (bx < 0 || (done >= 1 && bd > 20.0f * 20.0f)) break;
        build_chunk(bx, by);
        done++;
    }
    /*what is far away is forgotten: it is cheap to build again*/
    for (int cy = 0; cy < NCY; cy++)
        for (int cx = 0; cx < NCX; cx++) {
            Chunk *c = &g_chunks[cy][cx];
            if (cx >= cx0 - 1 && cx <= cx1 + 1 && cy >= cy0 - 1 && cy <= cy1 + 1) continue;
            if (!c->opaque.cap && !c->trans.cap) continue;
            mesh_free(&c->opaque);
            mesh_free(&c->trans);
            c->nlights = c->nemit = 0;
            c->built = false;
        }
    g_vis_cx0 = cx0; g_vis_cx1 = cx1; g_vis_cy0 = cy0; g_vis_cy1 = cy1;
    g_nlist = 0;
    for (int cy = cy0; cy <= cy1; cy++)
        for (int cx = cx0; cx <= cx1; cx++) {
            const Chunk *c = &g_chunks[cy][cx];
            if (!c->built || !c->opaque.n) continue;
            g_list[g_nlist++] = (GfxChunk){cy * NCX + cx, c->version, c->opaque.v, c->opaque.n, c->x0, c->z0, c->x1, c->z1, true};
        }
}

/*The chunks to draw, marked visible when their box touches the view.*/
const GfxChunk *world_chunks(uint32_t *n, const m4 *vp) {
    for (uint32_t i = 0; i < g_nlist; i++) {
        GfxChunk *g = &g_list[i];
        const Chunk *c = &g_chunks[g->id / NCX][g->id % NCX];
        int out[6] = {0};
        for (int k = 0; k < 8; k++) {
            float p[4] = {(k & 1) ? c->x1 : c->x0, (k & 2) ? c->y1 : -1.6f, (k & 4) ? c->z1 : c->z0, 1}, q[4];
            m4xform4(vp, p, q);
            for (int a = 0; a < 3; a++) {
                out[a * 2] += q[a] < -q[3];
                out[a * 2 + 1] += q[a] > q[3];
            }
        }
        g->visible = true;
        for (int a = 0; a < 6; a++)
            if (out[a] == 8) g->visible = false;
    }
    *n = g_nlist;
    return g_list;
}

void world_append_trans(Mesh *dst) {
    if (g_vis_cx0 < 0) return;
    for (int cy = g_vis_cy0; cy <= g_vis_cy1; cy++)
        for (int cx = g_vis_cx0; cx <= g_vis_cx1; cx++)
            if (g_chunks[cy][cx].built) mesh_append(dst, &g_chunks[cy][cx].trans);
}

/*Roofs: they open when the hero walks in, so they are drawn every frame.*/
void world_append_roofs(Mesh *dst, float px, float pz, float dt) {
    if (!g_town || !M) return;
    for (int i = 0; i < city_building_count() && i < MAX_BLD; i++) {
        CityBuilding b = city_building(i);
        if (b.is_temple) continue;
        float mx = (float)b.x + (float)(b.size - 1) * 0.5f, mz = (float)b.y + (float)(b.size - 1) * 0.5f, h = (float)b.size * 0.5f;
        float dx = px - mx, dz = pz - mz;
        bool inside = fabsf(dx) < h - 0.1f && fabsf(dz) < h - 0.1f;
        g_roof_alpha[i] = damp(g_roof_alpha[i], inside ? 0.0f : 1.0f, 7.0f, dt);
        if (dx * dx + dz * dz > 46.0f * 46.0f || !building_here(i)) continue;
        prop_roof(dst, &b, hash_u32((uint32_t)i * 77u + 5u), g_roof_alpha[i]);
    }
}

/*How low the ground is at a point: whoever wades stands in the water.*/
float world_ground_y(float x, float z) {
    if (!M) return 0;
    int tx = (int)floorf(x + 0.5f), ty = (int)floorf(z + 0.5f);
    float wx[3], wz[3], w = 0;
    spline(x - (float)tx, wx);
    spline(z - (float)ty, wz);
    for (int k = 0; k < 9; k++)
        if (T(tx + k % 3 - 1, ty + k / 3 - 1) == VOXEL_WATER) w += wx[k % 3] * wz[k / 3];
    return w > 0 ? fmaxf(bed_y(w, 0), -0.30f) : 0;
}

int world_collect_lights(GfxLight *out, int max, float px, float pz, float radius) {
    /*Gather candidates, keep the closest `max`.*/
    static GfxLight cand[2048];
    static float dist[2048];
    int n = 0;
    if (g_vis_cx0 < 0) return 0;
    for (int cy = g_vis_cy0; cy <= g_vis_cy1; cy++)
        for (int cx = g_vis_cx0; cx <= g_vis_cx1; cx++) {
            Chunk *c = &g_chunks[cy][cx];
            for (int i = 0; i < c->nlights && n < 2048; i++) {
                float dx = c->lights[i].pos[0] - px, dz = c->lights[i].pos[2] - pz;
                float d = sqrtf(dx * dx + dz * dz);
                if (d > radius + c->lights[i].pos[3]) continue;
                cand[n] = c->lights[i];
                dist[n] = d;
                n++;
            }
        }
    /*partial selection sort*/
    int k = n < max ? n : max;
    for (int i = 0; i < k; i++) {
        int best = i;
        for (int j = i + 1; j < n; j++)
            if (dist[j] < dist[best]) best = j;
        GfxLight tl = cand[i]; cand[i] = cand[best]; cand[best] = tl;
        float td = dist[i]; dist[i] = dist[best]; dist[best] = td;
        out[i] = cand[i];
    }
    return k;
}

int world_collect_emitters(WorldEmitter *out, int max, float px, float pz, float radius) {
    int n = 0;
    if (g_vis_cx0 < 0) return 0;
    for (int cy = g_vis_cy0; cy <= g_vis_cy1; cy++)
        for (int cx = g_vis_cx0; cx <= g_vis_cx1; cx++) {
            Chunk *c = &g_chunks[cy][cx];
            for (int i = 0; i < c->nemit && n < max; i++) {
                float dx = c->emit[i].pos.x - px, dz = c->emit[i].pos.z - pz;
                if (dx * dx + dz * dz > radius * radius) continue;
                out[n++] = c->emit[i];
            }
        }
    return n;
}
