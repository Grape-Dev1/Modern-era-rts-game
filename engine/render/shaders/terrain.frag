#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec3 vColor;
layout(location = 2) in vec3 vWorld;
layout(location = 0) out vec4 outColor;

float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }

float valueNoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(i), hash(i + vec2(1, 0)), f.x), mix(hash(i + vec2(0, 1)), hash(i + vec2(1, 1)), f.x), f.y);
}

// Breaks up the flat vertex colours: large dry/lush patches, medium clumps and fine grain.
// Finer layers fade out with distance (by screen-space footprint) so they never shimmer.
vec3 groundDetail(vec3 albedo, vec2 xz) {
    float footprint = length(fwidth(xz));
    float patches = valueNoise(xz / 70.0) * 0.6 + valueNoise(xz / 23.0) * 0.4;
    // Terrain stays calmer than the units (style guide): slightly desaturated, gentle variation.
    float lum = dot(albedo, vec3(0.3, 0.55, 0.15));
    albedo = mix(albedo, vec3(lum), 0.22) * 0.92;
    vec3 dry = albedo * vec3(1.08, 1.03, 0.86);
    vec3 lush = albedo * vec3(0.9, 0.97, 0.88);
    vec3 c = mix(lush, dry, smoothstep(0.3, 0.75, patches));
    float clumps = valueNoise(xz / 5.0) - 0.5;
    c *= 1.0 + clumps * 0.22 * (1.0 - smoothstep(2.0, 6.0, footprint));
    float grain = valueNoise(xz / 0.9) - 0.5;
    c *= 1.0 + grain * 0.16 * (1.0 - smoothstep(0.3, 1.2, footprint));
    return c;
}

void main() {
    vec3 albedo = groundDetail(vColor, vWorld.xz);
    vec3 c = shade(albedo, vNormal, sunShadow(vWorld, normalize(vNormal)));
    // Faint 32 m grid to help judge distance.
    vec2 g = abs(fract(vWorld.xz / 32.0 + 0.5) - 0.5) * 32.0;
    float line = 1.0 - smoothstep(0.0, 0.25, min(g.x, g.y));
    c = mix(c, c * 0.82, line * 0.5);
    outColor = vec4(applyHaze(toneMap(c), vWorld) * fogFactor(vWorld.xz), 1.0);
}
