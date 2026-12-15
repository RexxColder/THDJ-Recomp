#include "iop_native.hpp"

#include "kernel.hpp"
#include "../load_stats.hpp"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace ps2::iop::native {

bool g_active = false;
std::uint32_t g_code_lo = 0, g_code_hi = 0;

namespace {

struct Instance {
    const ModuleInfo *module;
    std::uint32_t base;
};

// Function-local statics: a generated module's static initialiser may call register_modules()
// before this file's namespace-scope objects would have been built.
std::vector<Instance> &instances() {
    static std::vector<Instance> list;
    return list;
}
std::vector<ModuleInfo> &table() {
    static std::vector<ModuleInfo> list;
    return list;
}

// The common case is one module: check it without walking the vector.
const ModuleInfo *g_one_module = nullptr;
std::uint32_t g_one_base = 0;

bool g_initialised = false;
bool g_trace = false;
bool g_fail = false;
bool g_suspended = false;
int g_mode = 0;  // 0: off, 1: every translated module, 2: only the names in g_names
std::vector<std::string> g_names;
std::uint32_t g_force = 0;

std::uint64_t g_runs = 0;
std::uint64_t g_instructions = 0;
std::uint64_t g_gaps = 0;
std::uint8_t g_seen[65536];
std::uint32_t g_distinct = 0;
bool g_ran_once = false;
std::uint64_t g_next_load_report = 100'000;
std::uint64_t g_last_load_ns = 0;
constexpr std::uint16_t kDelaySlot = 0xFFFFu;

std::uint32_t fnv1a(const std::uint8_t *data, std::size_t size) {
    std::uint32_t h = 2166136261u;
    for (std::size_t i = 0; i < size; ++i) h = (h ^ data[i]) * 16777619u;
    return h;
}

std::uint32_t fnv1a_words(std::uint32_t base, const ModuleInfo &m) {
    std::uint32_t h = 2166136261u;
    for (std::uint32_t off = m.code_start; off < m.code_end; off += 4) {
        const std::uint32_t w = ram32(base + off);
        for (unsigned k = 0; k < 4; ++k) h = (h ^ ((w >> (k * 8)) & 0xFFu)) * 16777619u;
    }
    return h;
}

std::string upper(std::string text) {
    for (char &ch : text) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return text;
}

bool selected(const char *name) {
    if (g_mode != 2) return true;
    const std::string want = upper(name ? name : "");
    for (const std::string &n : g_names)
        if (n == want) return true;
    return false;
}

void init() {
    if (g_initialised) return;
    g_initialised = true;
    const char *env = std::getenv("PS2_IOP_AOT");
    std::string value = env ? env : "";
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) value.erase(value.begin());
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) value.pop_back();
    if (value == "0" || upper(value) == "OFF" || upper(value) == "NONE") {
        g_mode = 0;
    } else if (value.empty() || value == "1" || upper(value) == "ALL" || upper(value) == "ON") {
        g_mode = 1;
    } else {
        g_mode = 2;
        std::size_t start = 0;
        while (start <= value.size()) {
            const std::size_t end = value.find_first_of(",;:", start);
            std::string name = value.substr(start, end == std::string::npos ? std::string::npos : end - start);
            while (!name.empty() && std::isspace(static_cast<unsigned char>(name.front()))) name.erase(name.begin());
            while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back()))) name.pop_back();
            if (!name.empty()) g_names.push_back(upper(name));
            if (end == std::string::npos) break;
            start = end + 1;
        }
        if (g_names.empty()) g_mode = 0;
    }
    g_trace = std::getenv("PS2_IOP_AOT_TRACE") != nullptr;
    g_fail = std::getenv("PS2_IOP_AOT_FAIL") != nullptr;
    if (g_trace && g_mode) {
        std::fprintf(stderr, "[iop-aot] enabled (%s)\n", g_mode == 1 ? "every translated module" : "named modules");
        std::atexit([] {
            if (!g_trace) return;
            std::fprintf(stderr, "[iop-aot] %llu unit runs, %llu instructions native\n", static_cast<unsigned long long>(g_runs),
                         static_cast<unsigned long long>(g_instructions));
        });
    }
}

void bounds() {
    g_code_lo = 0;
    g_code_hi = 0;
    for (const Instance &i : instances()) {
        const std::uint32_t lo = i.base + i.module->code_start;
        const std::uint32_t hi = i.base + i.module->code_end;
        if (!g_code_hi || lo < g_code_lo) g_code_lo = lo;
        if (hi > g_code_hi) g_code_hi = hi;
    }
    g_active = !instances().empty() && !g_suspended;
    if (instances().size() == 1) {
        g_one_module = instances().front().module;
        g_one_base = instances().front().base;
    } else {
        g_one_module = nullptr;
        g_one_base = 0;
    }
}

bool attached(std::uint32_t base) {
    for (const Instance &i : instances())
        if (i.base == base) return true;
    return false;
}

void attach(const ModuleInfo &m, std::uint32_t base, const char *why) {
    if (attached(base)) return;
    instances().push_back(Instance{&m, base});
    bounds();
    std::uint32_t entries = 0;
    for (std::uint32_t off = m.code_start; off < m.code_end; off += 4) {
        const std::uint16_t entry = m.entries[(off - m.code_start) >> 2];
        entries += entry != 0 && entry != 0xFFFFu;
    }
    std::fprintf(stderr, "[iop-aot] %s native at 0x%08X (%u entries, %u words, %s)\n", m.name, base, entries,
                 (m.code_end - m.code_start) / 4, why ? why : "linked");
}

void mismatch(const ModuleInfo &m, const char *why) {
    if (g_fail) {
        std::fprintf(stderr, "[iop-aot] %s: %s (PS2_IOP_AOT_FAIL)\n", m.name, why);
        std::abort();
    }
    if (g_trace) std::fprintf(stderr, "[iop-aot] %s not taken: %s\n", m.name, why);
}

}  // namespace

void register_modules(const ModuleInfo *modules, std::uint32_t count) {
    if (!modules) return;
    std::vector<ModuleInfo> &list = table();
    for (std::uint32_t i = 0; i < count; ++i) {
        bool known = false;
        for (const ModuleInfo &m : list)
            if (m.hash == modules[i].hash && m.code_hash == modules[i].code_hash && std::strcmp(m.name, modules[i].name) == 0) known = true;
        if (!known) list.push_back(modules[i]);
    }
}

void module_loaded(const std::uint8_t *data, std::size_t size, const char *name, std::uint32_t base) {
    init();
    if (!g_mode || !data || size < 4) return;
    const std::uint32_t hash = fnv1a(data, size);
    // The exact file first.  A game that patches data (not code) still has the same translated code,
    // so the second chance matches by name and the hash of the code words in RAM.
    for (const ModuleInfo &m : table()) {
        if (m.hash != hash) continue;
        if (!selected(m.name)) return;
        if (m.fixed_base && m.fixed_base != base) {
            mismatch(m, "base differs from the translated one");
            return;
        }
        if (m.code_end > kRamSize || base >= kRamSize || m.code_end > kRamSize - base) {
            mismatch(m, "the module does not fit in IOP RAM");
            return;
        }
        if (fnv1a_words(base, m) != m.code_hash) {
            mismatch(m, "the code in RAM differs from the translation");
            return;
        }
        attach(m, base, "linked");
        return;
    }
    for (const ModuleInfo &m : table()) {
        if (upper(name ? name : "") != upper(m.name)) continue;
        if (!selected(m.name)) return;
        if (m.fixed_base && m.fixed_base != base) continue;
        if (m.code_end > kRamSize || base >= kRamSize || m.code_end > kRamSize - base) continue;
        if (fnv1a_words(base, m) != m.code_hash) {
            mismatch(m, "name matches but the code in RAM does not");
            return;
        }
        attach(m, base, "linked by name and code");
        return;
    }
    if (g_trace) std::fprintf(stderr, "[iop-aot] no translation for %s at 0x%08X (hash %08X)\n", name ? name : "?", base, hash);
}

void module_unloaded(std::uint32_t base) {
    std::vector<Instance> &list = instances();
    for (std::size_t i = 0; i < list.size(); ++i)
        if (list[i].base == base) {
            list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
            bounds();
            return;
        }
}

void rescan() {
    init();
    if (!g_mode) return;
    for (const auto &[id, module] : kernel::modules()) {
        (void)id;
        for (const ModuleInfo &m : table()) {
            if (upper(module.name) != upper(m.name)) continue;
            if (!selected(m.name)) continue;
            if (m.fixed_base && m.fixed_base != module.base) continue;
            if (m.code_end > kRamSize || module.base >= kRamSize || m.code_end > kRamSize - module.base) continue;
            if (fnv1a_words(module.base, m) != m.code_hash) {
                mismatch(m, "a loaded state has different code in RAM");
                continue;
            }
            attach(m, module.base, "state");
        }
    }
}

void reset() {
    instances().clear();
    bounds();
    g_force = 0;
    std::memset(g_seen, 0, sizeof g_seen);
    g_distinct = 0;
}

bool has_code(std::uint32_t pc) {
    if (!g_active) return false;
    if (pc == g_force) {
        g_force = 0;
        return false;
    }
    if (g_one_module) {
        const std::uint32_t off = pc - g_one_base;
        if (off >= g_one_module->code_start && off < g_one_module->code_end) {
            const std::uint16_t entry = g_one_module->entries[(off - g_one_module->code_start) >> 2];
            return entry != 0 && entry != kDelaySlot;
        }
        return false;
    }
    for (const Instance &i : instances()) {
        const std::uint32_t off = pc - i.base;
        if (off < i.module->code_start || off >= i.module->code_end) continue;
        const std::uint16_t entry = i.module->entries[(off - i.module->code_start) >> 2];
        if (entry != 0 && entry != kDelaySlot) return true;
    }
    return false;
}

bool note_interpreter(std::uint32_t pc) {
    if (!g_active) return false;
    const auto inside = [&](const Instance &i) -> int {
        const std::uint32_t off = pc - i.base;
        if (off < i.module->code_start || off >= i.module->code_end) return -1;
        const std::uint16_t entry = i.module->entries[(off - i.module->code_start) >> 2];
        return entry == 0 ? 1 : 0;  // 1: a gap, 0: a delay slot or a translated word
    };
    if (g_one_module) {
        const int state = inside(instances().front());
        if (state != 1) return false;
        if (g_gaps++ < 8 && (g_trace || g_fail)) std::fprintf(stderr, "[iop-aot] fallback %s at 0x%08X (no translation)\n", g_one_module->name, pc);
        if (g_fail) std::abort();
        return true;
    }
    for (const Instance &i : instances()) {
        if (inside(i) != 1) continue;
        if (g_gaps++ < 8 && (g_trace || g_fail)) std::fprintf(stderr, "[iop-aot] fallback %s at 0x%08X (no translation)\n", i.module->name, pc);
        if (g_fail) std::abort();
        return true;
    }
    return false;
}

bool run(Cpu &c, std::int64_t &budget) {
    if (!g_active) return false;
    const std::uint32_t start = c.pc;
    const ModuleInfo *module = nullptr;
    std::uint32_t base = 0, entry = 0;
    if (g_one_module) {
        const std::uint32_t off = start - g_one_base;
        if (off >= g_one_module->code_start && off < g_one_module->code_end)
            entry = g_one_module->entries[(off - g_one_module->code_start) >> 2];
        if (entry && entry != kDelaySlot) {
            module = g_one_module;
            base = g_one_base;
        } else {
            entry = 0;
        }
    } else {
        for (const Instance &i : instances()) {
            const std::uint32_t off = start - i.base;
            if (off < i.module->code_start || off >= i.module->code_end) continue;
            entry = i.module->entries[(off - i.module->code_start) >> 2];
            if (entry && entry != kDelaySlot) {
                module = i.module;
                base = i.base;
                break;
            }
            entry = 0;
        }
    }
    if (!module) return false;
    if (g_trace && !g_ran_once) {
        g_ran_once = true;
        std::fprintf(stderr, "[iop-aot] first native unit: %s at 0x%08X (pc 0x%08X)\n", module->name, base, start);
    }
    const std::int64_t before = budget;
    {
        const cost::Timer timer(cost::kIopNative);
        module->unit(c, base, entry, budget);
    }
    ++g_runs;
    if (entry < 65536 && !g_seen[entry]) {
        g_seen[entry] = 1;
        ++g_distinct;
    }
    if (budget < before) g_instructions += static_cast<std::uint64_t>(before - budget);
    if (cost::on() && g_instructions >= g_next_load_report) {
        g_next_load_report = g_instructions + 100'000;
        const std::uint64_t now = cost::g_ns[cost::kIopNative];
        const std::uint64_t ns = now - g_last_load_ns;
        g_last_load_ns = now;
        std::fprintf(stderr, "[load-aot] %llu instructions native in %llu unit runs, %u distinct entries, %llu fallbacks, %.2f ms since the last report\n",
                     static_cast<unsigned long long>(g_instructions), static_cast<unsigned long long>(g_runs), g_distinct,
                     static_cast<unsigned long long>(g_gaps), static_cast<double>(ns) / 1e6);
    }
    // A unit that ran and came back to the same pc (a branch to itself) still made progress: the
    // budget went down.  A unit that found no room returns with both unchanged.
    return c.pc != start || budget != before;
}

void force_interpreter(std::uint32_t pc) { g_force = pc; }

void suspend() {
    g_suspended = true;
    g_active = false;
}

void resume() {
    g_suspended = false;
    bounds();
}

void code_written(std::uint32_t address, std::uint32_t size) {
    if (!g_active) return;
    std::vector<Instance> &list = instances();
    bool changed = false;
    for (std::size_t i = 0; i < list.size();) {
        const Instance &inst = list[i];
        const std::uint32_t lo = inst.base + inst.module->code_start;
        const std::uint32_t hi = inst.base + inst.module->code_end;
        if (address < hi && address + size > lo) {
            std::fprintf(stderr, "[iop-aot] a store reached translated code of %s at 0x%08X; running that module from the interpreter\n",
                         inst.module->name, address);
            list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
            changed = true;
        } else {
            ++i;
        }
    }
    if (changed) bounds();
}

}  // namespace ps2::iop::native
