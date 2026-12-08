#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec3 vColor;
layout(location = 2) in float vSelected;
layout(location = 3) in vec3 vWorld;
layout(location = 4) in float vEmissive;
layout(location = 0) out vec4 outColor;

void main() {
    if (vEmissive > 0.5) {
        outColor = vec4(applyHaze(vColor, vWorld), 1.0);
        return;
    }
    vec3 c = applyHaze(toneMap(shade(vColor, vNormal, sunShadow(vWorld, normalize(vNormal)))), vWorld);
    c = mix(c, vec3(0.45, 1.0, 0.45), vSelected * 0.45);
    outColor = vec4(c, 1.0);
}
