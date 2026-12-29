// Standalone deko3d check. No controllers, presentation, game files or saves.
#include <switch.h>
#include <deko3d.h>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <memory>
#include "fixture.inc"

struct Test {
    DkDevice device{};
    DkQueue queue{};
    DkCmdBuf cmd{};
    DkMemBlock code{}, commands{}, buffers{}, readback{};
    DkMemBlock images[2]{};
    ~Test() {
        if (queue) dkQueueDestroy(queue);
        if (cmd) dkCmdBufDestroy(cmd);
        for (auto block:images) if (block) dkMemBlockDestroy(block);
        if (readback) dkMemBlockDestroy(readback);
        if (commands) dkMemBlockDestroy(commands);
        if (buffers) dkMemBlockDestroy(buffers);
        if (code) dkMemBlockDestroy(code);
        if (device) dkDeviceDestroy(device);
    }
    DkMemBlock alloc(unsigned size, unsigned flags=0) {
        DkMemBlockMaker m;
        dkMemBlockMakerDefaults(&m,device,(size+4095u)&~4095u);
        m.flags |= flags;
        return dkMemBlockCreate(&m);
    }
    int run(FILE *out) {
        DkDeviceMaker dm;
        dkDeviceMakerDefaults(&dm);
        dm.userData=out;
        dm.cbDebug=[](void *data, const char *context, DkResult rc, const char *message) {
            auto *log=static_cast<FILE*>(data);
            std::fprintf(log,"deko3d %s %d %.150s\n",context?context:"",int(rc),message?message:"");
            std::fflush(log);
        };
        if (!(device=dkDeviceCreate(&dm))) return 1;
        DkQueueMaker qm;
        dkQueueMakerDefaults(&qm,device);
        if (!(queue=dkQueueCreate(&qm))) return 2;
        DkCmdBufMaker cm;
        dkCmdBufMakerDefaults(&cm,device);
        if (!(cmd=dkCmdBufCreate(&cm))) return 3;
        constexpr unsigned ram = 4<<20, tables = ram, data = tables+(256<<10);
        constexpr unsigned params = data+(64<<10), stub = params+256;
        static_assert(sizeof(gs_tables)<=data-tables && sizeof(gs_draw)<=params-data && sizeof(gs_params)==256);
        code=alloc(sizeof(gs_shader)+sizeof(gs_vs)+sizeof(gs_fs)+DK_SHADER_CODE_UNUSABLE_SIZE,DkMemBlockFlags_Code);
        commands=alloc(65536);
        buffers=alloc(stub+4096+8192,DkMemBlockFlags_ZeroFillInit);
        if (!code || !commands || !buffers) return 4;
        std::memcpy(dkMemBlockGetCpuAddr(code),gs_shader,sizeof(gs_shader));
        DkShaderMaker sm;
        dkShaderMakerDefaults(&sm,code,0);
        DkShader shader{};
        dkShaderInitialize(&shader,&sm);
        if (!dkShaderIsValid(&shader) || dkShaderGetStage(&shader)!=DkStage_Compute) return 5;
        auto *cpu=static_cast<unsigned char*>(dkMemBlockGetCpuAddr(buffers));
        auto gpu=dkMemBlockGetGpuAddr(buffers);
        std::memcpy(cpu+tables,gs_tables,sizeof(gs_tables));
        std::memcpy(cpu+data,gs_draw,sizeof(gs_draw));
        std::memcpy(cpu+params,gs_params,sizeof(gs_params));
        dkCmdBufAddMemory(cmd,commands,0,65536);
        const DkShader *shaders[]={&shader};
        dkCmdBufBindShaders(cmd,DkStageFlag_Compute,shaders,1);
        dkCmdBufBindUniformBuffer(cmd,DkStage_Compute,2,gpu+params,256);
        dkCmdBufBindStorageBuffer(cmd,DkStage_Compute,0,gpu,ram);
        dkCmdBufBindStorageBuffer(cmd,DkStage_Compute,1,gpu+tables,sizeof(gs_tables));
        dkCmdBufBindStorageBuffer(cmd,DkStage_Compute,3,gpu+data,sizeof(gs_draw));
        for (unsigned i=4;i<8;i++) dkCmdBufBindStorageBuffer(cmd,DkStage_Compute,i,gpu+stub,4096);
        dkCmdBufBarrier(cmd,DkBarrier_Full,DkInvalidateFlags_L2Cache|DkInvalidateFlags_Shader);
        dkCmdBufDispatchCompute(cmd,1024,5,1);
        dkCmdBufBarrier(cmd,DkBarrier_Full,DkInvalidateFlags_L2Cache);
        auto list=dkCmdBufFinishList(cmd);
        if (!list) return 6;
        auto copy=std::make_unique<unsigned char[]>(ram);
        std::uint32_t expected;
        std::memcpy(&expected,gs_expected,4);
        for (int pass=0;pass<6;pass++) {
            std::memset(cpu,0,ram);
            std::memset(cpu+(3u<<20),128,8192);
            const auto start=armGetSystemTick();
            dkQueueSubmitCommands(queue,list);
            dkQueueWaitIdle(queue);
            const double ms=armTicksToNs(armGetSystemTick()-start)/1e6;
            if (dkQueueIsInErrorState(queue)) return 7;
            std::memcpy(copy.get(),cpu,ram);
            std::uint32_t hash=2166136261u;
            for (unsigned i=0;i<ram;i++) hash=(hash^copy[i])*16777619u;
            std::fprintf(out,"%d %.3f %08x %08x\n",pass,ms,hash,expected);
            if (hash!=expected) return 8;
        }
        std::fflush(out);
        return triangle_test(out,cpu,gpu,tables,data,params,stub);
    }
    int triangle_test(FILE *out,unsigned char *cpu,DkGpuAddr gpu,unsigned tables,
                      unsigned data,unsigned params,unsigned stub) {
        constexpr unsigned w=640,h=448,bytes=w*h*4;
        // Keep the transfer engine's destination independent of all shader inputs.
        readback=alloc(bytes*2);
        if (!readback) return 14;
        DkImage image[2];
        DkImageView view[2];
        for (int i=0;i<2;i++) {
            DkImageLayoutMaker lm;
            dkImageLayoutMakerDefaults(&lm,device);
            lm.format=i ? DkImageFormat_ZF32 : DkImageFormat_RGBA8_Unorm;
            lm.flags=DkImageFlags_UsageRender;
            lm.dimensions[0]=w; lm.dimensions[1]=h;
            DkImageLayout layout;
            dkImageLayoutInitialize(&layout,&lm);
            images[i]=alloc(dkImageLayoutGetSize(&layout),DkMemBlockFlags_Image);
            if (!images[i]) return 9;
            dkImageInitialize(&image[i],&layout,images[i],0);
            dkImageViewDefaults(&view[i],&image[i]);
        }
        DkShader stages[2]{};
        const DkShader *graphics[]={&stages[0],&stages[1]};
        for (int i=0;i<2;i++) {
            const unsigned offset=sizeof(gs_shader)+(i?sizeof(gs_vs):0);
            std::memcpy(static_cast<unsigned char*>(dkMemBlockGetCpuAddr(code))+offset,
                        i?gs_fs:gs_vs,i?sizeof(gs_fs):sizeof(gs_vs));
            DkShaderMaker sm;
            dkShaderMakerDefaults(&sm,code,offset);
            dkShaderInitialize(&stages[i],&sm);
            if (!dkShaderIsValid(&stages[i])) return 10;
        }
        struct Vertex { float x,y,z,u,v,q; unsigned color,si; };
        Vertex vertices[6]{};
        for (int i=0;i<2;i++) {
            auto *v=vertices+3*i;
            v[0].x=i*w; v[0].y=i*h; v[1].x=w; v[2].y=h;
            for (int j=0;j<3;j++) {
                v[j].z=(100+i)/256.f; v[j].u=v[j].x*16; v[j].v=v[j].y*16;
                v[j].q=1; v[j].color=i?0x8014576eu:0x806e5714u;
            }
        }
        const float extent[4]={w,h,0,0};
        std::memcpy(cpu+params,extent,sizeof extent);
        // The entire 64x32 RGBA texture has the same value in this fixture.
        // Thus its decoded linear copy contains the same bytes as the page.
        std::memcpy(cpu+stub+4096,cpu+(3u<<20),8192);
        std::memset(cpu+data+24*4,0,4);
        std::memset(cpu+data+40*4,0,8*4);
        std::memcpy(cpu+stub+512,vertices,sizeof vertices);
        dkCmdBufClear(cmd);
        dkCmdBufAddMemory(cmd,commands,0,65536);
        dkCmdBufBarrier(cmd,DkBarrier_Full,DkInvalidateFlags_Shader|DkInvalidateFlags_L2Cache);
        dkCmdBufBindRenderTarget(cmd,&view[0],&view[1]);
        DkViewport viewport{0,0,w,h,0,1};
        DkScissor rect{0,0,w,h};
        dkCmdBufSetViewports(cmd,0,&viewport,1);
        dkCmdBufSetScissors(cmd,0,&rect,1);
        DkRasterizerState rs;
        dkRasterizerStateDefaults(&rs);
        rs.cullMode=DkFace_None;
        dkCmdBufBindRasterizerState(cmd,&rs);
        DkDepthStencilState zs;
        dkDepthStencilStateDefaults(&zs);
        zs.depthCompareOp=DkCompareOp_Gequal;
        dkCmdBufBindDepthStencilState(cmd,&zs);
        DkColorState color;
        dkColorStateDefaults(&color);
        dkCmdBufBindColorState(cmd,&color);
        DkColorWriteState cw;
        dkColorWriteStateDefaults(&cw);
        dkCmdBufBindColorWriteState(cmd,&cw);
        dkCmdBufClearColorFloat(cmd,0,DkColorMask_RGBA,0,0,0,0);
        dkCmdBufClearDepthStencil(cmd,true,0,0,0);
        dkCmdBufBindShaders(cmd,DkStageFlag_GraphicsMask,graphics,2);
        dkCmdBufBindUniformBuffer(cmd,DkStage_Vertex,2,gpu+params,256);
        dkCmdBufBindStorageBuffer(cmd,DkStage_Fragment,0,gpu+data,48*4);
        dkCmdBufBindStorageBuffer(cmd,DkStage_Fragment,1,gpu+stub+4096,8192);
        dkCmdBufBindStorageBuffer(cmd,DkStage_Fragment,3,gpu,4<<20);
        dkCmdBufBindStorageBuffer(cmd,DkStage_Fragment,4,gpu+tables,sizeof(gs_tables));
        dkCmdBufBindStorageBuffer(cmd,DkStage_Fragment,5,gpu+stub+1024,2048);
        const DkVtxBufferState stream{sizeof(Vertex),0};
        DkVtxAttribState attrs[]={
            {0,0,0,DkVtxAttribSize_2x32,DkVtxAttribType_Float,0},
            {0,0,8,DkVtxAttribSize_1x32,DkVtxAttribType_Float,0},
            {0,0,12,DkVtxAttribSize_3x32,DkVtxAttribType_Float,0},
            {0,0,24,DkVtxAttribSize_1x32,DkVtxAttribType_Uint,0},
            {0,0,28,DkVtxAttribSize_1x32,DkVtxAttribType_Uint,0}
        };
        dkCmdBufBindVtxBufferState(cmd,&stream,1);
        dkCmdBufBindVtxAttribState(cmd,attrs,5);
        dkCmdBufBindVtxBuffer(cmd,0,gpu+stub+512,sizeof vertices);
        dkCmdBufDraw(cmd,DkPrimitive_Triangles,6,1,0,0);
        dkCmdBufBarrier(cmd,DkBarrier_Primitives,DkInvalidateFlags_L2Cache);
        auto draw=dkCmdBufFinishList(cmd);
        if (!draw) return 11;
        const DkImageRect whole{0,0,0,w,h,1};
        for (int i=0;i<2;i++) {
            // Both strides are byte counts. Zero selects tightly packed rows
            // and layers based on the source format, including ZF32.
            const DkCopyBuf dst{dkMemBlockGetGpuAddr(readback)+i*bytes,0,0};
            dkCmdBufCopyImageToBuffer(cmd,&view[i],&whole,&dst,0);
        }
        dkCmdBufBarrier(cmd,DkBarrier_Full,DkInvalidateFlags_L2Cache);
        auto list=dkCmdBufFinishList(cmd);
        if (!list) return 11;
        std::uint32_t expected[3];
        std::memcpy(expected,gs_expected,sizeof expected);
        auto pixels=std::make_unique<std::uint32_t[]>(w*h*2);
        bool matches=true;
        for (int pass=0;pass<6;pass++) {
            const auto start=armGetSystemTick();
            dkQueueSubmitCommands(queue,draw);
            dkQueueWaitIdle(queue);
            if (dkQueueIsInErrorState(queue)) return 12;
            const auto rendered=armGetSystemTick();
            dkQueueSubmitCommands(queue,list);
            dkQueueWaitIdle(queue);
            const double ms=armTicksToNs(armGetSystemTick()-start)/1e6;
            if (dkQueueIsInErrorState(queue)) return 12;
            std::fprintf(out,"draw %.3f\n",armTicksToNs(rendered-start)/1e6);
            std::memcpy(pixels.get(),dkMemBlockGetCpuAddr(readback),bytes*2);
            unsigned rgb=2166136261u,z=2166136261u,other=0;
            for (unsigned i=0;i<w*h;i++) {
                auto c=pixels[i];
                rgb=(rgb^c)*16777619u;
                if (c!=0x8014576eu && c!=0x806e5714u) {
                    if (!pass && other<5) std::fprintf(out,"color %u %u %08x\n",i%w,i/w,c);
                    ++other;
                }
                auto depth=pixels[i+w*h];
                const unsigned value=depth==0x3ec80000u ? 100 : depth==0x3eca0000u ? 101 : 0;
                z=(z^value)*16777619u;
            }
            std::fprintf(out,"3D %d %.3f %08x %08x %08x %08x %u %08x %08x\n",pass,ms,rgb,expected[1],z,expected[2],other,pixels[0],pixels[w*h-1]);
            matches &= rgb==expected[1] && z==expected[2];
        }
        return matches ? 0 : 13;
    }
};

int main() {
    auto *out=std::fopen("sdmc:/switch/FuoriTutti/prova-gpu.txt","w");
    if (!out) return 1;
    std::fprintf(out,"GPU 640x448\n");
    std::fflush(out);
    const auto rc=Test{}.run(out);
    std::fprintf(out,"esito %d\n",rc);
    std::fclose(out);
    return 0;
}
