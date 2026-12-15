#pragma once

#include "ps2/cpu.hpp"

#include <cstdint>
#include <string>

namespace ps2::state {
class Stream;
}

namespace ps2::vu {

void state(ps2::state::Stream &s);

void reset();
void run(int unit, std::uint32_t address);
// Native render seam, prototype (vu_micro.cpp): PS2_SEAMSKIP / PS2_SEAMCAP, a whole VU1 batch at a time.
bool seam_skip(std::uint32_t entry, std::uint32_t tops);
bool seam_skip_active();  // the covered batch is being skipped: its MSCNT follow-ups are part of it
void seam_skip_end();
void seam_arm(std::uint32_t entry, std::uint32_t tops);
void seam_kicked(std::uint32_t address, const std::uint8_t *data, std::uint32_t qwords);
// Safe seam prototype: the covered batch's VU1 still runs (its memory/state stays exact) but its XGKICK is not handed to the GS.
bool seam_kick_suppressed();
bool seam_native_active();  // the selected batch replaces its geometry XGKICK with a host packet
std::uint32_t tpc(int unit);
void set_tops(std::uint32_t top, std::uint32_t itop);
void code_changed(int unit);
bool vu0_polling();
void vu0_vi_written(unsigned reg);
void cancel_vu0_poll();
Vu0Regs &regs(int unit);
std::uint64_t interpreted_calls();
// XGKICK packets that did not end within VU1's data memory (see gif::end_runaway_kick), and the end-of-run line of which program sent them.
std::uint64_t runaway_kicks();
void runaway_summary();
// The GIF tags a kick at `address` walks through, one line each (what the report of the first such packet shows).
std::string describe_packet(std::uint32_t address);

}
