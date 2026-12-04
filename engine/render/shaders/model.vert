#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// Model vertex (assets::Vertex)
layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inTangent;
layout(location = 7) in vec4 inColor;    // baked dirt / occlusion (glTF COLOR_0), white if absent
// Per instance (render::UnitInstance)
layout(location = 4) in vec4 iPosYaw;    // xyz = world position of the base, w = yaw (radians)
layout(location = 5) in vec4 iScaleSel;  // xyz = scale, w = selected (0 or 1)
layout(location = 6) in vec4 iColor;     // team colour

layout(location = 0) out vec3 vWorld;
layout(location = 1) out vec3 vNormal;
layout(location = 2) out vec4 vTangent;
layout(location = 3) out vec2 vUV;
layout(location = 4) out vec3 vTeam;
layout(location = 5) out float vSelected;
layout(location = 6) out vec4 vColor;

void main() {
    float c = cos(iPosYaw.w), s = sin(iPosYaw.w);
    // Local +z is the unit's forward direction (glTF and our style guide agree on this).
    mat3 rot = mat3(c, 0.0, -s,  0.0, 1.0, 0.0,  s, 0.0, c);
    vec3 world = rot * (inPos * iScaleSel.xyz) + iPosYaw.xyz;
    vWorld = world;
    vNormal = rot * (inNormal / iScaleSel.xyz);
    vTangent = vec4(rot * (inTangent.xyz * iScaleSel.xyz), inTangent.w);
    vUV = inUV;
    vTeam = iColor.rgb;
    vSelected = iScaleSel.w;
    vColor = inColor;
    gl_Position = pc.viewProj * vec4(world, 1.0);
}
