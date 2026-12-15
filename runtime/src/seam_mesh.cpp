// Native render seam, Phase 1 (mesh import) for ps2-native-recomp.
// See seam_mesh.hpp for the design reference (BT3-Recomp, GPL-3.0) and the list format.

#include "seam_mesh.hpp"

#include "vif.hpp"

#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace ps2::seam::mesh {
namespace {

constexpr std::uint32_t kRamMask = ps2::kRamSize - 1;

struct Sim {
    std::uint32_t cycle = 0, mode = 0, mask = 0;
    std::uint32_t row[4] = {}, col[4] = {};
    std::uint32_t base = 0, ofst = 0, tops = 0, itops = 0, itop = 0, top = 0;
    std::uint32_t code = 0, pending_words = 0;
    bool dbf = false;
};

struct Decoded {
    std::array<std::uint8_t, kVuBytes> mem{};
    std::array<std::uint8_t, kVuQwords> written{};
    std::uint32_t commands = 0, unpacks = 0, other = 0, mscal_entry = 0;
    std::uint32_t written_qwords = 0, qmin = kVuQwords, qmax = 0;
    bool has_mscal = false;
    bool ok = false;
    const char *why = "";
    std::uint32_t fail_cmd = 0, fail_pos = 0, fail_words = 0;
};

struct CacheEntry {
    std::uint64_t hash = 0;
    std::uint32_t qwc = 0;
    std::vector<std::uint8_t> payload;
};

// One imported geometry span (GIF geometry tag + its vertex qwords) keyed by its content.
// Threads run ahead (the VIF1 ring is 32 MiB), so a CALL cannot be paired with the VU1 run by
// order; it is paired by content and then verified byte for byte against live VU1 memory.
struct MeshSpan {
    std::uint32_t list = 0;
    std::uint64_t list_hash = 0;
    std::uint32_t vertices = 0;
    std::vector<std::uint8_t> span;  // tag + 3 qwords per vertex, in list order
};

struct State {
    std::mutex mtx;
    std::unordered_map<std::uint32_t, CacheEntry> cache;
    std::unordered_map<std::uint64_t, MeshSpan> meshes;
    std::uint64_t calls = 0, hits = 0, misses = 0, rehash = 0, bad = 0, imported_meshes = 0, used = 0, mismatch = 0;
    std::uint64_t logged_calls = 0, logged_bad = 0, logged_use = 0, logged_mismatch = 0;
};

State &state() {
    static State *s = new State;
    return *s;
}

std::uint64_t skipped_direct = 0;

std::uint64_t fnv(const std::uint8_t *p, std::size_t n) {
    std::uint64_t h = 1469598103934665603ull;
    for (std::size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

bool geometry_tag(const std::uint32_t *w) {
    return (w[0] & 0xFFFF0000u) == 0x34C00000u && (w[1] & 0xFFFF0000u) == 0x303E0000u &&
           ((w[1] >> 28) & 0xFu) == 3u;
}

std::uint32_t element_bits(std::uint32_t vl) {
    // Same table as vif.cpp: 32, 16, 8, and vl=3 reads 16 bits (V4-5 is special-cased).
    return vl == 0 ? 32u : vl == 2 ? 8u : 16u;
}

std::uint32_t write_length(const Sim &s) {
    const std::uint32_t wl = (s.cycle >> 8) & 0xFFu;
    return wl ? wl : 256u;
}

std::uint32_t cycle_length(const Sim &s, std::uint32_t wl) {
    const std::uint32_t cl = s.cycle & 0xFFu;
    return cl == 0 && (s.cycle & 0xFF00u) == 0 ? wl : cl;
}

std::uint32_t unpack_words(std::uint32_t cmd, const Sim &s, std::uint32_t num) {
    const std::uint32_t vn = (cmd >> 26) & 3u, vl = (cmd >> 24) & 3u;
    const std::uint32_t wl = write_length(s), cl = cycle_length(s, wl);
    std::uint32_t data = num;
    if (wl > cl) data = (num / wl) * cl + std::min(num % wl, cl);
    const std::uint32_t bits = (vn == 3 && vl == 3) ? 16u : (vn + 1) * element_bits(vl);
    return (data * bits + 31u) / 32u;
}

std::uint32_t data_words(std::uint32_t cmd, const Sim &s) {
    const std::uint32_t op = (cmd >> 24) & 0x7Fu, num = (cmd >> 16) & 0xFFu, imm = cmd & 0xFFFFu;
    switch (op) {
    case 0x20: return 1;
    case 0x30: case 0x31: return 4;
    case 0x4A: return (num ? num : 256u) * 2u;
    case 0x50: case 0x51: return (imm ? imm : 0x10000u) * 4u;
    default:
        if ((op & 0x60u) == 0x60u) return unpack_words(cmd, s, num ? num : 256u);
        return 0;
    }
}

Sim initial_state() {
    const vif::SeamState v = vif::seam_state(1);
    Sim s;
    s.cycle = v.cycle;
    s.mode = v.mode;
    s.mask = v.mask;
    std::memcpy(s.row, v.row, sizeof s.row);
    std::memcpy(s.col, v.col, sizeof s.col);
    s.base = v.base;
    s.ofst = v.ofst;
    s.tops = v.tops;
    s.itops = v.itops;
    s.itop = v.itop;
    s.top = v.top;
    s.code = v.code;
    s.pending_words = v.pending_words;
    s.dbf = v.dbf;
    return s;
}

// One UNPACK, matching runtime/src/vif.cpp's unpack() for the formats the lists use: V2-16, V3-16,
// V4-5, V4-8/V3-8/V2-8, V2/V3/V4-32, STCYCL fill, STMOD 0..3, STROW/STCOL, STMASK, TOPS-relative
// addresses and the 1024-qword wrap.
bool unpack(Decoded &d, Sim &s, std::uint32_t cmd, const std::uint32_t *data, std::uint32_t words) {
    const std::uint32_t vn = (cmd >> 26) & 3u, vl = (cmd >> 24) & 3u;
    const bool masked = (cmd >> 28) & 1u;
    const bool usn = (cmd >> 14) & 1u;
    std::uint32_t num = (cmd >> 16) & 0xFFu;
    if (!num) num = 256;
    std::uint32_t addr = cmd & 0x3FFu;
    if ((cmd >> 15) & 1u) addr += s.tops;
    const std::uint32_t wl = write_length(s), cl = cycle_length(s, wl);
    const std::uint32_t components = vn + 1;
    const std::uint32_t bits = element_bits(vl);
    const std::uint32_t need = unpack_words(cmd, s, num);
    if (need > words) return false;
    std::size_t bit_pos = 0;
    bool overrun = false;
    const auto read_element = [&]() -> std::uint32_t {
        const std::size_t word = bit_pos / 32u, shift = bit_pos % 32u;
        if (word >= words) { overrun = true; return 0; }
        std::uint32_t raw = data[word] >> shift;
        if (shift && bits > 32u - shift) {
            if (word + 1 >= words) { overrun = true; return 0; }
            raw |= data[word + 1] << (32u - shift);
        }
        if (bits < 32u) raw &= (1u << bits) - 1u;
        bit_pos += bits;
        if (bits == 16) return usn ? raw : static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(raw)));
        if (bits == 8) return usn ? raw : static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int8_t>(raw)));
        return raw;
    };
    std::uint32_t cycle = 0;
    for (std::uint32_t n = 0; n < num; ++n) {
        const bool fill = wl > cl && cycle >= cl;
        std::uint32_t value[4] = {0, 0, 0, 0};
        if (!fill) {
            if (vn == 3 && vl == 3) {
                const std::uint32_t c = read_element() & 0xFFFFu;
                value[0] = (c & 0x1Fu) << 3u;
                value[1] = ((c >> 5) & 0x1Fu) << 3u;
                value[2] = ((c >> 10) & 0x1Fu) << 3u;
                value[3] = ((c >> 15) & 1u) << 7u;
            } else {
                for (std::uint32_t j = 0; j < components; ++j) value[j] = read_element();
                if (components == 1) value[1] = value[2] = value[3] = value[0];
                else if (components == 2) { value[2] = value[0]; value[3] = value[1]; }
            }
        }
        if (overrun) return false;
        const std::uint32_t slot = addr & (kVuQwords - 1u);
        std::uint8_t *q = d.mem.data() + slot * 16u;
        const std::uint32_t mrow = std::min<std::uint32_t>(cycle, 3u);
        for (std::uint32_t j = 0; j < 4; ++j) {
            std::uint32_t m = masked ? (s.mask >> ((mrow * 4 + j) * 2)) & 3u : 0u;
            if (fill && m == 0) m = 1;
            std::uint32_t out;
            if (m == 3) continue;
            if (m == 1) out = s.row[j];
            else if (m == 2) out = s.col[mrow];
            else if (s.mode == 1) out = value[j] + s.row[j];
            else if (s.mode == 2) { out = value[j] + s.row[j]; s.row[j] = out; }
            else if (s.mode == 3) { out = value[j]; s.row[j] = out; }
            else out = value[j];
            std::memcpy(q + j * 4, &out, 4);
        }
        if (!d.written[slot]) { d.written[slot] = 1; ++d.written_qwords; }
        d.qmin = std::min(d.qmin, slot);
        d.qmax = std::max(d.qmax, slot);
        ++addr;
        ++cycle;
        if (cl >= wl) {
            if (cycle >= wl) { addr += cl - wl; cycle = 0; }
        } else if (cycle >= wl) {
            cycle = 0;
        }
    }
    return true;
}

Decoded decode_list(const std::uint8_t *payload, std::uint32_t qwc, Sim s) {
    Decoded d;
    const std::uint32_t *words = reinterpret_cast<const std::uint32_t *>(payload);
    const std::uint32_t total = qwc * 4u;
    std::uint32_t pos = 0;
    d.ok = true;
    while (pos < total) {
        const std::uint32_t cmd = words[pos];
        const std::uint32_t op = (cmd >> 24) & 0x7Fu, imm = cmd & 0xFFFFu;
        const std::uint32_t need = data_words(cmd, s);
        if (pos + 1u + need > total) {
            d.ok = false;
            d.why = "command/data range";
            d.fail_cmd = cmd;
            d.fail_pos = pos;
            d.fail_words = total;
            return d;
        }
        const std::uint32_t *data = words + pos + 1u;
        ++d.commands;
        switch (op) {
        case 0x00: break;  // NOP
        case 0x01: s.cycle = imm; break;
        case 0x02: s.ofst = imm & 0x3FFu; s.dbf = false; s.tops = s.base; break;
        case 0x03: s.base = imm & 0x3FFu; break;
        case 0x04: s.itops = imm; s.itop = imm & 0x3FFu; break;
        case 0x05: s.mode = imm & 3u; break;
        case 0x06: case 0x07: break;  // MSKPATH3, MARK
        case 0x10: case 0x11: case 0x13: break;  // FLUSH*
        case 0x14: case 0x15:  // MSCAL/MSCALF
        case 0x17:  // MSCNT: run_vu() latches TOP/ITOP and toggles the double buffer too
            s.top = s.tops;
            s.itop = s.itops;
            s.dbf = !s.dbf;
            s.tops = s.base + (s.dbf ? s.ofst : 0u);
            if (op != 0x17) {
                d.has_mscal = true;
                d.mscal_entry = imm * 8u;
            }
            break;
        case 0x20: s.mask = data[0]; break;
        case 0x30: std::memcpy(s.row, data, 16); break;
        case 0x31: std::memcpy(s.col, data, 16); break;
        case 0x4A: break;  // MPG: data skipped
        case 0x50: case 0x51: break;  // DIRECT/HL: data skipped
        default:
            if ((op & 0x60u) == 0x60u) {
                if (!unpack(d, s, cmd, data, need)) {
                    d.ok = false;
                    d.why = "unpack";
                    return d;
                }
                ++d.unpacks;
            } else {
                ++d.other;
            }
            break;
        }
        pos += 1u + need;
    }
    if (d.unpacks == 0) {
        d.ok = false;
        d.why = "no unpack";
    }
    return d;
}

bool ram_range(const std::uint8_t *&out, std::uint32_t addr, std::uint32_t bytes) {
    if (addr & 0x80000000u) return false;
    const std::uint32_t off = addr & kRamMask;
    if (bytes > ps2::kRamSize || off + bytes > ps2::kRamSize) return false;
    out = PS2_RAM + off;
    return true;
}

void report_locked(State &st) {
    std::fprintf(stderr,
                 "[seam-mesh] cache: %zu lists, %zu meshes; calls=%llu hits=%llu misses=%llu rehash=%llu bad=%llu imported=%llu used=%llu mismatch=%llu\n",
                 st.cache.size(), st.meshes.size(), static_cast<unsigned long long>(st.calls), static_cast<unsigned long long>(st.hits),
                 static_cast<unsigned long long>(st.misses), static_cast<unsigned long long>(st.rehash),
                 static_cast<unsigned long long>(st.bad), static_cast<unsigned long long>(st.imported_meshes),
                 static_cast<unsigned long long>(st.used), static_cast<unsigned long long>(st.mismatch));
    if (skipped_direct) std::fprintf(stderr, "[seam-mesh] %llu CALL target payloads were DIRECT data continuations (skipped)\n", static_cast<unsigned long long>(skipped_direct));
}

}  // namespace

bool enabled() {
    static const bool on = [] {
        const char *m = std::getenv("PS2_SEAMMESH");
        const char *d = std::getenv("PS2_SEAMDUMP");
        const bool mesh = m && m[0] && std::strcmp(m, "0") != 0;
        const bool dump = d && d[0];
        return mesh || dump;
    }();
    return on;
}

void note_call(std::uint32_t list) {
    if (!enabled()) return;
    State &st = state();
    std::lock_guard<std::mutex> lock(st.mtx);
    ++st.calls;

    const std::uint8_t *tag_bytes = nullptr;
    if (!ram_range(tag_bytes, list, 16)) {
        ++st.bad;
        if (st.logged_bad++ < 8) std::fprintf(stderr, "[seam-mesh] list 0x%08X: no memory\n", list);
        return;
    }
    std::uint64_t tag = 0;
    std::memcpy(&tag, tag_bytes, 8);
    const std::uint32_t qwc = static_cast<std::uint32_t>(tag) & 0xFFFFu;
    const std::uint32_t id = static_cast<std::uint32_t>(tag >> 28) & 7u;
    if (id != 6u || qwc == 0u || qwc > 0x4000u) {
        ++st.bad;
        if (st.logged_bad++ < 8) std::fprintf(stderr, "[seam-mesh] list 0x%08X: tag id %u qwc %u (not an END list)\n", list, id, qwc);
        return;
    }
    const std::uint32_t bytes = 16u + qwc * 16u;
    const std::uint8_t *payload_bytes = nullptr;
    if (!ram_range(payload_bytes, list + 16u, qwc * 16u) || !ram_range(tag_bytes, list, bytes)) {
        ++st.bad;
        if (st.logged_bad++ < 8) std::fprintf(stderr, "[seam-mesh] list 0x%08X: %u qwords out of range\n", list, qwc);
        return;
    }
    const std::uint64_t hash = (fnv(tag_bytes, 16) * 1099511628211ull) ^ fnv(payload_bytes, qwc * 16u);
    const std::uint32_t key = list & 0x01FFFFF0u;
    const std::vector<std::uint8_t> *payload = nullptr;
    auto it = st.cache.find(key);
    if (it != st.cache.end() && it->second.hash == hash && it->second.qwc == qwc) {
        ++st.hits;
        payload = &it->second.payload;
    } else {
        if (it == st.cache.end()) {
            ++st.misses;
            CacheEntry e;
            e.hash = hash;
            e.qwc = qwc;
            e.payload.assign(payload_bytes, payload_bytes + qwc * 16u);
            it = st.cache.emplace(key, std::move(e)).first;
        } else {
            ++st.rehash;
            it->second.hash = hash;
            it->second.qwc = qwc;
            it->second.payload.assign(payload_bytes, payload_bytes + qwc * 16u);
        }
        payload = &it->second.payload;
    }

    Sim start = initial_state();
    if (start.pending_words != 0) {
        // The VIF1 stream is in the middle of a DIRECT/UNPACK whose data continues into this tag:
        // the payload is not a VIF list (e.g. GIF upload data), so leave it to the runtime.
        ++skipped_direct;
        return;
    }
    Decoded d = decode_list(payload->data(), qwc, start);
    if (!d.ok) {
        ++st.bad;
        if (st.logged_bad++ < 8)
            std::fprintf(stderr, "[seam-mesh] list 0x%08X qwc %u hash %016llX: parse failed (%s) at cmd %u word %u/%u (cmd %08X)\n", list, qwc,
                         static_cast<unsigned long long>(hash), d.why, d.commands, d.fail_pos, d.fail_words, d.fail_cmd);
        return;
    }
    if (st.logged_calls++ < 8)
        std::fprintf(stderr,
                     "[seam-mesh] list 0x%08X qwc %u hash %016llX: %u cmds, %u unpacks, %u qwords [%u..%u], mscal %s%04X\n", list, qwc,
                     static_cast<unsigned long long>(hash), d.commands, d.unpacks, d.written_qwords, d.qmin, d.qmax,
                     d.has_mscal ? "" : "none", d.mscal_entry);

    // Extract every geometry span (GIF tag 34C0/303E with NREG 3 + 3 qwords per vertex) this list
    // decoded into VU1 memory, and index it by content for the capture that follows.
    for (std::uint32_t q = 0; q < kVuQwords; ++q) {
        if (!d.written[q]) continue;
        const std::uint32_t *w = reinterpret_cast<const std::uint32_t *>(d.mem.data() + q * 16u);
        if (!geometry_tag(w)) continue;
        const std::uint32_t count = w[0] & 0x7FFFu;
        if (count == 0 || count > 64) continue;
        const std::uint32_t span_q = 1u + 3u * count;
        if (span_q > kVuQwords) continue;
        std::vector<std::uint8_t> span(span_q * 16u);
        bool complete = true;
        for (std::uint32_t n = 0; n < span_q; ++n) {
            const std::uint32_t slot = (q + n) & (kVuQwords - 1u);
            if (!d.written[slot]) { complete = false; break; }
            std::memcpy(span.data() + n * 16u, d.mem.data() + slot * 16u, 16);
        }
        if (!complete) continue;
        const std::uint64_t ch = fnv(span.data(), span.size());
        auto existing = st.meshes.find(ch);
        if (existing != st.meshes.end() && existing->second.span == span) continue;
        MeshSpan ms;
        ms.list = list;
        ms.list_hash = hash;
        ms.vertices = count;
        ms.span = std::move(span);
        st.meshes[ch] = std::move(ms);
        ++st.imported_meshes;
        if (st.logged_calls <= 8)
            std::fprintf(stderr, "[seam-mesh] imported mesh content %016llX from list 0x%08X: %u vertices, %u qwords\n",
                         static_cast<unsigned long long>(ch), list, count, span_q);
    }
}

bool find_for_tops(std::uint32_t tops, Found &out, const std::uint8_t *live_vu1_mem) {
    if (!enabled() || !live_vu1_mem) return false;
    int tag_at = -1;
    for (int i = 0; i < 17; ++i) {
        const std::uint32_t q = (tops + static_cast<std::uint32_t>(i)) & (kVuQwords - 1u);
        const std::uint32_t *w = reinterpret_cast<const std::uint32_t *>(live_vu1_mem + q * 16u);
        if (geometry_tag(w)) { tag_at = i; break; }
    }
    if (tag_at < 0) return false;
    const std::uint32_t tq = (tops + static_cast<std::uint32_t>(tag_at)) & (kVuQwords - 1u);
    const std::uint32_t *tw = reinterpret_cast<const std::uint32_t *>(live_vu1_mem + tq * 16u);
    const std::uint32_t count = tw[0] & 0x7FFFu;
    if (count == 0 || count > 64) return false;
    const std::uint32_t span_q = 1u + 3u * count;
    if (static_cast<std::uint32_t>(tag_at) + span_q > kVuQwords) return false;
    std::vector<std::uint8_t> live_span(span_q * 16u);
    for (std::uint32_t n = 0; n < span_q; ++n) {
        const std::uint32_t slot = (tops + static_cast<std::uint32_t>(tag_at) + n) & (kVuQwords - 1u);
        std::memcpy(live_span.data() + n * 16u, live_vu1_mem + slot * 16u, 16);
    }
    const std::uint64_t ch = fnv(live_span.data(), live_span.size());
    State &st = state();
    std::lock_guard<std::mutex> lock(st.mtx);
    auto it = st.meshes.find(ch);
    if (it == st.meshes.end() || it->second.span.size() != live_span.size() || std::memcmp(it->second.span.data(), live_span.data(), live_span.size()) != 0) {
        ++st.mismatch;
        if (st.logged_mismatch++ < 8)
            std::fprintf(stderr, "[seam-mesh] tops %u: live mesh content %016llX (%u vertices) has no imported list match (%zu meshes imported)\n",
                         tops, static_cast<unsigned long long>(ch), count, st.meshes.size());
        return false;
    }
    const MeshSpan &ms = it->second;
    out.valid = true;
    out.list = ms.list;
    out.hash = ms.list_hash;
    out.tag_at = static_cast<std::uint32_t>(tag_at);
    out.vertices = count;
    out.compared_qwords = span_q;
    out.image.fill(0);
    for (std::uint32_t n = 0; n < span_q; ++n) {
        const std::uint32_t slot = (tops + static_cast<std::uint32_t>(tag_at) + n) & (kVuQwords - 1u);
        std::memcpy(out.image.data() + slot * 16u, ms.span.data() + n * 16u, 16);
    }
    ++st.used;
    if (st.logged_use++ < 8)
        std::fprintf(stderr,
                     "[seam-mesh] verified list 0x%08X list-hash %016llX content %016llX: tag_at %u, %u vertices, %u qwords equal to VU1 memory at tops %u (0 diff)\n",
                     ms.list, static_cast<unsigned long long>(ms.list_hash), static_cast<unsigned long long>(ch),
                     static_cast<std::uint32_t>(tag_at), count, span_q, tops);
    return true;
}

void report() {
    if (!enabled()) return;
    State &st = state();
    std::lock_guard<std::mutex> lock(st.mtx);
    report_locked(st);
}

}
