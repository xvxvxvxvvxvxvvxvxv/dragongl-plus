#version 450
#extension GL_GOOGLE_include_directive : require
// World, entities and effects (every SVert of gfx.h).
#include "common.glsl"
#include "scene_ubo.glsl"
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_nrm;
layout(location = 2) in vec2 a_uv;
layout(location = 3) in vec3 a_mats; // material, second material, blend
layout(location = 4) in float a_glow;
layout(location = 5) in float a_flags;
layout(location = 6) in vec4 a_col;
LOC(0) out vec3 v_wpos;
LOC(1) out vec3 v_nrm;
LOC(2) out vec2 v_uv;
LOC(3) flat out vec2 v_layers;
LOC(4) out float v_glow;
LOC(5) flat out int v_flags;
LOC(6) out vec4 v_col;
LOC(7) out float v_blend;
void main() {
    vec3 p = a_pos;
    int fl = int(a_flags + 0.5);
    float t = cam_pos.w;
    // cut-away: wall tops between the camera and the player sink
    if ((fl & 1) != 0 && cut_dir.w > 0.5) {
        vec2 d = p.xz - player_pos.xz;
        vec2 f = cut_dir.xy;
        float along = dot(d, -f);
        float lat = abs(d.x * f.y - d.y * f.x);
        float k = smoothstep(0.3, 1.3, along) * (1.0 - smoothstep(2.0 + along * 0.35, 3.5 + along * 0.45, lat)) *
                  (1.0 - smoothstep(11.0, 14.0, along));
        p.y = mix(p.y, min(p.y, 0.16), k);
    }
    if ((fl & 2) != 0) p.y += sin(t * 1.3 + p.x * 1.3 + p.z * 0.9) * 0.018 + sin(t * 0.9 - p.x * 0.7 + p.z * 1.7) * 0.012;
    if ((fl & 8) != 0) { // leaves and grass: a slow gust and a quick flutter
        float gust = sin(t * 0.9 + a_pos.x * 0.35 + a_pos.z * 0.25) * 0.5 + 0.5;
        float sway = sin(t * 2.3 + a_pos.x * 2.0 + a_pos.z * 1.3) * (0.3 + 0.7 * gust);
        p.xz += vec2(sway, sway * 0.6) * 0.035 * min(a_pos.y, 3.0);
    }
    vec2 uv = a_uv;
    if ((fl & 4) != 0) uv += vec2(t * 0.02, -t * 0.015);
    v_wpos = p;
    v_nrm = a_nrm;
    v_uv = uv;
    v_layers = a_mats.xy;
    v_blend = a_mats.z;
    v_glow = a_glow;
    v_flags = fl;
    v_col = vec4(to_linear(a_col.rgb), a_col.a);
    gl_Position = viewproj * vec4(p, 1.0);
#ifdef VULKAN
    gl_Position.y = -gl_Position.y;
    gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5;
#endif
}
