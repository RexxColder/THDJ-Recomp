#pragma once

#include <cstdint>

namespace ps2::state {
class Stream;
}
namespace ps2::gs {
struct TripTicket;
}

namespace ps2::vif {

void state(ps2::state::Stream &s);

void reset();
void reset_vu_side();
// Snapshot of a VIF unit's command state for the native seam mesh importer (seam_mesh.cpp): the
// list a DMA CALL points to inherits BASE/OFFSET/TOPS/STROW/STCOL/STCYCL/STMOD from the packets
// just before it, so the importer replays the list from the state it actually starts with.
struct SeamState {
    std::uint32_t cycle = 0, mode = 0, mask = 0;
    std::uint32_t row[4] = {}, col[4] = {};
    std::uint32_t base = 0, ofst = 0, tops = 0, itops = 0, itop = 0, top = 0;
    std::uint32_t code = 0, pending_words = 0;
    bool dbf = false;
};
SeamState seam_state(int unit);
// The ITOP VU0 sees (XITOP): the one VIF0 latched at its last MSCAL. VU0 has its own, apart from VU1's TOP and ITOP.
std::uint32_t itop(int unit);
void stats();
// VIF1 as VU1's thread sees it, for the report of a packet that does not end (vu_micro.cpp).
void describe_vu1();
void transfer(int unit, const std::uint8_t *data, std::uint32_t qwc);
void transfer_words(int unit, const std::uint32_t *words, std::uint32_t count);
// Native render seam prototype: walk a skipped display-list group's VIF packet and keep the unit's state (BASE/OFFSET/ITOP,
// STCYCL/STMOD/STMASK/STROW/STCOL and the TOP double-buffer toggle of every MSCAL/MSCALF) without writing VU1 memory or running
// a program. The whole group is then gone from the guest path (no XGKICK) while the groups after it see the VIF state they expect.
void skip_packet(const std::uint8_t *data, std::uint32_t qwc);
// The depth round trip (gs.cpp): a VIF1 DMA (REF tag) whose qwc quadwords at `data` in main memory are exactly a
// depth download's bytes, still missing there. When VIF1 waits in a DIRECT for exactly these quadwords, they go to the GIF as the
// ticket, without being copied (a copy would touch them and wait for the drawing thread), and it returns true; otherwise false, and
// the DMA copies them as always.
bool transfer_trip(int unit, const std::uint8_t *data, std::uint32_t qwc, const gs::TripTicket &ticket);
bool stalled(int unit);
std::uint32_t read(int unit, std::uint32_t reg);
void write(int unit, std::uint32_t reg, std::uint32_t value);
void flush(int unit);

}
