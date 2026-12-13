#version 450

layout(location = 0) in vec3 vWorldNormal;
layout(location = 1) in vec3 vWorldPos;
layout(location = 2) in vec2 vUV;
layout(location = 3) in vec3 vColor;

layout(location = 0) out vec4 outColor;

void main()
{
    vec3 N = normalize(vWorldNormal);
    vec3 L = normalize(vec3(0.55, 0.85, 0.70));
    vec3 V = normalize(vec3(0.0, 0.4, 4.2) - vWorldPos);
    vec3 H = normalize(L + V);

    // Subtle procedural 4x4 tile pattern + crisp edge bevel per cube face
    vec2 cell = floor(vUV * 4.0);
    float checker = mod(cell.x + cell.y, 2.0);
    vec2 edge = min(vUV, 1.0 - vUV);
    float border = smoothstep(0.025, 0.055, min(edge.x, edge.y));

    vec3 albedo = mix(vColor * 0.76, vColor * 1.04, checker);
    albedo = mix(vec3(0.10, 0.12, 0.16), albedo, border);

    float diff = max(dot(N, L), 0.0);
    float spec = pow(max(dot(N, H), 0.0), 32.0) * 0.45;
    float rim  = pow(1.0 - max(dot(N, V), 0.0), 3.0) * 0.18;

    vec3 lit = albedo * (0.22 + 0.82 * diff) + vec3(spec) + vec3(0.35, 0.55, 0.90) * rim;
    outColor = vec4(clamp(lit, 0.0, 1.0), 1.0);
}
