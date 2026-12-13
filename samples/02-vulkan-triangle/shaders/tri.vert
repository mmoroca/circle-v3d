#version 450

layout(push_constant) uniform Push {
    float angle;
} pc;

layout(location = 0) out vec3 vColor;

const vec2 kPositions[3] = vec2[](
    vec2( 0.0,  -0.75),
    vec2( 0.70,  0.55),
    vec2(-0.70,  0.55)
);

const vec3 kColors[3] = vec3[](
    vec3(1.0, 0.15, 0.15),
    vec3(0.15, 1.0, 0.25),
    vec3(0.20, 0.45, 1.0)
);

void main()
{
    vec2 p = kPositions[gl_VertexIndex];
    float c = cos(pc.angle);
    float s = sin(pc.angle);
    vec2 rot = vec2(p.x * c - p.y * s, p.x * s + p.y * c);
    gl_Position = vec4(rot, 0.0, 1.0);
    vColor = kColors[gl_VertexIndex];
}
