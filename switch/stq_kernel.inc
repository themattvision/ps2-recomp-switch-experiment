// Shared by the game and the offline replay. Each pixel sees the original
// submission order, even when triangles overlap inside a tile.
bool accepts(float edge, float dx, float dy, float signum) {
    return edge * signum > 0.f ||
        (edge == 0.f && (dx * signum > 0.f || (dx == 0.f && dy * signum > 0.f)));
}
#ifndef STQ_RAW
uint tap256(int x, int y) { return texels[(uint(y)&255u)*256u+(uint(x)&255u)]; }
#endif
float channel(uint value, uint shift) { return float((value >> shift) & 255u); }
#ifdef SCENE_TILES
#include "scene_kernel.inc"
#else
uint filtered(float u, float v) {
    int l = int(floor(u)), t = int(floor(v));
    float fx = u-float(l), fy = v-float(t);
    uint a=tap256(l,t), b=tap256(l+1,t), c=tap256(l,t+1), d=tap256(l+1,t+1);
    uint rgba=0u;
    for (uint shift=0u; shift<32u; shift+=8u) {
        float lt=channel(a,shift), lb=channel(c,shift);
        float top=fma(channel(b,shift)-lt,fx,lt), bottom=fma(channel(d,shift)-lb,fx,lb);
        rgba |= uint(fma(bottom-top,fy,top)+0.5f) << shift;
    }
    return rgba;
}
#endif
float interpolateSTQ(uint i, float a, float b, float c) {
    STQ_PRECISE float second=triangles[i+6u]*b;
    return fma(triangles[i+12u],c,fma(triangles[i],a,second));
}
// At an integer boundary, avoid losing subpixel depth when a backend
// contracts or reassociates float operations. Multiply the 24-bit weight
// significand by the 16-bit depth difference as two integer limbs.
uint depthPart(float d, float w, bool fraction) {
    uint bits=floatBitsToUint(w);
    uint exponent=(bits>>23u)&255u;
    if (exponent<87u || exponent>127u || d==0.f) return 0u;
    uint sig=(bits&8388607u)|8388608u, scale=uint(abs(d));
    uint l=(sig&65535u)*scale, h=(sig>>16u)*scale+(l>>16u);
    uint lo=(l&65535u)|(h<<16u), hi=h>>16u;
    uint shift=150u-exponent;
    uint whole=shift<32u ? (hi<<(32u-shift))|(lo>>shift) : hi>>(shift-32u);
    uint part=shift<32u ? lo<<(32u-shift) : shift==32u ? lo :
        (lo>>(shift-32u))|(hi<<(64u-shift));
    if ((d<0.f)!=((bits>>31u)!=0u)) {
        whole=0u-whole-uint(part!=0u);
        part=0u-part;
    }
    return fraction ? part : whole;
}
uint depth16(float z0, float db, float b, float dc, float c) {
    float depth=z0+db*b+dc*c;
    float nearest=floor(depth+0.5f);
    if (abs(depth-nearest)>0.02f) return uint(clamp(depth,0.f,65535.f));
    uint u=depthPart(db,b,true), v=depthPart(dc,c,true);
    uint z=uint(z0)+depthPart(db,b,false)+depthPart(dc,c,false)+uint(u+v<u);
    return uint(clamp(int(z),0,65535));
}
float quotient(float n, float d) {
    STQ_PRECISE float q=n/d;
    return fma(fma(-q,d,n),1.f/d,q);
}
#ifdef STQ_RAW
void shadePairMember(uint x, uint y, inout uint color, inout uint z) {
#else
void shadePixel(uint x, uint y) {
    uint pixel=(y*640u+x)*2u;
    uint z=pixels[pixel+1u], color=pixels[pixel];
#endif
    uint tile=(y>>3u)*80u+(x>>3u);
    for (uint i=bins[tile]; i<bins[tile+1u]; ++i) {
        uint p=bins[i];
        float x0=triangles[p], y0=triangles[p+1u], x1=triangles[p+6u], y1=triangles[p+7u];
        float x2=triangles[p+12u], y2=triangles[p+13u], inv=triangles[p+18u];
        float px=float(x), py=float(y), sg=inv>0.f ? 1.f : -1.f;
        STQ_PRECISE float e0=fma(x1-px,y2-py,-((x2-px)*(y1-py)));
        STQ_PRECISE float e1=fma(x2-px,y0-py,-((x0-px)*(y2-py)));
        STQ_PRECISE float e2=fma(x0-px,y1-py,-((x1-px)*(y0-py)));
        if (!accepts(e0,y1-y2,x2-x1,sg) || !accepts(e1,y2-y0,x0-x2,sg) ||
            !accepts(e2,y0-y1,x1-x0,sg)) continue;
        // Covered edge weights are nonnegative. Keep the two rounded
        // products separate from the following subtractions on the GPU.
        STQ_PRECISE float a=abs(e0*inv), b=abs(e1*inv);
        STQ_PRECISE float c=clamp(1.f-a,0.f,1.f)-b;
        float z0=triangles[p+2u], db=triangles[p+8u]-z0, dc=triangles[p+14u]-z0;
        uint iz=depth16(z0,db,b,dc,c);
        if (iz<z) continue;
#ifdef SCENE_TILES
        uint pass=uint(triangles[p+19u]);
        uint tint=pass==1u ? 0u : sceneTint(p,b,c);
        if (pass==2u) {
            color=sceneAdd(tint,color);
            continue;
        }
#endif
        float q=interpolateSTQ(p+5u,a,b,c);
        float s=interpolateSTQ(p+3u,a,b,c), t=interpolateSTQ(p+4u,a,b,c);
#ifdef SCENE_TILES
        if (q==0.f) q=1.f;
        uint rgba=sceneSample(p,quotient(s,q),quotient(t,q),q,pass);
        color=pass==1u ? sceneAdd(rgba,color) : sceneModulate(rgba,tint);
        z=iz;
#else
        uint rgba=filtered(quotient(s,q)*256.f-0.5f,quotient(t,q)*256.f-0.5f);
        if ((rgba>>24u)<64u) continue;
        z=iz;
        color=rgba|0x80000000u;
#endif
    }
#ifndef STQ_RAW
    pixels[pixel]=color;
    pixels[pixel+1u]=z;
#endif
}
