#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 inPos;      // unit cube, base at y = 0
layout(location = 1) in vec3 inNormal;
// Per instance
layout(location = 2) in vec4 iPosYaw;    // xyz = world position of the base, w = yaw (radians)
layout(location = 3) in vec4 iScaleSel;  // xyz = size in metres, w = selected (0 or 1)
layout(location = 4) in vec4 iColor;

layout(location = 0) out vec3 vNormal;
layout(location = 1) out vec3 vColor;
layout(location = 2) out float vSelected;
layout(location = 3) out vec3 vWorld;
layout(location = 4) out float vEmissive;

void main() {
    float c = cos(iPosYaw.w), s = sin(iPosYaw.w);
    // Local +z is the unit's forward direction.
    mat3 rot = mat3(c, 0.0, -s,  0.0, 1.0, 0.0,  s, 0.0, c);
    vec3 world = rot * (inPos * iScaleSel.xyz) + iPosYaw.xyz;
    vNormal = rot * inNormal;
    vColor = iColor.rgb;
    // Colour alpha >= 2 marks a self-lit box: tracers, muzzle flashes, explosions.
    vEmissive = iColor.a >= 2.0 ? 1.0 : 0.0;
    vSelected = iScaleSel.w;
    vWorld = world;
    gl_Position = pc.viewProj * vec4(world, 1.0);
}
