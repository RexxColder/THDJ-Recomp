// No game data: a VIF1 reset (VIF1_FBRST bit 0) clears the PATH3 mask the VIF1 MSKPATH3 command set, and the PATH3 packets it held
// back go on to the GS (PCSX2's vif1FBRST: mskpath3 = false, gifRegs.stat.M3P = 0). Build and run: ninja ps2vif_fbrsttest
#include "gs/gif.hpp"
#include "gs/gs.hpp"
#include "hw.hpp"
#include "ps2/system.hpp"
#include "vif.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {
namespace hw = ps2::hw;

int failed = 0;
void check(bool ok, const char *message) {
    if (!ok) { ++failed; std::fprintf(stderr, "FAIL: %s\n", message); }
}

constexpr std::uint32_t kGifStat = 0x10003020u, kVif1Fbrst = 0x10003C10u;
constexpr std::uint64_t kFrameValue = 0x0000012345678ull;

// A two-qword GIF packet: PACKED NLOOP 1 EOP NREG 1 with descriptor A+D, writing FRAME_1.
void frame_packet(std::uint8_t *out, std::uint64_t value) {
    const std::uint64_t tag_lo = 1ull | (1ull << 15);  // NLOOP 1, EOP
    const std::uint64_t tag_hi = (static_cast<std::uint64_t>(1u) << 60) | 0xEu;  // 1 register, A+D
    const std::uint64_t q[4] = {tag_lo, tag_hi, value, 0x4Cull};  // FRAME_1 = 0x4C
    std::memcpy(out, q, sizeof q);
}
}  // namespace

int main() {
    ps2::boot(0x00100000u, {});
    ps2::gif::reset();
    ps2::vif::reset();
    ps2::gif::render_reset();

    // Mask PATH3 from VIF1 (MSKPATH3 bit 15 = 1).
    const std::uint32_t mask_on = 0x06008000u;
    ps2::vif::transfer_words(1, &mask_on, 1);
    check(ps2::gif::path3_masked(), "MSKPATH3(1) masks PATH3");
    check((hw::read32(kGifStat) & 2u) != 0, "GIF_STAT.M3P shows PATH3 masked");

    std::uint8_t packet[32];
    frame_packet(packet, kFrameValue);
    ps2::gif::transfer(3, packet, 2);
    check(ps2::gs::g_state.ctx[0].frame != kFrameValue, "a PATH3 packet is held while PATH3 is masked");

    // VIF1_FBRST reset: PATH3 unmasks and the held packet reaches the GS.
    hw::write32(kVif1Fbrst, 1u);
    check(!ps2::gif::path3_masked(), "VIF1 reset clears the PATH3 mask");
    check((hw::read32(kGifStat) & 2u) == 0, "GIF_STAT.M3P is clear after the VIF1 reset");
    check(ps2::gs::g_state.ctx[0].frame == kFrameValue, "the PATH3 packet held back reaches the GS after the VIF1 reset");

    std::printf("VIF1 FBRST PATH3 mask: %d failed\n", failed);
    return failed ? 1 : 0;
}
