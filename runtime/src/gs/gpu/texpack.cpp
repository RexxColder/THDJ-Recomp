// PCSX2-format texture packs: the index, the identity and the decoders. See texpack.hpp.

#define XXH_INLINE_ALL
#include "third_party/xxhash.h"

#include "texpack.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace ps2::gs::gpu::texpack {
namespace {

namespace fs = std::filesystem;

struct Entry {
    std::uint64_t tex0 = 0, clut = 0;
    std::string path;
};
std::unordered_map<std::uint64_t, std::vector<Entry>> g_index;  // pair key -> entries (the vector is a collision guard)
std::once_flag g_once;
bool g_on = false;
std::string g_root;
std::size_t g_skipped = 0;
bool g_log = false;

bool log_on() {
    static const bool on = [] {
        const std::string v = ps2::os::env("PS2_TEXPACK_LOG");
        return !v.empty() && v != "0";
    }();
    return on;
}

inline std::uint64_t pair_key(std::uint64_t tex0, std::uint64_t clut) {
    return tex0 ^ (clut + 0x9E3779B97F4A7C15ull + (tex0 << 6) + (tex0 >> 2));
}

std::string lower(std::string s) {
    for (char &c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

// PCSX2's filename forms (GSTextureReplacements::ParseReplacementName), without the optional
// region ("-rWxH") and mip ("-mipN") forms: a region name is a different patch than the full
// texture and is skipped here rather than guessed. The third field is advisory.
bool parse_name(const std::string &stem, std::uint64_t &tex0, std::uint64_t &clut, std::uint32_t &bits, bool &paletted) {
    const std::string s = lower(stem);
    int n = 0;
    unsigned long long a = 0, b = 0;
    unsigned c = 0;
    if (std::sscanf(s.c_str(), "%llx-%llx-%8x%n", &a, &b, &c, &n) == 3 && static_cast<std::size_t>(n) == s.size()) {
        tex0 = a, clut = b, bits = c, paletted = true;
        return true;
    }
    n = 0;
    if (std::sscanf(s.c_str(), "%llx-%8x%n", &a, &c, &n) == 2 && static_cast<std::size_t>(n) == s.size()) {
        tex0 = a, clut = 0, bits = c, paletted = false;
        return true;
    }
    return false;
}

void index_add(const fs::path &path, std::size_t &count) {
    const std::string stem = ps2::os::utf8(path.stem());
    if (stem.find("-mip") != std::string::npos) return;  // mip levels are not used yet
    std::uint64_t tex0 = 0, clut = 0;
    std::uint32_t bits = 0;
    bool paletted = false;
    if (!parse_name(stem, tex0, clut, bits, paletted)) {
        ++g_skipped;
        return;
    }
    Entry e;
    e.tex0 = tex0;
    e.clut = paletted ? clut : 0;
    e.path = ps2::os::utf8(path);
    g_index[pair_key(e.tex0, e.clut)].push_back(std::move(e));
    ++count;
}

void disk_load();  // the file cache (defined with the decoders, below)

void build() {
    g_on = false;
    g_root.clear();
    if (ps2::os::env("PS2_TEXPACK_OFF") == "1") return;
    std::string opt = ps2::os::env("PS2_TEXPACK");
    if (opt.empty() || opt == "0") return;
    std::error_code ec;
    std::vector<fs::path> candidates;
    if (opt == "1") {
        if (!ps2::g_options.game_dir.empty()) {
            const fs::path g = ps2::os::path(ps2::g_options.game_dir);
            candidates.push_back(g / "Textures");
            candidates.push_back(g / "textures");
            candidates.push_back(g / "data" / "Textures");
        }
        candidates.push_back(fs::current_path(ec) / "Textures");
    } else {
        candidates.push_back(ps2::os::path(opt));
    }
    fs::path chosen;
    for (const fs::path &c : candidates) {
        if (fs::is_directory(c, ec)) {
            chosen = c;
            break;
        }
    }
    if (chosen.empty()) {
        std::fprintf(stderr, "[texpack] not a directory: %s\n", opt.c_str());
        return;
    }
    g_root = ps2::os::utf8(chosen);
    g_log = log_on();
    disk_load();
    std::size_t count = 0;
    std::error_code walk_ec;
    for (fs::recursive_directory_iterator it(chosen, fs::directory_options::skip_permission_denied, walk_ec), end;
         it != end && !walk_ec; it.increment(walk_ec)) {
        std::error_code file_ec;
        if (!it->is_regular_file(file_ec)) continue;
        const std::string ext = lower(ps2::os::utf8(it->path().extension()));
        if (ext != ".png" && ext != ".dds") continue;
        index_add(it->path(), count);
    }
    g_on = count > 0;
    if (g_on) {
        std::fprintf(stderr, "[texpack] indexed %zu replacements from %s (%zu unparsed)\n", count, g_root.c_str(), g_skipped);
    } else {
        std::fprintf(stderr, "[texpack] no replacements in %s (expecting PCSX2 names: <TEX0Hash>-<CLUTHash>-<bits>.png or .dds)\n",
                     g_root.c_str());
    }
}

// ---- hashing, the way GSTextureCache::HashTextureLevel does it for paletted formats (1.7 and
// later; the bits-not-covering-all-words clause of current PCSX2 does not apply to PSMT8/PSMT4,
// whose fmsk is 0xFFFFFFFF, so they take the block path whenever the texture is at least one block
// and the expanded-row path otherwise).

inline std::uint32_t block_start(const std::uint32_t *fmt, const std::uint32_t *swz, std::uint32_t x, std::uint32_t y) {
    const std::uint32_t pws = fmt[3] & 15u, phs = (fmt[3] >> 4) & 15u, nbit = (fmt[3] >> 10) & 1u;
    const std::uint32_t n = swz[fmt[2] + ((y & ((1u << phs) - 1u)) << pws) + (x & ((1u << pws) - 1u))];
    return (fmt[0] + ((x >> pws) + (y >> phs) * fmt[1]) * 8192u + (n >> nbit)) & 0x3FFFFFu;
}

inline std::uint32_t read_index(const std::uint32_t *fmt, const std::uint32_t *swz, const std::uint8_t *vram,
                                std::uint32_t x, std::uint32_t y) {
    const std::uint32_t pws = fmt[3] & 15u, phs = (fmt[3] >> 4) & 15u, amask = (fmt[3] >> 8) & 3u, nbit = (fmt[3] >> 10) & 1u;
    const std::uint32_t fixed = (fmt[3] >> 11) & 31u;
    const std::uint32_t n = swz[fmt[2] + ((y & ((1u << phs) - 1u)) << pws) + (x & ((1u << pws) - 1u))];
    const std::uint32_t a = (fmt[0] + ((x >> pws) + (y >> phs) * fmt[1]) * 8192u + (n >> nbit)) & 0x3FFFFFu;
    const std::uint32_t shift = fixed + (a & amask) * 8u + (n & nbit) * 4u;
    std::uint32_t word = 0;
    std::memcpy(&word, vram + (a & ~3u), 4);
    return (word >> shift) & fmt[4];
}

std::uint64_t tex0_hash(const std::uint32_t *fmt, const std::uint32_t *swz, const std::uint8_t *vram,
                        std::uint32_t psm, std::uint32_t tw, std::uint32_t th) {
    const std::uint32_t w = 1u << tw, h = 1u << th;
    const std::uint32_t bw = psm == 0x13u ? 16u : 32u;   // a 256-byte block: 16x16 at 8 bits, 32x16 at 4
    const std::uint32_t bh = 16u;
    XXH3_state_t st;
    XXH3_64bits_reset(&st);
    if (w < bw || h < bh) {
        // Expanded rows, width `tw` bytes, as psm.rtxP writes them (one byte an index).
        std::array<std::uint8_t, 1024> row{};
        for (std::uint32_t y = 0; y < h; ++y) {
            for (std::uint32_t x = 0; x < w; ++x) row[x] = static_cast<std::uint8_t>(read_index(fmt, swz, vram, x, y) & 0xFFu);
            XXH3_64bits_update(&st, row.data(), w);
        }
    } else {
        for (std::uint32_t by = 0; by < (h + bh - 1u) / bh; ++by)
            for (std::uint32_t bx = 0; bx < (w + bw - 1u) / bw; ++bx) {
                const std::uint32_t a = block_start(fmt, swz, bx * bw, by * bh);
                XXH3_64bits_update(&st, vram + a, 256);
            }
    }
    return XXH3_64bits_digest(&st);
}

inline std::uint32_t expand16(std::uint32_t c, std::uint8_t ta0, bool aem, std::uint8_t ta1) {
    const std::uint32_t r = (c & 0x1Fu) << 3u, g = ((c >> 5u) & 0x1Fu) << 3u, b = ((c >> 10u) & 0x1Fu) << 3u;
    std::uint32_t a = ta0;
    if (c & 0x8000u) a = ta1;
    else if (aem && (c & 0x7FFFu) == 0u) a = 0u;
    return r | (g << 8u) | (b << 16u) | (a << 24u);
}

// The 16 or 256 entries the setup's texture reads, as PCSX2 hashes them (m_buff32 after Read32:
// CT32/CT24 raw, CT16 expanded with the draw's TEXA).
void palette(const std::uint32_t *setup, const std::uint32_t *clut, std::uint32_t *out, std::uint32_t &count) {
    const std::uint32_t tpsm = setup[14], cpsm = setup[16], csa = setup[17] & 15u;
    const bool eight = tpsm == 0x13u;
    count = eight ? 256u : 16u;
    // The slot is the painter's; for 8-bit indices its entry 0 is the texture's index 0 (the loader
    // copies the whole 256-entry block there), for 4-bit indices they start at CSA * 16.
    const std::uint32_t start = eight ? 0u : csa * 16u;
    const std::uint8_t ta0 = static_cast<std::uint8_t>(setup[20] & 0xFFu), ta1 = static_cast<std::uint8_t>((setup[20] >> 8) & 0xFFu);
    const bool aem = (setup[0] & 32768u) != 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint32_t e = clut[(start + i) & 511u];
        if (cpsm == 0x00u || cpsm == 0x01u) out[i] = e;
        else out[i] = expand16(e, ta0, aem, ta1);
    }
}

// ---- DDS: base level of BC1/BC2/BC3 or uncompressed 32-bit BGRA/RGBA. Enough for the packs that
// ship DDS (BT3's pack is DXT5, PCSX2 accepts DDS too). Returns RGBA8 words with PS2 alpha.
void decode_bc1_block(const std::uint8_t *b, std::uint32_t *dst, std::uint32_t stride, bool bc1_alpha) {
    const std::uint16_t c0 = static_cast<std::uint16_t>(b[0] | (b[1] << 8));
    const std::uint16_t c1 = static_cast<std::uint16_t>(b[2] | (b[3] << 8));
    const std::uint32_t idx = static_cast<std::uint32_t>(b[4]) | (static_cast<std::uint32_t>(b[5]) << 8) |
                              (static_cast<std::uint32_t>(b[6]) << 16) | (static_cast<std::uint32_t>(b[7]) << 24);
    const auto expand = [](std::uint16_t c) {
        const std::uint32_t r = (c >> 11) & 31u, g = (c >> 5) & 63u, bb = c & 31u;
        const std::uint32_t r8 = (r << 3) | (r >> 2), g8 = (g << 2) | (g >> 4), b8 = (bb << 3) | (bb >> 2);
        return r8 | (g8 << 8) | (b8 << 16);
    };
    const auto mix3 = [](std::uint32_t a, std::uint32_t b, int wa, int wb) {
        const int den = wa + wb;
        return ((((a & 0xFF) * wa + (b & 0xFF) * wb) / den) & 0xFF) |
               (((((a >> 8) & 0xFF) * wa + ((b >> 8) & 0xFF) * wb) / den) & 0xFF) << 8 |
               (((((a >> 16) & 0xFF) * wa + ((b >> 16) & 0xFF) * wb) / den) & 0xFF) << 16;
    };
    std::uint32_t col[4];
    bool transparent = false;
    col[0] = expand(c0);
    col[1] = expand(c1);
    if (bc1_alpha && c0 <= c1) {
        col[2] = mix3(col[0], col[1], 1, 1);
        col[3] = 0;
        transparent = true;
    } else {
        col[2] = mix3(col[0], col[1], 2, 1);
        col[3] = mix3(col[0], col[1], 1, 2);
    }
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            const int k = (idx >> (2 * (y * 4 + x))) & 3;
            const std::uint32_t v = col[k];
            const std::uint32_t a = (transparent && k == 3) ? 0u : 255u;
            dst[y * stride + x] = v | (a << 24);
        }
}

void decode_bc3_alpha(const std::uint8_t *b, std::uint32_t *dst, std::uint32_t stride) {
    const std::uint32_t a0 = b[0], a1 = b[1];
    std::uint64_t bits = 0;
    for (int i = 0; i < 6; ++i) bits |= static_cast<std::uint64_t>(b[2 + i]) << (8 * i);
    std::uint32_t pal[8] = {a0, a1, 0, 0, 0, 0, 0, 0};
    if (a0 > a1) {
        for (int i = 1; i <= 6; ++i) pal[i] = ((7 - i) * a0 + i * a1 + 3) / 7;
    } else {
        for (int i = 1; i <= 4; ++i) pal[i] = ((5 - i) * a0 + i * a1 + 2) / 5;
        pal[6] = 0;
        pal[7] = 255;
    }
    for (int i = 0; i < 16; ++i) {
        const std::uint32_t k = static_cast<std::uint32_t>((bits >> (3 * i)) & 7);
        dst[(i / 4) * stride + (i % 4)] = (dst[(i / 4) * stride + (i % 4)] & 0xFFFFFFu) | (pal[k] << 24);
    }
}

bool read_file(const std::string &path, std::vector<std::uint8_t> &data) {
    std::ifstream f(ps2::os::path(path), std::ios::binary | std::ios::ate);
    if (!f) return false;
    const auto size = f.tellg();
    if (size <= 0 || size > (128 << 20)) return false;
    data.resize(static_cast<std::size_t>(size));
    f.seekg(0);
    return static_cast<bool>(f.read(reinterpret_cast<char *>(data.data()), size));
}

bool decode_dds(const std::vector<std::uint8_t> &d, std::vector<std::uint32_t> &words, std::uint32_t &w, std::uint32_t &h) {
    if (d.size() < 128 || std::memcmp(d.data(), "DDS ", 4) != 0) return false;
    auto u32 = [&](std::size_t at) {
        std::uint32_t v = 0;
        std::memcpy(&v, d.data() + at, 4);
        return v;
    };
    if (u32(4) != 124) return false;
    h = u32(12);
    w = u32(16);
    if (!w || !h || w > 8192 || h > 8192) return false;
    const std::uint32_t fourcc = u32(84);
    const std::uint32_t rgbbits = u32(88);
    const std::uint32_t amask = u32(104);
    const std::uint8_t *src = d.data() + 128;
    const std::size_t avail = d.size() - 128;
    words.assign(static_cast<std::size_t>(w) * h, 0);
    const auto to_word = [](std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a) {
        const std::uint32_t ps2a = (static_cast<std::uint32_t>(a) * 128u + 127u) / 255u;
        return static_cast<std::uint32_t>(r) | (static_cast<std::uint32_t>(g) << 8) | (static_cast<std::uint32_t>(b) << 16) | (ps2a << 24);
    };
    if (fourcc == 0x31545844u || fourcc == 0x33545844u || fourcc == 0x35545844u) {  // DXT1, DXT3, DXT5
        const bool bc1 = fourcc == 0x31545844u, bc2 = fourcc == 0x33545844u;
        const std::size_t block = bc1 ? 8 : 16;
        const std::uint32_t bw4 = (w + 3) / 4, bh4 = (h + 3) / 4;
        if (avail < static_cast<std::size_t>(bw4) * bh4 * block) return false;
        std::array<std::uint32_t, 16> px{};
        for (std::uint32_t by = 0; by < bh4; ++by)
            for (std::uint32_t bx = 0; bx < bw4; ++bx) {
                const std::uint8_t *b = src + (static_cast<std::size_t>(by) * bw4 + bx) * block;
                std::fill(px.begin(), px.end(), 0u);
                if (bc1) {
                    decode_bc1_block(b, px.data(), 4, true);
                } else {
                    decode_bc1_block(b + (bc2 ? 8 : 8), px.data(), 4, false);
                    if (bc2) {
                        for (int i = 0; i < 16; ++i) {
                            const std::uint32_t a4 = (b[i / 2] >> ((i & 1) * 4)) & 0xFu;
                            px[i] = (px[i] & 0xFFFFFFu) | ((a4 * 17u) << 24);
                        }
                    } else {
                        decode_bc3_alpha(b, px.data(), 4);
                    }
                }
                for (std::uint32_t y = 0; y < 4 && by * 4 + y < h; ++y)
                    for (std::uint32_t x = 0; x < 4 && bx * 4 + x < w; ++x) {
                        const std::uint32_t c = px[y * 4 + x];
                        words[static_cast<std::size_t>(by * 4 + y) * w + bx * 4 + x] =
                            to_word(static_cast<std::uint8_t>(c), static_cast<std::uint8_t>(c >> 8),
                                    static_cast<std::uint8_t>(c >> 16), static_cast<std::uint8_t>(c >> 24));
                    }
            }
        return true;
    }
    if (fourcc == 0 && rgbbits == 32 && avail >= static_cast<std::size_t>(w) * h * 4) {
        // A8R8G8B8 (BGRA in memory) or X8R8G8B8; both have the alpha byte in the top 8 bits.
        const bool has_alpha = amask != 0;
        for (std::size_t i = 0; i < static_cast<std::size_t>(w) * h; ++i) {
            const std::uint8_t *p = src + i * 4;
            words[i] = to_word(p[2], p[1], p[0], has_alpha ? p[3] : 255u);
        }
        return true;
    }
    return false;
}

struct Cached {
    std::vector<std::uint32_t> words;
    std::uint32_t w = 0, h = 0;
    std::uint64_t mtime = 0, size = 0, used = 0;
};
std::unordered_map<std::string, Cached> g_cache;
std::uint64_t g_use = 0, g_cache_bytes = 0;

// ---- the file cache (PS2_TEXPACK_DISKCACHE=<file>|1): decoded images survive a run. A record is
// keyed by XXH3(path) ^ size ^ mtime and the size/mtime are checked again on load, so a changed or
// truncated file simply misses. A bad magic or a short record drops the whole cache (it is rebuilt
// from the pack on the next decodes). Nothing here can make a frame wrong: only a decode is skipped.
struct DiskRec {
    std::uint64_t size = 0, mtime = 0;
    std::uint32_t w = 0, h = 0;
    std::vector<std::uint32_t> words;
};
std::unordered_map<std::uint64_t, DiskRec> g_disk;
std::string g_disk_path;
bool g_disk_on = false;
std::uint64_t g_disk_hits = 0;

std::uint64_t disk_key(const std::string &path, std::uint64_t size, std::uint64_t mtime) {
    std::uint64_t h = XXH3_64bits(path.data(), path.size());
    h ^= size + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    h ^= mtime + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    return h;
}

void disk_load() {
    const std::string opt = ps2::os::env("PS2_TEXPACK_DISKCACHE");
    if (opt.empty() || opt == "0") return;
    std::error_code ec;
    fs::path p;
    if (opt == "1") {
        if (ps2::g_options.game_dir.empty()) return;
        p = ps2::os::path(ps2::g_options.game_dir) / "cache" / "texpack.bin";
    } else {
        p = ps2::os::path(opt);
    }
    fs::create_directories(p.parent_path(), ec);
    if (p.parent_path().empty()) p = fs::absolute(p, ec);
    g_disk_path = ps2::os::utf8(p);
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    if (f) {
        const auto sz = static_cast<std::size_t>(f.tellg());
        f.seekg(0);
        char magic[8] = {};
        std::uint32_t version = 0;
        if (sz >= 12 && f.read(magic, 8) && std::memcmp(magic, "PS2TXPK", 8) == 0 && f.read(reinterpret_cast<char *>(&version), 4) &&
            version == 1) {
            while (f) {
                std::uint64_t key = 0, size = 0, mtime = 0;
                std::uint32_t w = 0, h = 0, words = 0;
                if (!f.read(reinterpret_cast<char *>(&key), 8)) break;
                if (!f.read(reinterpret_cast<char *>(&size), 8)) break;
                if (!f.read(reinterpret_cast<char *>(&mtime), 8)) break;
                if (!f.read(reinterpret_cast<char *>(&w), 4)) break;
                if (!f.read(reinterpret_cast<char *>(&h), 4)) break;
                if (!f.read(reinterpret_cast<char *>(&words), 4)) break;
                if (!w || !h || !words || static_cast<std::uint64_t>(words) > (1ull << 26)) break;
                DiskRec r;
                r.size = size;
                r.mtime = mtime;
                r.w = w;
                r.h = h;
                r.words.resize(words);
                if (!f.read(reinterpret_cast<char *>(r.words.data()), static_cast<std::streamsize>(words) * 4)) break;
                g_disk[key] = std::move(r);
            }
        }
    }
    const std::size_t cap = [] {
        const std::string v = ps2::os::env("PS2_TEXPACK_DISKCACHE_MB");
        return static_cast<std::size_t>(v.empty() ? 1024 : std::max(16L, std::atol(v.c_str()))) << 20;
    }();
    std::error_code size_ec;
    const auto size = fs::file_size(p, size_ec);
    if (!size_ec && size > cap) {  // a cache bigger than the budget starts over (the old one is kept aside once)
        const fs::path old = p.parent_path() / (p.filename().string() + ".old");
        fs::rename(p, old, size_ec);
        g_disk.clear();
    }
    g_disk_on = true;
    if (!g_disk.empty())
        std::fprintf(stderr, "[texpack] file cache: %zu decoded images from %s\n", g_disk.size(), g_disk_path.c_str());
}

bool disk_get(const std::string &path, std::uint64_t size, std::uint64_t mtime, std::vector<std::uint32_t> &words, std::uint32_t &w,
              std::uint32_t &h) {
    if (!g_disk_on) return false;
    const auto it = g_disk.find(disk_key(path, size, mtime));
    if (it == g_disk.end() || it->second.size != size || it->second.mtime != mtime) return false;
    words = it->second.words;
    w = it->second.w;
    h = it->second.h;
    ++g_disk_hits;
    return true;
}

void disk_put(const std::string &path, std::uint64_t size, std::uint64_t mtime, const std::vector<std::uint32_t> &words, std::uint32_t w,
              std::uint32_t h) {
    if (!g_disk_on) return;
    const std::uint64_t key = disk_key(path, size, mtime);
    if (g_disk.count(key)) return;
    std::error_code ec;
    const fs::path dp = ps2::os::path(g_disk_path);
    const auto disk_size = fs::file_size(dp, ec);
    const bool fresh = ec || disk_size == 0;
    std::FILE *f = ps2::os::open(g_disk_path, fresh ? "wb" : "ab");
    if (!f) {
        g_disk_on = false;
        return;
    }
    if (fresh) {
        static const char kMagic[8] = {'P', 'S', '2', 'T', 'X', 'P', 'K', '\0'};
        std::fwrite(kMagic, 1, 8, f);
        const std::uint32_t version = 1;
        std::fwrite(&version, 4, 1, f);
    }
    const std::uint32_t n = static_cast<std::uint32_t>(words.size());
    std::fwrite(&key, 8, 1, f);
    std::fwrite(&size, 8, 1, f);
    std::fwrite(&mtime, 8, 1, f);
    std::fwrite(&w, 4, 1, f);
    std::fwrite(&h, 4, 1, f);
    std::fwrite(&n, 4, 1, f);
    std::fwrite(words.data(), 4, n, f);
    std::fclose(f);
    DiskRec r;
    r.size = size;
    r.mtime = mtime;
    r.w = w;
    r.h = h;
    r.words = words;
    g_disk[key] = std::move(r);
}

std::size_t cache_cap() {
    static const std::size_t cap = [] {
        const std::string v = ps2::os::env("PS2_TEXPACK_CACHE_MB");
        return static_cast<std::size_t>(v.empty() ? 128 : std::max(0L, std::atol(v.c_str()))) << 20;
    }();
    return cap;
}

bool file_stamp(const std::string &path, std::uint64_t &mtime, std::uint64_t &size) {
    std::error_code ec;
    const fs::path p = ps2::os::path(path);
    const auto t = fs::last_write_time(p, ec);
    if (ec) return false;
    size = fs::file_size(p, ec);
    if (ec) return false;
    mtime = static_cast<std::uint64_t>(t.time_since_epoch().count());
    return true;
}

}  // namespace

std::string name(const Ident &id) {
    char buf[64];
    if (id.paletted)
        std::snprintf(buf, sizeof buf, "%llx-%llx-%08x", static_cast<unsigned long long>(id.tex0),
                      static_cast<unsigned long long>(id.clut), id.bits);
    else
        std::snprintf(buf, sizeof buf, "%llx-%08x", static_cast<unsigned long long>(id.tex0), id.bits);
    return std::string(buf);
}

void init() { std::call_once(g_once, build); }

bool on() {
    init();
    return g_on;
}

std::size_t count() {
    init();
    return g_index.size();
}

const std::string &root() {
    init();
    return g_root;
}

bool identify(const std::uint32_t *setup, const std::uint32_t *fmt, const std::uint32_t *swizzle,
              const std::uint8_t *vram, const std::uint32_t *clut, Ident &out) {
    out = Ident{};
    if (!setup || !fmt || !swizzle || !vram) return false;
    const std::uint32_t psm = setup[14];
    if (psm != 0x13u && psm != 0x14u) return false;  // PSMT8, PSMT4: what identify() hashes
    if (!(setup[0] & 2u) || !clut) return false;
    const std::uint32_t tw = setup[15] & 0xFFu, th = setup[15] >> 8;
    if (tw > 10 || th > 10) return false;
    out.tex0 = tex0_hash(fmt, swizzle, vram, psm, tw, th);
    std::uint32_t entries[256];
    std::uint32_t n = 0;
    palette(setup, clut, entries, n);
    out.clut = XXH3_64bits(entries, sizeof(std::uint32_t) * n);
    // PCSX2's bits: TEXA is zeroed for paletted formats, so only PSM, TW and TH are set.
    out.bits = (psm & 0x3Fu) | ((tw & 0xFu) << 6) | ((th & 0xFu) << 10);
    out.paletted = true;
    out.valid = true;
    return true;
}

const std::string *find(const Ident &id) {
    init();
    if (!g_on || !id.valid) return nullptr;
    const auto it = g_index.find(pair_key(id.tex0, id.paletted ? id.clut : 0));
    if (it == g_index.end()) return nullptr;
    const std::uint64_t clut = id.paletted ? id.clut : 0;
    for (const Entry &e : it->second)
        if (e.tex0 == id.tex0 && e.clut == clut) return &e.path;
    return nullptr;
}

bool decode(const std::string &path, std::vector<std::uint32_t> &words, std::uint32_t &w, std::uint32_t &h) {
    std::uint64_t mtime = 0, size = 0;
    if (!file_stamp(path, mtime, size)) return false;
    if (disk_get(path, size, mtime, words, w, h)) return true;
    if (const auto it = g_cache.find(path); it != g_cache.end() && it->second.mtime == mtime && it->second.size == size) {
        it->second.used = ++g_use;
        words = it->second.words;
        w = it->second.w;
        h = it->second.h;
        return !words.empty();
    }
    std::vector<std::uint32_t> decoded;
    std::uint32_t dw = 0, dh = 0;
    const std::string ext = lower(ps2::os::utf8(ps2::os::path(path).extension()));
    bool ok = false;
    if (ext == ".png") {
        ok = decode_png_words(path, dw, dh, decoded);
    } else if (ext == ".dds") {
        std::vector<std::uint8_t> raw;
        ok = read_file(path, raw) && decode_dds(raw, decoded, dw, dh);
    }
    if (!ok || decoded.empty() || !dw || !dh) {
        if (g_log) std::fprintf(stderr, "[texpack] DECODE FAIL %s\n", path.c_str());
        return false;
    }
    Cached c;
    c.words = decoded;
    c.w = dw;
    c.h = dh;
    c.mtime = mtime;
    c.size = size;
    c.used = ++g_use;
    const std::size_t bytes = c.words.size() * 4;
    // Oldest first eviction; the cap is a whole-cache budget, never one image.
    while (!g_cache.empty() && g_cache_bytes + bytes > cache_cap()) {
        auto victim = g_cache.begin();
        for (auto it = g_cache.begin(); it != g_cache.end(); ++it)
            if (it->second.used < victim->second.used) victim = it;
        g_cache_bytes -= victim->second.words.size() * 4;
        g_cache.erase(victim);
        if (g_cache.empty()) break;
    }
    g_cache_bytes += bytes;
    g_cache[path] = std::move(c);
    disk_put(path, size, mtime, decoded, dw, dh);
    words = decoded;
    w = dw;
    h = dh;
    return true;
}

void log_line(const char *fmt, ...) {
    if (!log_on()) return;
    std::va_list args;
    va_start(args, fmt);
    std::vfprintf(stderr, fmt, args);
    va_end(args);
}

}  // namespace ps2::gs::gpu::texpack
