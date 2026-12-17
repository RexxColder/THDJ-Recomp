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
            candidates.push_back(ps2::os::path(exe_dir) / "savedata" / "settings.json");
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

    bool load_settings(const std::string &path, Settings &out)
    {
        const std::string file = path;  // `path` may be `out.file` itself: keep a copy before resetting `out`
        out = Settings{};
        out.file = file;
        if (file.empty())
        {
            out.problem = "No settings.json: paths y opciones salen de la linea de comandos.";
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
            return false;
        }
        Json root;
        Parser parser(text);
        if (!parser.value(root) || root.type != Json::Type::object)
        {
            out.problem = "settings.json invalido: " + (parser.error.empty() ? std::string("no es un objeto") : parser.error);
            return false;
        }

        const Json *paths = root.find("paths");
        const bool schema2 = paths && paths->type == Json::Type::object && (root.find("schema_version") || root.find("video"));
        if (schema2)
        {
            // Portable deploy (launcher/settings_schema.py, schema v2): paths relative to the deploy root; the live file is
            // savedata/settings.json (the template is launcher/settings.json), one folder below the root.
            std::filesystem::path base = ps2::os::path(file).parent_path();
            if (base.empty()) base = std::filesystem::current_path();
            const std::string folder = ps2::os::utf8(base.filename());
            const std::filesystem::path root_dir = (folder == "savedata" || folder == "launcher") ? base.parent_path() : base;
            out.runtime_dir = ps2::os::utf8(root_dir.lexically_normal());
            out.binary = json_string(paths->find("binary"));
            out.elf = json_string(paths->find("elf"));
            out.disc = json_string(paths->find("disc"));
            out.game_dir = json_string(paths->find("game_dir"));
            out.memcard = json_string(paths->find("memcard"));
            out.load_state = json_string(paths->find("load_state"));
            const Json *video = root.find("video");
            const auto field = [](const Json *obj, const char *key) -> const Json * { return obj ? obj->find(key) : nullptr; };
            const auto text_of = [&](const Json *obj, const char *key) {
                const Json *v = field(obj, key);
                return (v && v->type == Json::Type::string) ? v->text : std::string();
            };
            const auto flag_of = [&](const Json *obj, const char *key) { return json_bool(field(obj, key), false); };
            const auto put = [&](const char *name, const std::string &value) { if (!value.empty()) out.env[name] = value; };
            out.window = json_bool(field(video, "window"), true);
            out.fullscreen = json_bool(field(video, "fullscreen"), false);
            out.widescreen = json_bool(field(video, "widescreen"), false);
            // The environment the launcher would pass: the fields of settings_schema.to_env.
            put("PS2_GPU_HW", text_of(video, "gs") == "software" ? "0" : "1");
            put("PS2_SDL_RENDERER", text_of(video, "present") == "webgpu" ? "0" : "1");
            static const char *const kVideoMap[][2] = {{"present_mode", "PS2_PRESENT_MODE"}, {"frame_latency", "PS2_FRAME_LATENCY"},
                                                       {"present_skip", "PS2_PRESENT_SKIP"}, {"scale", "PS2_SCALE"}, {"sharp_2d", "PS2_SHARP_2D"},
                                                       {"gpu_hw_indep_max", "PS2_GPU_HW_INDEP_MAX"}, {"gpu_hw_switch_min", "PS2_GPU_HW_SWITCH_MIN"},
                                                       {"gpu_hw_cache", "PS2_GPU_HW_CACHE"}};
            for (const auto &m : kVideoMap)
                put(m[1], text_of(video, m[0]));
            if (flag_of(video, "aot2ff8")) put("PS2_VU2FF8_AOT", "1");
            const Json *perf = field(video, "performance");
            put("PS2_EE_SPEED", text_of(perf, "ee_speed"));
            static const char *const kPerfFlags[][2] = {{"no_limit", "PS2_NO_LIMIT"}, {"one_thread", "PS2_ONE_THREAD"}, {"no_wait_word", "PS2_NO_WAIT_WORD"},
                                                        {"tile_thread", "PS2_TILE_THREAD"}, {"gpu_submit_thread", "PS2_GPU_SUBMIT_THREAD"},
                                                        {"no_vu_thread", "PS2_NO_VU_THREAD"}};
            for (const auto &m : kPerfFlags)
                if (flag_of(perf, m[0])) put(m[1], "1");
            out.env["PS2_VU_LIVE"] = flag_of(perf, "vu_live") ? "1" : "0";
            const Json *audio = root.find("audio");
            if (!json_bool(field(audio, "stretch"), true)) put("PS2_AUDIO_STRETCH", "0");
            if (const std::string pace = text_of(audio, "pace"); !pace.empty() && pace != "auto") put("PS2_PACE", pace);
            put("PS2_AUDIO_STRETCH_MAX", text_of(audio, "stretch_max"));
            const Json *ctl = root.find("controllers");
            if (const Json *dz = field(ctl, "deadzone"); dz && dz->type != Json::Type::null_value)
                if (const std::string text = json_scalar(*dz); text != "0" && text != "0.0") put("PS2_PAD_DEADZONE", text);
            if (flag_of(ctl, "log")) put("PS2_PAD_LOG", "1");
            put("PS2_PAD_SCRIPT", text_of(ctl, "script"));
            if (!json_bool(field(ctl, "f1"), true)) put("PS2_NO_F1", "1");
            const Json *log = root.find("logging");
            if (const Json *tr = field(log, "trace"); tr && tr->type == Json::Type::array)
                for (const Json &item : tr->array)
                {
                    if (item.type != Json::Type::string) continue;
                    if (item.text == "dma") put("PS2_TRACE_DMA", "1");
                    else if (item.text == "intc") put("PS2_TRACE_INTC", "1");
                    else if (item.text == "wait_word") put("PS2_TRACE_WAIT_WORD", "1");
                }
            put("PS2_TRACE_DRAWS", text_of(log, "trace_draws"));
            put("PS2_WATCH", text_of(log, "watch"));
            put("PS2_FRAME_LOG", text_of(log, "frame_log"));
            if (flag_of(log, "ee_live_verbose")) put("PS2_EE_LIVE_VERBOSE", "1");
            if (flag_of(log, "log_copy")) put("PS2_LOG_COPY", "1");
            out.env_extra = json_env(field(root.find("advanced"), "env"));
        }
        else
        {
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
        }
        // One run, no profiles: "profiles" / "profile" in an older settings.json are ignored.
        std::fprintf(stderr, "[frontend] settings %s (runtime %s)\n", file.c_str(), out.runtime_dir.c_str());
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

    void apply_environment(const Settings &settings)
    {
        std::map<std::string, std::string> values = settings.env;
        for (const auto &[key, value] : settings.env_extra) values[key] = value;
        for (const auto &[key, value] : values)
            if (!key.empty() && key.find('=') == std::string::npos) ps2::os::set_env(key.c_str(), value);
        std::fprintf(stderr, "[frontend] environment: %zu value(s) applied\n", values.size());
    }

    bool game_present(const Settings &settings)
    {
        std::error_code ec;
        if (settings.elf.empty()) return false;
        if (!std::filesystem::is_regular_file(ps2::os::path(resolved(settings, settings.elf)), ec)) return false;
        if (settings.disc.empty()) return false;
        const std::filesystem::path disc = ps2::os::path(resolved(settings, settings.disc));
        if (std::filesystem::is_directory(disc, ec)) return std::filesystem::is_regular_file(disc / "disc_manifest.tsv", ec);
        return std::filesystem::is_regular_file(disc, ec);
    }

    namespace
    {
        std::string lower_name(std::string s)
        {
            for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        }
        bool iso_like(const std::string &name)
        {
            const auto dot = name.rfind('.');
            if (dot == std::string::npos) return false;
            const std::string ext = lower_name(name.substr(dot + 1));
            return ext == "iso" || ext == "img" || ext == "bin" || ext == "cso" || ext == "chd" || ext == "mdf" || ext == "nrg";
        }
        std::string last_dir_file(const Settings &settings)
        {
            if (settings.runtime_dir.empty()) return std::string();
            return ps2::os::utf8((ps2::os::path(settings.runtime_dir) / "savedata" / "iso_dir.txt").lexically_normal());
        }
        std::string read_last_dir(const Settings &settings)
        {
            const std::string path = last_dir_file(settings);
            if (path.empty()) return std::string();
            std::string out;
            if (std::FILE *f = ps2::os::open(path, "rb"))
            {
                char buffer[4096];
                while (std::fgets(buffer, sizeof buffer, f)) out += buffer;
                std::fclose(f);
            }
            while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
            return out;
        }
        void write_last_dir(const Settings &settings, const std::string &dir)
        {
            const std::string path = last_dir_file(settings);
            if (path.empty()) return;
            std::error_code ec;
            std::filesystem::create_directories(ps2::os::path(path).parent_path(), ec);
            if (std::FILE *f = ps2::os::open(path, "wb"))
            {
                std::fputs(dir.c_str(), f);
                std::fputc('\n', f);
                std::fclose(f);
            }
        }
        void browse_error(MenuState &state, const char *text)
        {
            state.iso_names.clear();
            state.iso_names.push_back("..");
            state.iso_sel = 0;
            state.iso_scroll = 0;
            state.install_message = text;
        }
    }  // namespace

    void browse_refresh(MenuState &state, const Settings &settings)
    {
        state.iso_names.clear();
        state.iso_names.push_back("..");
        std::error_code ec;
        const std::filesystem::path dir = ps2::os::path(state.iso_dir);
        std::vector<std::string> folders, images;
        if (!std::filesystem::is_directory(dir, ec))
        {
            browse_error(state, "No se puede leer la carpeta. Proba con otra.");
            return;
        }
        std::filesystem::directory_iterator it(dir, std::filesystem::directory_options::skip_permission_denied, ec), end;
        for (; !ec && it != end; it.increment(ec))
        {
            const std::string name = ps2::os::utf8(it->path().filename());
            if (name.empty() || name[0] == '.') continue;
            std::error_code ec2;
            if (it->is_directory(ec2)) folders.push_back(name + "/");
            else if (it->is_regular_file(ec2) && iso_like(name)) images.push_back(name);
        }
        const auto by_name = [](const std::string &a, const std::string &b) { return lower_name(a) < lower_name(b); };
        std::sort(folders.begin(), folders.end(), by_name);
        std::sort(images.begin(), images.end(), by_name);
        for (const std::string &f : folders) state.iso_names.push_back(f);
        for (const std::string &f : images) state.iso_names.push_back(f);
        state.iso_sel = std::clamp(state.iso_sel, 0, static_cast<int>(state.iso_names.size()) - 1);
        if (state.iso_sel < state.iso_scroll) state.iso_scroll = state.iso_sel;
        if (state.iso_sel >= state.iso_scroll + kIsoRows) state.iso_scroll = state.iso_sel - kIsoRows + 1;
        std::string message;
        if (folders.empty() && images.empty()) message = "No hay imagenes (.iso, .img, .bin, .cso, .chd) en esta carpeta.";
        else if (images.empty()) message = "No hay imagenes de disco en esta carpeta: entra a otra.";
        state.install_message = message;
        write_last_dir(settings, state.iso_dir);
    }

    std::string browse_selected_path(const MenuState &state)
    {
        if (state.iso_sel < 0 || state.iso_sel >= static_cast<int>(state.iso_names.size())) return std::string();
        const std::string &name = state.iso_names[state.iso_sel];
        if (name == ".." || (!name.empty() && name.back() == '/')) return std::string();
        return ps2::os::utf8((ps2::os::path(state.iso_dir) / ps2::os::path(name)).lexically_normal());
    }

    void init(Settings &settings, MenuState &state)
    {
        const auto env_int = [](const char *name, int fallback, int lo, int hi) {
            const std::string text = ps2::os::env(name);
            if (text.empty()) return fallback;
            return std::clamp(std::atoi(text.c_str()), lo, hi);
        };
        state.window_mode = env_int("PS2_WINDOW_MODE", settings.fullscreen ? 2 : 0, 0, 2);
        state.fullscreen = state.window_mode == 2;
        state.widescreen = settings.widescreen;
        state.scale = env_int("PS2_SCALE", 1, 1, 4);
        if (ps2::os::env("PS2_GPU_HW") == "1") state.scale = 1;  // the card path works at 1x (the runtime ignores PS2_SCALE too)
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
        // No game installed (no boot ELF or no disc): screen 2 asks for the ISO; the installer extracts it to a disc folder.
        state.game_ready = game_present(settings);
        if (!state.game_ready)
        {
            state.screen = 2;
            state.row = 0;
            state.install_state = 0;
            state.install_message.clear();
            state.chosen_iso.clear();
            std::string dir = read_last_dir(settings);
            std::error_code ec;
            if (dir.empty() || !std::filesystem::is_directory(ps2::os::path(dir), ec))
            {
                const std::string home = ps2::os::env("HOME");
                dir = !home.empty() ? home : ps2::os::utf8(std::filesystem::current_path(ec));
            }
            state.iso_dir = dir;
            state.iso_sel = 0;
            state.iso_scroll = 0;
            browse_refresh(state, settings);
            if (const std::string iso = ps2::os::env("PS2_FE_ISO"); !iso.empty()) state.initial_iso = iso;  // test aid
        }
    }

    void move(MenuState &state, int delta)
    {
        if (delta == 0) return;
        if (state.screen == 0) state.selected = (state.selected + delta + 3) % 3;
        else if (state.screen == 2)
        {
            if (state.iso_names.empty() || state.install_state != 0) return;
            state.iso_sel = std::clamp(state.iso_sel + delta, 0, static_cast<int>(state.iso_names.size()) - 1);
            if (state.iso_sel < state.iso_scroll) state.iso_scroll = state.iso_sel;
            if (state.iso_sel >= state.iso_scroll + kIsoRows) state.iso_scroll = state.iso_sel - kIsoRows + 1;
        }
        else state.row = std::clamp(state.row + delta, 0, 6);
    }

    void side(MenuState &state, int delta, const Settings &settings)
    {
        if (state.screen != 1 || delta == 0) return;
        if (state.row == 0)
        {
            state.window_mode = (state.window_mode + (delta > 0 ? 1 : 2)) % 3;
            state.fullscreen = state.window_mode == 2;
            ps2::os::set_env("PS2_WINDOW_MODE", std::to_string(state.window_mode));
            static const char *const kModes[] = {"Ventana", "Sin bordes", "Pantalla completa"};
            state.notice = std::string("Pantalla: ") + kModes[state.window_mode];
        }
        else if (state.row == 1)
        {
            state.widescreen = !state.widescreen;
            state.notice = std::string("Widescreen: ") + (state.widescreen ? "si" : "no");
        }
        else if (state.row == 2)
        {
            if (ps2::os::env("PS2_GPU_HW") == "1")
            {
                state.scale = 1;
                ps2::os::set_env("PS2_SCALE", "1");
                state.notice = "Resolucion: 1x fija (el card path PS2_GPU_HW=1 trabaja a 1x)";
            }
            else
            {
                state.scale = (state.scale - 1 + (delta > 0 ? 1 : 3) + 4) % 4 + 1;
                ps2::os::set_env("PS2_SCALE", std::to_string(state.scale));
                state.notice = "Resolucion: " + std::to_string(state.scale) + "x (se aplica al iniciar el juego)";
            }
        }
        else if (state.row == 3)
        {
            state.sharp = (state.sharp + (delta > 0 ? 1 : 2)) % 3;
            ps2::os::set_env("PS2_SHARP_2D", std::to_string(state.sharp));
            static const char *const kSharp[] = {"Suave", "Nitido", "Nitido max"};
            state.notice = std::string("Texto y menus: ") + kSharp[state.sharp];
        }
        else if (state.row == 4)
        {
            state.tex_filter = (state.tex_filter + (delta > 0 ? 1 : 2)) % 3;
            ps2::os::set_env("PS2_BILINEAR", state.tex_filter == 2 ? "0" : "1");
            ps2::os::set_env("PS2_FORCE_BILINEAR", state.tex_filter == 1 ? "1" : "0");
            static const char *const kFilter[] = {"Normal", "Forzar bilinear", "Point"};
            state.notice = std::string("Filtro de texturas: ") + kFilter[state.tex_filter];
        }
        else if (state.row == 5)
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
        if (state.screen == 2)
        {
            if (state.install_state != 0 || state.iso_names.empty()) return Action::none;
            const std::string &name = state.iso_names[state.iso_sel];
            const std::filesystem::path cur = ps2::os::path(state.iso_dir);
            if (name == "..")
            {
                const std::filesystem::path up = cur.parent_path();
                if (!up.empty() && up != cur)
                {
                    state.iso_dir = ps2::os::utf8(up);
                    state.iso_sel = 0;
                    state.iso_scroll = 0;
                    browse_refresh(state, settings);
                }
                return Action::none;
            }
            if (!name.empty() && name.back() == '/')
            {
                state.iso_dir = ps2::os::utf8((cur / name.substr(0, name.size() - 1)).lexically_normal());
                state.iso_sel = 0;
                state.iso_scroll = 0;
                browse_refresh(state, settings);
                return Action::none;
            }
            state.chosen_iso = ps2::os::utf8((cur / name).lexically_normal());
            state.install_message = "Instalando " + name + "...";
            return Action::install;
        }
        if (state.row == 6)
        {
            state.screen = 0;
            return Action::none;
        }
        side(state, 1, settings);
        return Action::none;
    }

    bool back(MenuState &state, const Settings &settings)
    {
        if (state.screen == 1)
        {
            state.screen = 0;
            state.row = 0;
            return true;
        }
        if (state.screen == 2)
        {
            if (state.install_state != 0) return true;  // installing: stay
            const std::filesystem::path cur = ps2::os::path(state.iso_dir);
            const std::filesystem::path up = cur.parent_path();
            if (!up.empty() && up != cur)
            {
                state.iso_dir = ps2::os::utf8(up);
                state.iso_sel = 0;
                state.iso_scroll = 0;
                browse_refresh(state, settings);
                return true;
            }
            if (!state.game_ready) return false;  // no game yet and at the root: leave
            state.screen = 0;
            state.selected = 0;
            return true;
        }
        return false;
    }

    int hit(const MenuState &state, int x, int y)
    {
        for (int i = 0; i < state.hit_count && i < 7; ++i)
            if (x >= state.hit_x[i] && x < state.hit_x[i] + state.hit_w[i] && y >= state.hit_y[i] && y < state.hit_y[i] + state.hit_h[i])
                return i;
        return -1;
    }
}  // namespace frontend
