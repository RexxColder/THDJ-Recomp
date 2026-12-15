#include "r3000.hpp"

#include <algorithm>
#include <cstring>
#include <set>

namespace ioprecomp {

namespace {

std::uint32_t word_at(const std::vector<std::uint8_t> &image, std::uint32_t off) {
    std::uint32_t w = 0;
    if (static_cast<std::size_t>(off) + 4 <= image.size()) std::memcpy(&w, image.data() + off, 4);
    return w;
}

// The interpreter's decode (runtime/src/iop/cpu.cpp) for the MIPS I subset.  Its quirks are kept:
// 0x08/0x09 with rt 0 and the immediate ops with rt 0 are nops, ADDIU is also ADD, the register
// forms with rd 0 are nops, CACHE is a nop and SPECIAL 0x0F is a nop.
Insn special(std::uint32_t word, std::uint32_t pc) {
    Insn in{pc, word, Op::kOther, static_cast<std::uint8_t>((word >> 21) & 31u), static_cast<std::uint8_t>((word >> 16) & 31u),
            static_cast<std::uint8_t>((word >> 11) & 31u)};
    switch (word & 63u) {
    case 0x00: in.op = Op::kSll; break;
    case 0x02: in.op = Op::kSrl; break;
    case 0x03: in.op = Op::kSra; break;
    case 0x04: in.op = Op::kSllv; break;
    case 0x06: in.op = Op::kSrlv; break;
    case 0x07: in.op = Op::kSrav; break;
    case 0x08: in.op = Op::kJr; break;
    case 0x09: in.op = Op::kJalr; break;
    case 0x0C: in.op = Op::kSyscall; break;
    case 0x0D: in.op = Op::kBreak; break;
    case 0x0F: in.op = Op::kNop; break;
    case 0x10: in.op = Op::kMfhi; break;
    case 0x11: in.op = Op::kMthi; break;
    case 0x12: in.op = Op::kMflo; break;
    case 0x13: in.op = Op::kMtlo; break;
    case 0x18: in.op = Op::kMult; break;
    case 0x19: in.op = Op::kMultu; break;
    case 0x1A: in.op = Op::kDiv; break;
    case 0x1B: in.op = Op::kDivu; break;
    case 0x20:
    case 0x21: in.op = Op::kAddu; break;
    case 0x22:
    case 0x23: in.op = Op::kSubu; break;
    case 0x24: in.op = Op::kAnd; break;
    case 0x25: in.op = Op::kOr; break;
    case 0x26: in.op = Op::kXor; break;
    case 0x27: in.op = Op::kNor; break;
    case 0x2A: in.op = Op::kSlt; break;
    case 0x2B: in.op = Op::kSltu; break;
    default: break;
    }
    const bool to_rd = (in.op >= Op::kSll && in.op <= Op::kSrav) || in.op == Op::kMfhi || in.op == Op::kMflo ||
                       (in.op >= Op::kAddu && in.op <= Op::kSltu);
    if (to_rd && in.rd == 0) in.op = Op::kNop;
    return in;
}

}  // namespace

Insn decode(std::uint32_t word, std::uint32_t pc) {
    Insn in{pc, word, Op::kOther, static_cast<std::uint8_t>((word >> 21) & 31u), static_cast<std::uint8_t>((word >> 16) & 31u),
            static_cast<std::uint8_t>((word >> 11) & 31u)};
    switch (word >> 26) {
    case 0x00: return special(word, pc);
    case 0x01: in.op = Op::kRegimm; break;
    case 0x02: in.op = Op::kJ; break;
    case 0x03: in.op = Op::kJal; break;
    case 0x04: in.op = Op::kBeq; break;
    case 0x05: in.op = Op::kBne; break;
    case 0x06: in.op = Op::kBlez; break;
    case 0x07: in.op = Op::kBgtz; break;
    case 0x14:
    case 0x15:
    case 0x16:
    case 0x17: in.op = Op::kBranchLikely; break;
    case 0x08:
    case 0x09: in.op = in.rt ? Op::kAddiu : Op::kNop; break;
    case 0x0A: in.op = in.rt ? Op::kSlti : Op::kNop; break;
    case 0x0B: in.op = in.rt ? Op::kSltiu : Op::kNop; break;
    case 0x0C: in.op = in.rt ? Op::kAndi : Op::kNop; break;
    case 0x0D: in.op = in.rt ? Op::kOri : Op::kNop; break;
    case 0x0E: in.op = in.rt ? Op::kXori : Op::kNop; break;
    case 0x0F: in.op = in.rt ? Op::kLui : Op::kNop; break;
    case 0x10: in.op = Op::kCop0; break;
    case 0x20: in.op = Op::kLb; break;
    case 0x21: in.op = Op::kLh; break;
    case 0x22: in.op = Op::kLwl; break;
    case 0x23: in.op = Op::kLw; break;
    case 0x24: in.op = Op::kLbu; break;
    case 0x25: in.op = Op::kLhu; break;
    case 0x26: in.op = Op::kLwr; break;
    case 0x28: in.op = Op::kSb; break;
    case 0x29: in.op = Op::kSh; break;
    case 0x2A: in.op = Op::kSwl; break;
    case 0x2B: in.op = Op::kSw; break;
    case 0x2E: in.op = Op::kSwr; break;
    case 0x2F: in.op = Op::kNop; break;  // CACHE
    default: break;
    }
    // A shift count of 0 with rt/rd 0 is the canonical nop; `sll rX, rX, 0` is still an instruction.
    return in;
}

bool is_control(Op op) {
    return op == Op::kJr || op == Op::kJalr || op == Op::kJ || op == Op::kJal || op == Op::kBeq || op == Op::kBne ||
           op == Op::kBlez || op == Op::kBgtz || op == Op::kRegimm || op == Op::kBranchLikely;
}

bool is_simple(Op op) {
    return op != Op::kOther && op != Op::kCop0 && op != Op::kSyscall && op != Op::kBreak && op != Op::kBranchLikely &&
           !is_control(op);
}

const char *op_name(Op op) {
    switch (op) {
    case Op::kNop: return "nop";
    case Op::kSll: return "sll";
    case Op::kSrl: return "srl";
    case Op::kSra: return "sra";
    case Op::kSllv: return "sllv";
    case Op::kSrlv: return "srlv";
    case Op::kSrav: return "srav";
    case Op::kJr: return "jr";
    case Op::kJalr: return "jalr";
    case Op::kSyscall: return "syscall";
    case Op::kBreak: return "break";
    case Op::kMfhi: return "mfhi";
    case Op::kMthi: return "mthi";
    case Op::kMflo: return "mflo";
    case Op::kMtlo: return "mtlo";
    case Op::kMult: return "mult";
    case Op::kMultu: return "multu";
    case Op::kDiv: return "div";
    case Op::kDivu: return "divu";
    case Op::kAddu: return "addu";
    case Op::kSubu: return "subu";
    case Op::kAnd: return "and";
    case Op::kOr: return "or";
    case Op::kXor: return "xor";
    case Op::kNor: return "nor";
    case Op::kSlt: return "slt";
    case Op::kSltu: return "sltu";
    case Op::kRegimm: return "regimm";
    case Op::kJ: return "j";
    case Op::kJal: return "jal";
    case Op::kBeq: return "beq";
    case Op::kBne: return "bne";
    case Op::kBlez: return "blez";
    case Op::kBgtz: return "bgtz";
    case Op::kBranchLikely: return "branch-likely";
    case Op::kAddiu: return "addiu";
    case Op::kSlti: return "slti";
    case Op::kSltiu: return "sltiu";
    case Op::kAndi: return "andi";
    case Op::kOri: return "ori";
    case Op::kXori: return "xori";
    case Op::kLui: return "lui";
    case Op::kCop0: return "cop0";
    case Op::kLb: return "lb";
    case Op::kLh: return "lh";
    case Op::kLwl: return "lwl";
    case Op::kLw: return "lw";
    case Op::kLbu: return "lbu";
    case Op::kLhu: return "lhu";
    case Op::kLwr: return "lwr";
    case Op::kSb: return "sb";
    case Op::kSh: return "sh";
    case Op::kSwl: return "swl";
    case Op::kSw: return "sw";
    case Op::kSwr: return "swr";
    case Op::kOther: return "?";
    }
    return "?";
}

std::uint32_t first_table(const std::vector<std::uint8_t> &image, std::uint32_t from, std::uint32_t limit) {
    from &= ~3u;
    limit = std::min<std::uint32_t>(limit, static_cast<std::uint32_t>(image.size() & ~3u));
    for (std::uint32_t off = from; off + 4 <= limit; off += 4) {
        const std::uint32_t w = word_at(image, off);
        if (w == 0x41C00000u || w == 0x41E00000u) return off;
    }
    return limit;
}

Program analyze(const std::vector<std::uint8_t> &image, std::uint32_t base, std::uint32_t code_start, std::uint32_t code_end,
                std::uint32_t entry, bool find_functions) {
    Program program;
    code_start &= ~3u;
    code_end &= ~3u;
    if (code_end > image.size()) code_end = static_cast<std::uint32_t>(image.size() & ~3u);
    program.code_start = code_start;
    program.code_end = code_end;
    program.entry = entry;

    for (std::uint32_t pc = code_start; pc + 4 <= code_end; pc += 4) {
        Word w;
        w.insn = decode(word_at(image, pc), pc);
        program.words.emplace(pc, w);
    }

    // A control instruction and its delay slot are translated together; the delay slot is never an
    // entry (the interpreter runs it if control arrives there out of a branch).
    for (auto &[pc, w] : program.words) {
        if (!is_control(w.insn.op)) continue;
        const auto slot = program.words.find(pc + 4);
        if (w.insn.op == Op::kBranchLikely) {
            // MIPS II branch-likely: the interpreter's table does not implement it, so its word
            // and its delay slot must stay together there.  Never make the delay slot an entry.
            if (slot != program.words.end()) slot->second.delay = true;
            w.skip = "branch-likely (the interpreter's own behaviour)";
            program.skipped.emplace_back(pc, w.skip);
            continue;
        }
        bool ok = slot != program.words.end();
        if (ok) {
            if (is_control(slot->second.insn.op)) ok = false;
            else if (!is_simple(slot->second.insn.op)) ok = false;
        }
        if (slot != program.words.end()) slot->second.delay = true;
        if (!ok) {
            w.skip = slot == program.words.end() ? "branch with no delay slot" : "branch with an untranslatable delay slot";
            program.skipped.emplace_back(pc, w.skip);
            continue;
        }
        w.entry = true;
        ++program.translated;  // the branch
        ++program.translated;  // its delay slot
        ++program.delay_slots;
    }

    for (auto &[pc, w] : program.words) {
        if (w.delay) continue;
        if (w.entry) continue;
        if (is_control(w.insn.op)) continue;  // already counted or skipped above
        if (!is_simple(w.insn.op)) {
            w.skip = std::string("the interpreter runs ") + op_name(w.insn.op);
            program.skipped.emplace_back(pc, w.skip);
            continue;
        }
        w.entry = true;
        ++program.translated;
    }
    for (const auto &[pc, w] : program.words)
        if (w.entry) ++program.entries;

    if (!find_functions) return program;

    std::set<std::uint32_t> starts;
    if (entry >= code_start && entry < code_end) starts.insert(entry);

    // The export table (magic 0x41C00000): normally at the end of the code; in a library such as
    // LIBSD it is at the start of .text and the code follows it.  fptrs at +20, zeros are unused
    // slots, and the table ends at the first non-zero word outside the code (BT3-Recomp's rule).
    std::uint32_t export_at = 0;
    bool have_exports = false;
    if (code_end + 20 <= image.size() && word_at(image, code_end) == 0x41C00000u) {
        export_at = code_end;
        have_exports = true;
    } else if (image.size() >= 24 && word_at(image, 0) == 0x41C00000u) {
        export_at = 0;
        have_exports = true;
    }
    if (have_exports) {
        for (std::uint32_t k = 0; k < 4096; ++k) {
            const std::uint32_t at = export_at + 20 + k * 4;
            if (static_cast<std::size_t>(at) + 4 > image.size()) break;
            const std::uint32_t v = word_at(image, at);
            if (v == 0) continue;
            if (v < base + code_start || v >= base + code_end) break;
            starts.insert(v - base);
        }
    }

    // Direct calls are function starts even when no export names them.
    for (const auto &[pc, w] : program.words) {
        if (w.insn.op != Op::kJal && w.insn.op != Op::kJ) continue;
        const std::uint32_t target = target26(w.insn.word, base + pc);
        if (target >= base + code_start && target < base + code_end) starts.insert(target - base);
    }

    // Function pointers built with LUI + ORI/ADDIU (thread entries and callbacks are data, not
    // calls).  Same rule as BT3-Recomp's irx_functions.py.
    std::map<std::uint32_t, std::uint32_t> lui;
    for (const auto &[pc, w] : program.words) {
        const std::uint32_t word = w.insn.word;
        const std::uint32_t rs = (word >> 21) & 31u, rt = (word >> 16) & 31u;
        const std::uint32_t op = word >> 26;
        if (op == 0x0F) {
            lui[rt] = (word & 0xFFFFu) << 16;
        } else if (op == 0x0D && lui.count(rs)) {
            const std::uint32_t v = lui[rs] | (word & 0xFFFFu);
            if (v >= base + 0x100u && v < base + code_end && (v & 3u) == 0) starts.insert(v - base);
        } else if (op == 0x09 && lui.count(rs)) {
            const std::uint32_t v = lui[rs] + static_cast<std::uint32_t>(simm(word));
            if (v >= base + 0x100u && v < base + code_end && (v & 3u) == 0) starts.insert(v - base);
        }
    }

    std::vector<std::uint32_t> ordered(starts.begin(), starts.end());
    ordered.erase(std::remove_if(ordered.begin(), ordered.end(), [&](std::uint32_t pc) {
                      const auto it = program.words.find(pc);
                      return it == program.words.end() || !it->second.entry;
                  }),
                  ordered.end());
    for (std::size_t i = 0; i < ordered.size(); ++i) {
        const std::uint32_t end = i + 1 < ordered.size() ? ordered[i + 1] : code_end;
        if (end > ordered[i]) program.functions.push_back(Function{ordered[i], end});
    }
    return program;
}

}  // namespace ioprecomp
