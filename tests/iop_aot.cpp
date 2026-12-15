// Differential test of the IOP AOT fast path against the interpreter.
//
// The translated program is our own MIPS I test code (tests/iop_aot_program.s), generated at
// build time by ioprecomp into tests/iop_aot_program.bin.  Each round starts from random
// registers and random data, runs the native unit one transfer at a time, then restores the same
// state and lets the interpreter run exactly the instructions the unit charged; registers, HI/LO,
// pc/npc and all of IOP RAM must be identical.  Words left out of the translation (the assembler's
// `break`s) must run in the interpreter and be the only fallbacks.
#include "iop_native.hpp"
#include "kernel.hpp"
#include "iop_test_aot.hpp"

#include "ps2/os.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace ps2::iop {
void execute(Cpu &c, std::int64_t &budget);
}

namespace {

constexpr std::uint32_t kBase = 0x20000;
constexpr std::uint32_t kData = 0x100000;
constexpr std::uint32_t kSentinel = 0x100000;
constexpr std::int64_t kBudget = 1'000'000;

std::uint32_t g_seed = 1;
std::uint32_t rnd() {
    g_seed = g_seed * 1664525u + 1013904223u;
    return g_seed;
}

bool same_cpu(const ps2::iop::Cpu &a, const ps2::iop::Cpu &b, std::uint32_t round, std::uint64_t step, const char *what) {
    if (a.pc != b.pc || a.npc != b.npc || a.hi != b.hi || a.lo != b.lo || std::memcmp(a.r, b.r, sizeof a.r) != 0) {
        std::fprintf(stderr, "round %u step %llu: %s differs\n", round, static_cast<unsigned long long>(step), what);
        std::fprintf(stderr, "  native      pc %08X npc %08X hi %08X lo %08X\n", a.pc, a.npc, a.hi, a.lo);
        std::fprintf(stderr, "  interpreter pc %08X npc %08X hi %08X lo %08X\n", b.pc, b.npc, b.hi, b.lo);
        for (int i = 0; i < 32; ++i)
            if (a.r[i] != b.r[i]) std::fprintf(stderr, "  r%d native %08X interpreter %08X\n", i, a.r[i], b.r[i]);
        return false;
    }
    return true;
}

}  // namespace

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : "tests/iop_aot_program.bin";
    const int rounds = argc > 2 ? std::atoi(argv[2]) : 10;
    std::FILE *file = ps2::os::open(path, "rb");
    if (!file) {
        std::fprintf(stderr, "cannot read %s\n", path);
        return 2;
    }
    std::vector<std::uint8_t> image;
    for (int ch; (ch = std::fgetc(file)) != EOF;) image.push_back(static_cast<std::uint8_t>(ch));
    std::fclose(file);
    if (image.size() < 16 || (image.size() & 3u)) {
        std::fprintf(stderr, "%s is not a word image\n", path);
        return 2;
    }

    ps2::os::set_env("PS2_IOP_AOT", "1");
    std::vector<std::uint8_t> native_ram(ps2::iop::kRamSize);
    std::vector<std::uint8_t> before_ram(ps2::iop::kRamSize);

    std::uint64_t all_steps = 0, all_instructions = 0, all_fallbacks = 0;
    for (int round = 0; round < rounds; ++round) {
        g_seed = 0x12345678u + static_cast<std::uint32_t>(round) * 7919u;
        std::memset(ps2::iop::g_ram, 0, ps2::iop::kRamSize);
        std::memcpy(ps2::iop::g_ram + kBase, image.data(), image.size());
        for (std::uint32_t i = 0; i < 0x200; ++i) ps2::iop::g_ram[(kData + i) & (ps2::iop::kRamSize - 1)] = static_cast<std::uint8_t>(rnd());

        ps2::iop::Cpu &cpu = ps2::iop::g_cpu;
        std::memset(&cpu, 0, sizeof cpu);
        for (int i = 1; i < 32; ++i) cpu.r[i] = rnd();
        cpu.r[0] = 0;
        cpu.r[29] = kData;
        cpu.r[31] = kSentinel;
        cpu.pc = kBase;
        cpu.npc = kBase + 4;

        ps2::iop::native::reset();
        ps2::iop::native::module_loaded(image.data(), image.size(), "TEST_AOT", kBase);
        if (!ps2::iop::native::active() || !ps2::iop::native::has_code(cpu.pc)) {
            std::fprintf(stderr, "round %d: the translated module did not register\n", round);
            return 1;
        }

        const ps2::iop::Cpu initial_cpu = cpu;
        const std::vector<std::uint8_t> initial_ram(ps2::iop::g_ram, ps2::iop::g_ram + ps2::iop::kRamSize);
        std::uint64_t steps = 0, instructions = 0, fallbacks = 0, interpreted = 0;

        auto phase = [&](std::int64_t slice, const char *label, std::uint64_t &phase_steps, std::uint64_t &phase_instructions,
                         std::uint64_t &phase_fallbacks, std::uint64_t &phase_interpreted) -> bool {
            cpu = initial_cpu;
            std::memcpy(ps2::iop::g_ram, initial_ram.data(), ps2::iop::kRamSize);
            phase_steps = phase_instructions = phase_fallbacks = phase_interpreted = 0;
            while (cpu.pc != kSentinel) {
                if (++phase_steps > 1000000) {
                    std::fprintf(stderr, "round %d %s: no sentinel after %llu steps (pc %08X)\n", round, label,
                                 static_cast<unsigned long long>(phase_steps), cpu.pc);
                    return false;
                }
                ps2::iop::kernel::g_switch = false;
                ps2::iop::kernel::g_nesting = 0;
                ps2::iop::kernel::g_nested_done = false;
                if (!ps2::iop::native::has_code(cpu.pc)) {
                    // Static fallback (the assembler's `break` before a division): exactly one
                    // interpreter instruction, as the game's execute() does for a missing entry.
                    std::int64_t one = 1;
                    ps2::iop::execute(cpu, one);
                    ++phase_fallbacks;
                    continue;
                }

                const ps2::iop::Cpu before = cpu;
                std::memcpy(before_ram.data(), ps2::iop::g_ram, ps2::iop::kRamSize);
                std::int64_t budget = slice;
                if (!ps2::iop::native::run(cpu, budget)) {
                    // The slice had no room for the next group (a branch needs two cycles): the
                    // interpreter runs one instruction and the fast path resumes after it.
                    cpu = before;
                    std::memcpy(ps2::iop::g_ram, before_ram.data(), ps2::iop::kRamSize);
                    std::int64_t one = 1;
                    ps2::iop::execute(cpu, one);
                    ++phase_interpreted;
                    continue;
                }
                const std::int64_t used = slice - budget;
                if (used <= 0) {
                    std::fprintf(stderr, "round %d %s step %llu: native charged %lld instructions\n", round, label,
                                 static_cast<unsigned long long>(phase_steps), static_cast<long long>(used));
                    return false;
                }
                const ps2::iop::Cpu native_cpu = cpu;
                std::memcpy(native_ram.data(), ps2::iop::g_ram, ps2::iop::kRamSize);

                // The same start, and the interpreter for exactly the instructions the unit
                // charged.  The fast path must be out of the way or execute() would take the
                // translated code again.
                ps2::iop::native::suspend();
                cpu = before;
                std::memcpy(ps2::iop::g_ram, before_ram.data(), ps2::iop::kRamSize);
                std::int64_t left = used;
                while (left > 0) {
                    std::int64_t part = left;
                    ps2::iop::execute(cpu, part);
                    left = part;
                }
                ps2::iop::native::resume();
                if (!same_cpu(native_cpu, cpu, static_cast<std::uint32_t>(round), phase_steps, label)) return false;
                if (std::memcmp(native_ram.data(), ps2::iop::g_ram, ps2::iop::kRamSize) != 0) {
                    for (std::uint32_t i = 0; i < ps2::iop::kRamSize; ++i)
                        if (native_ram[i] != ps2::iop::g_ram[i]) {
                            std::fprintf(stderr, "round %d %s step %llu: RAM differs at %08X (native %02X interpreter %02X)\n", round,
                                         label, static_cast<unsigned long long>(phase_steps), i, native_ram[i], ps2::iop::g_ram[i]);
                            break;
                        }
                    return false;
                }
                // Both are equal; keep the native state for the next step.
                cpu = native_cpu;
                std::memcpy(ps2::iop::g_ram, native_ram.data(), ps2::iop::kRamSize);
                phase_instructions += static_cast<std::uint64_t>(used);
            }
            std::printf("round %d %s: %llu steps, %llu instructions, %llu static fallbacks, %llu interpreted at slice edges, final pc %08X\n",
                        round, label, static_cast<unsigned long long>(phase_steps), static_cast<unsigned long long>(phase_instructions),
                        static_cast<unsigned long long>(phase_fallbacks), static_cast<unsigned long long>(phase_interpreted), cpu.pc);
            return true;
        };

        std::uint64_t steps5 = 0, ins5 = 0, fb5 = 0, in5 = 0;
        std::uint64_t steps1 = 0, ins1 = 0, fb1 = 0, in1 = 0;
        if (!phase(1000000, "whole", steps, instructions, fallbacks, interpreted)) return 1;
        if (!phase(5, "slice 5", steps5, ins5, fb5, in5)) return 1;
        if (!phase(1, "slice 1", steps1, ins1, fb1, in1)) return 1;
        all_steps += steps + steps5 + steps1;
        all_instructions += instructions + ins5 + ins1;
        all_fallbacks += fallbacks + fb5 + fb1;
    }
    std::printf("OK: %llu steps, %llu instructions, %llu fallbacks\n", static_cast<unsigned long long>(all_steps),
                static_cast<unsigned long long>(all_instructions), static_cast<unsigned long long>(all_fallbacks));
    return 0;
}
