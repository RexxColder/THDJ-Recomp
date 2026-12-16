// The runner's front-end drawing: the first screen of `ps2run --frontend`. It uses SDL's window/renderer (host/window.cpp),
// FreeType for smooth text and the local PNG decoder for the game's logo; the GTK4 launcher stays for settings and deploy.
// The old pixel-font menu lives in git history; this file replaces only the visual side, the settings/actions stay in frontend.cpp.

#include "frontend.hpp"
#include "gameoptions.hpp"
#include "quickmenu.hpp"
#include "ps2/os.hpp"

#ifdef PS2_HAVE_FREETYPE
#include <ft2build.h>
#include FT_FREETYPE_H
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace ps2::gs::gpu
{
    // Defined in runtime/src/gs/gpu/gpu.cpp and linked through ps2runtime. Output words: r | g<<8 | b<<16 | a<<24,
    // with the PS2 alpha range 0..128 (the same straight RGB order the Picture below uses).
    bool decode_png_words(const std::string &path, std::uint32_t &w, std::uint32_t &h, std::vector<std::uint32_t> &words);
#ifndef PS2_GPU
    // gpu.cpp is only built when wgpu-native is present; without it the front-end keeps its gradient background and text.
    bool decode_png_words(const std::string &, std::uint32_t &, std::uint32_t &, std::vector<std::uint32_t> &) { return false; }
#endif
}

namespace frontend
{
    namespace
    {
        using u32 = std::uint32_t;
        constexpr u32 col(int r, int g, int b, int a = 255)
        {
            return static_cast<u32>(std::clamp(r, 0, 255)) | static_cast<u32>(std::clamp(g, 0, 255)) << 8 |
                   static_cast<u32>(std::clamp(b, 0, 255)) << 16 | static_cast<u32>(std::clamp(a, 0, 255)) << 24;
        }
        float clamp01(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }
        float mixf(float a, float b, float t) { return a + (b - a) * t; }
        u32 mixcol(u32 a, u32 b, float t)
        {
            t = clamp01(t);
            const auto lane = [&](int s) { return static_cast<int>(mixf(static_cast<float>((a >> s) & 255), static_cast<float>((b >> s) & 255), t)); };
            return col(lane(0), lane(8), lane(16), 255);
        }

        double now_seconds()
        {
            using clock = std::chrono::steady_clock;
            static const clock::time_point start = clock::now();
            return std::chrono::duration<double>(clock::now() - start).count();
        }

        // ---- pixels ----
        void blend_px(quickmenu::Picture &p, int x, int y, u32 c, float alpha)
        {
            if (x < 0 || y < 0 || x >= p.width || y >= p.height) return;
            alpha *= static_cast<float>((c >> 24) & 255) / 255.f;
            alpha = clamp01(alpha);
            if (alpha <= 0.002f) return;
            u32 &d = p.rgba[static_cast<std::size_t>(y) * p.width + x];
            const float sr = static_cast<float>(c & 255), sg = static_cast<float>((c >> 8) & 255), sb = static_cast<float>((c >> 16) & 255);
            const float dr = static_cast<float>(d & 255), dg = static_cast<float>((d >> 8) & 255), db = static_cast<float>((d >> 16) & 255);
            d = col(static_cast<int>(dr + (sr - dr) * alpha), static_cast<int>(dg + (sg - dg) * alpha), static_cast<int>(db + (sb - db) * alpha), 255);
        }

        // Signed distance to a rounded rectangle: negative inside, 0 on the edge.
        float rrect_sdf(float px, float py, float x, float y, float w, float h, float r)
        {
            r = std::min(r, std::min(w, h) * 0.5f);
            const float cx = x + w * 0.5f, cy = y + h * 0.5f;
            const float qx = std::fabs(px - cx) - (w * 0.5f - r);
            const float qy = std::fabs(py - cy) - (h * 0.5f - r);
            const float ax = std::max(qx, 0.f), ay = std::max(qy, 0.f);
            return std::sqrt(ax * ax + ay * ay) + std::min(std::max(qx, qy), 0.f) - r;
        }

        void fill_rrect(quickmenu::Picture &p, float x, float y, float w, float h, float r, u32 top, u32 bottom, float alpha = 1.f)
        {
            if (w <= 0.f || h <= 0.f) return;
            const int x0 = std::max(0, static_cast<int>(std::floor(x)) - 1), x1 = std::min(p.width - 1, static_cast<int>(std::ceil(x + w)) + 1);
            const int y0 = std::max(0, static_cast<int>(std::floor(y)) - 1), y1 = std::min(p.height - 1, static_cast<int>(std::ceil(y + h)) + 1);
            for (int py = y0; py <= y1; ++py)
                for (int px = x0; px <= x1; ++px)
                {
                    const float d = rrect_sdf(px + 0.5f, py + 0.5f, x, y, w, h, r);
                    if (d > 0.75f) continue;
                    const float cov = clamp01(0.5f - d);
                    const float t = clamp01((py + 0.5f - y) / h);
                    const u32 c = mixcol(top, bottom, t);
                    blend_px(p, px, py, c, alpha * cov);
                }
        }

        void stroke_rrect(quickmenu::Picture &p, float x, float y, float w, float h, float r, float thickness, u32 c, float alpha = 1.f)
        {
            const int x0 = std::max(0, static_cast<int>(std::floor(x)) - 2), x1 = std::min(p.width - 1, static_cast<int>(std::ceil(x + w)) + 2);
            const int y0 = std::max(0, static_cast<int>(std::floor(y)) - 2), y1 = std::min(p.height - 1, static_cast<int>(std::ceil(y + h)) + 2);
            for (int py = y0; py <= y1; ++py)
                for (int px = x0; px <= x1; ++px)
                {
                    const float d = rrect_sdf(px + 0.5f, py + 0.5f, x, y, w, h, r);
                    const float cov = clamp01(thickness * 0.5f + 0.5f - std::fabs(d));
                    if (cov > 0.f) blend_px(p, px, py, c, alpha * cov);
                }
        }

        void glow_rrect(quickmenu::Picture &p, float x, float y, float w, float h, float r, float spread, u32 c, float strength)
        {
            const int x0 = std::max(0, static_cast<int>(std::floor(x - spread * 3.f))), x1 = std::min(p.width - 1, static_cast<int>(std::ceil(x + w + spread * 3.f)));
            const int y0 = std::max(0, static_cast<int>(std::floor(y - spread * 3.f))), y1 = std::min(p.height - 1, static_cast<int>(std::ceil(y + h + spread * 3.f)));
            for (int py = y0; py <= y1; ++py)
                for (int px = x0; px <= x1; ++px)
                {
                    const float d = rrect_sdf(px + 0.5f, py + 0.5f, x, y, w, h, r);
                    if (d > spread * 3.f) continue;
                    const float g = std::exp(-std::max(d, 0.f) / std::max(spread, 1.f));
                    blend_px(p, px, py, c, strength * g);
                }
        }

        void radial_glow(quickmenu::Picture &p, float cx, float cy, float rx, float ry, u32 c, float strength)
        {
            const int x0 = std::max(0, static_cast<int>(cx - rx * 2.f)), x1 = std::min(p.width - 1, static_cast<int>(cx + rx * 2.f));
            const int y0 = std::max(0, static_cast<int>(cy - ry * 2.f)), y1 = std::min(p.height - 1, static_cast<int>(cy + ry * 2.f));
            for (int py = y0; py <= y1; ++py)
                for (int px = x0; px <= x1; ++px)
                {
                    const float dx = (px + 0.5f - cx) / rx, dy = (py + 0.5f - cy) / ry;
                    const float r2 = dx * dx + dy * dy;
                    if (r2 > 4.f) continue;
                    blend_px(p, px, py, c, strength * std::exp(-r2 * 2.6f));
                }
        }

        void draw_segment(quickmenu::Picture &p, float x0, float y0, float x1, float y1, float thickness, u32 c, float alpha)
        {
            const float pad = thickness + 1.5f;
            const int bx0 = std::max(0, static_cast<int>(std::floor(std::min(x0, x1) - pad))), bx1 = std::min(p.width - 1, static_cast<int>(std::ceil(std::max(x0, x1) + pad)));
            const int by0 = std::max(0, static_cast<int>(std::floor(std::min(y0, y1) - pad))), by1 = std::min(p.height - 1, static_cast<int>(std::ceil(std::max(y0, y1) + pad)));
            const float dx = x1 - x0, dy = y1 - y0;
            const float len2 = dx * dx + dy * dy;
            if (len2 <= 1e-6f) return;
            for (int py = by0; py <= by1; ++py)
                for (int px = bx0; px <= bx1; ++px)
                {
                    const float t = clamp01(((px + 0.5f - x0) * dx + (py + 0.5f - y0) * dy) / len2);
                    const float qx = x0 + dx * t, qy = y0 + dy * t;
                    const float d = std::sqrt((px + 0.5f - qx) * (px + 0.5f - qx) + (py + 0.5f - qy) * (py + 0.5f - qy));
                    const float cov = clamp01(thickness * 0.5f + 0.5f - d);
                    if (cov > 0.f) blend_px(p, px, py, c, alpha * cov);
                }
        }

        // ---- logo and fonts ----
        struct Image
        {
            int w = 0, h = 0;
            std::vector<u32> px;
            bool ok() const { return w > 0 && h > 0 && !px.empty(); }
        };

        std::vector<std::filesystem::path> asset_roots()
        {
            std::vector<std::filesystem::path> out;
            std::error_code ec;
            const std::filesystem::path exe = ps2::os::path(executable_dir());
            for (const char *sub : {"", "..", "../..", "../../..", "../../../.."})
                out.push_back((exe / ps2::os::path(sub) / "assets").lexically_normal());
            out.push_back(std::filesystem::current_path(ec) / "assets");
            out.push_back(std::filesystem::current_path(ec) / ".." / "assets");
            out.erase(std::unique(out.begin(), out.end()), out.end());
            return out;
        }

        std::string find_asset(const std::vector<std::string> &names)
        {
            std::error_code ec;
            for (const auto &root : asset_roots())
                for (const auto &name : names)
                {
                    const std::filesystem::path p = root / ps2::os::path(name);
                    if (std::filesystem::is_regular_file(p, ec)) return ps2::os::utf8(p);
                }
            return std::string();
        }

        const Image &logo_image()
        {
            static Image img;
            static bool tried = false;
            if (tried) return img;
            tried = true;
            const std::string path = find_asset({"frontend-logo.png"});
            if (path.empty()) return img;
            std::uint32_t w = 0, h = 0;
            std::vector<u32> words;
            if (!ps2::gs::gpu::decode_png_words(path, w, h, words) || !w || !h) return img;
            img.px.resize(words.size());
            for (std::size_t i = 0; i < words.size(); ++i)
            {
                const u32 c = words[i];
                const int a = static_cast<int>((c >> 24) & 0xFFu);
                img.px[i] = (c & 0x00FFFFFFu) | static_cast<u32>(std::min(255, a * 2)) << 24;
            }
            img.w = static_cast<int>(w);
            img.h = static_cast<int>(h);
            return img;
        }

        // Bilinear logo blit; the logo has straight alpha.
        void blit_image(quickmenu::Picture &p, const Image &img, float x, float y, float w, float h, float alpha)
        {
            if (!img.ok() || w <= 0.f || h <= 0.f || alpha <= 0.f) return;
            const int x0 = std::max(0, static_cast<int>(std::floor(x))), x1 = std::min(p.width - 1, static_cast<int>(std::ceil(x + w)));
            const int y0 = std::max(0, static_cast<int>(std::floor(y))), y1 = std::min(p.height - 1, static_cast<int>(std::ceil(y + h)));
            for (int py = y0; py <= y1; ++py)
                for (int px = x0; px <= x1; ++px)
                {
                    const float fx = (px + 0.5f - x) / w * img.w - 0.5f;
                    const float fy = (py + 0.5f - y) / h * img.h - 0.5f;
                    const int ix = static_cast<int>(std::floor(fx)), iy = static_cast<int>(std::floor(fy));
                    const float tx = fx - ix, ty = fy - iy;
                    const auto sample = [&](int sx, int sy) -> u32 {
                        sx = std::clamp(sx, 0, img.w - 1);
                        sy = std::clamp(sy, 0, img.h - 1);
                        return img.px[static_cast<std::size_t>(sy) * img.w + sx];
                    };
                    const u32 p00 = sample(ix, iy), p10 = sample(ix + 1, iy), p01 = sample(ix, iy + 1), p11 = sample(ix + 1, iy + 1);
                    const auto l = [&](int s) {
                        const float a = mixf(static_cast<float>((p00 >> s) & 255), static_cast<float>((p10 >> s) & 255), tx);
                        const float b = mixf(static_cast<float>((p01 >> s) & 255), static_cast<float>((p11 >> s) & 255), tx);
                        return mixf(a, b, ty);
                    };
                    const u32 c = col(static_cast<int>(l(0)), static_cast<int>(l(8)), static_cast<int>(l(16)), static_cast<int>(l(24)));
                    blend_px(p, px, py, c, alpha * static_cast<float>((c >> 24) & 255) / 255.f);
                }
        }

        struct GlyphMask
        {
            int w = 0, h = 0, baseline = 0;
            std::vector<std::uint8_t> a;
        };

#ifdef PS2_HAVE_FREETYPE
        struct Fonts
        {
            FT_Library lib = nullptr;
            FT_Face bold = nullptr;
            FT_Face regular = nullptr;
            std::vector<std::vector<std::uint8_t>> keep;  // font bytes must outlive the faces (FT_New_Memory_Face)
            bool tried = false;
            FT_Face open_face(const std::string &path)
            {
                // Read through ps2::os::open, which handles UTF-8 paths on Windows (FT_New_Face uses the ANSI code page there).
                std::FILE *f = ps2::os::open(path, "rb");
                if (!f) return nullptr;
                std::vector<std::uint8_t> bytes;
                char buffer[16384];
                for (std::size_t n; (n = std::fread(buffer, 1, sizeof buffer, f)) > 0;) bytes.insert(bytes.end(), buffer, buffer + n);
                std::fclose(f);
                if (bytes.empty()) return nullptr;
                keep.push_back(std::move(bytes));
                FT_Face opened = nullptr;
                if (FT_New_Memory_Face(lib, keep.back().data(), static_cast<FT_Long>(keep.back().size()), 0, &opened) != 0)
                {
                    keep.pop_back();
                    return nullptr;
                }
                return opened;
            }
            void ensure()
            {
                if (tried) return;
                tried = true;
                if (FT_Init_FreeType(&lib) != 0)
                {
                    lib = nullptr;
                    return;
                }
                const std::string bold_path = find_asset({"frontend-ui.ttf"});
                const std::string regular_path = find_asset({"frontend-ui-regular.ttf"});
                std::vector<std::string> bold_files, regular_files;
                if (!bold_path.empty()) bold_files.push_back(bold_path);
                if (!regular_path.empty()) regular_files.push_back(regular_path);
#ifdef _WIN32
                // Last resort when assets/ is missing: the window fonts under %WINDIR%\Fonts.
                std::string windir = ps2::os::env("WINDIR");
                if (windir.empty()) windir = ps2::os::env("SystemRoot");
                if (!windir.empty())
                {
                    const std::filesystem::path fonts_dir = ps2::os::path(windir) / "Fonts";
                    for (const char *f : {"segoeuib.ttf", "arialbd.ttf", "seguisb.ttf"})
                        bold_files.push_back(ps2::os::utf8(fonts_dir / f));
                    for (const char *f : {"segoeui.ttf", "arial.ttf", "seguisb.ttf"})
                        regular_files.push_back(ps2::os::utf8(fonts_dir / f));
                }
#else
                for (const char *f : {"/usr/share/fonts/noto/NotoSans-Bold.ttf", "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
                                      "/usr/share/fonts/liberation/LiberationSans-Bold.ttf"})
                    bold_files.push_back(f);
                for (const char *f : {"/usr/share/fonts/noto/NotoSans-Regular.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf",
                                      "/usr/share/fonts/liberation/LiberationSans-Regular.ttf"})
                    regular_files.push_back(f);
#endif
                for (const auto &f : bold_files)
                    if ((bold = open_face(f)))
                    {
                        FT_Select_Charmap(bold, FT_ENCODING_UNICODE);
                        break;
                    }
                for (const auto &f : regular_files)
                    if ((regular = open_face(f)))
                    {
                        FT_Select_Charmap(regular, FT_ENCODING_UNICODE);
                        break;
                    }
                if (!regular) regular = bold;
                if (!bold) bold = regular;
                if (!bold && !regular)
                {
                    FT_Done_FreeType(lib);
                    lib = nullptr;
                }
            }
            FT_Face face(bool bold_wanted) const { return bold_wanted ? bold : regular; }
        };

        Fonts &fonts()
        {
            static Fonts f;
            f.ensure();
            return f;
        }
#endif

        std::vector<u32> utf8_codes(const std::string &s)
        {
            std::vector<u32> out;
            for (std::size_t i = 0; i < s.size();)
            {
                const unsigned char c = static_cast<unsigned char>(s[i]);
                u32 cp = '?';
                std::size_t n = 1;
                if (c < 0x80)
                {
                    cp = c;
                    n = 1;
                }
                else if ((c & 0xE0) == 0xC0 && i + 1 < s.size())
                {
                    cp = (c & 0x1F) << 6 | (static_cast<unsigned char>(s[i + 1]) & 0x3F);
                    n = 2;
                }
                else if ((c & 0xF0) == 0xE0 && i + 2 < s.size())
                {
                    cp = (c & 0x0F) << 12 | (static_cast<unsigned char>(s[i + 1]) & 0x3F) << 6 | (static_cast<unsigned char>(s[i + 2]) & 0x3F);
                    n = 3;
                }
                else if ((c & 0xF8) == 0xF0 && i + 3 < s.size())
                {
                    cp = (c & 0x07) << 18 | (static_cast<unsigned char>(s[i + 1]) & 0x3F) << 12 |
                         (static_cast<unsigned char>(s[i + 2]) & 0x3F) << 6 | (static_cast<unsigned char>(s[i + 3]) & 0x3F);
                    n = 4;
                }
                out.push_back(cp);
                i += n;
            }
            return out;
        }

        std::string utf8_decode(const std::vector<u32> &codes)
        {
            std::string out;
            for (u32 cp : codes)
            {
                if (cp < 0x80) out.push_back(static_cast<char>(cp));
                else if (cp < 0x800)
                {
                    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
                else if (cp < 0x10000)
                {
                    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
                else
                {
                    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
                    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
            }
            return out;
        }

        std::string ascii_only(const std::string &line)
        {
            std::string out = line;
            for (char &c : out)
                if (static_cast<unsigned char>(c) < 32 || static_cast<unsigned char>(c) > 126) c = '?';
            return out;
        }

        const GlyphMask *glyph_mask(bool bold, int px, const std::string &text)
        {
#ifndef PS2_HAVE_FREETYPE
            (void)bold;
            (void)px;
            (void)text;
            return nullptr;  // built without FreeType: draw_text uses the built-in pixel font
#else
            static std::unordered_map<std::string, std::shared_ptr<GlyphMask>> cache;
            const std::string key = std::string(bold ? "B" : "R") + ":" + std::to_string(px) + ":" + text;
            if (const auto it = cache.find(key); it != cache.end()) return it->second.get();
            Fonts &f = fonts();
            FT_Face face = f.face(bold);
            if (!face)
            {
                // no FreeType: keep the function usable, the caller falls back to the built-in font
                return nullptr;
            }
            if (FT_Set_Pixel_Sizes(face, 0, static_cast<FT_UInt>(std::max(6, px))) != 0) return nullptr;
            const int asc = static_cast<int>(face->size->metrics.ascender >> 6);
            const int desc = static_cast<int>(face->size->metrics.descender >> 6);
            const int base = asc + 2;
            const int mask_h = std::max(1, asc - desc + 4);
            struct Piece
            {
                int x = 0, y = 0, w = 0, h = 0;
                std::vector<std::uint8_t> a;
            };
            std::vector<Piece> pieces;
            int pen = 4;
            FT_UInt previous = 0;
            for (u32 cp : utf8_codes(text))
            {
                const FT_UInt gi = FT_Get_Char_Index(face, cp);
                if (!gi && cp != ' ') continue;
                if (previous && FT_HAS_KERNING(face))
                {
                    FT_Vector delta{};
                    if (FT_Get_Kerning(face, previous, gi, FT_KERNING_DEFAULT, &delta) == 0) pen += delta.x >> 6;
                }
                if (FT_Load_Glyph(face, gi, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL) != 0)
                {
                    previous = gi;
                    continue;
                }
                const FT_GlyphSlot slot = face->glyph;
                const FT_Bitmap &bm = slot->bitmap;
                Piece piece;
                piece.x = pen + slot->bitmap_left;
                piece.y = base - slot->bitmap_top;
                piece.w = static_cast<int>(bm.width);
                piece.h = static_cast<int>(bm.rows);
                if (piece.w > 0 && piece.h > 0 && bm.buffer)
                {
                    piece.a.resize(static_cast<std::size_t>(piece.w) * piece.h);
                    for (int yy = 0; yy < piece.h; ++yy)
                        for (int xx = 0; xx < piece.w; ++xx)
                        {
                            const int sx = xx, sy = yy;
                            piece.a[static_cast<std::size_t>(yy) * piece.w + xx] = bm.buffer[sy * bm.pitch + sx];
                        }
                }
                pen += static_cast<int>(slot->advance.x >> 6);
                previous = gi;
                pieces.push_back(std::move(piece));
            }
            auto mask = std::make_shared<GlyphMask>();
            mask->w = std::max(1, pen + 4);
            mask->h = mask_h;
            mask->baseline = base;
            mask->a.assign(static_cast<std::size_t>(mask->w) * mask->h, 0);
            for (const auto &piece : pieces)
                for (int yy = 0; yy < piece.h; ++yy)
                    for (int xx = 0; xx < piece.w; ++xx)
                    {
                        const int dx = piece.x + xx, dy = piece.y + yy;
                        if (dx < 0 || dy < 0 || dx >= mask->w || dy >= mask->h) continue;
                        mask->a[static_cast<std::size_t>(dy) * mask->w + dx] = piece.a[static_cast<std::size_t>(yy) * piece.w + xx];
                    }
            if (cache.size() > 700) cache.clear();
            cache.emplace(key, mask);
            return mask.get();
#endif
        }

        // Draw text with a soft shadow. y is the top of the line box. If the font is missing, fall back to the pixel font.
        void draw_text(quickmenu::Picture &p, int x, int y, bool bold, int px, const std::string &text, u32 color, float alpha = 1.f, bool shadow = true)
        {
            if (text.empty()) return;
            const GlyphMask *m = glyph_mask(bold, px, text);
            if (!m)
            {
                const int scale = std::max(1, px / 8);
                quickmenu::draw_text(p, x, y + px / 8, scale, ascii_only(text), color);
                return;
            }
            if (shadow)
            {
                const int off = std::max(1, px / 14);
                for (int yy = 0; yy < m->h; ++yy)
                    for (int xx = 0; xx < m->w; ++xx)
                    {
                        const int a = m->a[static_cast<std::size_t>(yy) * m->w + xx];
                        if (a) blend_px(p, x + xx + off, y + yy + off, col(0, 0, 0), alpha * (static_cast<float>(a) / 255.f) * 0.62f);
                    }
            }
            for (int yy = 0; yy < m->h; ++yy)
                for (int xx = 0; xx < m->w; ++xx)
                {
                    const int a = m->a[static_cast<std::size_t>(yy) * m->w + xx];
                    if (a) blend_px(p, x + xx, y + yy, color, alpha * static_cast<float>(a) / 255.f);
                }
        }

        int text_width(bool bold, int px, const std::string &text)
        {
            if (const GlyphMask *m = glyph_mask(bold, px, text)) return m->w;
            return static_cast<int>(ascii_only(text).size()) * 6 * std::max(1, px / 8);
        }

        int text_height(bool bold, int px, const std::string &text)
        {
            if (const GlyphMask *m = glyph_mask(bold, px, text)) return m->h;
            return 8 * std::max(1, px / 8);
        }

        std::string fit_text(bool bold, int px, const std::string &text, int max_width)
        {
            if (max_width <= 0) return std::string();
            if (text_width(bold, px, text) <= max_width) return text;
            std::vector<u32> codes = utf8_codes(text);
            while (!codes.empty())
            {
                codes.pop_back();
                const std::string candidate = utf8_decode(codes) + "...";
                if (text_width(bold, px, candidate) <= max_width) return candidate;
            }
            return "...";
        }

        void draw_text_centered(quickmenu::Picture &p, int cx, int y, bool bold, int px, const std::string &text, u32 color, float alpha = 1.f, bool shadow = true)
        {
            draw_text(p, cx - text_width(bold, px, text) / 2, y, bold, px, text, color, alpha, shadow);
        }

        void draw_text_right(quickmenu::Picture &p, int right, int y, bool bold, int px, const std::string &text, u32 color, float alpha = 1.f, bool shadow = true)
        {
            draw_text(p, right - text_width(bold, px, text), y, bold, px, text, color, alpha, shadow);
        }

        // ---- layout ----
        struct Layout
        {
            int logo_x = 0, logo_y = 0, logo_w = 0, logo_h = 0;
            int panel_x = 0, panel_w = 0;
            int y0 = 0, item_h = 0, gap = 0, rows = 0;
            int hint_x = 0, hint_y = 0, hint_px = 15;
            int title_y = 0, title_px = 34, row_px = 24, info_px = 14;
            int info_y = 0, info_h = 0;
        };

        Layout layout_for(int w, int h, int screen)
        {
            Layout L;
            const float s = static_cast<float>(h) / 720.f;
            const float aspect = 813.f / 567.f;
            L.hint_px = std::clamp(static_cast<int>(std::lround(15.f * s)), 12, 19);
            L.hint_y = h - L.hint_px - std::max(10, static_cast<int>(20.f * s)) - 4;
            if (screen == 0)
            {
                const float max_h = h * 0.42f, max_w = w * 0.50f;
                L.logo_h = static_cast<int>(std::min(max_h, max_w / aspect));
                L.logo_w = static_cast<int>(L.logo_h * aspect);
                L.logo_x = (w - L.logo_w) / 2;
                L.logo_y = static_cast<int>(h * 0.045f);
                L.rows = 3;
                L.panel_w = std::min(static_cast<int>(w * 0.44f), static_cast<int>(580.f * s));
                L.panel_w = std::max(std::min(w - 48, 340), L.panel_w);
                L.panel_x = (w - L.panel_w) / 2;
                L.item_h = std::max(42, static_cast<int>(std::lround(62.f * s)));
                L.gap = std::max(9, static_cast<int>(std::lround(14.f * s)));
                L.y0 = L.logo_y + L.logo_h + static_cast<int>(h * 0.055f);
                const int avail = L.hint_y - 16 - L.y0;
                const int need = L.rows * L.item_h + (L.rows - 1) * L.gap;
                if (need > avail && need > 0)
                {
                    const float f = static_cast<float>(avail) / static_cast<float>(need);
                    L.item_h = std::max(34, static_cast<int>(L.item_h * f));
                    L.gap = std::max(7, static_cast<int>(L.gap * f));
                }
                L.row_px = std::clamp(static_cast<int>(std::lround(L.item_h * 0.46f)), 19, 36);
            }
            else
            {
                const float max_h = h * 0.20f, max_w = w * 0.28f;
                L.logo_h = static_cast<int>(std::min(max_h, max_w / aspect));
                L.logo_w = static_cast<int>(L.logo_h * aspect);
                L.logo_x = (w - L.logo_w) / 2;
                L.logo_y = static_cast<int>(h * 0.028f);
                L.title_px = std::clamp(static_cast<int>(std::lround(34.f * s)), 24, 44);
                L.title_y = L.logo_y + L.logo_h + static_cast<int>(h * 0.018f);
                L.rows = 8;
                L.panel_w = std::min(static_cast<int>(w * 0.82f), static_cast<int>(940.f * s));
                L.panel_w = std::max(std::min(w - 40, 360), L.panel_w);
                L.panel_x = (w - L.panel_w) / 2;
                L.item_h = std::max(38, static_cast<int>(std::lround(54.f * s)));
                L.gap = std::max(7, static_cast<int>(std::lround(10.f * s)));
                L.y0 = L.title_y + static_cast<int>(L.title_px * 1.40f) + static_cast<int>(h * 0.018f);
                L.row_px = std::clamp(static_cast<int>(std::lround(22.f * s)), 17, 29);
                L.info_px = std::clamp(static_cast<int>(std::lround(14.f * s)), 11, 17);
                const int avail = L.hint_y - 16 - L.y0;
                const int need = L.rows * L.item_h + (L.rows - 1) * L.gap;
                if (need + 72 > avail && need > 0)
                {
                    const float f = static_cast<float>(std::max(40, avail - 72)) / static_cast<float>(need);
                    L.item_h = std::max(32, static_cast<int>(L.item_h * f));
                    L.gap = std::max(6, static_cast<int>(L.gap * f));
                    L.row_px = std::clamp(static_cast<int>(L.item_h * 0.46f), 15, 26);
                }
                L.info_y = L.y0 + L.rows * L.item_h + (L.rows - 1) * L.gap + static_cast<int>(h * 0.018f);
                L.info_h = std::max(0, std::min(static_cast<int>(124.f * s), L.hint_y - 8 - L.info_y));
            }
            return L;
        }

        // ---- background cache: gradient, glow, watermark and the foreground logo ----
        struct Base
        {
            int w = 0, h = 0, screen = -1;
            std::vector<u32> px;
        };
        Base g_base;

        void build_base(int w, int h, int screen)
        {
            const Layout L = layout_for(w, h, screen);
            std::vector<u32> px(static_cast<std::size_t>(w) * h);
            const u32 top = col(6, 7, 11), bottom = col(22, 8, 12);
            for (int y = 0; y < h; ++y)
            {
                const float ty = (y + 0.5f) / static_cast<float>(h);
                for (int x = 0; x < w; ++x)
                {
                    u32 c = mixcol(top, bottom, ty);
                    const float dx = (x + 0.5f - w * 0.5f) / (w * 0.58f);
                    const float dy = (y + 0.5f - h * 0.30f) / (h * 0.50f);
                    const float g = std::exp(-(dx * dx + dy * dy) * 2.2f) * 0.28f;
                    const float r = static_cast<float>(c & 255) + 190.f * g;
                    const float gg = static_cast<float>((c >> 8) & 255) + 34.f * g;
                    const float b = static_cast<float>((c >> 16) & 255) + 26.f * g;
                    const float vx = (x + 0.5f - w * 0.5f) / (w * 0.5f), vy = (y + 0.5f - h * 0.5f) / (h * 0.5f);
                    const float vig = 1.f - 0.34f * clamp01(vx * vx + vy * vy - 0.25f);
                    c = col(static_cast<int>(r * vig), static_cast<int>(gg * vig), static_cast<int>(b * vig));
                    px[static_cast<std::size_t>(y) * w + x] = c;
                }
            }
            quickmenu::Picture out;
            out.width = w;
            out.height = h;
            out.rgba.swap(px);
            const Image &logo = logo_image();
            if (logo.ok())
            {
                // The logo as a big dim watermark (the "fondo"): it is the level's badge behind the menu.
                float wmh = h * 0.96f;
                float wmw = wmh * static_cast<float>(logo.w) / static_cast<float>(logo.h);
                if (wmw > w * 1.02f)
                {
                    wmw = w * 1.02f;
                    wmh = wmw * static_cast<float>(logo.h) / static_cast<float>(logo.w);
                }
                blit_image(out, logo, (w - wmw) * 0.5f, h * 0.46f - wmh * 0.5f, wmw, wmh, 0.075f);
                // A warm glow behind the foreground logo.
                radial_glow(out, static_cast<float>(w) * 0.5f, L.logo_y + L.logo_h * 0.5f, L.logo_w * 0.62f, L.logo_h * 0.62f, col(220, 46, 30), 0.20f);
                blit_image(out, logo, static_cast<float>(L.logo_x), static_cast<float>(L.logo_y), static_cast<float>(L.logo_w), static_cast<float>(L.logo_h), 1.f);
            }
            else
            {
                // No logo asset: keep a clean title with the real font.
                const int px = std::max(22, h / 14);
                const int tw = text_width(true, px, "TONY HAWK'S DOWNHILL JAM");
                draw_text(out, (w - tw) / 2, L.logo_y + (L.logo_h - text_height(true, px, "TONY HAWK'S DOWNHILL JAM")) / 2, true, px,
                          "TONY HAWK'S DOWNHILL JAM", col(255, 238, 222));
            }
            // Thin warm line at the top and bottom.
            for (int y = 0; y < 2 && y < h; ++y)
                for (int x = 0; x < w; ++x) blend_px(out, x, y, col(255, 196, 110), 0.45f * (1.f - static_cast<float>(y) / 2.f));
            for (int y = std::max(0, h - 2); y < h; ++y)
                for (int x = 0; x < w; ++x) blend_px(out, x, y, col(180, 36, 30), 0.35f);
            g_base.w = w;
            g_base.h = h;
            g_base.screen = screen;
            g_base.px = std::move(out.rgba);
        }

        void draw_speed_lines(quickmenu::Picture &p, int w, int h, double t)
        {
            for (int i = 0; i < 9; ++i)
            {
                const float speed = 0.030f + 0.008f * (i % 3);
                const float phase = static_cast<float>(std::fmod(t * speed + i * 0.137, 1.0));
                const float x = -h * 0.65f + phase * (w + h * 1.5f);
                const u32 c = (i % 3 == 0) ? col(255, 190, 130) : col(255, 90, 70);
                draw_segment(p, x, h * 1.05f, x + h * 0.62f, -h * 0.05f, 1.2f + (i % 3), c, 0.022f);
            }
        }

        void draw_sheen(quickmenu::Picture &p, float x, float y, float w, float h, float r, double t)
        {
            const int x0 = std::max(0, static_cast<int>(std::floor(x))), x1 = std::min(p.width - 1, static_cast<int>(std::ceil(x + w)));
            const int y0 = std::max(0, static_cast<int>(std::floor(y))), y1 = std::min(p.height - 1, static_cast<int>(std::ceil(y + h)));
            const float band = (static_cast<float>(std::fmod(t * 0.42, 1.0)) * 1.6f - 0.3f) * (w + h);
            for (int py = y0; py <= y1; ++py)
                for (int px = x0; px <= x1; ++px)
                {
                    const float d = rrect_sdf(px + 0.5f, py + 0.5f, x, y, w, h, r);
                    if (d > 0.5f) continue;
                    const float cov = clamp01(0.5f - d);
                    const float u = (px - x) + (py - y) * 0.55f;
                    const float g = std::exp(-((u - band) / (w * 0.12f)) * ((u - band) / (w * 0.12f)));
                    blend_px(p, px, py, col(255, 235, 220), 0.16f * g * cov);
                }
        }

        // The button surface: dark glass with a thin light border.
        void draw_glass(quickmenu::Picture &p, float x, float y, float w, float h, float r)
        {
            fill_rrect(p, x, y, w, h, r, col(120, 130, 155), col(90, 96, 118), 0.26f);
            fill_rrect(p, x + 1.2f, y + 1.2f, w - 2.4f, h - 2.4f, std::max(2.f, r - 1.2f), col(26, 30, 44), col(12, 14, 22), 0.80f);
            // a soft top highlight
            fill_rrect(p, x + r * 0.45f, y + 1.2f, w - r * 0.9f, 1.2f, 0.6f, col(255, 255, 255), col(255, 255, 255), 0.10f);
        }

        void draw_selected(quickmenu::Picture &p, float x, float y, float w, float h, float r, double t)
        {
            const float pulse = 0.5f + 0.5f * static_cast<float>(std::sin(t * 3.8));
            glow_rrect(p, x, y, w, h, r, h * 0.32f, col(255, 76, 44), 0.10f + 0.10f * pulse);
            fill_rrect(p, x, y, w, h, r, col(255, 214, 150), col(255, 176, 96), 0.95f);
            fill_rrect(p, x + 1.6f, y + 1.6f, w - 3.2f, h - 3.2f, std::max(2.f, r - 1.6f), col(218, 44, 32), col(122, 12, 20), 1.f);
            // a subtle inner top glow
            fill_rrect(p, x + 2.f, y + 2.f, w - 4.f, h * 0.42f, std::max(2.f, r - 2.f), col(255, 150, 110), col(255, 90, 60), 0.16f);
            fill_rrect(p, x + 2.f, y + h * 0.44f, w - 4.f, h * 0.56f - 2.f, std::max(2.f, r - 2.f), col(120, 10, 18), col(70, 4, 10), 0.22f);
            draw_sheen(p, x + 1.6f, y + 1.6f, w - 3.2f, h - 3.2f, std::max(2.f, r - 1.6f), t);
        }
    }  // namespace

    void draw(const Settings &settings, MenuState &state, int width, int height, quickmenu::Picture &out)
    {
        out.x = 0;
        out.y = 0;
        out.width = std::max(1, width);
        out.height = std::max(1, height);
        const int w = out.width, h = out.height;
        const int screen = state.screen == 0 ? 0 : 1;
        if (g_base.w != w || g_base.h != h || g_base.screen != screen || g_base.px.size() != static_cast<std::size_t>(w) * h) build_base(w, h, screen);
        out.rgba = g_base.px;

        const double t = now_seconds();
        draw_speed_lines(out, w, h, t);
        const Layout L = layout_for(w, h, screen);

        static double last_t = 0.0;
        static float hl_y = 0.f;
        static int last_screen = -1;
        const double dt = last_t > 0.0 ? std::min(0.05, t - last_t) : 0.0;
        last_t = t;
        const int count = screen == 0 ? 3 : 8;
        const int index = screen == 0 ? state.selected : state.row;
        const float target_y = static_cast<float>(L.y0 + index * (L.item_h + L.gap));
        if (last_screen != screen || dt == 0.0) hl_y = target_y;
        else hl_y += (target_y - hl_y) * static_cast<float>(1.0 - std::exp(-dt * 16.0));
        last_screen = screen;

        const float item_h = static_cast<float>(L.item_h), gap = static_cast<float>(L.gap), panel_w = static_cast<float>(L.panel_w);
        const float x0 = static_cast<float>(L.panel_x), y0 = static_cast<float>(L.y0);
        const float radius = item_h * 0.30f;
        const float glow_y = hl_y;
        const float pulse = 0.5f + 0.5f * static_cast<float>(std::sin(t * 3.8));

        state.hit_kind = screen;
        state.hit_count = count;

        // Buttons (all dark glass first, the moving highlight on top).
        for (int i = 0; i < count; ++i)
        {
            const float y = y0 + i * (item_h + gap);
            draw_glass(out, x0, y, panel_w, item_h, radius);
            state.hit_x[i] = L.panel_x;
            state.hit_y[i] = L.y0 + i * (L.item_h + L.gap);
            state.hit_w[i] = L.panel_w;
            state.hit_h[i] = L.item_h;
        }
        draw_selected(out, x0 - 4.f, glow_y, panel_w + 8.f, item_h, radius + 2.f, t);

        const u32 kText = col(214, 219, 230);
        const u32 kLit = col(255, 250, 240);
        const u32 kGold = col(255, 204, 122);
        const u32 kDim = col(156, 164, 182);
        const u32 kShadow = col(0, 0, 0);

        if (screen == 0)
        {
            static const char *const kEntries[] = {"JUGAR", "CONFIGURACIÓN", "SALIR"};
            for (int i = 0; i < 3; ++i)
            {
                const float row_y = y0 + i * (item_h + gap);
                const float lit = 1.f - clamp01(std::fabs((glow_y + item_h * 0.5f) - (row_y + item_h * 0.5f)) / (item_h + gap));
                const u32 text_col = mixcol(kText, kLit, lit);
                const int ty = static_cast<int>(std::lround(row_y + (item_h - text_height(true, L.row_px, kEntries[i])) * 0.5f));
                draw_text(out, L.panel_x + static_cast<int>(item_h * 0.42f), ty + 2, true, L.row_px, kEntries[i], text_col, 0.55f + 0.45f * lit);
                if (lit > 0.05f)
                {
                    const int arrow_px = std::max(18, static_cast<int>(L.row_px * 1.15f));
                    const int ax = L.panel_x + L.panel_w - static_cast<int>(item_h * 0.55f) + static_cast<int>(std::sin(t * 4.0) * 3.0);
                    const int tya = static_cast<int>(std::lround(row_y + (item_h - text_height(true, arrow_px, "›")) * 0.5f));
                    draw_text(out, ax, tya + 1, true, arrow_px, "›", kLit, lit);
                }
            }
            const std::string hint = "Flechas / D-Pad: elegir     Enter / Cross: OK     Esc: salir";
            draw_text_centered(out, w / 2, L.hint_y, false, L.hint_px, hint, kDim, 0.92f);
            const std::string tag = "ps2-native-recomp";
            draw_text_right(out, w - 18, h - L.hint_px - 18, false, std::max(10, L.hint_px - 3), tag, col(150, 120, 110), 0.60f, false);
        }
        else
        {
            // Title
            const std::string title = "CONFIGURACIÓN";
            const int ty = L.title_y;
            draw_text_centered(out, w / 2, ty + 2, true, L.title_px, title, col(0, 0, 0), 0.55f);
            draw_text_centered(out, w / 2, ty, true, L.title_px, title, col(255, 236, 204));
            const int line_w = std::min(L.panel_w, text_width(true, L.title_px, title) + 80);
            fill_rrect(out, (w - line_w) * 0.5f, static_cast<float>(ty) + L.title_px * 1.32f, static_cast<float>(line_w), 2.f, 1.f, kGold, col(180, 60, 30), 0.55f);

            const std::string profile = state.profile >= 0 && state.profile < static_cast<int>(state.profile_names.size())
                                             ? state.profile_names[state.profile]
                                             : std::string("default");
            static const char *const kModeName[] = {"Ventana", "Sin bordes", "Pantalla completa"};
            static const char *const kSharpName[] = {"Suave", "Nítido", "Nítido máx"};
            static const char *const kFilterName[] = {"Normal", "Forzar bilinear", "Point"};
            static const char *const kTemplateValue[] = {"THDJ", "PCSX2", "Personalizado"};
            const std::string labels[8] = {"Perfil", "Pantalla", "Widescreen", "Resolución", "Texto y menús", "Filtro de texturas", "Teclado (mando)", "Volver"};
            const std::string values[8] = {profile,
                                           kModeName[std::clamp(state.window_mode, 0, 2)],
                                           state.widescreen ? "Sí" : "No",
                                           std::to_string(std::clamp(state.scale, 1, 4)) + "x",
                                           kSharpName[std::clamp(state.sharp, 0, 2)],
                                           kFilterName[std::clamp(state.tex_filter, 0, 2)],
                                           kTemplateValue[std::clamp(state.key_template, 0, 2)],
                                           ""};
            for (int i = 0; i < 8; ++i)
            {
                const float row_y = y0 + i * (item_h + gap);
                const float lit = 1.f - clamp01(std::fabs((glow_y + item_h * 0.5f) - (row_y + item_h * 0.5f)) / (item_h + gap));
                const u32 lc = mixcol(kText, kLit, lit);
                const int ly = static_cast<int>(std::lround(row_y + (item_h - text_height(true, L.row_px, labels[i])) * 0.5f));
                draw_text(out, L.panel_x + static_cast<int>(item_h * 0.42f), ly + 1, true, L.row_px, labels[i], lc, 0.55f + 0.45f * lit);
                if (!values[i].empty())
                {
                    const int vpx = std::max(14, static_cast<int>(L.row_px * 0.92f));
                    const int avail = L.panel_w - static_cast<int>(item_h * 0.42f) * 2 - text_width(true, L.row_px, labels[i]) - 30;
                    const std::string v = fit_text(false, vpx, values[i], std::max(40, avail));
                    const int vy = static_cast<int>(std::lround(row_y + (item_h - text_height(false, vpx, v)) * 0.5f));
                    if (i <= 6)
                    {
                        const int arrow_px = std::max(14, static_cast<int>(vpx * 1.15f));
                        const int aw = text_width(true, arrow_px, "›");
                        const int right = L.panel_x + L.panel_w - static_cast<int>(item_h * 0.38f);
                        draw_text_right(out, right, vy, false, vpx, v, mixcol(kGold, kLit, lit), 0.75f + 0.25f * lit);
                        if (lit > 0.05f)
                        {
                            draw_text(out, right + static_cast<int>(std::sin(t * 4.0) * 2.0), static_cast<int>(row_y + (item_h - text_height(true, arrow_px, "›")) * 0.5f),
                                      true, arrow_px, "›", kLit, lit);
                            // a left chevron before the value
                            const int vx = right - text_width(false, vpx, v) - aw - 6;
                            draw_text(out, vx - text_width(true, arrow_px, "‹"), static_cast<int>(row_y + (item_h - text_height(true, arrow_px, "‹")) * 0.5f),
                                      true, arrow_px, "‹", kLit, lit * 0.85f);
                        }
                    }
                    else
                        draw_text_right(out, L.panel_x + L.panel_w - static_cast<int>(item_h * 0.42f), vy, false, vpx, v, kDim, 0.9f);
                }
            }

            // Info panel: paths and where the rest of the settings live.
            if (L.info_h >= static_cast<int>(L.info_px * 2.2f))
            {
                const float iy = static_cast<float>(L.info_y);
                fill_rrect(out, static_cast<float>(L.panel_x), iy, static_cast<float>(L.panel_w), static_cast<float>(L.info_h), std::max(8.f, item_h * 0.18f),
                           col(120, 130, 155), col(80, 86, 110), 0.20f);
                fill_rrect(out, static_cast<float>(L.panel_x) + 1.2f, iy + 1.2f, static_cast<float>(L.panel_w) - 2.4f, static_cast<float>(L.info_h) - 2.4f,
                           std::max(6.f, item_h * 0.16f), col(14, 17, 26), col(8, 10, 16), 0.72f);
                const int pad = std::max(10, static_cast<int>(item_h * 0.22f));
                const int maxw = L.panel_w - pad * 2;
                const std::string elf = settings.elf.empty() ? std::string("(no definido)") : resolved(settings, settings.elf);
                const std::string disc = settings.disc.empty() ? std::string("(no definido)") : resolved(settings, settings.disc);
                const std::string card = settings.memcard.empty() ? std::string("(no definido)") : resolved(settings, settings.memcard);
                const std::string lines[5] = {
                    "ELF:  " + elf,
                    "ISO:  " + disc,
                    "Card: " + card,
                    "Los paths se cambian en el launcher GTK4.",
                    "Overlay/FPS/GPU/Mandos/Logs: en el launcher GTK4.",
                };
                int y = static_cast<int>(iy) + std::max(6, static_cast<int>(L.info_px * 0.55f));
                for (const std::string &line : lines)
                {
                    draw_text(out, L.panel_x + pad, y, false, L.info_px, fit_text(false, L.info_px, line, maxw), kDim, 0.92f, false);
                    y += static_cast<int>(std::lround(L.info_px * 1.42f));
                    if (y + L.info_px > static_cast<int>(iy + L.info_h)) break;
                }
            }

            if (!state.notice.empty())
            {
                const int npx = std::max(12, L.hint_px);
                const std::string notice = fit_text(false, npx, state.notice, w - 60);
                draw_text_centered(out, w / 2, L.hint_y - npx - 8, false, npx, notice, kGold, 0.95f);
            }
            const std::string hint = "Izquierda / Derecha: cambiar     Enter / Cross: OK     Esc / Circle: volver";
            draw_text_centered(out, w / 2, L.hint_y, false, L.hint_px, hint, kDim, 0.92f);
        }
    }
}  // namespace frontend

// ---- the in-game Options screen replacement (gameoptions.hpp) ----
namespace frontend
{
    void draw_game_options_impl(const gameoptions::Model &m, int width, int height, quickmenu::Picture &out)
    {
        out.x = 0;
        out.y = 0;
        out.width = std::max(1, width);
        out.height = std::max(1, height);
        const int w = out.width, h = out.height;
        out.rgba.assign(static_cast<std::size_t>(w) * h, col(0, 0, 0));
        float s = 1.f;
        int ox = 0, oy = 0;
        gameoptions::layout(w, h, s, ox, oy);
        const int rx0 = std::max(0, ox), ry0 = std::max(0, oy);
        const int rx1 = std::min(w, ox + static_cast<int>(std::lround(gameoptions::kBaseW * s)));
        const int ry1 = std::min(h, oy + static_cast<int>(std::lround(gameoptions::kBaseH * s)));
        // The blurred grey-blue menu backdrop (original look): soft gradient, light diagonal rays, dark centre rail.
        for (int y = ry0; y < ry1; ++y)
            for (int x = rx0; x < rx1; ++x)
            {
                const float lx = (x + 0.5f - ox) / s, ly = (y + 0.5f - oy) / s;
                const float cx = (lx - 320.f) / 320.f, cy = (ly - 224.f) / 224.f;
                const float rad = std::sqrt(cx * cx * 0.9f + cy * cy * 0.75f);
                const float base = 1.f - clamp01(rad * 0.82f);
                const float wave1 = 0.5f + 0.5f * std::sin(lx * 0.033f + ly * 0.021f + 0.6f * std::sin(ly * 0.017f + 1.1f));
                const float wave2 = 0.5f + 0.5f * std::sin(lx * 0.011f - ly * 0.027f + 2.0f);
                const float v = clamp01(base * 0.70f + wave1 * 0.21f + wave2 * 0.09f);
                int r = static_cast<int>(std::lround(49 + 80 * v)), g = static_cast<int>(std::lround(56 + 82 * v)), b = static_cast<int>(std::lround(69 + 88 * v));
                const float band = std::exp(-std::pow((lx - 320.f) / 92.f, 2.f)) * clamp01((ly - 110.f) / 150.f);
                r = static_cast<int>(std::lround(r * (1.f - 0.28f * band)));
                g = static_cast<int>(std::lround(g * (1.f - 0.28f * band)));
                b = static_cast<int>(std::lround(b * (1.f - 0.28f * band)));
                out.rgba[static_cast<std::size_t>(y) * w + x] = col(r, g, b);
            }

        // Polygon fill in logical 640x447 coordinates, 2x2 supersampled edges.
        const auto fill_poly = [&](const std::vector<std::pair<float, float>> &pts, u32 c, float alpha) {
            float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f;
            for (const auto &p : pts)
            {
                minx = std::min(minx, p.first);
                maxx = std::max(maxx, p.first);
                miny = std::min(miny, p.second);
                maxy = std::max(maxy, p.second);
            }
            const int x0 = std::max(0, static_cast<int>(std::floor(ox + minx * s)) - 1), x1 = std::min(w - 1, static_cast<int>(std::ceil(ox + maxx * s)) + 1);
            const int y0 = std::max(0, static_cast<int>(std::floor(oy + miny * s)) - 1), y1 = std::min(h - 1, static_cast<int>(std::ceil(oy + maxy * s)) + 1);
            const int n = static_cast<int>(pts.size());
            const auto inside = [&](float lx, float ly) {
                bool in = false;
                for (int i = 0, j = n - 1; i < n; j = i++)
                {
                    const float xi = pts[static_cast<std::size_t>(i)].first, yi = pts[static_cast<std::size_t>(i)].second;
                    const float xj = pts[static_cast<std::size_t>(j)].first, yj = pts[static_cast<std::size_t>(j)].second;
                    if (((yi > ly) != (yj > ly)) && lx < (xj - xi) * (ly - yi) / (yj - yi) + xi) in = !in;
                }
                return in;
            };
            for (int py = y0; py <= y1; ++py)
                for (int px = x0; px <= x1; ++px)
                {
                    int hits = 0;
                    for (int sy = 0; sy < 2; ++sy)
                        for (int sx = 0; sx < 2; ++sx)
                            if (inside(((px + (sx + 0.5f) * 0.5f) - ox) / s, ((py + (sy + 0.5f) * 0.5f) - oy) / s)) ++hits;
                    if (hits) blend_px(out, px, py, c, alpha * static_cast<float>(hits) * 0.25f);
                }
        };
        const auto scaled_poly = [](std::vector<std::pair<float, float>> pts, float cx, float cy, float f) {
            for (auto &p : pts)
            {
                p.first = cx + (p.first - cx) * f;
                p.second = cy + (p.second - cy) * f;
            }
            return pts;
        };
        const auto fill_ellipse = [&](float ex, float ey, float erx, float ery, u32 c, float alpha) {
            const int x0 = std::max(0, static_cast<int>(std::floor(ox + (ex - erx) * s)) - 1), x1 = std::min(w - 1, static_cast<int>(std::ceil(ox + (ex + erx) * s)) + 1);
            const int y0 = std::max(0, static_cast<int>(std::floor(oy + (ey - ery) * s)) - 1), y1 = std::min(h - 1, static_cast<int>(std::ceil(oy + (ey + ery) * s)) + 1);
            for (int py = y0; py <= y1; ++py)
                for (int px = x0; px <= x1; ++px)
                {
                    const float lx = ((px + 0.5f) - ox) / s, ly = ((py + 0.5f) - oy) / s;
                    const float dx = (lx - ex) / erx, dy = (ly - ey) / ery;
                    const float d = std::sqrt(dx * dx + dy * dy) - 1.f;
                    const float cov = clamp01(0.5f - d * std::min(erx, ery) * s);
                    if (cov > 0.f) blend_px(out, px, py, c, alpha * cov);
                }
        };

        // ---- banner: red shield with wings, black outline, white frame, skull ----
        const std::vector<std::pair<float, float>> core{{168.f, 12.f}, {472.f, 12.f}, {472.f, 76.f}, {320.f, 129.f}, {168.f, 76.f}};
        const std::vector<std::pair<float, float>> lw{{103.f, 23.f}, {196.f, 23.f}, {262.f, 77.f}, {188.f, 72.f}, {103.f, 60.f}};
        std::vector<std::pair<float, float>> rw;
        for (const auto &p : lw) rw.push_back({640.f - p.first, p.second});
        const auto centroid = [](const std::vector<std::pair<float, float>> &pts) {
            float cx = 0.f, cy = 0.f;
            for (const auto &p : pts) { cx += p.first; cy += p.second; }
            return std::pair<float, float>{cx / static_cast<float>(pts.size()), cy / static_cast<float>(pts.size())};
        };
        const std::vector<std::pair<float, float>> *const shapes[3] = {&core, &lw, &rw};
        const float outer_f[3] = {1.030f, 1.070f, 1.070f};
        const float red_f[3] = {0.962f, 0.900f, 0.900f};
        for (int si = 0; si < 3; ++si)
        {
            const auto &shape = *shapes[si];
            const auto c = centroid(shape);
            fill_poly(scaled_poly(shape, c.first, c.second, outer_f[si]), col(0, 0, 0), 0.82f);
            fill_poly(shape, col(246, 246, 246), 1.f);
            fill_poly(scaled_poly(shape, c.first, c.second, red_f[si]), col(150, 20, 24), 1.f);
        }
        fill_poly({{176.f, 21.f}, {464.f, 21.f}, {464.f, 32.f}, {176.f, 32.f}}, col(196, 42, 40), 0.45f);
        // skull emblem under the title (white head, red sockets, jaw)
        fill_rrect(out, ox + 312.f * s, oy + 89.f * s, 16.f * s, 13.f * s, 4.f * s, col(250, 250, 250), col(228, 228, 228), 1.f);
        fill_ellipse(320.f, 83.f, 12.5f, 11.5f, col(252, 252, 252), 1.f);
        fill_ellipse(314.6f, 81.5f, 3.3f, 4.0f, col(112, 14, 18), 1.f);
        fill_ellipse(325.4f, 81.5f, 3.3f, 4.0f, col(112, 14, 18), 1.f);
        fill_poly({{320.f, 84.f}, {318.f, 88.5f}, {322.f, 88.5f}}, col(112, 14, 18), 1.f);
        for (float tx : {316.f, 320.f, 324.f})
            fill_poly({{tx - 0.9f, 92.f}, {tx + 0.9f, 92.f}, {tx + 0.9f, 100.f}, {tx - 0.9f, 100.f}}, col(120, 24, 26), 0.9f);

        // ---- title ----
        const std::string title = "OPTIONS";
        const int title_px = std::max(16, static_cast<int>(std::lround(40.f * s)));
        const int tw = text_width(true, title_px, title);
        const int tx = ox + static_cast<int>(std::lround(320.f * s)) - tw / 2;
        const int ty = oy + static_cast<int>(std::lround(22.f * s));
        const int opx = std::max(1, static_cast<int>(std::lround(1.7f * s)));
        for (int dy = -opx; dy <= opx; dy += opx)
            for (int dx = -opx; dx <= opx; dx += opx)
                if (dx || dy) draw_text(out, tx + dx, ty + dy, true, title_px, title, col(0, 0, 0), 0.85f, false);
        draw_text(out, tx, ty, true, title_px, title, col(255, 255, 255), 1.f, true);

        // ---- the list: original entries, port options, Back ----
        const std::vector<std::string> texts = gameoptions::row_texts(m);
        const int item_px = std::max(10, static_cast<int>(std::lround(19.f * s)));
        const int ot = std::max(1, static_cast<int>(std::lround(1.2f * s)));
        for (int i = 0; i < gameoptions::kRowCount; ++i)
        {
            const int px_w = text_width(true, item_px, texts[static_cast<std::size_t>(i)]);
            const int x = ox + static_cast<int>(std::lround(320.f * s)) - px_w / 2;
            const int y = oy + static_cast<int>(std::lround((gameoptions::row_y(i) - 2.f) * s));
            const bool sel = i == m.selected;
            const u32 colour = sel ? col(255, 255, 255) : col(248, 240, 40);
            (void)ot;
            draw_text(out, x, y, true, item_px, texts[static_cast<std::size_t>(i)], colour, 1.f, true);
        }

        // ---- bottom control bar ----
        const float bx = 18.f, by = 391.f, bw = 604.f, bh = 34.f;
        fill_rrect(out, ox + bx * s, oy + by * s, bw * s, bh * s, 14.f * s, col(13, 15, 20), col(5, 7, 11), 0.82f);
        stroke_rrect(out, ox + bx * s, oy + by * s, bw * s, bh * s, 14.f * s, std::max(1.f, 1.4f * s), col(190, 198, 214), 0.35f);
        const int lab_px = std::max(9, static_cast<int>(std::lround(15.f * s)));
        const int bar_cy = oy + static_cast<int>(std::lround((by + bh * 0.5f) * s));
        const std::string l_select = "Select", l_back = "Back", l_accept = "Accept";
        const int w_select = text_width(true, lab_px, l_select), w_back = text_width(true, lab_px, l_back), w_accept = text_width(true, lab_px, l_accept);
        const int icon_w = static_cast<int>(std::lround(22.f * s)), gap = static_cast<int>(std::lround(6.f * s)), sep = static_cast<int>(std::lround(22.f * s));
        const int total = w_select + w_back + w_accept + 3 * icon_w + 3 * gap + 2 * sep;
        int xcur = ox + static_cast<int>(std::lround(320.f * s)) - total / 2;
        const int ty_bar = bar_cy - text_height(true, lab_px, l_select) / 2 + static_cast<int>(std::lround(1.f * s));
        const auto logical_icon_center = [&](int x_start) {
            return std::pair<float, float>{static_cast<float>(x_start + icon_w / 2 - ox) / s, static_cast<float>(bar_cy - oy) / s};
        };
        {   // Select: D-pad arrows
            const auto c = logical_icon_center(xcur);
            fill_poly({{c.first - 2.7f, c.second - 2.4f}, {c.first + 2.7f, c.second - 2.4f}, {c.first, c.second - 6.6f}}, col(240, 243, 250), 1.f);
            fill_poly({{c.first - 2.7f, c.second + 2.4f}, {c.first + 2.7f, c.second + 2.4f}, {c.first, c.second + 6.6f}}, col(240, 243, 250), 1.f);
            fill_poly({{c.first - 6.6f, c.second}, {c.first - 2.4f, c.second - 2.4f}, {c.first - 2.4f, c.second + 2.4f}}, col(240, 243, 250), 1.f);
            fill_poly({{c.first + 6.6f, c.second}, {c.first + 2.4f, c.second - 2.4f}, {c.first + 2.4f, c.second + 2.4f}}, col(240, 243, 250), 1.f);
            xcur += icon_w + gap;
            draw_text(out, xcur, ty_bar, true, lab_px, l_select, col(245, 247, 252), 1.f, true);
            xcur += w_select + sep;
        }
        {   // Back: green triangle outline
            const auto c = logical_icon_center(xcur);
            fill_poly({{c.first, c.second - 5.6f}, {c.first - 6.0f, c.second + 4.8f}, {c.first + 6.0f, c.second + 4.8f}}, col(40, 205, 125), 1.f);
            fill_poly({{c.first, c.second - 2.7f}, {c.first - 3.1f, c.second + 3.1f}, {c.first + 3.1f, c.second + 3.1f}}, col(10, 12, 16), 1.f);
            xcur += icon_w + gap;
            draw_text(out, xcur, ty_bar, true, lab_px, l_back, col(245, 247, 252), 1.f, true);
            xcur += w_back + sep;
        }
        {   // Accept: blue X
            const auto c = logical_icon_center(xcur);
            const float xw = ox + c.first * s, yw = oy + c.second * s, r = 5.2f * s;
            draw_segment(out, xw - r, yw - r, xw + r, yw + r, 2.4f * s, col(70, 150, 255), 1.f);
            draw_segment(out, xw - r, yw + r, xw + r, yw - r, 2.4f * s, col(70, 150, 255), 1.f);
            xcur += icon_w + gap;
            draw_text(out, xcur, ty_bar, true, lab_px, l_accept, col(245, 247, 252), 1.f, true);
        }
    }
}  // namespace frontend

namespace gameoptions
{
    void draw(const Model &model, int width, int height, quickmenu::Picture &out)
    {
        frontend::draw_game_options_impl(model, width, height, out);
    }
}  // namespace gameoptions
