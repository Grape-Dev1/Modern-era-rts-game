// Shared push constants for every 3D pipeline.
layout(push_constant) uniform Push {
    mat4 viewProj;
    vec4 mapSize;     // x = world width (m), y = world height (m), z = sea level (m), w = time (s)
    vec4 sunDir;      // xyz = direction toward the sun
    vec4 cameraPos;   // xyz = camera position in world space
} pc;

layout(set = 0, binding = 0) uniform sampler2D fogTex;

// 1 where the player sees now, dimmer where explored, dark where never seen.
float fogFactor(vec2 worldXZ) {
    vec2 uv = worldXZ / pc.mapSize.xy;
    return texture(fogTex, uv).r;
}

vec3 shade(vec3 albedo, vec3 n) {
    float diffuse = max(dot(normalize(n), normalize(pc.sunDir.xyz)), 0.0);
    vec3 sky = vec3(0.55, 0.62, 0.72);
    return albedo * (0.30 * sky + 0.85 * diffuse * vec3(1.0, 0.96, 0.88));
}
