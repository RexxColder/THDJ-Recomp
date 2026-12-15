// ioprecomp: MIPS I (R3000A) -> C++ for the IOP's IRX modules.
//
// Input is either a game IRX (ELF32 little-endian MIPS, module-relative v1 or v2 relocations) or,
// with --raw, a flat word image used by the differential test.  The output is one module: a dense
// entry table (one id per code word, 0 for delay slots and words left to the interpreter) and a
// unit that runs the translated code until a call/jump/return, a slice boundary or a switch.
// The runtime (runtime/src/iop/iop_native.hpp) registers it by the hash of the file and of the
// code words, so a patched or different module always falls back to the interpreter.
//
// This tool does not link game data into the build: the C++ it writes is generated from the user's
// disc and is ignored by git.
#include "codegen.hpp"
#include "r3000.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

struct Elf {
    const std::vector<std::uint8_t> &data;
    mutable bool bad = false;
    bool has(std::uint64_t off, std::uint64_t n) const { return off <= data.size() && n <= data.size() - off; }
    std::uint16_t u16(std::uint64_t off) const {
        std::uint16_t v = 0;
        if (has(off, 2)) std::memcpy(&v, data.data() + off, 2);
        else bad = true;
        return v;
    }
    std::uint32_t u32(std::uint64_t off) const {
        std::uint32_t v = 0;
        if (has(off, 4)) std::memcpy(&v, data.data() + off, 4);
        else bad = true;
        return v;
    }
};

std::uint32_t fnv1a(const std::uint8_t *data, std::size_t size) {
    std::uint32_t h = 2166136261u;
    for (std::size_t i = 0; i < size; ++i) h = (h ^ data[i]) * 16777619u;
    return h;
}

std::uint32_t word_at(const std::vector<std::uint8_t> &image, std::uint32_t off) {
    std::uint32_t w = 0;
    if (static_cast<std::size_t>(off) + 4 <= image.size()) std::memcpy(&w, image.data() + off, 4);
    return w;
}

struct Module {
    std::vector<std::uint8_t> image;
    std::uint32_t entry = 0, gp = 0, text_size = 0;
    std::uint16_t type = 0;
};

struct Relocator {
    std::vector<std::uint8_t> &image;
    mutable bool bad = false;
    std::uint32_t get(std::uint32_t off) const {
        std::uint32_t v = 0;
        if (static_cast<std::size_t>(off) + 4 <= image.size()) std::memcpy(&v, image.data() + off, 4);
        else bad = true;
        return v;
    }
    void put(std::uint32_t off, std::uint32_t v) {
        if (static_cast<std::size_t>(off) + 4 <= image.size()) std::memcpy(image.data() + off, &v, 4);
        else bad = true;
    }
};

bool load_irx(const std::vector<std::uint8_t> &file, std::uint32_t base, Module &out, std::string &why) {
    const Elf elf{file};
    if (file.size() < 52 || std::memcmp(file.data(), "\x7f" "ELF", 4) != 0) {
        why = "not an ELF32 module";
        return false;
    }
    if (file[4] != 1 || file[5] != 1) {
        why = "not ELF32 little-endian";
        return false;
    }
    const std::uint16_t type = elf.u16(16);
    const std::uint32_t phoff = elf.u32(28);
    const std::uint16_t phnum = elf.u16(44), phentsize = elf.u16(42);
    std::uint32_t iopmod = 0, load_off = 0, load_size = 0, mem_size = 0;
    for (std::uint32_t i = 0; i < phnum; ++i) {
        const std::uint64_t ph = phoff + std::uint64_t{i} * phentsize;
        const std::uint32_t ptype = elf.u32(ph);
        if (ptype == 0x70000080u) iopmod = elf.u32(ph + 4);
        if (ptype == 1 && !load_size) {
            load_off = elf.u32(ph + 4);
            load_size = elf.u32(ph + 16);
            mem_size = elf.u32(ph + 20);
        }
    }
    if (elf.bad || !iopmod || !load_size) {
        why = "no iopmod/load segment";
        return false;
    }
    const std::uint32_t entry = elf.u32(std::uint64_t{iopmod} + 4), gp = elf.u32(std::uint64_t{iopmod} + 8);
    const std::uint32_t text = elf.u32(std::uint64_t{iopmod} + 12), data = elf.u32(std::uint64_t{iopmod} + 16),
                      bss = elf.u32(std::uint64_t{iopmod} + 20);
    const std::uint64_t whole = std::max<std::uint64_t>(mem_size, std::uint64_t{text} + data + bss);
    if (elf.bad || !elf.has(load_off, load_size) || whole > 8u << 20) {
        why = "damaged module header";
        return false;
    }
    out.image.assign(static_cast<std::size_t>(whole), 0);
    std::memcpy(out.image.data(), file.data() + load_off, load_size);
    out.entry = entry;
    out.gp = gp;
    out.text_size = text;
    out.type = type;

    // REL sections (SHT_REL = 9): r_offset is the module-relative place the loader relocates, and
    // R_MIPS_32/26/HI16/LO16 are the four types IRX modules use (the same arithmetic as the
    // runtime's relocate()); a v2 module (ELF type 0xFF81) carries HI16/LO16 already paired.
    const std::uint32_t shoff = elf.u32(32);
    const std::uint16_t shentsize = elf.u16(46), shnum = elf.u16(48);
    const bool v2 = type == 0xFF81u;
    Relocator rel{out.image};
    for (std::uint32_t i = 0; i < shnum; ++i) {
        const std::uint64_t sh = shoff + std::uint64_t{i} * shentsize;
        if (!elf.has(sh, 24)) { why = "section header past the end"; return false; }
        if (elf.u32(sh + 4) != 9) continue;
        const std::uint32_t off = elf.u32(sh + 16), count = elf.u32(sh + 20) / 8;
        if (!elf.has(off, std::uint64_t{count} * 8)) { why = "relocation table past the end"; return false; }
        std::int64_t hi_at = -1;
        std::uint32_t hi_word = 0;
        for (std::uint32_t k = 0; k < count; ++k) {
            const std::uint32_t at = elf.u32(off + k * 8);
            const std::uint32_t rtype = elf.u32(off + k * 8 + 4) & 0xFFu;
            const std::uint32_t insn = rel.get(at);
            switch (rtype) {
            case 2: rel.put(at, insn + base); break;
            case 4: rel.put(at, (insn & ~0x03FFFFFFu) | (((insn & 0x03FFFFFFu) + (base >> 2)) & 0x03FFFFFFu)); break;
            case 5:
                if (v2 && k + 1 < count) {
                    const std::uint32_t next_at = elf.u32(off + (k + 1) * 8);
                    std::uint32_t value = static_cast<std::uint32_t>(static_cast<std::int16_t>(rel.get(next_at))) + (insn << 16) + base;
                    if (value & 0x8000u) value += 0x10000u;
                    rel.put(at, (insn & ~0xFFFFu) | (value >> 16));
                } else {
                    hi_at = at;
                    hi_word = insn;
                }
                break;
            case 6:
                if (v2) {
                    rel.put(at, (insn & ~0xFFFFu) | ((static_cast<std::uint32_t>(static_cast<std::int16_t>(insn)) + base) & 0xFFFFu));
                } else if (hi_at >= 0) {
                    std::uint32_t value = static_cast<std::uint32_t>(static_cast<std::int16_t>(insn)) + (hi_word << 16) + base;
                    rel.put(at, (insn & ~0xFFFFu) | (value & 0xFFFFu));
                    if (value & 0x8000u) value += 0x10000u;
                    rel.put(static_cast<std::uint32_t>(hi_at), (hi_word & ~0xFFFFu) | (value >> 16));
                    hi_at = -1;
                } else {
                    rel.put(at, (insn & ~0xFFFFu) | ((static_cast<std::uint32_t>(static_cast<std::int16_t>(insn)) + base) & 0xFFFFu));
                }
                break;
            default: break;
            }
        }
    }
    if (rel.bad) { why = "relocation outside the module"; return false; }
    return true;
}

std::string symbol_of(const std::string &name) {
    std::string s;
    for (char ch : name) s += std::isalnum(static_cast<unsigned char>(ch)) ? static_cast<char>(std::tolower(static_cast<unsigned char>(ch))) : '_';
    if (s.empty() || std::isdigit(static_cast<unsigned char>(s[0]))) s = "m_" + s;
    return s;
}

std::uint32_t parse_u32(const std::string &text, const char *what) {
    try {
        std::size_t used = 0;
        const unsigned long long value = std::stoull(text, &used, 0);
        if (used != text.size() || value > 0xFFFFFFFFull) throw std::invalid_argument("range");
        return static_cast<std::uint32_t>(value);
    } catch (const std::exception &) {
        throw std::runtime_error(std::string("bad value for ") + what + ": " + text);
    }
}

std::string hex(std::uint32_t value, int width) {
    char text[16];
    std::snprintf(text, sizeof text, "0x%0*X", width, value);
    return text;
}

void usage() {
    std::fprintf(stderr,
                 "usage: ioprecomp <input.irx|file.bin> --out <file.cpp> [--header <file.hpp>] [--name NAME]\n"
                 "                 [--base 0x20000] [--code-start OFF] [--code-end OFF] [--raw]\n"
                 "                 [--allow-partial] [--dump-functions] [--quiet]\n"
                 "  --raw: the input is a flat word image (the differential test), not an IRX.\n");
}

}  // namespace

int main(int argc, char **argv) {
    std::string input, out, header, name;
    std::uint32_t base = 0x20000, code_start = 0, code_end = 0;
    bool have_start = false, have_end = false, raw = false, allow_partial = false, dump_functions = false, quiet = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--out" && i + 1 < argc) out = argv[++i];
        else if (a == "--header" && i + 1 < argc) header = argv[++i];
        else if (a == "--name" && i + 1 < argc) name = argv[++i];
        else if (a == "--base" && i + 1 < argc) base = parse_u32(argv[++i], "--base");
        else if (a == "--code-start" && i + 1 < argc) { code_start = parse_u32(argv[++i], "--code-start"); have_start = true; }
        else if (a == "--code-end" && i + 1 < argc) { code_end = parse_u32(argv[++i], "--code-end"); have_end = true; }
        else if (a == "--raw") raw = true;
        else if (a == "--allow-partial") allow_partial = true;
        else if (a == "--dump-functions") dump_functions = true;
        else if (a == "--quiet") quiet = true;
        else if (a == "-h" || a == "--help") { usage(); return 0; }
        else if (!a.empty() && a[0] == '-') { std::fprintf(stderr, "ioprecomp: unknown option %s\n", a.c_str()); usage(); return 2; }
        else if (input.empty()) input = a;
        else { std::fprintf(stderr, "ioprecomp: more than one input\n"); usage(); return 2; }
    }
    if (input.empty() || out.empty()) { usage(); return 2; }
    try {
        std::ifstream file(input, std::ios::binary);
        if (!file) throw std::runtime_error("cannot read " + input);
        const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(file), {}};
        if (bytes.empty()) throw std::runtime_error(input + " is empty");

        Module module;
        if (raw) {
            module.image = bytes;
            module.image.resize((module.image.size() + 3u) & ~std::size_t{3});
            module.entry = 0;
            module.text_size = static_cast<std::uint32_t>(module.image.size());
            code_start = have_start ? code_start : 0;
            code_end = have_end ? code_end : static_cast<std::uint32_t>(module.image.size());
        } else {
            std::string why;
            if (!load_irx(bytes, base, module, why)) throw std::runtime_error(input + ": " + why);
            const std::uint32_t first = ioprecomp::first_table(module.image, 0, module.text_size);
            if (!have_start) code_start = first == 0 ? module.entry : 0;
            if (have_end) {
                // keep the given end
            } else if (first == 0) {
                // The export table is at the start: the code runs from the entry to the next
                // import/export table, or to the end of .text when there is none.
                code_end = ioprecomp::first_table(module.image, code_start, module.text_size);
            } else {
                code_end = first;
            }
        }
        if (name.empty()) {
            name = input;
            const auto slash = name.find_last_of("/\\");
            if (slash != std::string::npos) name = name.substr(slash + 1);
            const auto dot = name.find('.');
            if (dot != std::string::npos) name = name.substr(0, dot);
            for (char &ch : name) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        }
        if (code_end <= code_start) throw std::runtime_error("empty code range");
        if (code_end > module.image.size()) throw std::runtime_error("code range past the module image");
        code_start &= ~3u;
        code_end &= ~3u;

        const auto program = ioprecomp::analyze(module.image, base, code_start, code_end, module.entry, true);

        std::uint32_t code_hash = 2166136261u;
        for (std::uint32_t off = code_start; off < code_end; off += 4) {
            const std::uint32_t w = word_at(module.image, off);
            for (unsigned k = 0; k < 4; ++k) code_hash = (code_hash ^ ((w >> (k * 8)) & 0xFFu)) * 16777619u;
        }

        ioprecomp::CodegenOptions options;
        options.name = name;
        options.symbol = symbol_of(name);
        options.origin = input;
        options.base = base;
        options.hash = fnv1a(bytes.data(), bytes.size());
        options.code_hash = code_hash;
        options.quiet = quiet;
        ioprecomp::generate(program, options, out, header);

        if (!quiet) {
            const std::uint32_t total = (program.code_end - program.code_start) / 4;
            std::printf("ioprecomp: %s: %u/%u words translated (%u entries, %u delay slots), %zu functions, code %s..%s, base %s -> %s\n",
                        name.c_str(), program.translated, total, program.entries, program.delay_slots, program.functions.size(),
                        hex(program.code_start, 4).c_str(), hex(program.code_end, 4).c_str(), hex(base, 8).c_str(), out.c_str());
            if (!program.skipped.empty()) {
                std::printf("ioprecomp: %zu words stay with the interpreter:\n", program.skipped.size());
                for (std::size_t i = 0; i < program.skipped.size() && i < 20; ++i)
                    std::printf("    0x%04X: %s\n", program.skipped[i].first, program.skipped[i].second.c_str());
                if (program.skipped.size() > 20) std::printf("    ...\n");
            }
            if (dump_functions) {
                for (const auto &f : program.functions) std::printf("    function 0x%04X..0x%04X\n", f.start, f.end);
            }
        }
        if (!program.skipped.empty() && !allow_partial) {
            std::fprintf(stderr, "ioprecomp: %zu words have no translation; pass --allow-partial to emit anyway\n", program.skipped.size());
            return 1;
        }
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "ioprecomp: %s\n", error.what());
        return 1;
    }
}
