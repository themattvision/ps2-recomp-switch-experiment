// Private to selected translated VU1 bodies. Operands have already passed
// through vfix. Rounding toward zero saturates finite overflow, FZ flushes
// tiny products before an add. Keep multiply and add as separate operations.
#pragma once
#include "ps2/vu_ops.hpp"

namespace ps2::vuarm {
using vuops::v4u;
inline unsigned read_control() {
    std::uint64_t value;
    asm volatile("mrs %0, fpcr" : "=r"(value));
    return unsigned(value);
}
inline void set_control(unsigned value) {
    asm volatile("msr fpcr, %0" :: "r"(std::uint64_t(value)) : "memory");
}
inline unsigned body_control(unsigned caller) {
    return caller | (3u<<22) | (1u<<24);
}
struct VuDaz {
    const unsigned csr;
    bool on=true;
    VuDaz():csr(read_control()) { set_control(body_control(csr)); }
    ~VuDaz() { if (on) set_control(csr); }
    VuDaz(const VuDaz&)=delete;
    VuDaz& operator=(const VuDaz&)=delete;
};

inline __attribute__((noinline)) void vkick(unsigned csr,int unit,std::uint32_t address) {
    set_control(csr);
    vu::kick(unit,address);
    set_control(body_control(csr));
}
inline __attribute__((noinline)) void vkick_last(VuDaz &state,int unit,std::uint32_t address) {
    set_control(state.csr);
    state.on=false;
    vu::kick(unit,address);
}
PS2_VU_INLINE v4u vaddd(v4u a,v4u b) {
    v4u out;
    asm volatile("fadd %0.4s, %1.4s, %2.4s" : "=w"(out) : "w"(a),"w"(b));
    return out;
}
PS2_VU_INLINE v4u vsubd(v4u a,v4u b) {
    v4u out;
    asm volatile("fsub %0.4s, %1.4s, %2.4s" : "=w"(out) : "w"(a),"w"(b));
    return out;
}
PS2_VU_INLINE v4u vmuld(v4u a,v4u b) {
    v4u out;
    asm volatile("fmul %0.4s, %1.4s, %2.4s" : "=w"(out) : "w"(a),"w"(b));
    return out;
}
PS2_VU_INLINE v4u vmaddd(v4u acc,v4u a,v4u b) { return vaddd(acc,vmuld(a,b)); }
PS2_VU_INLINE v4u vmsubd(v4u acc,v4u a,v4u b) { return vsubd(acc,vmuld(a,b)); }

// ERLENG and ESQRT are the two hot operations in the selected PAL programs.
// As on iPhone, cut the products in the current mode and round the double
// result explicitly. Keep the original EFU for exceptional inputs and sine.
inline __attribute__((noinline)) void vefu(unsigned csr,Vu0Regs &r,unsigned index,unsigned fs,unsigned fsf) {
    if (index==0x73 || index==0x78) {
        std::uint32_t x=r.vf[fs].w[fsf];
        if (index==0x73) {
            const auto v=vuops::vfix(vuops::vload(r.vf[fs]));
            const auto q=vmuld(v,v);
            x=vaddd(vaddd(q,__builtin_shufflevector(q,q,1,1,1,1)),__builtin_shufflevector(q,q,2,2,2,2))[0];
        }
        if (fp::exponent(x)-1u < 253u) {
            const double root=std::sqrt(double(std::bit_cast<float>(x & fp::kAbs)));
            const auto bits=(fp::exponent(x)&1u) ? vuops::efu_nearest(root) : fp::from_double(root);
            r.p=index==0x78 ? bits : vuops::efu_nearest(1.0/double(std::bit_cast<float>(bits)));
            return;
        }
    }
    set_control(csr);
    vuops::efu(r,index,fs,fsf);
    set_control(body_control(csr));
}
}
