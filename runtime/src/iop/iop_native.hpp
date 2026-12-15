#pragma once
// AOT-translated IOP modules: the fast path inside the R3000 interpreter loop.
//
// The generated units (recomp/iop/) hold the MIPS I code of a game's IRX modules translated to C++.
// They never call another guest function from C++: at a call, a jump or a return they set c.pc and
// return to execute(), which stays the scheduler, the HLE host and the hardware boundary.  A unit
// can therefore stop at any instruction boundary (a thread switch, an interrupt, a save state)
// without leaving a C++ frame behind, and the interpreter remains the fallback for every address
// the translation does not cover.
//
// PS2_IOP_AOT: unset/empty/1/all/on (default) every translated module; 0/off/none interpreter
// only; or a comma separated list of module names (e.g. sio2man).  PS2_IOP_AOT_TRACE=1 logs
// registration and fallbacks.  PS2_IOP_AOT_FAIL=1 turns a hash/base mismatch into a fault (tests).
#include "iop.hpp"
#include "kernel.hpp"

#include <cstdint>
#include <cstring>

namespace ps2::iop::native {

struct ModuleInfo {
    const char *name;
    std::uint32_t hash;        // FNV-1a of the original IRX file bytes
    std::uint32_t code_hash;   // FNV-1a of the relocated code words [code_start, code_end)
    std::uint32_t fixed_base;  // 0: any base; otherwise the module must be loaded there
    std::uint32_t code_start;  // offsets in the module image
    std::uint32_t code_end;
    // Executes the translated code at entry (1-based id of a word in [code_start, code_end)) until a
    // transfer out of the unit, a slice boundary or a thread switch; then sets c.pc/c.npc.
    void (*unit)(Cpu &c, std::uint32_t base, std::uint32_t entry, std::int64_t &budget);
        const std::uint16_t *entries;  // one id per word; 0xFFFF: a delay slot, 0: no translation
};

// Called by the generated module files (a static initialiser) and by tests.
void register_modules(const ModuleInfo *modules, std::uint32_t count);

// kernel.cpp: called when a module is linked and when its memory is freed.
void module_loaded(const std::uint8_t *data, std::size_t size, const char *name, std::uint32_t base);
void module_unloaded(std::uint32_t base);
// A save state restored the modules and the RAM without linking them again: look for the ones this
// build translated, by name, base and the hash of the code words in RAM.
void rescan();
void reset();

// cpu.cpp: active() is one load, so a run without translations pays almost nothing per instruction.
extern bool g_active;
inline bool active() { return g_active; }
bool has_code(std::uint32_t pc);
bool run(Cpu &c, std::int64_t &budget);
// cpu.cpp: called for an instruction the fast path did not take while a translated module is in
// place.  True when the word is inside one of those modules and has no translation at all (a
// delay slot is expected and says false); the interpreter still runs it.
bool note_interpreter(std::uint32_t pc);
// Test/debug only: stop taking the fast path while the reference interpreter runs the same code.
void suspend();
void resume();
// A unit that finds an instruction it cannot do marks that pc; the next has_code() for it says false
// and the interpreter runs it once.  (Static fallbacks are already left out of the entry table.)
void force_interpreter(std::uint32_t pc);

// Bounds of the translated code of the modules in place, for the store helpers below.
extern std::uint32_t g_code_lo, g_code_hi;
// A native store of `size` bytes at RAM offset `address` reached a translated module's code: that
// module's compiled copy is stale from now on (another module's code or data is not touched).
void code_written(std::uint32_t address, std::uint32_t size);

// Every instruction charges the budget and asks the scheduler, exactly as the interpreter's STEP
// does.  `pending` counts the instructions run since the last tick.  False means the unit must
// return with c.pc/c.npc already set to the next instruction.
inline bool tick(Cpu &c, std::uint32_t at, std::int64_t &budget, std::int64_t &pending) {
    budget -= pending;
    pending = 0;
    if (budget <= 0 || kernel::switch_pending()) {
        c.pc = at;
        c.npc = at + 4;
        return false;
    }
    return true;
}

// A branch or jump and its delay slot are two instructions: the slice must cover both.
inline bool pair_room(Cpu &c, std::uint32_t at, std::int64_t budget) {
    if (budget < 2) {
        c.pc = at;
        c.npc = at + 4;
        return false;
    }
    return true;
}

// Leaving the unit for an address that is not a translated entry (a return, an indirect call, a
// jump outside the module, the end of the code): charge what was run and let execute() dispatch.
inline void jump_to(Cpu &c, std::int64_t &budget, std::int64_t &pending, std::uint32_t target) {
    budget -= pending;
    pending = 0;
    c.pc = target;
    c.npc = target + 4;
}

// The interpreter's memory rules (cpu.cpp LOADS/STORES): RAM and its mirrors below 8 MiB inline,
// everything else through hw.cpp; stores while PS2_WATCH_IOP is on go the slow way, and a store
// that reaches translated code is reported.
inline std::int32_t s32(std::uint32_t v) { return static_cast<std::int32_t>(v); }
inline std::uint32_t sign8(std::uint32_t v) { return static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int8_t>(v))); }
inline std::uint32_t sign16(std::uint32_t v) { return static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(v))); }
inline std::uint32_t load8(std::uint32_t a) {
    const std::uint32_t p = phys(a);
    if (p < 0x00800000u) {
        std::uint8_t v;
        std::memcpy(&v, g_ram + (p & (kRamSize - 1)), 1);
        return v;
    }
    return read8(a);
}
inline std::uint32_t load16(std::uint32_t a) {
    const std::uint32_t p = phys(a);
    if (p < 0x00800000u) {
        std::uint16_t v;
        std::memcpy(&v, g_ram + (p & (kRamSize - 1)), 2);
        return v;
    }
    return read16(a);
}
inline std::uint32_t load32(std::uint32_t a) {
    const std::uint32_t p = phys(a);
    if (p < 0x00800000u) {
        std::uint32_t v;
        std::memcpy(&v, g_ram + (p & (kRamSize - 1)), 4);
        return v;
    }
    return read32(a);
}
inline void store8(std::uint32_t a, std::uint32_t v) {
    const std::uint32_t p = phys(a);
    if (p < 0x00800000u && !g_watch_hi) {
        const std::uint32_t off = p & (kRamSize - 1);
        const std::uint8_t b = static_cast<std::uint8_t>(v);
        std::memcpy(g_ram + off, &b, 1);
        if (off - g_code_lo < g_code_hi - g_code_lo) code_written(off, 1);
    } else {
        write8(a, static_cast<std::uint8_t>(v));
    }
}
inline void store16(std::uint32_t a, std::uint32_t v) {
    const std::uint32_t p = phys(a);
    if (p < 0x00800000u && !g_watch_hi) {
        const std::uint32_t off = p & (kRamSize - 1);
        const std::uint16_t h = static_cast<std::uint16_t>(v);
        std::memcpy(g_ram + off, &h, 2);
        if (off - g_code_lo < g_code_hi - g_code_lo) code_written(off, 2);
    } else {
        write16(a, static_cast<std::uint16_t>(v));
    }
}
inline void store32(std::uint32_t a, std::uint32_t v) {
    const std::uint32_t p = phys(a);
    if (p < 0x00800000u && !g_watch_hi) {
        const std::uint32_t off = p & (kRamSize - 1);
        std::memcpy(g_ram + off, &v, 4);
        if (off - g_code_lo < g_code_hi - g_code_lo) code_written(off, 4);
    } else {
        write32(a, v);
    }
}

// LWL/LWR/SWL/SWR, the same formulas as the interpreter's block code.
inline std::uint32_t lwl(std::uint32_t a, std::uint32_t old) {
    const std::uint32_t shift = (3u - (a & 3u)) * 8u;
    const std::uint32_t mem = load32(a & ~3u);
    return (mem << shift) | (shift ? (old & ((1u << shift) - 1u)) : 0u);
}
inline std::uint32_t lwr(std::uint32_t a, std::uint32_t old) {
    const std::uint32_t shift = (a & 3u) * 8u;
    const std::uint32_t mem = load32(a & ~3u);
    return (mem >> shift) | (shift ? (old & ~(0xFFFFFFFFu >> shift)) : 0u);
}
inline void swl(std::uint32_t a, std::uint32_t v) {
    const std::uint32_t shift = (3u - (a & 3u)) * 8u;
    const std::uint32_t mem = load32(a & ~3u);
    store32(a & ~3u, (v >> shift) | (shift ? (mem & ~(0xFFFFFFFFu >> shift)) : 0u));
}
inline void swr(std::uint32_t a, std::uint32_t v) {
    const std::uint32_t shift = (a & 3u) * 8u;
    const std::uint32_t mem = load32(a & ~3u);
    store32(a & ~3u, (v << shift) | (shift ? (mem & ((1u << shift) - 1u)) : 0u));
}

}  // namespace ps2::iop::native
