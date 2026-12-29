// Mesh records are 36 floats. First 19 match the STQ path, followed by
// pass, three RGBA vectors, atlas offset, log2 dimensions and LOD bias.
uint sceneTint(uint p,float b,float c) {
    uint outColor=0u;
    for (uint j=0u;j<4u;++j) {
        float a=triangles[p+20u+j];
        float v=fma(triangles[p+28u+j]-a,c,fma(triangles[p+24u+j]-a,b,a));
        outColor|=uint(clamp(v,0.f,255.f))<<(8u*j);
    }
    return outColor;
}
uint sceneAdd(uint src,uint dst) {
    uint value=src&0xff000000u;
    for (uint k=0u;k<24u;k+=8u) {
        uint v=((dst>>k)&255u)+((((src>>k)&255u)*(dst>>24u))>>7u);
        value|=min(255u,v)<<k;
    }
    return value;
}
uint sceneModulate(uint src,uint tint) {
    uint value=0u;
    for (uint k=0u;k<32u;k+=8u)
        value|=min(255u,(((src>>k)&255u)*((tint>>k)&255u))>>7u)<<k;
    return value;
}
uint sceneCoord(int x,uint n,bool wrapTex) {
    return wrapTex ? (uint(x)&(n-1u)) : uint(clamp(x,0,int(n)-1));
}
uint sceneLevel(uint p,float u,float v,uint level,bool wrapTex) {
    uint first=uint(triangles[p+32u]);
    uint w=1u<<uint(triangles[p+33u]), h=1u<<uint(triangles[p+34u]);
    for (uint i=0u;i<level;++i) {
        first+=w*h;
        w=max(1u,w>>1u);
        h=max(1u,h>>1u);
    }
    float x=u*float(w)-0.5f,y=v*float(h)-0.5f;
    int l=int(floor(x)),t=int(floor(y));
    float fx=x-float(l),fy=y-float(t);
    uint x0=sceneCoord(l,w,wrapTex),x1=sceneCoord(l+1,w,wrapTex);
    uint y0=first+sceneCoord(t,h,wrapTex)*w,y1=first+sceneCoord(t+1,h,wrapTex)*w;
    uint a=texels[y0+x0],b=texels[y0+x1],c=texels[y1+x0],d=texels[y1+x1];
    uint value=0u;
    for (uint k=0u;k<32u;k+=8u) {
        float top=fma(channel(b,k)-channel(a,k),fx,channel(a,k));
        float bot=fma(channel(d,k)-channel(c,k),fx,channel(c,k));
        value|=uint(fma(bot-top,fy,top)+0.5f)<<k;
    }
    return value;
}
uint sceneSample(uint p,float u,float v,float q,uint pass) {
    if (pass==1u) return sceneLevel(p,u,v,0u,true);
    float lod=clamp(log2(1.f/abs(q))+triangles[p+35u],0.f,5.f);
    uint level=uint(floor(lod));
    float fraction=lod-float(level);
    uint first=sceneLevel(p,u,v,level,false);
    if (fraction<=0.f || level==5u) return first;
    uint nextLevel=sceneLevel(p,u,v,level+1u,false);
    uint value=0u;
    for (uint k=0u;k<32u;k+=8u) {
        float a=channel(first,k);
        value|=uint(fma(channel(nextLevel,k)-a,fraction,a)+0.5f)<<k;
    }
    return value;
}
