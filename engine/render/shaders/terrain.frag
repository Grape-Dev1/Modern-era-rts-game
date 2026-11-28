#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec3 vColor;
layout(location = 2) in vec3 vWorld;
layout(location = 0) out vec4 outColor;

void main() {
    vec3 c = shade(vColor, vNormal);
    // Faint 32 m grid to help judge distance.
    vec2 g = abs(fract(vWorld.xz / 32.0 + 0.5) - 0.5) * 32.0;
    float line = 1.0 - smoothstep(0.0, 0.25, min(g.x, g.y));
    c = mix(c, c * 0.82, line * 0.5);
    outColor = vec4(c * fogFactor(vWorld.xz), 1.0);
}
