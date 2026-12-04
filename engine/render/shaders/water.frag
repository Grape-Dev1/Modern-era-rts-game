#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 vWorld;
layout(location = 0) out vec4 outColor;

void main() {
    float t = pc.mapSize.w;
    float ripple = sin(vWorld.x * 0.08 + t * 0.9) * sin(vWorld.z * 0.07 - t * 0.7);
    vec3 n = normalize(vec3(ripple * 0.08, 1.0, ripple * 0.06));
    vec3 deep = vec3(0.05, 0.16, 0.24);
    vec3 c = shade(deep, n) + vec3(0.03, 0.05, 0.06) * (ripple * 0.5 + 0.5);
    outColor = vec4(applyHaze(toneMap(c), vWorld) * fogFactor(vWorld.xz), 0.82);
}
