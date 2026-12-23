#version 450
#extension GL_GOOGLE_include_directive : require
// Linear-space lighting into the HDR target. p0.x = pass:
// 0 opaque, 1 alpha blended, 2 additive.
#include "common.glsl"
#include "scene_ubo.glsl"
SAMPLER(1, sampler2DArray, u_tex);
SAMPLER(2, sampler2D, u_explored);
#ifdef VULKAN
SAMPLER(6, sampler2DArray, u_surf); // normal x, y, height, roughness
#else
SAMPLER(3, sampler2DArray, u_surf);
#endif
#ifdef VULKAN
// Vulkan only: scene depth (soft particles) and the shadow maps
SAMPLER(3, sampler2D, u_depth);
SAMPLER(4, sampler2DShadow, u_sun_shadow);
SAMPLER(5, samplerCube, u_torch_shadow);
#endif
PUSH_BLOCK;
LOC(0) in vec3 v_wpos;
LOC(1) in vec3 v_nrm;
LOC(2) in vec2 v_uv;
LOC(3) flat in vec2 v_layers;
LOC(4) in float v_glow;
LOC(5) flat in int v_flags;
LOC(6) in vec4 v_col;
LOC(7) in float v_blend;
layout(location = 0) out vec4 o_col;

#ifdef VULKAN
// 1 = lit, 0 = in the sun's shadow (3x3 PCF on the hardware comparison)
float sun_shadow(vec3 wp, vec3 n) {
    vec4 c = sun_vp * vec4(wp + n * 0.06, 1.0);
    vec3 p = c.xyz / c.w;
    vec2 uv = p.xy * 0.5 + 0.5;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return 1.0;
    float z = p.z * 0.5 + 0.5 - 0.0015;
    float s = 0.0;
    for (int y = -1; y <= 1; y++)
        for (int x = -1; x <= 1; x++) s += texture(u_sun_shadow, vec3(uv + vec2(x, y) * shadow.w, z));
    return s / 9.0;
}
// player's torch: cube map of distance / radius
float torch_shadow(vec3 wp, vec3 n, vec4 lp) {
    vec3 d = wp + n * 0.05 - lp.xyz;
    float cur = length(d) / lp.w - 0.012;
    vec3 a = safe_dir(cross(d, abs(d.y) < 0.9 * length(d) ? vec3(0, 1, 0) : vec3(1, 0, 0)), vec3(1, 0, 0));
    vec3 b = cross(safe_dir(d, vec3(0.0, 1.0, 0.0)), a);
    float r = 0.015 * length(d);
    float s = 0.0;
    s += cur < texture(u_torch_shadow, d + (a + b) * r).r ? 1.0 : 0.0;
    s += cur < texture(u_torch_shadow, d + (a - b) * r).r ? 1.0 : 0.0;
    s += cur < texture(u_torch_shadow, d + (-a + b) * r).r ? 1.0 : 0.0;
    s += cur < texture(u_torch_shadow, d + (-a - b) * r).r ? 1.0 : 0.0;
    return s * 0.25;
}
float linear_depth(float d) {
    float z = d * 2.0 - 1.0;
    return 2.0 * proj.x * proj.y / (proj.y + proj.x - z * (proj.y - proj.x));
}
// particles and glows fade out where they cut into walls and floors
float soft_fade() {
    if (proj.z <= 0.0) return 1.0;
    float scene = linear_depth(texture(u_depth, gl_FragCoord.xy / proj.zw).r);
    float self = linear_depth(gl_FragCoord.z);
    return clamp((scene - self) / 0.35, 0.0, 1.0);
}
#endif

// Normal map without vertex tangents: the frame comes from how the
// position and the texture coordinates change across the pixel.
vec3 bump(vec3 n, vec2 m, vec2 uv) {
    vec3 dp1 = dFdx(v_wpos), dp2 = dFdy(v_wpos);
    vec2 du1 = dFdx(uv), du2 = dFdy(uv);
    vec3 p2 = cross(dp2, n), p1 = cross(n, dp1);
    vec3 T = p2 * du1.x + p1 * du2.x;
    vec3 B = p2 * du1.y + p1 * du2.y;
    float k = max(dot(T, T), dot(B, B));
    if (k < 1e-12) return n;
    k = inversesqrt(k);
    return safe_dir(T * k * m.x + B * k * m.y + n * sqrt(max(1.0 - dot(m, m), 0.05)), n);
}

// What the light of every source adds up to on a surface.
void shade(vec3 n, vec3 V, float rough, bool body, out vec3 diffuse, out vec3 specular) {
    float r2 = rough * rough;
    float shininess = max(2.0 / max(r2 * r2, 1e-3) - 2.0, 0.5);
    float spec_norm = (shininess + 8.0) / 25.13;
    // light from the sky above, a warmer and darker one from the ground
    vec3 amb = to_linear(ambient.rgb);
    diffuse = mix(amb * vec3(0.50, 0.44, 0.40), amb * vec3(1.02, 1.05, 1.12), n.y * 0.5 + 0.5);
    specular = vec3(0.0);
    float wrap = body ? 0.35 : 0.0;
    if (sun_dir.w > 0.0) {
        vec3 L = safe_dir(sun_dir.xyz, vec3(0.0, 1.0, 0.0));
        float raw = dot(n, L);
        float ndl = max((raw + wrap) / (1.0 + wrap), 0.0);
        vec3 sc = to_linear(sun_col.rgb) * sun_dir.w;
#ifdef VULKAN
        if (shadow.x > 0.5 && ndl > 0.0) sc *= sun_shadow(v_wpos, safe_dir(v_nrm, vec3(0.0, 1.0, 0.0)));
#endif
        diffuse += sc * ndl;
        vec3 H = safe_dir(L + V, n);
        specular += sc * safe_pow(dot(n, H), shininess) * spec_norm * max(raw, 0.0);
    }
    int nl = int(misc.x);
    for (int i = 0; i < nl; i++) {
        vec4 lp = lights[i * 2];
        vec3 L = lp.xyz - v_wpos;
        float d = length(L);
        if (d > lp.w) continue;
        vec4 lc = lights[i * 2 + 1];
        L /= max(d, 1e-3);
        float att = 1.0 - d / lp.w;
        att *= att;
        float raw = dot(n, L);
        float ndl = max((raw + wrap) / (1.0 + wrap), 0.0);
        vec3 c = to_linear(lc.rgb) * lc.a * att;
#ifdef VULKAN
        if (i == 0 && shadow.y > 0.5) c *= mix(0.42, 1.0, torch_shadow(v_wpos, safe_dir(v_nrm, vec3(0.0, 1.0, 0.0)), lp));
#endif
        diffuse += c * (ndl * 0.82 + 0.18);
        vec3 H = safe_dir(L + V, n);
        specular += c * safe_pow(dot(n, H), shininess) * spec_norm * max(raw, 0.0);
    }
}

// Water: two ripple maps sliding over each other, deep where v_col.a says
// so, the sky in it at a shallow angle, foam along the shore.
vec4 water(vec3 V) {
    float t = cam_pos.w;
    vec2 w = v_wpos.xz;
    vec2 m = texture(u_surf, vec3(w * 0.23 + vec2(t * 0.021, t * 0.013), v_layers.x)).xy +
             texture(u_surf, vec3(w.yx * 0.41 + vec2(-t * 0.017, t * 0.024), v_layers.x)).xy - 1.0;
    vec3 n = safe_dir(vec3(m.x * 0.9, 1.0, m.y * 0.9), vec3(0.0, 1.0, 0.0));
    float depth = smoothstep(0.0, 1.0, v_col.a);
    vec3 diffuse, specular;
    shade(n, V, 0.16, false, diffuse, specular);
    vec3 tint = v_col.rgb;
    vec3 body = mix(tint * vec3(0.30, 0.62, 0.60), tint * vec3(0.03, 0.13, 0.20), depth) * (diffuse + 0.02);
    float fres = 0.04 + 0.96 * safe_pow(1.0 - max(dot(n, V), 0.0), 5.0);
    vec3 sky = to_linear(ambient.rgb) * vec3(0.55, 0.75, 1.0) + sun_dir.w * vec3(0.10, 0.16, 0.24);
    // light broken up on the bottom, seen through the shallows
    float ca = texture(u_surf, vec3(w * 0.33 + m * 0.06 - vec2(t * 0.012), v_layers.x)).b;
    body += tint * diffuse * safe_pow(ca, 6.0) * 1.6 * (1.0 - depth * 0.75);
    float edge = 1.0 - smoothstep(0.02, 0.30, v_col.a + (ca - 0.5) * 0.22 + sin(t * 1.1 + w.x * 1.7 + w.y) * 0.03);
    vec3 col = mix(body, sky, fres) + specular * 0.9;
    col = mix(col, diffuse * 0.75, edge * 0.55);
    return vec4(col, clamp(mix(0.42, 0.93, depth) + fres * 0.4 + edge * 0.2, 0.0, 1.0));
}

void main() {
    int pass = int(pc.p0.x + 0.5);
    float expl = texture(u_explored, (v_wpos.xz + 0.5) / misc.y).r;
    float pd = length(v_wpos.xz - player_pos.xz);
    float vis = 1.0 - smoothstep(player_pos.w - 2.2, player_pos.w + 0.6, pd);
    if ((v_flags & 16) != 0) { expl = 1.0; vis = 1.0; }
    if (expl < 0.03) discard;
    // the unknown closes in softly, not tile by tile
    float known = smoothstep(0.06, 0.92, expl);
    vec4 tex = texture(u_tex, vec3(v_uv, v_layers.x));
    float soft = 1.0;
#ifdef VULKAN
    if (pass != 0) soft = soft_fade();
#endif
    if (pass == 2) {
        vec4 b = tex * v_col;
        o_col = vec4(finite(b.rgb * b.a * max(vis, 0.0) * soft * known * 1.6), 1.0);
        return;
    }
    if ((v_flags & (64 | 128)) != 0 && pass == 0) {
        float keep = (v_flags & 64) != 0 ? v_col.a : 1.0;
        if ((v_flags & 128) != 0 && cut_dir.w > 0.5) { // roofs and trees between the camera and the hero
            vec3 hero = player_pos.xyz + vec3(0.0, 0.8, 0.0);
            vec3 ray = hero - cam_pos.xyz;
            float len = length(ray);
            ray /= max(len, 1e-3);
            vec3 d = v_wpos - cam_pos.xyz;
            float along = dot(d, ray);
            float side = length(d - ray * along);
            float k = (1.0 - smoothstep(1.3, 2.4, side)) * (1.0 - smoothstep(len - 1.0, len - 0.4, along));
            keep *= 1.0 - 0.94 * k;
        }
        if (keep < fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) * 0.98 + 0.01) discard;
    }

    vec3 V = safe_dir(cam_pos.xyz - v_wpos, vec3(0.0, 1.0, 0.0));
    vec3 fogc = to_linear(fog.rgb);
    vec3 lit, base;
    float alpha = 1.0;
    if ((v_flags & 2) != 0) {
        vec4 w = water(V);
        lit = w.rgb;
        base = w.rgb;
        alpha = w.a;
    } else {
        vec4 surf = texture(u_surf, vec3(v_uv, v_layers.x));
        vec2 mp = material(v_layers.x); // x = specular strength, y = roughness
        if (v_blend > 0.001) {
            // the higher relief wins: grass between stones, sand over rock
            vec4 tex2 = texture(u_tex, vec3(v_uv, v_layers.y));
            vec4 surf2 = texture(u_surf, vec3(v_uv, v_layers.y));
            float w = clamp((v_blend - 0.5) * 2.4 + (surf2.b - surf.b) * 0.9 + 0.5, 0.0, 1.0);
            tex = mix(tex, tex2, w);
            surf = mix(surf, surf2, w);
            mp = mix(mp, material(v_layers.y), w);
        }
        vec4 b = tex * v_col;
        if (pass == 0 && (v_flags & 64) == 0 && b.a < 0.35) discard;
        base = b.rgb;
        alpha = b.a;
        bool body = (v_flags & 32) != 0;
        vec3 n = safe_dir(v_nrm, vec3(0.0, 1.0, 0.0));
        vec3 geo = n;
        n = bump(n, surf.xy * 2.0 - 1.0, v_uv);
        vec3 diffuse, specular;
        shade(n, V, clamp(mp.y * (0.55 + surf.a * 0.9), 0.08, 1.0), body, diffuse, specular);
        // the hollows of the relief stay darker
        diffuse *= 0.72 + 0.40 * surf.b;
        lit = base * diffuse + specular * mp.x + base * v_glow * 3.0;
        if (body) {
            float rim = safe_pow(1.0 - max(dot(geo, V), 0.0), 3.0) * (0.35 + 0.65 * max(geo.y, 0.0));
            lit += (to_linear(ambient.rgb) * 0.9 + diffuse * 0.35) * rim * (0.25 + base);
        }
    }
    // seen before but out of sight: a cold grey "memory" of the place
    vec3 mem = vec3(luma(base)) * to_linear(vec3(0.62, 0.70, 0.95) * ambient.a);
    vec3 col = mix(mem, lit, vis);
    float cd = length(v_wpos - cam_pos.xyz);
    col = mix(col, fogc, 1.0 - exp(-fog.a * max(cd - 14.0, 0.0)));
    col = mix(fogc, col, known);
    o_col = vec4(finite(col), pass == 1 ? min(finite(alpha * soft), 1.0) : 1.0);
}
