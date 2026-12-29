#version 450
layout(location=0) in vec3 stq;
layout(location=1) in vec4 tint;
layout(location=2) flat in uint textureId;
layout(location=0) out vec4 result;
layout(std430,binding=0) readonly buffer Materials { uvec4 materials[]; };
layout(std430,binding=1) readonly buffer Pixels { uint pixels[]; };

uint coord(float uv, uint dim, uint mode) {
    float t = mode == 0u ? fract(uv) : clamp(uv, 0.0, 1.0);
    return min(uint(t * float(dim)), dim - 1u);
}

void main() {
    uvec4 m = materials[textureId];
    vec2 texcoord = stq.xy / stq.z;
    uint x = coord(texcoord.x, m.y, (m.w >> 3u) & 3u);
    uint y = coord(texcoord.y, m.z, (m.w >> 5u) & 3u);
    uint c = pixels[m.x + y * m.y + x];
    vec4 texel = vec4((uvec4(c) >> uvec4(0,8,16,24)) & 255u);
    uint functionId = m.w & 3u;
    bool useAlpha = (m.w & 4u) != 0u;
    vec3 rgb = texel.rgb * tint.rgb / 128.0;
    float alpha = tint.a;
    if (functionId == 1u) rgb = texel.rgb;
    if (functionId >= 2u) rgb += tint.a;
    if (useAlpha) {
        alpha = texel.a;
        if (functionId == 0u) alpha *= tint.a / 128.0;
        if (functionId == 2u) alpha += tint.a;
    }
    if (floor(alpha + 0.01) < float((m.w >> 8u) & 255u)) discard;
    if ((m.w & 0x1000000u) != 0u) rgb *= float((m.w >> 16u) & 255u) / 128.0;
    result = clamp(vec4(rgb / 255.0, alpha / 128.0), 0.0, 1.0);
}
