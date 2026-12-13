#version 450

layout(push_constant) uniform Push {
    mat4 mvp;
    mat4 model;
} pc;

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec3 inColor;

layout(location = 0) out vec3 vWorldNormal;
layout(location = 1) out vec3 vWorldPos;
layout(location = 2) out vec2 vUV;
layout(location = 3) out vec3 vColor;

void main()
{
    vec4 worldPos = pc.model * vec4(inPos, 1.0);
    vWorldPos     = worldPos.xyz;
    vWorldNormal  = normalize(mat3(pc.model) * inNormal);
    vUV           = inUV;
    vColor        = inColor;
    gl_Position   = pc.mvp * vec4(inPos, 1.0);
}
