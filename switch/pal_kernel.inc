// Shared by the compute shader and the host conformance test.
// PSMCT32 pages are 64x32. PSMCT16S pairs x and x+8 in a single word.
// One invocation owns both halfwords, so no atomic updates are needed.
uint sample32(uint x, uint y) {
    uint page = (y >> 5u) * 10u + (x >> 6u);
    return src[page * 2048u + (offsets[(y & 31u) * 64u + (x & 63u)] >> 2u)];
}
uint pairMix(uint l, uint r, uint f) {
    return (((l & 0x00ff00ffu) * (16u-f) + (r & 0x00ff00ffu) * f + 0x00080008u) >> 4u) & 0x00ff00ffu;
}
uint packed16(uint x, uint y) {
    uint k = 14u*y + 15u;
    uint b = k >> 4u;
    uint l = sample32(x, b == 0u ? 0u : b-1u), r = sample32(x,b);
    uint rb = pairMix(l,r,k & 15u), ga = pairMix(l >> 8u,r >> 8u,k & 15u);
    return ((rb >> 3u) & 31u) | ((ga << 2u) & 0x3e0u) |
           ((rb >> 9u) & 0x7c00u) | ((ga >> 8u) & 0x8000u);
}
void resolvePair(uint lane, uint y) {
    uint x = (lane & 7u) + ((lane >> 3u) << 4u);
    uint page = (y >> 6u) * 10u + (x >> 6u);
    uint off = offsets[2048u + (y & 63u) * 64u + (x & 63u)];
    dst[page * 2048u + (off >> 2u)] = packed16(x,y) | (packed16(x+8u,y) << 16u);
}
