#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// Physically based shading (glTF metallic-roughness model): one sun plus sky light.

layout(set = 1, binding = 0) uniform sampler2D baseColorTex;
layout(set = 1, binding = 1) uniform sampler2D metalRoughTex;  // G = roughness, B = metallic
layout(set = 1, binding = 2) uniform sampler2D normalTex;
layout(set = 1, binding = 3) uniform Material {
    vec4 baseColorFactor;
    vec4 params;   // x = metallic, y = roughness, z = normal scale, w = alpha cutoff
    uvec4 flags;   // x = tint with team colour, y = alpha mask, z = has normal map
} mat;

layout(location = 0) in vec3 vWorld;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in vec4 vTangent;
layout(location = 3) in vec2 vUV;
layout(location = 4) in vec3 vTeam;
layout(location = 5) in float vSelected;
layout(location = 0) out vec4 outColor;

const float PI = 3.14159265;

float distributionGGX(float NdotH, float a) {
    float a2 = a * a;
    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / (PI * d * d);
}

float visibilitySmithGGX(float NdotV, float NdotL, float a) {
    float k = a * 0.5;
    float gv = NdotV / (NdotV * (1.0 - k) + k);
    float gl = NdotL / (NdotL * (1.0 - k) + k);
    return gv * gl / max(4.0 * NdotV * NdotL, 1e-4);
}

vec3 fresnelSchlick(float cosTheta, vec3 f0) {
    return f0 + (1.0 - f0) * pow(1.0 - cosTheta, 5.0);
}

// Cheap analytic stand-in for a pre-filtered environment map (Karis, "Mobile PBR").
vec3 envBRDFApprox(vec3 f0, float roughness, float NdotV) {
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NdotV)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    return f0 * ab.x + ab.y;
}

void main() {
    vec4 base = texture(baseColorTex, vUV) * mat.baseColorFactor;
    if (mat.flags.y != 0u && base.a < mat.params.w) discard;
    vec3 albedo = base.rgb;
    if (mat.flags.x != 0u) albedo *= vTeam;

    vec4 mr = texture(metalRoughTex, vUV);
    float metallic = clamp(mat.params.x * mr.b, 0.0, 1.0);
    float roughness = clamp(mat.params.y * mr.g, 0.04, 1.0);

    vec3 N = normalize(vNormal);
    if (!gl_FrontFacing) N = -N;  // models are drawn without back-face culling
    if (mat.flags.z != 0u) {
        vec3 T = normalize(vTangent.xyz - N * dot(N, vTangent.xyz));
        vec3 B = cross(N, T) * vTangent.w;
        vec3 tn = texture(normalTex, vUV).xyz * 2.0 - 1.0;
        tn.xy *= mat.params.z;
        N = normalize(mat3(T, B, N) * tn);
    }

    vec3 V = normalize(pc.cameraPos.xyz - vWorld);
    vec3 L = normalize(pc.sunDir.xyz);
    vec3 H = normalize(V + L);
    float NdotL = max(dot(N, L), 0.0);
    float NdotV = max(dot(N, V), 1e-3);
    float NdotH = max(dot(N, H), 0.0);
    float VdotH = max(dot(V, H), 0.0);

    vec3 f0 = mix(vec3(0.04), albedo, metallic);
    vec3 diffuseColor = albedo * (1.0 - metallic);
    float a = roughness * roughness;

    // Same sun and sky colours as the terrain, so models sit in the scene.
    vec3 sunColor = vec3(1.0, 0.96, 0.88) * 0.85;
    vec3 skyColor = vec3(0.55, 0.62, 0.72) * 0.30;
    vec3 groundColor = vec3(0.30, 0.28, 0.22) * 0.30;

    vec3 F = fresnelSchlick(VdotH, f0);
    vec3 specular = F * distributionGGX(NdotH, a) * visibilitySmithGGX(NdotV, NdotL, a);
    vec3 direct = (diffuseColor * (1.0 - F) + PI * specular) * sunColor * NdotL;

    vec3 ambientLight = mix(groundColor, skyColor, N.y * 0.5 + 0.5);
    vec3 ambient = diffuseColor * ambientLight + envBRDFApprox(f0, roughness, NdotV) * skyColor * 1.5;

    vec3 c = direct + ambient;
    c = mix(c, vec3(0.45, 1.0, 0.45), vSelected * 0.35);
    outColor = vec4(c, 1.0);
}
