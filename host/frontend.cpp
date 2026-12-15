#include "frontend.hpp"

#include "quickmenu.hpp"
#include "ps2/os.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <map>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace frontend
{
    namespace
    {
        // ---- settings.json (a small JSON reader: the launcher writes plain JSON and we only read it) ----
        struct Json
        {
            enum class Type
            {
                null_value,
                boolean,
                number,
                string,
                object,
                array
            } type = Type::null_value;
            bool boolean = false;
            double number = 0.0;
            std::string text;
            std::map<std::string, Json> object;
            std::vector<Json> array;

            const Json *find(const std::string &key) const
            {
                const auto it = object.find(key);
                return it == object.end() ? nullptr : &it->second;
            }
        };

        struct Parser
        {
            const std::string &text;
            std::size_t pos = 0;
            std::string error;

            explicit Parser(const std::string &source) : text(source) {}

            bool fail(const char *why)
            {
                if (error.empty()) error = std::string(why) + " at byte " + std::to_string(pos);
                return false;
            }
            void skip()
            {
                while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\n' || text[pos] == '\r')) ++pos;
            }
            bool eat(char c)
            {
                skip();
                if (pos < text.size() && text[pos] == c)
                {
                    ++pos;
                    return true;
                }
                return false;
            }
            bool value(Json &out)
            {
                skip();
                if (pos >= text.size()) return fail("unexpected end");
                const char c = text[pos];
                if (c == '{') return object_value(out);
                if (c == '[') return array_value(out);
                if (c == '"')
                {
                    out.type = Json::Type::string;
                    return string_value(out.text);
                }
                if (c == 't' || c == 'f') return boolean_value(out);
                if (c == 'n') return null_value(out);
                if (c == '-' || (c >= '0' && c <= '9')) return number_value(out);
                return fail("unexpected character");
            }
            bool string_value(std::string &out)
            {
                skip();
                if (pos >= text.size() || text[pos] != '"') return fail("string expected");
                ++pos;
                out.clear();
                while (pos < text.size())
                {
                    const unsigned char c = static_cast<unsigned char>(text[pos++]);
                    if (c == '"') return true;
                    if (c != '\\')
                    {
                        out.push_back(static_cast<char>(c));
                        continue;
                    }
                    if (pos >= text.size()) return fail("escape at end");
                    const char e = text[pos++];
                    switch (e)
                    {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u':
                    {
                        if (pos + 4 > text.size()) return fail("short \\u escape");
                        unsigned value = 0;
                        for (int i = 0; i < 4; ++i)
                        {
                            const char h = text[pos++];
                            value <<= 4;
                            if (h >= '0' && h <= '9') value |= static_cast<unsigned>(h - '0');
                            else if (h >= 'a' && h <= 'f') value |= static_cast<unsigned>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') value |= static_cast<unsigned>(h - 'A' + 10);
                            else return fail("bad \\u escape");
                        }
                        // a UTF-16 surrogate pair, else one BMP code point, as UTF-8
                        if (value >= 0xD800 && value <= 0xDBFF && pos + 6 <= text.size() && text[pos] == '\\' && text[pos + 1] == 'u')
                        {
                            pos += 2;
                            unsigned low = 0;
                            for (int i = 0; i < 4; ++i)
                            {
                                const char h = text[pos++];
                                low <<= 4;
                                if (h >= '0' && h <= '9') low |= static_cast<unsigned>(h - '0');
                                else if (h >= 'a' && h <= 'f') low |= static_cast<unsigned>(h - 'a' + 10);
                                else if (h >= 'A' && h <= 'F') low |= static_cast<unsigned>(h - 'A' + 10);
                                else return fail("bad \\u escape");
                            }
                            if (low >= 0xDC00 && low <= 0xDFFF) value = 0x10000 + ((value - 0xD800) << 10) + (low - 0xDC00);
                        }
                        if (value < 0x80)
                            out.push_back(static_cast<char>(value));
                        else if (value < 0x800)
                        {
                            out.push_back(static_cast<char>(0xC0 | (value >> 6)));
                            out.push_back(static_cast<char>(0x80 | (value & 0x3F)));
                        }
                        else if (value < 0x10000)
                        {
                            out.push_back(static_cast<char>(0xE0 | (value >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((value >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (value & 0x3F)));
                        }
                        else
                        {
                            out.push_back(static_cast<char>(0xF0 | (value >> 18)));
                            out.push_back(static_cast<char>(0x80 | ((value >> 12) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | ((value >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (value & 0x3F)));
                        }
                        break;
                    }
                    default: return fail("unknown escape");
                    }
                }
                return fail("unterminated string");
            }
            bool number_value(Json &out)
            {
                const std::size_t start = pos;
                if (pos < text.size() && text[pos] == '-') ++pos;
                while (pos < text.size() && ((text[pos] >= '0' && text[pos] <= '9') || text[pos] == '.' || text[pos] == 'e' ||
                                             text[pos] == 'E' || text[pos] == '+' || text[pos] == '-'))
                    ++pos;
                if (pos == start) return fail("number expected");
                out.type = Json::Type::number;
                out.number = std::strtod(text.substr(start, pos - start).c_str(), nullptr);
                return true;
            }
            bool literal(const char *word)
            {
                const std::size_t n = std::char_traits<char>::length(word);
                if (text.compare(pos, n, word) != 0) return fail("literal expected");
                pos += n;
                return true;
            }
            bool boolean_value(Json &out)
            {
                out.type = Json::Type::boolean;
                if (text[pos] == 't')
                {
                    out.boolean = true;
                    return literal("true");
                }
                out.boolean = false;
                return literal("false");
            }
            bool null_value(Json &out)
            {
                out.type = Json::Type::null_value;
                return literal("null");
            }
            bool object_value(Json &out)
            {
                out.type = Json::Type::object;
                if (!eat('{')) return fail("{ expected");
                skip();
                if (eat('}')) return true;
                for (;;)
                {
                    std::string key;
                    if (!string_value(key)) return false;
                    if (!eat(':')) return fail(": expected");
                    Json item;
                    if (!value(item)) return false;
                    out.object[std::move(key)] = std::move(item);
                    skip();
                    if (eat('}')) return true;
                    if (!eat(',')) return fail(", or } expected");
                }
            }
            bool array_value(Json &out)
            {
                out.type = Json::Type::array;
                if (!eat('[')) return fail("[ expected");
                skip();
                if (eat(']')) return true;
                for (;;)
                {
                    Json item;
                    if (!value(item)) return false;
                    out.array.push_back(std::move(item));
                    skip();
                    if (eat(']')) return true;
                    if (!eat(',')) return fail(", or ] expected");
                }
            }
        };

        std::string json_string(const Json *j)
        {
            return j && j->type == Json::Type::string ? j->text : std::string();
        }
        bool json_bool(const Json *j, bool fallback)
        {
            if (!j) return fallback;
            if (j->type == Json::Type::boolean) return j->boolean;
            if (j->type == Json::Type::string) return j->text == "1" || j->text == "true" || j->text == "on";
            if (j->type == Json::Type::number) return j->number != 0.0;
            return fallback;
        }
        std::string json_scalar(const Json &j)
        {
            switch (j.type)
            {
            case Json::Type::string: return j.text;
            case Json::Type::boolean: return j.boolean ? "1" : "0";
            case Json::Type::number:
            {
                char text[40];
                if (j.number == std::floor(j.number) && std::fabs(j.number) < 1e15)
                    std::snprintf(text, sizeof text, "%.0f", j.number);
                else
                    std::snprintf(text, sizeof text, "%g", j.number);
                return text;
            }
            default: return std::string();
            }
        }
        std::map<std::string, std::string> json_env(const Json *j)
        {
            std::map<std::string, std::string> out;
            if (!j || j->type != Json::Type::object) return out;
            for (const auto &[key, value] : j->object)
                if (!key.empty()) out[key] = json_scalar(value);
            return out;
        }
    }  // namespace

    std::string executable_dir()
    {
        std::error_code error;
#ifdef _WIN32
        wchar_t buffer[32768];
        const DWORD n = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
        if (n > 0 && n < std::size(buffer)) return ps2::os::utf8(std::filesystem::path(buffer).parent_path());
#elif defined(__linux__)
        const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", error);
        if (!error) return ps2::os::utf8(self.parent_path());
#endif
        return ps2::os::utf8(std::filesystem::absolute(ps2::os::path("."), error));
    }

    std::string find_settings(const std::string &exe_dir, const std::string &explicit_file)
    {
        std::error_code error;
        const auto regular = [&](const std::filesystem::path &p) { return std::filesystem::is_regular_file(p, error); };
        if (!explicit_file.empty())
        {
            std::filesystem::path p = ps2::os::path(explicit_file);
            if (p.is_relative()) p = std::filesystem::current_path(error) / p;
            return ps2::os::utf8(p.lexically_normal());
        }
        if (const std::string env = ps2::os::env("PS2_FRONTEND_SETTINGS"); !env.empty())
        {
            std::filesystem::path p = ps2::os::path(env);
            if (p.is_relative()) p = std::filesystem::current_path(error) / p;
            return ps2::os::utf8(p.lexically_normal());
        }
        std::vector<std::filesystem::path> candidates;
        if (!exe_dir.empty())
        {
            candidates.push_back(ps2::os::path(exe_dir) / "settings.json");
            candidates.push_back(ps2::os::path(exe_dir) / "launcher" / "settings.json");
        }
        const std::filesystem::path cwd = std::filesystem::current_path(error);
        candidates.push_back(cwd / "settings.json");
        candidates.push_back(cwd / "launcher" / "settings.json");
        for (const auto &p : candidates)
            if (regular(p)) return ps2::os::utf8(p);
        return std::string();
    }

    bool load_settings(const std::string &file, Settings &out)
    {
        out = Settings{};
        out.file = file;
        if (file.empty())
        {
            out.problem = "No settings.json: paths y opciones salen de la linea de comandos.";
            out.profiles["default"] = {};
            return false;
        }
        std::string text;
        if (std::FILE *f = ps2::os::open(file, "rb"))
        {
            char buffer[8192];
            std::size_t n;
            while ((n = std::fread(buffer, 1, sizeof buffer, f)) > 0) text.append(buffer, n);
            std::fclose(f);
        }
        else
        {
            out.problem = "No se pudo leer " + file;
            out.profiles["default"] = {};
            return false;
        }
        Json root;
        Parser parser(text);
        if (!parser.value(root) || root.type != Json::Type::object)
        {
            out.problem = "settings.json invalido: " + (parser.error.empty() ? std::string("no es un objeto") : parser.error);
            out.profiles["default"] = {};
            return false;
        }

        std::filesystem::path base = ps2::os::path(file).parent_path();
        if (base.empty()) base = std::filesystem::current_path();
        const std::string raw_runtime = json_string(root.find("runtime_dir"));
        if (raw_runtime.empty())
            out.runtime_dir = ps2::os::utf8(base);
        else
        {
            std::filesystem::path p = ps2::os::path(raw_runtime);
            if (p.is_relative()) p = base / p;
            out.runtime_dir = ps2::os::utf8(p.lexically_normal());
        }
        out.binary = json_string(root.find("binary"));
        out.elf = json_string(root.find("elf"));
        out.disc = json_string(root.find("disc"));
        out.game_dir = json_string(root.find("game_dir"));
        out.memcard = json_string(root.find("memcard"));
        out.load_state = json_string(root.find("load_state"));
        out.window = json_bool(root.find("window"), true);
        out.fullscreen = json_bool(root.find("fullscreen"), false);
        out.widescreen = json_bool(root.find("widescreen"), false);
        out.env = json_env(root.find("env"));
        out.env_extra = json_env(root.find("env_extra"));
        if (const Json *profiles = root.find("profiles"); profiles && profiles->type == Json::Type::object)
            for (const auto &[name, value] : profiles->object)
                if (value.type == Json::Type::object)
                {
                    std::map<std::string, std::string> values;
                    for (const auto &[key, item] : value.object)
                        if (!key.empty()) values[key] = json_scalar(item);
                    out.profiles[name] = std::move(values);
                }
        out.profile = json_string(root.find("profile"));
        if (out.profile.empty()) out.profile = "default";
        out.profiles["default"];  // it is always offered, even when the file has no profiles at all
        if (!out.profiles.count(out.profile)) out.profile = "default";
        std::fprintf(stderr, "[frontend] settings %s (runtime %s, profile %s)\n", file.c_str(), out.runtime_dir.c_str(), out.profile.c_str());
        return true;
    }

    std::string resolved(const Settings &settings, const std::string &path)
    {
        if (path.empty()) return std::string();
        std::error_code error;
        std::filesystem::path p = ps2::os::path(path);
        if (p.is_absolute()) return ps2::os::utf8(p.lexically_normal());
        const std::filesystem::path base = settings.runtime_dir.empty() ? std::filesystem::current_path(error) : ps2::os::path(settings.runtime_dir);
        return ps2::os::utf8((base / p).lexically_normal());
    }

    void apply_environment(const Settings &settings, const std::string &profile)
    {
        std::map<std::string, std::string> values = settings.env;
        if (const auto it = settings.profiles.find(profile); it != settings.profiles.end())
            for (const auto &[key, value] : it->second) values[key] = value;
        for (const auto &[key, value] : settings.env_extra) values[key] = value;
        for (const auto &[key, value] : values)
            if (!key.empty() && key.find('=') == std::string::npos) ps2::os::set_env(key.c_str(), value);
        std::fprintf(stderr, "[frontend] profile %s: %zu environment value(s) applied\n", profile.c_str(), values.size());
    }

    void init(Settings &settings, MenuState &state)
    {
        state.profile_names.clear();
        if (settings.profiles.count("default")) state.profile_names.push_back("default");
        for (const auto &[name, values] : settings.profiles)
            if (name != "default") state.profile_names.push_back(name);
        if (state.profile_names.empty()) state.profile_names.push_back("default");
        state.profile = 0;
        for (std::size_t i = 0; i < state.profile_names.size(); ++i)
            if (state.profile_names[i] == settings.profile) state.profile = static_cast<int>(i);
        const auto env_int = [](const char *name, int fallback, int lo, int hi) {
            const std::string text = ps2::os::env(name);
            if (text.empty()) return fallback;
            return std::clamp(std::atoi(text.c_str()), lo, hi);
        };
        state.window_mode = env_int("PS2_WINDOW_MODE", settings.fullscreen ? 2 : 0, 0, 2);
        state.fullscreen = state.window_mode == 2;
        state.widescreen = settings.widescreen;
        state.scale = env_int("PS2_SCALE", 1, 1, 4);
        state.sharp = env_int("PS2_SHARP_2D", 1, 0, 2);
        const std::string bil = ps2::os::env("PS2_BILINEAR"), force = ps2::os::env("PS2_FORCE_BILINEAR");
        state.tex_filter = (!bil.empty() && bil == "0") ? 2 : (!force.empty() && force != "0") ? 1 : 0;
        if (std::string screen = ps2::os::env("PS2_FE_SCREEN"); screen == "settings" || screen == "1")
        {
            state.screen = 1;
            state.row = 0;
        }
        if (!settings.problem.empty()) state.notice = settings.problem;
        else if (settings.file.empty()) state.notice = "Sin settings.json: se usan los argumentos de la linea de comandos.";
        else state.notice.clear();
    }

    void move(MenuState &state, int delta)
    {
        if (delta == 0) return;
        if (state.screen == 0) state.selected = (state.selected + delta + 3) % 3;
        else state.row = std::clamp(state.row + delta, 0, 7);
    }

    void side(MenuState &state, int delta, const Settings &settings)
    {
        if (state.screen != 1 || delta == 0) return;
        if (state.row == 0 && !state.profile_names.empty())
        {
            const int count = static_cast<int>(state.profile_names.size());
            state.profile = (state.profile + delta + count) % count;
            apply_environment(settings, state.profile_names[state.profile]);
            state.notice = "Perfil aplicado a este arranque: " + state.profile_names[state.profile];
        }
        else if (state.row == 1)
        {
            state.window_mode = (state.window_mode + (delta > 0 ? 1 : 2)) % 3;
            state.fullscreen = state.window_mode == 2;
            ps2::os::set_env("PS2_WINDOW_MODE", std::to_string(state.window_mode));
            static const char *const kModes[] = {"Ventana", "Sin bordes", "Pantalla completa"};
            state.notice = std::string("Pantalla: ") + kModes[state.window_mode];
        }
        else if (state.row == 2)
        {
            state.widescreen = !state.widescreen;
            state.notice = std::string("Widescreen: ") + (state.widescreen ? "si" : "no");
        }
        else if (state.row == 3)
        {
            state.scale = (state.scale - 1 + (delta > 0 ? 1 : 3) + 4) % 4 + 1;
            ps2::os::set_env("PS2_SCALE", std::to_string(state.scale));
            state.notice = "Resolucion: " + std::to_string(state.scale) + "x (se aplica al iniciar el juego)";
        }
        else if (state.row == 4)
        {
            state.sharp = (state.sharp + (delta > 0 ? 1 : 2)) % 3;
            ps2::os::set_env("PS2_SHARP_2D", std::to_string(state.sharp));
            static const char *const kSharp[] = {"Suave", "Nitido", "Nitido max"};
            state.notice = std::string("Texto y menus: ") + kSharp[state.sharp];
        }
        else if (state.row == 5)
        {
            state.tex_filter = (state.tex_filter + (delta > 0 ? 1 : 2)) % 3;
            ps2::os::set_env("PS2_BILINEAR", state.tex_filter == 2 ? "0" : "1");
            ps2::os::set_env("PS2_FORCE_BILINEAR", state.tex_filter == 1 ? "1" : "0");
            static const char *const kFilter[] = {"Normal", "Forzar bilinear", "Point"};
            state.notice = std::string("Filtro de texturas: ") + kFilter[state.tex_filter];
        }
        else if (state.row == 6)
        {
            if (state.key_template == 2) state.key_template = delta > 0 ? 0 : 1;  // custom -> THDJ / PCSX2
            else state.key_template = 1 - state.key_template;
            static const char *const kTemplates[] = {"THDJ", "PCSX2", "Personalizado"};
            state.notice = std::string("Teclado (mando): ") + kTemplates[state.key_template] + " (escrito en keys.ini)";
        }
    }

    Action confirm(MenuState &state, const Settings &settings)
    {
        if (state.screen == 0)
        {
            if (state.selected == 0) return Action::play;
            if (state.selected == 1)
            {
                state.screen = 1;
                state.row = 0;
                return Action::none;
            }
            return Action::quit;
        }
        if (state.row == 7)
        {
            state.screen = 0;
            return Action::none;
        }
        if (state.row == 0)
        {
            // Enter on the profile row cycles it, as left/right does: the same thing with one key.
            side(state, 1, settings);
            return Action::none;
        }
        side(state, 1, settings);
        return Action::none;
    }

    bool back(MenuState &state)
    {
        if (state.screen == 1)
        {
            state.screen = 0;
            state.row = 0;
            return true;
        }
        return false;
    }

    int hit(const MenuState &state, int x, int y)
    {
        for (int i = 0; i < state.hit_count && i < 8; ++i)
            if (x >= state.hit_x[i] && x < state.hit_x[i] + state.hit_w[i] && y >= state.hit_y[i] && y < state.hit_y[i] + state.hit_h[i])
                return i;
        return -1;
    }
}  // namespace frontend
