// Compile an isolated version of the units that contain the measured hot
// programs. Only the explicitly registered entry points can reach it.
// The original translation remains unmodified and available for comparison.
#include "vu_arm.inc"
namespace armgen {
using ps2::vuarm::VuDaz;
using ps2::vuarm::vkick;
using ps2::vuarm::vkick_last;
using ps2::vuarm::vefu;
using ps2::vuarm::vaddd;
using ps2::vuarm::vsubd;
using ps2::vuarm::vmuld;
using ps2::vuarm::vmaddd;
using ps2::vuarm::vmsubd;
}
#define gen armgen
#include "../generated/sims/vu1_001.cpp"
#include "../generated/sims/vu1_003.cpp"
#undef gen
