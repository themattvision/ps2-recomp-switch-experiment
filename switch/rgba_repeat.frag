#version 450
// Flat, modulated RGBA with explicit UV, repeat wrapping, bilinear filtering
// and texture alpha. The input is decoded, one RGBA word per texel.
layout(location=0) flat in vec4 tint;
layout(location=1) in vec3 st;
layout(location=3) flat in uint setupId;
layout(location=0) out vec4 result;
layout(std430,binding=0) readonly buffer Setups { uint state[]; };
layout(std430,binding=1) readonly buffer Textures { uint texels[]; };

vec4 tap(ivec2 pos, ivec2 mask, uint base) {
    ivec2 p = pos & mask;
    uint c = texels[base + uint(p.y * (mask.x + 1) + p.x)];
    return vec4((uvec4(c) >> uvec4(0,8,16,24)) & 255u);
}

void main() {
    uint index = setupId * 48u;
    uint dims = state[index + 15u];
    uint base = state[index + 24u];
    ivec2 mask = (ivec2(1) << ivec2(dims & 255u, (dims >> 8u) & 255u)) - 1;
    vec2 uv = st.xy / 16.0 - 0.5;
    ivec2 p = ivec2(floor(uv));
    vec2 f = fract(uv);
    vec4 a = mix(tap(p, mask, base), tap(p+ivec2(1,0), mask, base), f.x);
    vec4 b = mix(tap(p+ivec2(0,1), mask, base), tap(p+ivec2(1,1), mask, base), f.x);
    uvec4 rgba = uvec4(floor(mix(a, b, f.y) + 0.5));
    result = vec4(min((rgba * uvec4(tint)) >> 7u, uvec4(255))) / 255.0;
}
