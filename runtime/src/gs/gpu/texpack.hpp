#pragma once

// PCSX2-format texture packs for the painter (and, later, the card path).
//
// A pack is a folder of files named the way PCSX2 names them:
//     <TEX0Hash>-<CLUTHash>-<bits>.png   (paletted textures)
//     <TEX0Hash>-<bits>.png              (no palette)
// with .dds accepted as well. The identity is PCSX2's (GSTextureReplacements / GSTextureCache):
// TEX0Hash is XXH3-64 over the texture's 256-byte GS blocks (or over the expanded rows when the
// texture is smaller than one block), CLUTHash is XXH3-64 over the 16 or 256 palette entries as the
// draw sees them, and bits is PSM(6) | TW(4)<<6 | TH(4)<<10 | TA0(8)<<15 | AEM(1)<<23 | TA1(8)<<24.
//
// The third field is ADVISORY: packs in the wild were dumped by PCSX2 versions with different TEXA
// conventions (and TEXA is zero for paletted textures anyway), so the lookup keys on the hash PAIR,
// exactly like the BT3 tree's ps2_texreplace does.
//
// Everything here is off with PS2_TEXPACK unset: no scan, no shadow, no cost beyond one bool test.
// PS2_TEXPACK=<dir> names the pack, PS2_TEXPACK=1 looks in <game dir>/Textures, <game dir>/textures
// and <game dir>/data/Textures (then in the current folder's Textures). PS2_TEXPACK_OFF=1 wins.

#include <cstdint>
#include <string>
#include <vector>

namespace ps2::gs::gpu::texpack {

// PCSX2's texture name. `bits` is part of the name but never part of the key.
struct Ident {
    std::uint64_t tex0 = 0;
    std::uint64_t clut = 0;
    std::uint32_t bits = 0;
    bool paletted = false;
    bool valid = false;
};

// The PCSX2 filename stem ("<tex0>-<clut>-<bits>" or "<tex0>-<bits>").
std::string name(const Ident &id);

// ---- switches. init() scans the pack once; it is called by gpu::init (init_tex_overrides).
void init();
bool on();
std::size_t count();
const std::string &root();

// The identity of a texture a painter setup draws. `setup` is the 40-word setup (make_setup),
// `fmt` the fmt_words of its texture format (gpu.cpp), `swizzle` the gs.cpp swizzle table and
// `vram` the 1x shadow of GS memory (g_state_vram_1x). `clut` is the 512-entry painter palette
// slot the setup draws with; for formats without a palette it may be null.
// False when the format is not one this hashes (only PSMT8 and PSMT4 for now).
bool identify(const std::uint32_t *setup, const std::uint32_t *fmt, const std::uint32_t *swizzle,
              const std::uint8_t *vram, const std::uint32_t *clut, Ident &out);

// The file for this identity's hash pair, or nullptr. The bits field is not compared.
const std::string *find(const Ident &id);

// A decode cache is kept in memory (whole decoded images, bounded by PS2_TEXPACK_CACHE_MB).
// The result is RGBA8 words as the painter's decoded buffer holds them: r | g<<8 | b<<16 | a<<24
// with alpha in 0..128. `w`/`h` are the image's own pixels (1x, 2x, 4x or 8x of the GS size).
bool decode(const std::string &path, std::vector<std::uint32_t> &words, std::uint32_t &w, std::uint32_t &h);

// ---- diagnostics (PS2_TEXPACK_LOG=1, PS2_TEXPACK_STAT=1)
void log_line(const char *fmt, ...);

}  // namespace ps2::gs::gpu::texpack

namespace ps2::gs::gpu {

// gpu.cpp's own PNG decoder (decode_png_rgba_ps2), so texpack.cpp can read .png without a second
// inflate. Defined in gpu.cpp.
bool decode_png_words(const std::string &path, std::uint32_t &w, std::uint32_t &h, std::vector<std::uint32_t> &words);

}  // namespace ps2::gs::gpu
