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

/*Renderer-independent frame description.
 *
 * DragonGL+ splits the client in two halves:
 *   - scene.c / ui.c build, every frame, plain vertex arrays (world,
 *     entities, transparent and additive effects, 2D interface) plus a
 *     block of uniforms (camera, lights, fog, time);
 *   - a backend (gfx_gl.c = OpenGL 3.3, gfx_vk.c = Vulkan 1.3) only
 *     uploads and draws them with the SAME shading model.
 * Both backends therefore look identical and every visual feature is
 * written once.*/
#ifndef GFX_H
#define GFX_H

#include <stdbool.h>
#include <stdint.h>

#define GFX_MAX_LIGHTS 32

/*World vertex (56 bytes).
 *  layer : material layer in the texture array (textures.h, MAT_*)
 *  layer2, blend : a second material and how much of it (0..1): the ground
 *          melts from grass to path; the higher relief of the two wins
 *  glow  : 0..1 emissive amount (lava, crystals, eyes...)
 *  flags : bitfield as float (exact for small ints):
 *          1 = cut-away vertex (top of a wall: lowered when it hides
 *              the player from the camera)
 *          2 = water surface (vertex wave + scrolling UV)
 *          4 = lava / flowing emissive (scrolling UV)
 *          8 = foliage (wind sway)
 *         16 = unlit (ignore lights, e.g. UI-like markers)
 *         32 = living body (soft wrap light and a rim that lifts it off
 *              the background)
 *         64 = dissolve: alpha is the part of the pixels that is drawn
 *         128 = see through: dissolves where it hides the hero
 *  col   : RGBA8 tint; alpha is used by the transparent pass*/
typedef struct {
    float pos[3];
    float nrm[3];
    float uv[2];
    float layer;
    float layer2;
    float blend;
    float glow;
    float flags;
    uint8_t col[4];
} SVert;

#define SV_CUT 1
#define SV_WATER 2
#define SV_LAVA 4
#define SV_FOLIAGE 8
#define SV_UNLIT 16
#define SV_BODY 32
#define SV_DISSOLVE 64
#define SV_FADE 128

/*2D interface vertex (20 bytes). Pixel coordinates, origin top-left.
 * The colour multiplies the UI atlas sample (font coverage in alpha,
 * a white texel for solid fills, RGBA for icons).*/
typedef struct {
    float pos[2];
    float uv[2];
    uint8_t col[4];
} UIVert;

typedef struct {
    float pos[4]; /*xyz, w = radius*/
    float col[4]; /*rgb, a = intensity*/
} GfxLight;

#define GFX_MAX_MATERIALS 64

/*Uniform block shared by every scene shader (std140-compatible:
 * vec4-aligned members only). Mirror: shaders/scene_ubo.glsl.
 * Colours are sRGB values (the shaders convert them to linear).*/
typedef struct {
    float viewproj[16];
    float cam_pos[4];      /*xyz, w = time (seconds)*/
    float player_pos[4];   /*xyz, w = vision radius*/
    float ambient[4];      /*rgb, a = memory brightness (explored, unseen)*/
    float fog_color[4];    /*rgb, a = fog density*/
    float cut_dir[4];      /*xz = camera forward on the ground, z unused, w = cut-away on/off*/
    float misc[4];         /*x = light count, y = explored map size, zw unused*/
    float sun_dir[4];      /*xyz = direction towards the sun, w = intensity (0 = no sun)*/
    float sun_col[4];      /*rgb*/
    float sun_vp[16];      /*sun shadow map: world -> clip (orthographic, around the player)*/
    float shadow[4];       /*x = sun shadows on, y = light 0 shadows on (set by the renderer),
                             z = light 0 is the player's light, w = sun shadow texel size*/
    float proj[4];         /*camera near, far; renderer: 3D image width, height*/
    GfxLight lights[GFX_MAX_LIGHTS];
    float mat_params[GFX_MAX_MATERIALS / 2][4]; /*per material: specular strength, roughness*/
} SceneUniforms;

/*Look of the final image (post-processing), chosen by the scene.*/
typedef struct {
    float exposure;        /*linear multiplier before the tone curve*/
    float bloom;           /*strength of the glow around bright lights*/
    float saturation;      /*1 = unchanged*/
    float contrast;        /*1 = unchanged*/
    float grade[3];        /*colour multiplier (biome / time of day mood)*/
} GfxPost;

/*Renderer options (graphics settings). Effects a backend does not have
 * are ignored (see GfxBackend.caps).*/
enum { GFX_AA_OFF = 0, GFX_AA_FXAA = 1, GFX_AA_MSAA = 2 };
typedef struct {
    int aa;                /*GFX_AA_**/
    bool bloom;
    float render_scale;    /*0.5 .. 1: size of the 3D image (the interface stays sharp)*/
    int shadows;           /*0 off, 1 medium, 2 high (sun and torch shadow maps)*/
    bool ssao;             /*ambient occlusion (and soft particles)*/
} RenderSettings;

/*Explored-tiles mask (R8, MAP_WIDTH x MAP_HEIGHT): fragments on tiles
 * never seen are not drawn, tiles seen but out of view are drawn as a
 * dim "memory". Uploaded only when it changes (version).*/
typedef struct {
    const uint8_t *data;
    int w, h;
    uint32_t version;
} GfxExplored;

/*One map chunk of the world. The backend keeps a vertex buffer per id and
 * uploads it only when the version changes, so exploring never uploads the
 * whole world again. The bounds are on the ground: the shadow passes draw
 * only what is near the light.*/
#define GFX_MAX_CHUNKS 400
typedef struct {
    int id;            /*0 .. GFX_MAX_CHUNKS-1*/
    uint32_t version;  /*never reused, whatever the chunk*/
    const SVert *v;
    uint32_t count;
    float x0, z0, x1, z1;
    bool visible;      /*in the view of the camera*/
} GfxChunk;

typedef struct {
    bool draw_scene;
    const GfxChunk *chunks; uint32_t nchunks;
    const SVert *dyn;   uint32_t dyn_count;   /*opaque, rebuilt each frame*/
    const SVert *trans; uint32_t trans_count; /*alpha blended, no depth write*/
    const SVert *add;   uint32_t add_count;   /*additive, no depth write*/
    SceneUniforms u;
    GfxExplored explored;
    float clear_color[4];
    float screen_tint[4];  /*rgb, a = full-screen overlay (damage flash, fades)*/
    float vignette;        /*0..1 darkening of the screen corners*/
    GfxPost post;
} SceneFrame;

typedef struct {
    const UIVert *v;
    uint32_t count;        /*triangle list*/
    uint32_t atlas_version;/*re-upload the atlas when it changes*/
    const uint8_t *atlas;  /*RGBA8*/
    int atlas_w, atlas_h;
} UIFrame;

typedef struct GLFWwindow GLFWwindow;

typedef struct {
    const char *name;
    /*GLFW window hints for this API (called before glfwCreateWindow).*/
    void (*window_hints)(void);
    bool (*init)(GLFWwindow *win, bool vsync);
    /*Material texture arrays, layers x (size x size) RGBA8, mipmapped:
     * colour (sRGB), and surface (normal x, y, height, roughness).*/
    void (*upload_materials)(const uint8_t *rgba, const uint8_t *surface, int size, int layers);
    void (*render)(const SceneFrame *scene, const UIFrame *ui, int fb_w, int fb_h);
    /*Read back the last presented frame as RGBA8 (top-left origin);
     * returns a malloc'ed buffer or NULL.*/
    uint8_t *(*screenshot)(int *w, int *h);
    void (*set_vsync)(bool on);
    void (*shutdown)(void);
    /*Human-readable GPU/driver line for the settings screen.*/
    const char *(*device_name)(void);
    /*Apply graphics settings (may rebuild render targets).*/
    void (*configure)(const RenderSettings *rs);
    unsigned caps;         /*GFX_CAP_*: effects this renderer has*/
} GfxBackend;

#define GFX_CAP_MSAA 1u
#define GFX_CAP_SHADOWS 2u
#define GFX_CAP_SSAO 4u

extern const GfxBackend gfx_gl_backend;
extern const GfxBackend gfx_vk_backend;
/*Is a Vulkan driver present at all? (volk can load the loader)*/
bool gfx_vk_available(void);
/*Result of the start-up probe (never touches the Vulkan loader again:
 * probing it while an OpenGL context is current crashed on some drivers
 * with overlay layers installed).*/
bool gfx_vk_cached(void);

#endif
