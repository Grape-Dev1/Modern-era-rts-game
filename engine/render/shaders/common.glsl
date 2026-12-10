// Shared push constants, resources and lighting for every 3D pipeline.
layout(push_constant) uniform Push {
    mat4 viewProj;
    vec4 mapSize;     // x = world width (m), y = world height (m), z = sea level (m), w = time (s)
    vec4 sunDir;      // xyz = direction toward the sun
    vec4 cameraPos;   // xyz = camera position in world space
} pc;

layout(set = 0, binding = 0) uniform sampler2D fogTex;
layout(set = 0, binding = 1) uniform sampler2DShadow shadowMap;
layout(set = 0, binding = 2) uniform Frame {
    mat4 lightViewProj;
    vec4 shadowParams;  // x = 1 / shadow map size, y = shadows on, z = radius of the shadowed area (m)
    vec4 shadowCenter;  // xz = centre of the shadowed area
} frame;

// Light colours (linear, HDR). Everything is tone-mapped at the end, so the sun can be bright.
const vec3 kSunColor = vec3(1.0, 0.95, 0.86) * 1.35;
const vec3 kSkyColor = vec3(0.55, 0.65, 0.80) * 0.45;
const vec3 kGroundBounce = vec3(0.34, 0.31, 0.24) * 0.30;
const vec3 kHazeColor = vec3(0.62, 0.70, 0.78);

// 1 where the player sees now, dimmer where explored, dark where never seen.
float fogFactor(vec2 worldXZ) {
    vec2 uv = worldXZ / pc.mapSize.xy;
    return texture(fogTex, uv).r;
}

// 1 = in sunlight, 0 = in shadow. 3x3 taps of hardware 2x2 PCF give soft-edged shadows.
float sunShadow(vec3 world, vec3 n) {
    if (frame.shadowParams.y < 0.5) return 1.0;
    float texel = frame.shadowParams.x;
    float worldTexel = 2.0 * frame.shadowParams.z * texel;
    // Normal offset: sample slightly off the surface so it doesn't shadow itself.
    vec3 p = world + n * worldTexel * 1.5;
    vec4 clip = frame.lightViewProj * vec4(p, 1.0);
    vec3 s = clip.xyz / clip.w;
    vec2 uv = s.xy * 0.5 + 0.5;
    if (s.z >= 1.0 || any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return 1.0;  // outside the map
    float lit = 0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) lit += texture(shadowMap, vec3(uv + vec2(x, y) * texel, s.z));
    lit /= 9.0;
    // Fade shadows out near the edge of the shadowed area instead of a hard cut-off.
    float d = length(world.xz - frame.shadowCenter.xz) / frame.shadowParams.z;
    return mix(lit, 1.0, smoothstep(0.8, 1.0, d));
}

// Diffuse sun + sky light, used by terrain and placeholder boxes.
vec3 shade(vec3 albedo, vec3 n, float shadow) {
    n = normalize(n);
    float diffuse = max(dot(n, normalize(pc.sunDir.xyz)), 0.0);
    vec3 ambient = mix(kGroundBounce, kSkyColor, n.y * 0.5 + 0.5);
    return albedo * (ambient + diffuse * shadow * kSunColor);
}

vec3 shade(vec3 albedo, vec3 n) { return shade(albedo, n, 1.0); }

// Filmic tone mapping (ACES fit by Krzysztof Narkowicz): soft highlights, richer mid-tones.
vec3 toneMap(vec3 c) {
    c *= 0.58;  // exposure
    return clamp((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0);
}

// Atmospheric haze: distant ground fades toward the sky colour, which gives the map depth.
vec3 applyHaze(vec3 c, vec3 world) {
    float d = length(world - pc.cameraPos.xyz);
    float h = 1.0 - exp(-max(d - 150.0, 0.0) * 0.00035);
    return mix(c, kHazeColor, h * 0.55);
}
