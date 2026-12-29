// Emulator-only, offline. The executable contains no game data.
#include <switch.h>
#include <deko3d.h>
#include <cstdio>
#include <cstring>
#ifdef SCENE_TILES
#include <cmath>
#include "scene_shader.inc"
static constexpr auto &program=scene_shader;
#else
#include "stq_shader.inc"
static constexpr auto &program=stq_shader;
#endif

struct Probe {
    DkDevice device{};
    DkQueue queue{};
    DkCmdBuf cmd{};
    DkMemBlock code{}, commands{}, buffers{};
    ~Probe() {
        if (queue) dkQueueDestroy(queue);
        if (cmd) dkCmdBufDestroy(cmd);
        if (buffers) dkMemBlockDestroy(buffers);
        if (commands) dkMemBlockDestroy(commands);
        if (code) dkMemBlockDestroy(code);
        if (device) dkDeviceDestroy(device);
    }
    DkMemBlock alloc(unsigned bytes, unsigned flags=0) {
        DkMemBlockMaker m;
        dkMemBlockMakerDefaults(&m,device,(bytes+4095u)&~4095u);
        m.flags |= flags;
        return dkMemBlockCreate(&m);
    }
    int run(FILE *out) {
        DkDeviceMaker dm;
        dkDeviceMakerDefaults(&dm);
        if (!(device=dkDeviceCreate(&dm))) return 1;
        DkQueueMaker qm;
        dkQueueMakerDefaults(&qm,device);
        if (!(queue=dkQueueCreate(&qm))) return 2;
        DkCmdBufMaker cm;
        dkCmdBufMakerDefaults(&cm,device);
        if (!(cmd=dkCmdBufCreate(&cm))) return 3;
        constexpr unsigned size=640*448*8;
#ifdef SCENE_TILES
        constexpr unsigned words=36, atlas=8<<20, geometry=8192*words*4, indices=1<<20;
#else
        constexpr unsigned words=19, atlas=1<<18, geometry=atlas, indices=atlas;
#endif
        constexpr unsigned offsets[]={0,atlas,atlas+geometry,atlas+geometry+indices,atlas+geometry+indices+size};
        constexpr unsigned lengths[]={atlas,geometry,indices,size,size};
        code=alloc(sizeof(program)+DK_SHADER_CODE_UNUSABLE_SIZE,DkMemBlockFlags_Code);
        commands=alloc(65536);
        buffers=alloc(offsets[4]+size);
        if (!code || !commands || !buffers) return 4;
        std::memcpy(dkMemBlockGetCpuAddr(code),program,sizeof(program));
        DkShaderMaker sm;
        dkShaderMakerDefaults(&sm,code,0);
        DkShader shader{};
        dkShaderInitialize(&shader,&sm);
        if (!dkShaderIsValid(&shader) || dkShaderGetStage(&shader)!=DkStage_Compute) return 5;
        auto *cpu=static_cast<unsigned char*>(dkMemBlockGetCpuAddr(buffers));
        auto gpu=dkMemBlockGetGpuAddr(buffers);
        dkCmdBufAddMemory(cmd,commands,0,65536);
        const DkShader *stages[]={&shader};
        dkCmdBufBindShaders(cmd,DkStageFlag_Compute,stages,1);
        for (unsigned i=0;i<4;i++)
            dkCmdBufBindStorageBuffer(cmd,DkStage_Compute,i,gpu+offsets[i],lengths[i]);
        dkCmdBufBarrier(cmd,DkBarrier_Full,DkInvalidateFlags_L2Cache|DkInvalidateFlags_Shader);
        dkCmdBufDispatchCompute(cmd,80,56,1);
        dkCmdBufBarrier(cmd,DkBarrier_Full,DkInvalidateFlags_L2Cache);
        auto list=dkCmdBufFinishList(cmd);
        if (!list) return 6;
        unsigned errors=0;
        for (unsigned frame=0;frame<16;frame++) {
            char path[64];
            std::snprintf(path,sizeof path,"sdmc:/stq/%u.bin",frame);
            auto *input=std::fopen(path,"rb");
            if (!input) return frame ? int(errors!=0) : 7;
            unsigned n[5]{};
            bool ok=true;
            for (unsigned i=0;i<5 && ok;i++)
                ok=std::fread(n+i,4,1,input)==1 && n[i]>0 && !(n[i]%4) &&
                    (i>=3 ? n[i]==size : n[i]<=lengths[i]) &&
                    std::fread(cpu+offsets[i],1,n[i],input)==n[i];
            ok=ok && std::fgetc(input)==EOF && !std::ferror(input);
            std::fclose(input);
            auto *bins=reinterpret_cast<unsigned*>(cpu+offsets[2]);
            constexpr unsigned tiles=80*56;
            if (!ok || n[1]%(words*4) || n[2]<(tiles+1)*4 ||
                bins[0]!=tiles+1 || bins[tiles]!=n[2]/4) return 8;
#ifdef SCENE_TILES
            auto *mesh=reinterpret_cast<float*>(cpu+offsets[1]);
            for (unsigned p=0;p<n[1]/4;p+=words) {
                for (unsigned j=0;j<words;++j) if (!std::isfinite(mesh[p+j])) return 12;
                auto integer=[&](unsigned j,unsigned cap) {
                    float v=mesh[p+j];
                    return v>=0.f && v<=float(cap) && float(unsigned(v))==v;
                };
                if (!integer(19,2) || !integer(32,n[0]/4) || !integer(33,10) || !integer(34,10)) return 13;
                if (mesh[p+19]==2.f) continue;
                unsigned end=unsigned(mesh[p+32]), w=1u<<unsigned(mesh[p+33]), h=1u<<unsigned(mesh[p+34]);
                for (int level=0;level<=(mesh[p+19]==0.f ? 5 : 0);++level) {
                    end+=w*h;
                    if (w>1) w>>=1;
                    if (h>1) h>>=1;
                }
                if (end>n[0]/4) return 14;
            }
#else
            if (n[0]!=atlas) return 8;
#endif
            for (unsigned i=0;i<tiles;i++) if (bins[i]>bins[i+1]) return 9;
            for (unsigned i=tiles+1;i<n[2]/4;i++)
                if (bins[i]%words || bins[i]>=n[1]/4) return 10;
            dkQueueSubmitCommands(queue,list);
            dkQueueWaitIdle(queue);
            if (dkQueueIsInErrorState(queue)) return 11;
            auto *result=reinterpret_cast<unsigned*>(cpu+offsets[3]);
            auto *expected=reinterpret_cast<unsigned*>(cpu+offsets[4]);
            unsigned diff[2]{};
            for (unsigned i=0;i<size/4;i++) {
                if (result[i]==expected[i]) continue;
                if (++diff[i%2]<=3)
                    std::fprintf(out,"diff,%u,%u,%u,%u,%08x,%08x\n",frame,(i/2)%640,i/1280,i%2,result[i],expected[i]);
            }
            std::fprintf(out,"%u,%u,%u\n",frame,diff[0],diff[1]);
            std::fflush(out);
            errors+=diff[0]+diff[1];
        }
        return int(errors!=0);
    }
};
int main() {
    auto *out=std::fopen("sdmc:/stq/report.csv","w");
    if (!out) return 1;
    auto rc=Probe{}.run(out);
    std::fprintf(out,"end,%d\n",rc);
    std::fclose(out);
    return 0;
}
