#pragma once

// The runner's own front-end: the first screen of a windowed ps2run (--frontend), drawn in the same SDL window the game will use.
// It reads the launcher's settings.json (paths, window, environment, profiles), and on PLAY the game boots in this very window and
// process: no second ps2run, no second window. Nothing here runs unless --frontend is given.
//
// The drawing uses the local PNG reader for the logo and FreeType for smooth text when it is available; without FreeType it
// falls back to the quick menu's built-in font (host/quickmenu.cpp), so the front-end still works on a build whose only UI
// toolkit is SDL2. The GTK4 launcher stays the place for every setting this screen does not show.

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace quickmenu
{
    struct Picture;
}

namespace frontend
{
    // settings.json, as the GTK4 launcher writes it. Relative paths are resolved against runtime_dir, which itself is resolved
    // against the settings file's folder: the deploy's launcher/settings.json has runtime_dir ".." and paths "data/...".
    struct Settings
    {
        std::string file;     // the settings.json read ("" when none was found)
        std::string problem;  // why it could not be read, shown at the bottom of the front-end
        std::string runtime_dir;
        std::string binary;
        std::string elf, disc, game_dir, memcard, load_state;
        bool window = true, fullscreen = false, widescreen = false;
        std::map<std::string, std::string> env;        // "env"
        std::map<std::string, std::string> env_extra;  // "env_extra"
        std::map<std::string, std::map<std::string, std::string>> profiles;
        std::string profile = "default";
    };

    // The program's own folder (/proc/self/exe on Linux, GetModuleFileNameW on Windows), for the default settings.json lookup.
    std::string executable_dir();

    // --settings <file> when given (relative to the current folder), else PS2_FRONTEND_SETTINGS, else settings.json beside the
    // program, else launcher/settings.json beside it (the deploy layout), else settings.json in the current folder. Empty when none.
    std::string find_settings(const std::string &exe_dir, const std::string &explicit_file);

    // Reads the file. On a parse or read error returns false and fills Settings::problem (Settings::file is still set).
    bool load_settings(const std::string &file, Settings &out);

    // An absolute path for a value of settings.json: unchanged when absolute, else under runtime_dir.
    std::string resolved(const Settings &settings, const std::string &path);

    // The environment the launcher would pass to ps2run: "env", then profiles[profile], then "env_extra", in that order.
    // Applied to this process (ps2::os::set_env), so the runtime reads it exactly as if the launcher had started ps2run with it.
    void apply_environment(const Settings &settings, const std::string &profile);

    struct MenuState
    {
        int screen = 0;    // 0 = main (Jugar / Configuracion / Salir), 1 = settings
        int selected = 0;  // main: 0 Jugar, 1 Configuracion, 2 Salir
        int row = 0;       // settings: 0 perfil, 1 pantalla, 2 widescreen, 3 resolucion, 4 texto y menus, 5 filtro de texturas, 6 teclado, 7 volver
        int profile = 0;
        bool fullscreen = false;
        bool widescreen = false;
        int window_mode = 0; // 0 ventana, 1 sin bordes, 2 pantalla completa (PS2_WINDOW_MODE)
        int scale = 1;       // 1..4 (PS2_SCALE)
        int sharp = 1;       // 0 suave, 1 nitido, 2 nitido max (PS2_SHARP_2D)
        int tex_filter = 0;  // 0 normal, 1 forzar bilinear, 2 point (PS2_BILINEAR / PS2_FORCE_BILINEAR)
        int key_template = 0; // 0 THDJ, 1 PCSX2, 2 personalizado (detectado de keys.ini por window.cpp)
        std::vector<std::string> profile_names;
        std::string notice;  // the last change ("Perfil: hardware") or the settings problem
        // Where the last drawing put the rows, in window pixels, for the mouse. hit_kind: 0 main, 1 settings.
        int hit_kind = 0, hit_count = 0;
        int hit_x[8] = {}, hit_y[8] = {}, hit_w[8] = {}, hit_h[8] = {};
    };

    enum class Action
    {
        none,
        play,
        quit
    };

    void init(Settings &settings, MenuState &state);

    // The whole window as a picture (out.x = out.y = 0; out.width x out.height = window pixels), and the rows' rectangles in
    // state for hit().
    void draw(const Settings &settings, MenuState &state, int width, int height, quickmenu::Picture &out);

    void move(MenuState &state, int delta);  // up (-1) / down (+1)
    // left (-1) / right (+1): cycles the profile on its row, toggles the two switches on theirs (and applies the profile's env).
    void side(MenuState &state, int delta, const Settings &settings);
    Action confirm(MenuState &state, const Settings &settings);
    bool back(MenuState &state);  // true when the key was used (settings -> main)
    int hit(const MenuState &state, int x, int y);  // the row under the pointer, or -1
}
