#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec3 inColor;

layout(location = 0) out vec3 vNormal;
layout(location = 1) out vec3 vColor;
layout(location = 2) out vec3 vWorld;

void main() {
    vNormal = inNormal;
    vColor = inColor;
    vWorld = inPos;
    gl_Position = pc.viewProj * vec4(inPos, 1.0);
}
