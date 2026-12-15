// No game data: D_CTRL.DMAE (bit 0) gates the DMAC's channels, as the EE User's Manual says and PCSX2 does: a channel whose CHCR.STR
// is written while DMAE is clear does not run; it waits (with STR set) and starts, lowest first, when DMAE is set. It shares the
// pending queue with the D_ENABLEW.CPND hold (bit 16), so a channel started with both gates closed waits until both open.
// Build and run: ninja ps2dmacdmaetest && build/<dir>/ps2dmacdmaetest
#include "hw.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {
namespace hw = ps2::hw;

int failed = 0;
void check(bool ok, const char *message) {
    if (!ok) { ++failed; std::fprintf(stdout, "FAIL: %s\n", message); }
}

constexpr std::uint32_t kDCtrl = 0x1000E000u, kDStat = 0x1000E010u, kDEnableW = 0x1000F590u;
constexpr std::uint32_t kHold = 0x10000u, kDmae = 0x1u;
constexpr std::uint32_t kD8Chcr = 0x1000D000u, kD8Madr = 0x1000D010u, kD8Qwc = 0x1000D020u, kD8Sadr = 0x1000D080u;
constexpr std::uint32_t kStart = 0x100u;
constexpr std::uint32_t kSpr0 = 0x0000u, kDst0 = 0x00100000u, kSpr1 = 0x0100u, kDst1 = 0x00110000u, kSpr2 = 0x0200u, kDst2 = 0x00120000u;
constexpr std::uint32_t kQwc = 4;

bool running() { return (hw::read32(kD8Chcr) & kStart) != 0; }
bool status(unsigned ch) { return ((hw::read32(kDStat) >> ch) & 1u) != 0; }

void fill(std::uint32_t spr, std::uint32_t dst, std::uint8_t seed) {
    for (std::uint32_t i = 0; i < kQwc * 16; ++i) {
        ps2::g_spr[(spr + i) & 0x3FFFu] = static_cast<std::uint8_t>(seed + i * 7u);
        ps2::g_ram[(dst + i) & 0x1FFFFFFu] = 0;
    }
}
bool copied(std::uint32_t spr, std::uint32_t dst) {
    for (std::uint32_t i = 0; i < kQwc * 16; ++i)
        if (ps2::g_ram[(dst + i) & 0x1FFFFFFu] != ps2::g_spr[(spr + i) & 0x3FFFu]) return false;
    return true;
}
bool untouched(std::uint32_t dst) {
    for (std::uint32_t i = 0; i < kQwc * 16; ++i)
        if (ps2::g_ram[(dst + i) & 0x1FFFFFFu] != 0) return false;
    return true;
}
void start_from_spr(std::uint32_t spr, std::uint32_t dst) {
    hw::write32(kD8Madr, dst);
    hw::write32(kD8Sadr, spr);
    hw::write32(kD8Qwc, kQwc);
    hw::write32(kD8Chcr, kStart);
}
}  // namespace

int main() {
    ps2::boot(0x00100000u, {});
    hw::write32(kDCtrl, kDmae);

    // 1. Normal start with DMAE set runs and finishes at once.
    fill(kSpr0, kDst0, 0x11);
    start_from_spr(kSpr0, kDst0);
    check(!running() && copied(kSpr0, kDst0) && status(8), "DMAE set: fromSPR copies and ends");
    hw::dmac_ack(8);

    // 2. With DMAE clear the channel waits (STR stays set, no data moved, no end), and starting DMAE runs it.
    hw::write32(kDCtrl, 0);
    fill(kSpr0, kDst0, 0x22);
    start_from_spr(kSpr0, kDst0);
    check(running(), "DMAE clear: the channel stays started (STR set)");
    check(untouched(kDst0), "DMAE clear: nothing is copied yet");
    check(!status(8), "DMAE clear: the channel has not ended");
    hw::write32(kDCtrl, kDmae);
    check(!running() && copied(kSpr0, kDst0) && status(8), "setting DMAE runs the waiting channel");
    hw::dmac_ack(8);

    // 3. The D_ENABLEW hold still holds a start with DMAE set, and releases it (the hold path is unchanged).
    hw::write32(kDEnableW, kHold);
    fill(kSpr1, kDst1, 0x33);
    start_from_spr(kSpr1, kDst1);
    check(running() && untouched(kDst1), "hold: a channel started during the hold waits");
    hw::write32(kDEnableW, 0);
    check(!running() && copied(kSpr1, kDst1), "ending the hold runs the waiting channel");
    hw::dmac_ack(8);

    // 4. Both gates: hold on, DMAE clear, start; ending the hold alone does not start it, DMAE set does.
    hw::write32(kDCtrl, 0);
    hw::write32(kDEnableW, kHold);
    fill(kSpr2, kDst2, 0x44);
    start_from_spr(kSpr2, kDst2);
    check(running() && untouched(kDst2), "both gates closed: the channel waits");
    hw::write32(kDEnableW, 0);
    check(running() && untouched(kDst2), "ending the hold with DMAE clear: still waits");
    hw::write32(kDCtrl, kDmae);
    check(!running() && copied(kSpr2, kDst2), "setting DMAE after the hold runs the channel");
    hw::dmac_ack(8);

    // 5. Stopping a waiting channel (STR off) cancels it: setting DMAE later must not run it.
    hw::write32(kDCtrl, 0);
    fill(kSpr0, kDst0, 0x55);
    start_from_spr(kSpr0, kDst0);
    hw::write32(kD8Chcr, 0);
    hw::write32(kDCtrl, kDmae);
    check(!running() && untouched(kDst0) && !status(8), "a waiting channel stopped before DMAE is set does not run later");

    std::printf("DMAC DMAE gating: %d failed\n", failed);
    return failed ? 1 : 0;
}
