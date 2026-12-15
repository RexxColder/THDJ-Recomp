#pragma once
// MIPS I (R3000A) decode and control-flow analysis for ioprecomp.
//
// The IOP modules of a PS2 game are MIPS I with the ABI of the R3000: no FPU, no COP2, no MMI.
// Branch-likely (MIPS II) is decoded only to keep its delay slot out of the entry table; the
// interpreter runs it, because its own decode table does not implement it.  The decoder here
// knows that subset; anything else is `kOther` and the word is left to the interpreter.  The
// interpreter's own decode table (runtime/src/iop/cpu.cpp) is the reference for the semantics of
// every operation, including its quirks (add/sub wrap, division by zero, LWL/LWR, no load delay).
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace ioprecomp {

enum class Op : std::uint8_t {
    kNop,
    kSll, kSrl, kSra, kSllv, kSrlv, kSrav,
    kJr, kJalr, kSyscall, kBreak,
    kMfhi, kMthi, kMflo, kMtlo,
    kMult, kMultu, kDiv, kDivu,
    kAddu, kSubu, kAnd, kOr, kXor, kNor, kSlt, kSltu,
    kRegimm, kJ, kJal, kBeq, kBne, kBlez, kBgtz, kBranchLikely,
    kAddiu, kSlti, kSltiu, kAndi, kOri, kXori, kLui,
    kCop0,
    kLb, kLh, kLwl, kLw, kLbu, kLhu, kLwr,
    kSb, kSh, kSwl, kSw, kSwr,
    kOther,
};

struct Insn {
    std::uint32_t pc = 0;
    std::uint32_t word = 0;
    Op op = Op::kOther;
    std::uint8_t rs = 0, rt = 0, rd = 0;
};

Insn decode(std::uint32_t word, std::uint32_t pc);
bool is_control(Op op);
// True when the instruction can be emitted as ordinary straight-line code (a delay slot, or a
// word that can be an entry).
bool is_simple(Op op);
const char *op_name(Op op);

inline std::int32_t simm(std::uint32_t word) { return static_cast<std::int16_t>(word & 0xFFFFu); }
inline std::uint32_t imm(std::uint32_t word) { return word & 0xFFFFu; }
inline std::uint32_t target26(std::uint32_t word, std::uint32_t pc) {
    return (pc & 0xF0000000u) | ((word & 0x03FFFFFFu) << 2);
}
inline std::uint32_t target16(std::uint32_t word, std::uint32_t pc) {
    return pc + 4u + (static_cast<std::uint32_t>(simm(word)) << 2);
}

struct Word {
    Insn insn;
    bool delay = false;  // the branch's delay slot: emitted inline, never an entry
    bool entry = false;  // has a dispatch id (the scheduler may resume here)
    std::string skip;    // why it has no entry, when it has none
};

struct Function {
    std::uint32_t start = 0, end = 0;
};

struct Program {
    std::uint32_t code_start = 0, code_end = 0, entry = 0;
    std::map<std::uint32_t, Word> words;  // keys are module offsets
    std::vector<std::pair<std::uint32_t, std::string>> skipped;
    std::vector<Function> functions;
    std::uint32_t translated = 0;  // words emitted, delay slots included
    std::uint32_t delay_slots = 0;
    std::uint32_t entries = 0;
};

// `image` is the relocated module image; offsets in Program are relative to the module base.
// `base` is the fixed load address, used to read absolute function pointers in the export table.
// `find_functions` also builds the report-only function map (entry, exports, JAL and pointer
// targets), as tools/iop/irx_functions.py does in BT3-Recomp.
Program analyze(const std::vector<std::uint8_t> &image, std::uint32_t base, std::uint32_t code_start, std::uint32_t code_end,
                std::uint32_t entry, bool find_functions);

// First export/import table magic at a word-aligned place in [from, limit), or limit.
std::uint32_t first_table(const std::vector<std::uint8_t> &image, std::uint32_t from, std::uint32_t limit);

}  // namespace ioprecomp
