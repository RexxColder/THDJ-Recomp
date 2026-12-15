#pragma once

// Native render seam, Phase 1 (mesh import), adapted to ps2-native-recomp's VIF1 DMA lists.
//
// Design reference: BT3-Recomp docs/NATIVE-RENDER-SEAM.md and ps2xRuntime/src/lib/ps2_seammesh.cpp
// (GPL-3.0): the on-disc list a batch CALLs is treated as a mesh description, parsed once into
// expanded VU1 quadwords and cached by list address plus content hash, with OBJ dumps and an exact
// comparison against the bytes VIF1 actually unpacked.
//
// In THDJ a DMA CALL (VIF1 ch1 tag id 5) points to an END tag (id 6) whose payload is a complete
// VIF stream for the batch: state (OFFSET/STCYCL/STMOD), the header/constant UNPACKs, the geometry
// tag + vertices (ST V2-16, RGBA V4-5, XYZ V4-32 with STMOD/STROW) and the MSCAL. The stream can
// depend on VIF state set by the REF tags just before the CALL (BASE and STROW in particular), so
// the import takes the live VIF1 shadow state at the CALL and simulates the list with it.
//
// Default OFF: nothing is parsed, cached or logged unless PS2_SEAMMESH or PS2_SEAMDUMP is set.

#include <array>
#include <cstdint>

namespace ps2::seam::mesh {

constexpr std::uint32_t kVuQwords = 1024;
constexpr std::uint32_t kVuBytes = kVuQwords * 16;

struct Found {
    bool valid = false;
    std::uint32_t list = 0;
    std::uint64_t hash = 0;
    std::uint32_t tag_at = 0;
    std::uint32_t vertices = 0;
    std::uint32_t compared_qwords = 0;
    std::array<std::uint8_t, kVuBytes> image{};
};

// True when PS2_SEAMMESH or PS2_SEAMDUMP enables the importer (read once, after switches.txt).
bool enabled();

// Called from the DMAC chain walker for a VIF1 CALL (ch1 tag id 5), before the target list is
// delivered. Imports the list at `list` with the current VIF1 state and stores the decoded VU1
// image for the seam capture that follows. Cheap and silent when disabled.
void note_call(std::uint32_t list);

// At the seam's batch entry (`tops` = the VU1 TOP the VIF unpacked the batch to): find the most
// recent imported list whose decoded image holds the geometry tag at `tops`, verify that the tag and
// every vertex qword equal the live VU1 data memory, and return it as the mesh source. False when
// none matches (the caller keeps using the live capture).
bool find_for_tops(std::uint32_t tops, Found &out, const std::uint8_t *live_vu1_mem);

void report();

}
