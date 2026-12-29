#pragma once
#include <switch.h>
#include <deko3d.h>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <vector>
#include "world_draw.hpp"
#include "world_shaders.inc"

namespace nxsim::worldgpu {
constexpr uint32_t width = 640, height = 448;
constexpr size_t frameBytes = width * height * 4;
constexpr uint32_t background = 0xff241810;
constexpr size_t aligned(size_t n, size_t a) { return (n + a - 1) & ~(a - 1); }
static_assert(sizeof(WorldMaterial) == 16);

struct Renderer {
    bool borrowed=false;
    DkDevice device{};
    DkQueue queue{};
    DkCmdBuf cmd{};
    DkMemBlock code{}, commands{}, inputs{}, readback{}, images[2]{};

    ~Renderer() {
        if (!borrowed && queue) dkQueueDestroy(queue);
        if (cmd) dkCmdBufDestroy(cmd);
        for (auto block : {images[0], images[1], readback, inputs, commands, code})
            if (block) dkMemBlockDestroy(block);
        if (!borrowed && device) dkDeviceDestroy(device);
    }

    DkMemBlock allocate(size_t bytes, unsigned flags = 0) {
        if (!bytes || bytes > UINT32_MAX - DK_MEMBLOCK_ALIGNMENT) return nullptr;
        DkMemBlockMaker maker;
        dkMemBlockMakerDefaults(&maker, device, aligned(bytes, DK_MEMBLOCK_ALIGNMENT));
        maker.flags |= flags;
        return dkMemBlockCreate(&maker);
    }

    int run(FILE* log, const World& world, std::vector<uint32_t>* projected = nullptr) {
        if (world.vertices.empty() || world.batches.empty() || world.materials.empty() ||
            world.pixels.empty() || (!projected && (!std::isfinite(world.radius) || world.radius <= 0))) return 2;
        borrowed = device && queue;
        if (!borrowed) {
            DkDeviceMaker dm;
            dkDeviceMakerDefaults(&dm);
            dm.userData = log;
            dm.cbDebug = [](void* data, const char* where, DkResult result, const char* message) {
                auto* file = static_cast<FILE*>(data);
                std::fprintf(file, "deko3d %s %d %s\n", where ? where : "", int(result), message ? message : "");
                std::fflush(file);
            };
            if (!(device = dkDeviceCreate(&dm))) return 3;
            DkQueueMaker qm;
            dkQueueMakerDefaults(&qm, device);
            if (!(queue = dkQueueCreate(&qm))) return 4;
        }
        DkCmdBufMaker cm;
        dkCmdBufMakerDefaults(&cm, device);
        if (!(cmd = dkCmdBufCreate(&cm))) return 5;

        constexpr auto fragOffset = aligned(sizeof(world_vert), DK_SHADER_CODE_ALIGNMENT);
        code = allocate(fragOffset + sizeof(world_frag) + DK_SHADER_CODE_UNUSABLE_SIZE, DkMemBlockFlags_Code);
        commands = allocate(65536 + world.batches.size() * 256);
        const auto vertexBytes = world.vertices.size() * sizeof(WorldVertex);
        const auto materialBytes = world.materials.size() * sizeof(WorldMaterial);
        const auto pixelBytes = world.pixels.size() * sizeof(uint32_t);
        constexpr size_t vertexOffset = DK_UNIFORM_BUF_ALIGNMENT;
        const auto materialOffset = aligned(vertexOffset + vertexBytes, 256);
        const auto pixelOffset = aligned(materialOffset + materialBytes, 256);
        inputs = allocate(pixelOffset + pixelBytes);
        readback = allocate(frameBytes);
        if (!code || !commands || !inputs || !readback) return 6;

        auto* cpuCode = static_cast<unsigned char*>(dkMemBlockGetCpuAddr(code));
        std::memcpy(cpuCode, world_vert, sizeof(world_vert));
        std::memcpy(cpuCode + fragOffset, world_frag, sizeof(world_frag));
        DkShader stages[2]{};
        const DkShader* shaders[] = {&stages[0], &stages[1]};
        for (int i = 0; i < 2; ++i) {
            DkShaderMaker sm;
            dkShaderMakerDefaults(&sm, code, i ? fragOffset : 0);
            dkShaderInitialize(&stages[i], &sm);
            if (!dkShaderIsValid(&stages[i]) || dkShaderGetStage(&stages[i]) !=
                (i ? DkStage_Fragment : DkStage_Vertex)) return 7;
        }
        float camera[] = {world.center[0], world.center[1], world.center[2], world.radius,
                          0.94f * height / width, 0.94f, 0, 0};
        if (projected) camera[3]=camera[6]=1.f;
        auto* cpu = static_cast<unsigned char*>(dkMemBlockGetCpuAddr(inputs));
        const auto gpu = dkMemBlockGetGpuAddr(inputs);
        std::memcpy(cpu, camera, sizeof(camera));
        std::memcpy(cpu + vertexOffset, world.vertices.data(), vertexBytes);
        std::memcpy(cpu + materialOffset, world.materials.data(), materialBytes);
        std::memcpy(cpu + pixelOffset, world.pixels.data(), pixelBytes);

        DkImage image[2];
        DkImageView view[2];
        for (int i = 0; i < 2; ++i) {
            DkImageLayoutMaker lm;
            dkImageLayoutMakerDefaults(&lm, device);
            lm.format = i ? DkImageFormat_ZF32 : DkImageFormat_RGBA8_Unorm;
            lm.flags = DkImageFlags_UsageRender;
            lm.dimensions[0] = width;
            lm.dimensions[1] = height;
            DkImageLayout layout;
            dkImageLayoutInitialize(&layout, &lm);
            images[i] = allocate(dkImageLayoutGetSize(&layout), DkMemBlockFlags_Image);
            if (!images[i]) return 8;
            dkImageInitialize(&image[i], &layout, images[i], 0);
            dkImageViewDefaults(&view[i], &image[i]);
        }

        const DkViewport viewport{0, 0, width, height, 0, 1};
        const DkScissor rect{0, 0, width, height};
        const DkVtxBufferState stream{sizeof(WorldVertex), 0};
        const DkVtxAttribState attrs[] = {
            {0,0,offsetof(WorldVertex,x),DkVtxAttribSize_3x32,DkVtxAttribType_Float,0},
            {0,0,offsetof(WorldVertex,u),DkVtxAttribSize_2x32,DkVtxAttribType_Float,0},
            {0,0,offsetof(WorldVertex,color),DkVtxAttribSize_1x32,DkVtxAttribType_Uint,0},
            {0,0,offsetof(WorldVertex,material),DkVtxAttribSize_1x32,DkVtxAttribType_Uint,0},
            {0,0,offsetof(WorldVertex,q),DkVtxAttribSize_1x32,DkVtxAttribType_Float,0}
        };
        DkRasterizerState raster;
        dkRasterizerStateDefaults(&raster);
        raster.cullMode = DkFace_None;
        DkColorWriteState writes;
        dkColorWriteStateDefaults(&writes);

        std::vector<uint32_t> frame(width * height), fixed;
        // The fixed and single profiles must produce the same image. They isolate
        // the cost of splitting draws without changing the triangles.
        constexpr const char* names[] = {"ordered","fixed","single","close"};
        for (int profile = 0; profile < (projected ? 1 : 4); ++profile) {
            if (profile == 3) {
                // Close-up of the Capuleti lot in the private reference scene.
                camera[0]=21.f; camera[1]=17.f; camera[2]=1.4f;
                camera[4]=world.radius/9.f*height/width;
                camera[5]=world.radius/9.f;
                std::memcpy(cpu, camera, sizeof(camera));
            }
            const auto recording = armGetSystemTick();
            dkCmdBufClear(cmd);
            dkCmdBufAddMemory(cmd, commands, 0, dkMemBlockGetSize(commands));
            dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Shader | DkInvalidateFlags_L2Cache);
            dkCmdBufBindRenderTarget(cmd, &view[0], &view[1]);
            dkCmdBufSetViewports(cmd, 0, &viewport, 1);
            dkCmdBufSetScissors(cmd, 0, &rect, 1);
            dkCmdBufBindRasterizerState(cmd, &raster);
            dkCmdBufBindColorWriteState(cmd, &writes);
            dkCmdBufClearColorFloat(cmd, 0, DkColorMask_RGBA, 16/255.f, 24/255.f, 36/255.f, 1.f);
            dkCmdBufClearDepthStencil(cmd, true, 1.f, 0, 0);
            dkCmdBufBindShaders(cmd, DkStageFlag_GraphicsMask, shaders, 2);
            dkCmdBufBindUniformBuffer(cmd, DkStage_Vertex, 0, gpu, DK_UNIFORM_BUF_ALIGNMENT);
            dkCmdBufBindStorageBuffer(cmd, DkStage_Fragment, 0, gpu + materialOffset, materialBytes);
            dkCmdBufBindStorageBuffer(cmd, DkStage_Fragment, 1, gpu + pixelOffset, pixelBytes);
            dkCmdBufBindVtxBufferState(cmd, &stream, 1);
            dkCmdBufBindVtxAttribState(cmd, attrs, 5);
            dkCmdBufBindVtxBuffer(cmd, 0, gpu + vertexOffset, vertexBytes);
            draw_world(cmd, world.batches, profile == 1 || profile == 2, profile == 2);
            dkCmdBufBarrier(cmd, DkBarrier_Primitives, DkInvalidateFlags_L2Cache);
            auto draw = dkCmdBufFinishList(cmd);
            const auto recorded = armGetSystemTick();
            std::fprintf(log, "%s record_ms %.3f\n", names[profile],
                         armTicksToNs(recorded - recording) / 1e6);
            const DkImageRect whole{0,0,0,width,height,1};
            const DkCopyBuf dst{dkMemBlockGetGpuAddr(readback),0,0};
            dkCmdBufCopyImageToBuffer(cmd, &view[0], &whole, &dst, 0);
            dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_L2Cache);
            auto copy = dkCmdBufFinishList(cmd);
            if (!draw || !copy) return 9;
            uint32_t firstHash = 0;
            for (int pass = 0; pass < (projected ? 1 : 4); ++pass) {
                const auto start = armGetSystemTick();
                dkQueueSubmitCommands(queue, draw);
                dkQueueWaitIdle(queue);
                const auto rendered = armGetSystemTick();
                if (dkQueueIsInErrorState(queue)) return 10;
                dkQueueSubmitCommands(queue, copy);
                dkQueueWaitIdle(queue);
                const auto copied = armGetSystemTick();
                if (dkQueueIsInErrorState(queue)) return 10;
                std::memcpy(frame.data(), dkMemBlockGetCpuAddr(readback), frameBytes);
                uint32_t hash = 2166136261u, painted = 0;
                for (uint32_t pixel : frame) {
                    hash = (hash ^ pixel) * 16777619u;
                    painted += pixel != background;
                }
                std::fprintf(log, "%s %d draw_ms %.3f copy_ms %.3f painted %u hash %08x\n",
                             names[profile], pass,
                             armTicksToNs(rendered - start) / 1e6, armTicksToNs(copied - rendered) / 1e6,
                             painted, hash);
                std::fflush(log);
                if (projected) { projected->swap(frame); return painted ? 0 : 11; }
                if (!painted || (profile != 3 && painted == frame.size()) || (pass && hash != firstHash)) return 11;
                if (profile == 1 && !pass) fixed = frame;
                if (profile == 2 && frame != fixed) return 13;
                firstHash = hash;
                if ((profile == 0 || profile == 3) && !pass) {
                    auto* file = std::fopen(profile == 0 ? "sdmc:/switch/ProvaMondo/world.rgba"
                                                        : "sdmc:/switch/ProvaMondo/close.rgba", "wb");
                    if (!file) return 12;
                    auto bytes = std::fwrite(frame.data(), 1, frameBytes, file);
                    if (std::fclose(file) != 0 || bytes != frameBytes) return 12;
                }
            }
        }
        return 0;
    }
};
}
