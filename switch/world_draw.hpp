#pragma once
#include "world.hpp"
#include <deko3d.h>

namespace nxsim {
// A batch keeps depth writes in bit 0, the GS blend equation in 1..9 and
// the fixed coefficient in 10..17. Preserve submission order for lights.
inline void draw_world(DkCmdBuf cmd, const std::vector<WorldBatch>& batches,
                       bool fixed = false, bool single = false) {
    DkDepthStencilState depth;
    dkDepthStencilStateDefaults(&depth);
    depth.depthCompareOp = DkCompareOp_Lequal;
    DkColorState color;
    dkColorStateDefaults(&color);
    unsigned lastFlags = UINT32_MAX;
    for (const auto& batch : batches) {
        const unsigned flags = fixed ? 1u : batch.flags;
        if (flags != lastFlags) {
            depth.depthWriteEnable = flags & 1;
            const unsigned eq = (flags >> 1) & 511;
            dkColorStateSetBlendEnable(&color, 0, eq != 0);
            DkBlendState blend;
            dkBlendStateDefaults(&blend);
            if (eq == 177 || eq == 209) {
                blend.srcColorBlendFactor = eq == 177 ? DkBlendFactor_DstAlpha : DkBlendFactor_One;
                blend.dstColorBlendFactor = DkBlendFactor_One;
            } else if (eq == 201) {
                blend.srcColorBlendFactor = DkBlendFactor_ConstAlpha;
                blend.dstColorBlendFactor = DkBlendFactor_InvConstAlpha;
                dkCmdBufSetBlendConst(cmd, 0, 0, 0, float(flags >> 10) / 128.f);
            }
            dkCmdBufBindBlendState(cmd, 0, &blend);
            dkCmdBufBindDepthStencilState(cmd, &depth);
            dkCmdBufBindColorState(cmd, &color);
            lastFlags = flags;
        }
        if (fixed && single) {
            dkCmdBufDraw(cmd, DkPrimitive_Triangles, batches.back().first + batches.back().count, 1, 0, 0);
            break;
        }
        dkCmdBufDraw(cmd, DkPrimitive_Triangles, batch.count, 1, batch.first, 0);
    }
}
}
