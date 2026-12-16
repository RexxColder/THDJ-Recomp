#pragma once

// The runner replaces the game's Options screen with its own screen drawn in the original style (red shield banner, centred
// white/yellow list, control bar) listing the game's four original entries plus the port's options. window.cpp detects the
// native Options screen (fixed 640x447 picture probes), owns the input and forwards the original entries to the native menu
// with synthetic pad taps; frontend_ui.cpp draws the screen with the FreeType / pixel-font helpers it already has.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace quickmenu
{
    struct Picture;
}

namespace gameoptions
{
    inline constexpr int kBaseW = 640, kBaseH = 447;
    inline constexpr int kRowCount = 11;

    enum Row
    {
        AudioVideo = 0,
        CheatCodes,
        Locators,
        Vibration,
        Resolution,
        TextMenus,
        ScreenMode,
        Widescreen,
        TextureFilter,
        KeyboardTemplate,
        Back,
        RowCount = kRowCount
    };

    struct Model
    {
        int selected = 0;
        std::string locators = "Off";    // Off / Leader Only / Always On (read from the native menu's screen)
        std::string vibration = "On";    // On / Off
        int scale = 1;                   // 1..4 (PS2_SCALE)
        int sharp = 1;                   // 0 soft, 1 sharp, 2 sharpest (PS2_SHARP_2D)
        int screen = 0;                  // 0 windowed, 1 borderless, 2 fullscreen (PS2_WINDOW_MODE)
        bool widescreen = false;
        int texture_filter = 0;          // 0 normal, 1 force bilinear, 2 point
        int keyboard = 0;                // 0 THDJ, 1 PCSX2
    };

    inline float layout_scale(int w, int h)
    {
        return std::min(static_cast<float>(w) / kBaseW, static_cast<float>(h) / kBaseH);
    }

    inline void layout(int w, int h, float &scale, int &ox, int &oy)
    {
        scale = layout_scale(w, h);
        ox = static_cast<int>(std::lround((w - kBaseW * scale) * 0.5f));
        oy = static_cast<int>(std::lround((h - kBaseH * scale) * 0.5f));
    }

    // Logical y (in the 640x447 picture) of the top of the text of row i: two groups of rows (original entries, port options)
    // with a small separation and the Back row after another gap.
    inline int row_y(int i)
    {
        return 141 + i * 19 + (i >= 4 ? 4 : 0) + (i >= 10 ? 4 : 0);
    }

    inline std::vector<std::string> row_texts(const Model &m)
    {
        static const char *const kSharp[] = {"Soft", "Sharp", "Sharpest"};
        static const char *const kScreen[] = {"Windowed", "Borderless", "Fullscreen"};
        static const char *const kFilter[] = {"Normal", "Force Bilinear", "Point"};
        static const char *const kKeyboard[] = {"THDJ", "PCSX2"};
        return {
            "Audio / Video",
            "Cheat Codes",
            "Locators: " + m.locators,
            "Vibration: " + m.vibration,
            "Resolution: " + std::to_string(std::clamp(m.scale, 1, 4)) + "x",
            std::string("Text & Menus: ") + kSharp[std::clamp(m.sharp, 0, 2)],
            std::string("Screen: ") + kScreen[std::clamp(m.screen, 0, 2)],
            std::string("Widescreen: ") + (m.widescreen ? "Yes" : "No"),
            std::string("Texture Filter: ") + kFilter[std::clamp(m.texture_filter, 0, 2)],
            std::string("Keyboard: ") + kKeyboard[std::clamp(m.keyboard, 0, 1)],
            "Back",
        };
    }

    // The row under a window pixel (x, y), or -1. Same layout as draw().
    inline int hit(const Model &, int width, int height, int x, int y)
    {
        float s;
        int ox, oy;
        layout(width, height, s, ox, oy);
        if (s <= 0.f) return -1;
        const float lx = (static_cast<float>(x) - ox) / s;
        if (lx < 120.f || lx > 520.f) return -1;
        const float ly = (static_cast<float>(y) - oy) / s;
        for (int i = 0; i < kRowCount; ++i)
        {
            const float top = static_cast<float>(row_y(i)) - 2.f;
            if (ly >= top && ly < top + 20.f) return i;
        }
        return -1;
    }

    void draw(const Model &model, int width, int height, quickmenu::Picture &out);
}  // namespace gameoptions
