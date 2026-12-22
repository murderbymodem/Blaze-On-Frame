// The installer's window: pick the disc image, set the game up, add it to Steam.
// usage: gui <kit folder> <folder of the game> <font.bin>
//
// Works with a mouse, a headset's pointer, a keyboard and a game controller. The
// work itself is done by build_game.py and steam_library.py in the kit.
#include <SDL.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr int kWidth = 1280, kHeight = 800, kMargin = 72;
struct Colour { std::uint8_t r, g, b; };
constexpr Colour kBack{16, 18, 26}, kPanel{30, 34, 47}, kFocus{54, 62, 88}, kText{236, 238, 244}, kQuiet{158, 166, 186}, kAccent{255, 74, 104}, kGood{112, 214, 150}, kInk{20, 8, 12};

SDL_Window *g_window = nullptr;
SDL_Renderer *g_draw = nullptr;
std::string g_kit, g_game;

void fill(int x, int y, int w, int h, Colour c) {
    SDL_SetRenderDrawColor(g_draw, c.r, c.g, c.b, 255);
    const SDL_Rect r{x, y, w, h};
    SDL_RenderFillRect(g_draw, &r);
}

// --- letters (make_font.py)

struct Letter { std::int16_t x, y, w, h, left, top, advance; };
struct Size {
    int size = 0, line = 0;
    std::map<std::uint32_t, Letter> letters;
    SDL_Texture *picture = nullptr;
};
std::vector<Size> g_sizes;

bool load_font(const char *path) {
    std::ifstream in(path, std::ios::binary);
    const std::string data((std::istreambuf_iterator<char>(in)), {});
    std::size_t at = 0;
    const auto word = [&] {
        std::uint16_t v = 0;
        if (at + 2 <= data.size()) std::memcpy(&v, &data[at], 2);
        at += 2;
        return v;
    };
    const int sizes = word(), count = word();
    std::vector<std::uint32_t> codes;
    for (int i = 0; i < count; ++i) codes.push_back(word());
    for (int n = 0; n < sizes; ++n) {
        Size s;
        s.size = word();
        s.line = word();
        const int w = word(), h = word();
        for (const std::uint32_t c : codes) {
            std::int16_t v[7];
            for (auto &x : v) x = static_cast<std::int16_t>(word());
            s.letters[c] = {v[0], v[1], v[2], v[3], v[4], v[5], v[6]};
        }
        const std::size_t area = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
        if (at + area > data.size() || !area) return false;
        std::vector<std::uint32_t> pixels(area);
        for (std::size_t i = 0; i < area; ++i) pixels[i] = 0x00FFFFFFu | (static_cast<std::uint32_t>(static_cast<std::uint8_t>(data[at + i])) << 24);
        at += area;
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
        s.picture = SDL_CreateTexture(g_draw, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
        if (!s.picture) return false;
        SDL_UpdateTexture(s.picture, nullptr, pixels.data(), w * 4);
        SDL_SetTextureBlendMode(s.picture, SDL_BLENDMODE_BLEND);
        g_sizes.push_back(std::move(s));
    }
    return !g_sizes.empty();
}

std::vector<std::uint32_t> codes(const std::string &text) {
    std::vector<std::uint32_t> out;
    for (std::size_t i = 0; i < text.size();) {
        const auto b = static_cast<std::uint8_t>(text[i]);
        const int more = b < 0x80 ? 0 : b >= 0xF0 ? 3 : b >= 0xE0 ? 2 : b >= 0xC0 ? 1 : 0;
        std::uint32_t c = more == 3 ? b & 7u : more == 2 ? b & 15u : more == 1 ? b & 31u : b;
        for (int k = 1; k <= more && i + static_cast<std::size_t>(k) < text.size(); ++k) c = (c << 6) | (static_cast<std::uint8_t>(text[i + static_cast<std::size_t>(k)]) & 63u);
        out.push_back(c);
        i += static_cast<std::size_t>(more) + 1;
    }
    return out;
}
const Size &sized(int px) {
    for (const Size &s : g_sizes)
        if (s.size >= px * 2) return s;
    return g_sizes.back();
}
const Letter &letter(const Size &s, std::uint32_t c) {
    const auto it = s.letters.find(c);
    return it != s.letters.end() ? it->second : s.letters.at('?');
}
float width(const std::string &text, int px) {
    const Size &s = sized(px);
    int w = 0;
    for (const auto c : codes(text)) w += letter(s, c).advance;
    return static_cast<float>(w * px) / static_cast<float>(s.size);
}
void write(const std::string &text, float x, float y, int px, Colour colour) {
    const Size &s = sized(px);
    const float k = static_cast<float>(px) / static_cast<float>(s.size);
    SDL_SetTextureColorMod(s.picture, colour.r, colour.g, colour.b);
    for (const auto c : codes(text)) {
        const Letter &l = letter(s, c);
        const SDL_Rect from{l.x, l.y, l.w, l.h};
        const SDL_FRect to{x + static_cast<float>(l.left) * k, y + static_cast<float>(l.top) * k, static_cast<float>(l.w) * k, static_cast<float>(l.h) * k};
        if (l.w && l.h) SDL_RenderCopyF(g_draw, s.picture, &from, &to);
        x += static_cast<float>(l.advance) * k;
    }
}
// Shortened in the middle if it is too long, so that the end of a file's name stays.
std::string fitted(const std::string &text, int px, float room) {
    if (width(text, px) <= room) return text;
    std::size_t keep = text.size();
    const auto edge = [&](std::size_t i) { return i >= text.size() || (static_cast<std::uint8_t>(text[i]) & 0xC0) != 0x80; };
    while (keep > 8) {
        --keep;
        std::size_t front = keep / 2, back = text.size() - (keep - keep / 2);
        while (!edge(front)) --front;
        while (!edge(back)) ++back;
        const std::string shorter = text.substr(0, front) + "…" + text.substr(back);
        if (width(shorter, px) <= room) return shorter;
    }
    return text.substr(0, 8);
}
float paragraph(const std::string &text, float x, float y, int px, Colour colour, float room) {
    std::string line;
    const float step = static_cast<float>(px) * 1.4f;
    const auto flush = [&] {
        write(line, x, y, px, colour);
        y += step;
        line.clear();
    };
    std::string word;
    const auto add = [&] {
        if (!line.empty() && width(line + " " + word, px) > room) flush();
        line += (line.empty() ? "" : " ") + fitted(word, px, room);
        word.clear();
    };
    for (const char c : text) {
        if (c == ' ' || c == '\n') {
            add();
            if (c == '\n') flush();
        } else {
            word += c;
        }
    }
    add();
    flush();
    return y;
}

// --- programs that do the work

struct Job {
    pid_t pid = 0;
    int out = -1;
    std::string rest;
    bool open = false;

    bool start(const std::vector<std::string> &command) {
        int ends[2];
        if (pipe2(ends, O_CLOEXEC) != 0) return false;
        fs::create_directories(g_game + "/logs");
        const int log = ::open((g_game + "/logs/setup.txt").c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
        std::vector<char *> words;
        for (const auto &w : command) words.push_back(const_cast<char *>(w.c_str()));
        words.push_back(nullptr);
        pid = fork();
        if (pid == 0) {
            setpgid(0, 0);
            dup2(ends[1], 1);
            if (log >= 0) dup2(log, 2);
            execvp(words[0], words.data());
            _exit(127);
        }
        close(ends[1]);
        if (log >= 0) close(log);
        out = ends[0];
        fcntl(out, F_SETFL, O_NONBLOCK);
        rest.clear();
        open = pid > 0;
        return open;
    }
    // Its new lines. False once it has ended; `code` is what it ended with.
    bool read(std::vector<std::string> &lines, int &code) {
        char buffer[4096];
        ssize_t n;
        while ((n = ::read(out, buffer, sizeof buffer)) > 0) rest.append(buffer, static_cast<std::size_t>(n));
        for (std::size_t end; (end = rest.find('\n')) != std::string::npos; rest.erase(0, end + 1)) lines.push_back(rest.substr(0, end));
        if (n != 0) return true;  // nothing now, but it is still open
        int status = 0;
        waitpid(pid, &status, 0);
        close(out);
        open = false;
        code = WIFEXITED(status) ? WEXITSTATUS(status) : 128;
        return false;
    }
    void stop() const {
        if (open) kill(pid, SIGTERM);
    }
};

std::vector<std::string> python(const std::string &script, std::initializer_list<std::string> more) {
    std::vector<std::string> c{"python3", "-I", g_kit + "/" + script};
    c.insert(c.end(), more);
    return c;
}

// Runs a quick one to its end.
int run(const std::vector<std::string> &command, std::vector<std::string> &lines) {
    Job job;
    int code = 127;
    if (!job.start(command)) return code;
    while (job.read(lines, code)) SDL_Delay(10);
    return code;
}
std::string word_of(const std::vector<std::string> &lines, const char *start) {
    for (const auto &l : lines)
        if (l.rfind(start, 0) == 0) return l.substr(std::strlen(start));
    return {};
}

// --- files

std::string lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
bool is_disc(const fs::path &p) {
    const std::string e = lower(p.extension().string());
    return e == ".iso" || e == ".bin" || e == ".cue" || e == ".img";
}
std::string shown(const std::string &path) {
    const char *home = std::getenv("HOME");
    return home && *home && path.rfind(std::string(home) + "/", 0) == 0 ? "~" + path.substr(std::strlen(home)) : path;
}
std::string megabytes(const fs::path &p) {
    std::error_code e;
    const auto n = fs::file_size(p, e);
    return e ? "" : n < 1000000 ? "" : std::to_string(n / 1000000) + " MB";
}

// Disc images and the texture pack in the places where downloads and drives are.
void search(std::vector<std::string> &discs, std::string &pack) {
    const std::string home = std::getenv("HOME") ? std::getenv("HOME") : "/";
    std::vector<std::pair<int, std::string>> found;
    int seen = 0;
    const std::function<void(const fs::path &, int)> look = [&](const fs::path &folder, int depth) {
        std::error_code e;
        for (fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, e), end; !e && it != end; it.increment(e)) {
            if (++seen > 40000) return;
            const std::string name = it->path().filename().string();
            std::error_code bad;
            if (name.empty() || name[0] == '.') continue;
            if (it->is_directory(bad)) {
                if (depth > 0 && !it->is_symlink(bad)) look(it->path(), depth - 1);
            } else if (it->is_regular_file(bad)) {
                const std::string small = lower(name);
                if (small.find("slus-20080") != std::string::npos && small.ends_with(".zip")) pack = it->path().string();
                if (!is_disc(it->path())) continue;
                const auto size = it->file_size(bad);
                fs::path cue = it->path();
                if (!small.ends_with(".cue") && size < 100'000'000) continue;
                if (!small.ends_with(".cue") && !small.ends_with(".iso") && fs::exists(cue.replace_extension(".cue"), bad)) continue;
                const bool likely = small.find("griffon") != std::string::npos || small.find("20080") != std::string::npos || small.find("200.80") != std::string::npos;
                found.emplace_back(likely ? 0 : 1, it->path().string());
            }
        }
    };
    look(home, 3);
    for (const char *drives : {"/run/media", "/media", "/mnt"}) look(drives, 3);
    std::sort(found.begin(), found.end());
    for (const auto &[_, path] : found)
        if (std::find(discs.begin(), discs.end(), path) == discs.end()) discs.push_back(path);
}

// --- pages

struct Row {
    std::string text, note;
    std::function<void()> act;
    int mark = -1;        // 0 or 1: a switch
    bool button = false;  // in the bottom line
    bool main = false;    // the one to press normally
};

enum class Page { disc, browse, options, work, done, home, message, about, read };
Page g_page = Page::disc;
std::vector<Row> g_rows;
int g_focus = 0, g_scroll = 0;
bool g_quit = false;

std::vector<std::string> g_discs;
std::string g_pack, g_image, g_error, g_folder, g_message, g_title;
bool g_checked = false;
bool g_want_textures = true, g_want_steam = true, g_have_textures = false, g_picking_pack = false;
Job g_job;
float g_done = 0;
std::string g_doing, g_result;
std::vector<std::string> g_notes;
Uint32 g_started = 0;
bool g_waiting_for_steam = false;
std::string g_read;                 // the license text on the screen
std::vector<std::string> g_lines;   // its lines, as wide as the window
int g_line = 0;
constexpr int kReadLines = 24;

void show(Page page);

bool installed() { return fs::exists(g_game + "/ps2run") && fs::exists(g_game + "/play.sh"); }

void choose_disc(const std::string &path) {
    std::vector<std::string> lines;
    g_error.clear();
    const int code = run(python("setup/build_game.py", {"check", path}), lines);
    if (code == 127) g_error = "This needs python3, which was not found.";
    else if (code) g_error = word_of(lines, "@error ").empty() ? "This file could not be checked." : word_of(lines, "@error ");
    if (!g_error.empty()) return show(Page::disc);
    g_checked = lines.empty() || lines.back() != "@later";
    g_image = path;
    show(Page::options);
}

void begin_work() {
    std::vector<std::string> command = python("setup/build_game.py", {"make", g_kit, g_image, g_game});
    if (g_want_textures && !g_have_textures) command.push_back(g_pack.empty() ? "download" : g_pack);
    g_done = 0;
    g_doing = "Starting";
    g_error.clear();
    g_notes.clear();
    g_started = SDL_GetTicks();
    SDL_DisableScreenSaver();
    if (!g_job.start(command)) g_error = "The setup could not be started.";
    show(Page::work);
}

void add_to_steam(const char *how) {
    std::vector<std::string> lines;
    const int code = run(python("game/steam_library.py", {how, g_game}), lines);
    g_error = word_of(lines, "@error ");
    if (code && g_error.empty()) g_error = "The Steam library could not be changed.";
    g_waiting_for_steam = !lines.empty() && lines.back() == "waiting";
}

void start_game() {
    // on its own, so that it stays when this window goes
    if (fork() == 0) {
        setsid();
        const int nothing = ::open("/dev/null", O_RDWR);
        for (int i = 0; i < 3; ++i) dup2(nothing, i);
        execl((g_game + "/play.sh").c_str(), "play.sh", nullptr);
        _exit(127);
    }
    g_quit = true;
}

void show(Page page) {
    g_page = page;
    g_rows.clear();
    g_focus = g_scroll = 0;
    const auto row = [](std::string text, std::string note, std::function<void()> act, int mark = -1) { g_rows.push_back({std::move(text), std::move(note), std::move(act), mark}); };
    const auto button = [](std::string text, std::function<void()> act, bool main = false) { g_rows.push_back({std::move(text), "", std::move(act), -1, true, main}); };
    switch (page) {
    case Page::disc:
        g_title = "Choose your disc image";
        g_message = "Gungriffon Blaze for PlayStation 2, USA release (SLUS-20080), copied from your own disc, as an .iso or .bin file.";
        for (const auto &d : g_discs) row(fs::path(d).filename().string(), shown(fs::path(d).parent_path().string()) + "   " + megabytes(d), [d] { choose_disc(d); });
        row("Look somewhere else…", "Open your folders", [] {
            g_picking_pack = false;
            g_folder = std::getenv("HOME") ? std::getenv("HOME") : "/";
            show(Page::browse);
        });
        button(installed() ? "Back" : "Quit", [] { installed() ? show(Page::home) : void(g_quit = true); });
        if (!installed()) button("About and licenses", [] { show(Page::about); });
        break;
    case Page::browse: {
        g_title = g_picking_pack ? "Choose the texture pack" : "Choose your disc image";
        g_message = shown(g_folder);
        const fs::path here = g_folder;
        const auto go = [](const fs::path &to) {
            g_folder = to.string();
            show(Page::browse);
        };
        if (here.has_parent_path() && here != here.parent_path()) row("..", "One folder up", [here, go] { go(here.parent_path()); });
        std::vector<fs::path> folders, files;
        std::error_code e;
        for (fs::directory_iterator it(here, fs::directory_options::skip_permission_denied, e), end; !e && it != end; it.increment(e)) {
            std::error_code bad;
            const fs::path p = it->path();
            if (p.filename().string()[0] == '.') continue;
            if (it->is_directory(bad)) folders.push_back(p);
            else if (g_picking_pack ? lower(p.extension().string()) == ".zip" : is_disc(p)) files.push_back(p);
        }
        std::sort(folders.begin(), folders.end());
        std::sort(files.begin(), files.end());
        for (const auto &p : files)
            row(p.filename().string(), megabytes(p), [p] {
                if (!g_picking_pack) return choose_disc(p.string());
                g_pack = p.string();
                g_want_textures = true;
                show(Page::options);
            });
        for (const auto &p : folders) row(p.filename().string() + "/", "", [p, go] { go(p); });
        if (g_folder != "/run/media" && fs::is_directory("/run/media", e)) button("Drives", [go] { go("/run/media"); });
        button("Back", [] { show(g_picking_pack ? Page::options : Page::disc); });
        break;
    }
    case Page::options:
        g_title = "Set up the game";
        g_message = std::string(g_checked ? "This is the right disc." : "The disc is checked when you start.") + " The game is then translated and compiled for this headset. This takes a few minutes, once.";
        g_have_textures = fs::exists(g_game + "/textures/.complete");
        row("HD textures",
            g_have_textures ? "Already here" : g_pack.empty() ? "Downloads the pack from its author's page: 1.9 GB, needs 4.5 GB free" : "From " + shown(g_pack),
            [] {
                g_want_textures = !g_want_textures;
                const int at = g_focus;
                show(Page::options);
                g_focus = at;
            },
            g_have_textures ? 1 : g_want_textures);
        if (!g_have_textures && g_pack.empty())
            row("I already have the texture pack…", "Choose its .zip file", [] {
                g_picking_pack = true;
                g_folder = std::getenv("HOME") ? std::getenv("HOME") : "/";
                show(Page::browse);
            });
        row("Add to my Steam library", "As a VR game, with the original cover", [] {
                g_want_steam = !g_want_steam;
                const int at = g_focus;
                show(Page::options);
                g_focus = at;
            }, g_want_steam);
        button("Start", begin_work, true);
        button("Back", [] { show(Page::disc); });
        g_focus = static_cast<int>(g_rows.size()) - 2;
        break;
    case Page::work:
        g_title = "Setting up";
        g_message = "Keep the headset on or plugged in until this is done.";
        button("Stop", [] {
            g_doing = "Stopping";
            g_job.stop();
        });
        break;
    case Page::done:
        g_title = g_error.empty() ? "Ready to play" : "Almost ready";
        g_message = "";
        if (g_waiting_for_steam)
            button("Restart Steam now", [] {
                add_to_steam("restart");
                g_title = "Steam restarts now";
                g_result = "The picture may go away for a moment. Afterwards, Gungriffon Blaze VR is in your library.";
                g_rows.clear();
                g_rows.push_back({"Close", "", [] { g_quit = true; }, -1, true, false});
                g_focus = 0;
            }, true);
        button("Play now", start_game, !g_waiting_for_steam);
        button("Close", [] { g_quit = true; });
        break;
    case Page::home: {
        g_title = "Blaze on Frame";
        const auto text_of = [](const std::string &file) {
            std::ifstream in(file);
            std::string line;
            std::getline(in, line);
            return line;
        };
        const auto again = [] {
            const std::string own = g_game + "/disc/disc.iso";
            if (fs::exists(own)) choose_disc(own);
            else show(Page::disc);
        };
        const bool old = text_of(g_game + "/version.txt") != text_of(g_kit + "/game/version.txt");
        g_message = old ? "The game on this headset was made by another version of this program. Update it to get what is new." : "The game is set up on this headset, and up to date.";
        if (old) row("Update the game", "Makes it again with this version; your progress stays", again);
        std::vector<std::string> lines;
        run(python("game/steam_library.py", {"state", g_game}), lines);
        const std::string state = lines.empty() ? "" : lines.back();
        row("Play", "In the headset", start_game);
        row(state == "yes" ? "Update the entry in the Steam library" : "Add to my Steam library",
            state == "yes" ? "It is in your library" : state == "waiting" ? "It is added when Steam closes" : "As a VR game, with the original cover", [] {
                std::vector<std::string> none;
                run(python("setup/build_game.py", {"pictures", g_kit, g_game}), none);
                g_error.clear();
                add_to_steam("add");
                g_result = !g_error.empty() ? g_error : g_waiting_for_steam ? "Steam is running and only takes new games in when it starts. Restart it now, or later yourself." : "Gungriffon Blaze VR is in your Steam library.";
                show(Page::done);
            });
        if (!old) row("Set up again", "To add the HD textures, or if something is broken", again);
        if (state == "yes" || state == "waiting")
            row("Take it out of the Steam library", "The game itself stays", [] {
                g_error.clear();
                add_to_steam("remove");
                g_result = g_error.empty() ? "It is no longer in your Steam library." : g_error;
                show(Page::message);
            });
        button("Close", [] { g_quit = true; });
        button("About and licenses", [] { show(Page::about); });
        break;
    }
    case Page::about: {
        g_title = "About and licenses";
        g_message = "Blaze on Frame. Copyright (C) 2026 its contributors, exoteric33, Samir Nuri and the PCSX2 Dev Team. Free software under the GNU GPL, version 3: "
                    "you may share and change it under its terms. There is NO WARRANTY. Not affiliated with the makers of the game, Sony, Valve or PCSX2.";
        std::vector<std::string> names;
        const fs::path folder = fs::path(g_kit).parent_path() / "licenses";
        std::error_code e;
        for (fs::recursive_directory_iterator it(folder, e), end; !e && it != end; it.increment(e))
            if (it->is_regular_file(e)) names.push_back(fs::relative(it->path(), folder, e).string());
        const std::vector<std::pair<std::string, std::string>> first{{"NOTICE.txt", "Whose work this is"}, {"SOURCE.txt", "Where the source is"}, {"GPL-3.0.txt", "The GNU General Public License"},
            {"ps2-native-recomp-and-pcsx2.txt", "The recompiler and PCSX2's graphics part"}, {"changes-to-ps2-native-recomp-and-pcsx2.txt", "What was changed in them"}};
        for (const auto &[file, words] : first) row(words, file, [file] { g_read = file; show(Page::read); });
        // the main texts, then the libraries and the texts they point to
        std::sort(names.begin(), names.end(), [](const std::string &a, const std::string &b) {
            const bool deep_a = a.find('/') != std::string::npos, deep_b = b.find('/') != std::string::npos;
            return deep_a != deep_b ? deep_b : a < b;
        });
        for (const auto &name : names)
            if (std::none_of(first.begin(), first.end(), [&](const auto &f) { return f.first == name; })) row(name, "", [name] { g_read = name; show(Page::read); });
        button("Back", [] { show(installed() ? Page::home : Page::disc); });
        break;
    }
    case Page::read: {
        g_title = g_read;
        g_message.clear();
        g_lines.clear();
        g_line = 0;
        std::ifstream in(fs::path(g_kit).parent_path() / "licenses" / g_read);
        for (std::string line; std::getline(in, line);) {
            std::replace(line.begin(), line.end(), '\t', ' ');
            const float room = kWidth - 2 * kMargin;
            while (width(line, 17) > room) {
                std::size_t cut = line.size();
                while (cut > 1 && width(line.substr(0, cut), 17) > room) cut = cut > 160 ? 160 : cut - 1;
                const std::size_t gap = line.rfind(' ', cut);
                if (gap != std::string::npos && gap > line.find_first_not_of(' ')) cut = gap;
                g_lines.push_back(line.substr(0, cut));
                line = line.substr(std::min(line.size(), line.find_first_not_of(' ', cut)));
            }
            g_lines.push_back(line);
        }
        button("Back", [] { show(Page::about); });
        break;
    }
    case Page::message:
        g_title = "Steam library";
        g_message = g_result;
        button("Back", [] { show(Page::home); }, true);
        break;
    }
}

void follow_work() {
    std::vector<std::string> lines;
    int code = 0;
    const bool goes_on = g_job.read(lines, code);
    for (const auto &l : lines) {
        if (l.rfind("@progress ", 0) == 0) {
            char *end = nullptr;
            g_done = std::strtof(l.c_str() + 10, &end);
            if (g_doing != "Stopping") g_doing = end && *end ? end + 1 : "";
        } else if (l.rfind("@error ", 0) == 0) {
            g_error = l.substr(7);
        } else if (l.rfind("@note ", 0) == 0) {
            g_notes.push_back(l.substr(6));
        }
    }
    if (goes_on) return;
    SDL_EnableScreenSaver();
    if (code || !g_error.empty()) {
        if (g_error == "Stopped.") g_error = "Stopped. What was finished is kept for the next try.";
        else if (g_error.empty()) g_error = "The setup stopped with error " + std::to_string(code) + ".";
        show(Page::disc);
        return;
    }
    g_waiting_for_steam = false;
    g_result = "The game is set up.";
    if (g_want_steam) {
        add_to_steam("add");
        g_result = !g_error.empty()          ? "The game is set up. " + g_error
                   : g_waiting_for_steam ? "The game is set up. Steam is running and only takes new games in when it starts. Restart it now, or later yourself: "
                                                 "then Gungriffon Blaze VR is in your library."
                                               : "Gungriffon Blaze VR is in your Steam library.";
    }
    show(Page::done);
}

// --- drawing and input

std::vector<SDL_Rect> g_places;  // of g_rows, empty when not on the screen
constexpr int kRowHeight = 76, kListTop = 250, kListBottom = 660;

int list_length() { return static_cast<int>(std::count_if(g_rows.begin(), g_rows.end(), [](const Row &r) { return !r.button; })); }

void draw() {
    fill(0, 0, kWidth, kHeight, kBack);
    fill(0, 0, kWidth, 6, kAccent);
    write(g_title, kMargin, 52, 44, kText);
    float y = 118;
    if (!g_message.empty()) y = paragraph(g_message, kMargin, y, 22, kQuiet, kWidth - 2 * kMargin);
    if (!g_error.empty() && (g_page == Page::disc)) paragraph(g_error, kMargin, std::max(y + 4, 184.0f), 22, kAccent, kWidth - 2 * kMargin);
    if (g_page == Page::done) {
        y = paragraph(g_result, kMargin, 140, 28, g_error.empty() ? kText : kAccent, kWidth - 2 * kMargin) + 16;
        for (const auto &n : g_notes) y = paragraph(n, kMargin, y, 22, kQuiet, kWidth - 2 * kMargin) + 8;
        paragraph("In the game: the left stick aims, the right stick walks, the right trigger fires. Push both sticks in to make the way you look the new straight ahead.",
                  kMargin, y + 24, 22, kQuiet, kWidth - 2 * kMargin);
    }
    if (g_page == Page::work) {
        const int w = kWidth - 2 * kMargin;
        write(g_doing, kMargin, 300, 28, kText);
        char percent[16];
        std::snprintf(percent, sizeof percent, "%d %%", static_cast<int>(g_done * 100));
        write(percent, static_cast<float>(kWidth - kMargin) - width(percent, 28), 300, 28, kQuiet);
        fill(kMargin, 350, w, 18, kPanel);
        fill(kMargin, 350, static_cast<int>(static_cast<float>(w) * std::clamp(g_done, 0.0f, 1.0f)), 18, kAccent);
        const unsigned s = (SDL_GetTicks() - g_started) / 1000;
        char time[48];
        std::snprintf(time, sizeof time, "%u:%02u so far", s / 60, s % 60);
        write(time, kMargin, 388, 22, kQuiet);
    }
    if (g_page == Page::read) {
        const int all = static_cast<int>(g_lines.size()), top = 118, h = kReadLines * 23;
        for (int i = 0; i < kReadLines && g_line + i < all; ++i) write(g_lines[static_cast<std::size_t>(g_line + i)], kMargin, static_cast<float>(top + i * 23), 17, kText);
        if (all > kReadLines) {
            fill(kWidth - kMargin + 14, top, 6, h, kPanel);
            fill(kWidth - kMargin + 14, top + (h - 20) * g_line / (all - kReadLines), 6, 20, kQuiet);
        }
    }
    g_places.assign(g_rows.size(), {});
    const int length = list_length(), room = (kListBottom - kListTop) / kRowHeight;
    if (g_focus < length) g_scroll = std::clamp(g_scroll, g_focus - room + 1, g_focus);
    g_scroll = std::clamp(g_scroll, 0, std::max(0, length - room));
    int x = kMargin, line = 0;
    for (std::size_t i = 0; i < g_rows.size(); ++i) {
        const Row &r = g_rows[i];
        const bool focus = static_cast<int>(i) == g_focus;
        if (r.button) {
            const int w = static_cast<int>(width(r.text, 24)) + 64;
            g_places[i] = {x, 700, w, 60};
            fill(x, 700, w, 60, r.main ? kAccent : focus ? kFocus : kPanel);
            if (focus) {
                fill(x - 4, 764, w + 8, 4, kText);
            }
            write(r.text, static_cast<float>(x + 32), 714, 24, r.main ? kInk : kText);
            x += w + 20;
            continue;
        }
        const int at = line++ - g_scroll;
        if (at < 0 || at >= room) continue;
        const int top = kListTop + at * kRowHeight, w = kWidth - 2 * kMargin;
        g_places[i] = {kMargin, top, w, kRowHeight - 8};
        fill(kMargin, top, w, kRowHeight - 8, focus ? kFocus : kPanel);
        if (focus) fill(kMargin, top, 5, kRowHeight - 8, kAccent);
        const float text_room = static_cast<float>(w - 60 - (r.mark >= 0 ? 110 : 0));
        write(fitted(r.text, 24, text_room), kMargin + 26, static_cast<float>(top + (r.note.empty() ? 17 : 6)), 24, kText);
        if (!r.note.empty()) write(fitted(r.note, 17, text_room), kMargin + 26, static_cast<float>(top + 38), 17, kQuiet);
        if (r.mark >= 0) {
            const int sx = kWidth - kMargin - 96;
            fill(sx, top + 19, 68, 30, r.mark ? kGood : kBack);
            fill(r.mark ? sx + 40 : sx + 4, top + 23, 24, 22, r.mark ? kInk : kQuiet);
        }
    }
    if (length > room) {
        const int h = room * kRowHeight - 8;
        fill(kWidth - kMargin + 14, kListTop, 6, h, kPanel);
        fill(kWidth - kMargin + 14, kListTop + h * g_scroll / length, 6, std::max(20, h * room / length), kQuiet);
    }
    SDL_RenderPresent(g_draw);
}

void press() {
    if (g_focus < 0 || g_focus >= static_cast<int>(g_rows.size())) return;
    const auto act = g_rows[static_cast<std::size_t>(g_focus)].act;  // the page may change under it
    if (act) act();
}
void read_on(int by) { g_line = std::clamp(g_line + by, 0, std::max(0, static_cast<int>(g_lines.size()) - kReadLines)); }
void move(int by) {
    if (g_page == Page::read) return read_on(by * (std::abs(by) > 1 ? 4 : 3));
    if (!g_rows.empty()) g_focus = std::clamp(g_focus + by, 0, static_cast<int>(g_rows.size()) - 1);
}
void back() {
    for (std::size_t i = 0; i < g_rows.size(); ++i)
        if (g_rows[i].text == "Back") {
            g_focus = static_cast<int>(i);
            return press();
        }
}
int under(int x, int y) {
    const SDL_Point p{x, y};
    for (std::size_t i = 0; i < g_places.size(); ++i)
        if (g_places[i].w && SDL_PointInRect(&p, &g_places[i])) return static_cast<int>(i);
    return -1;
}

void handle(const SDL_Event &e) {
    static int stick = 0;
    switch (e.type) {
    case SDL_QUIT: g_quit = true; break;
    case SDL_MOUSEMOTION:
        if (const int i = under(e.motion.x, e.motion.y); i >= 0) g_focus = i;
        break;
    case SDL_MOUSEBUTTONUP:
        if (e.button.button == SDL_BUTTON_LEFT)
            if (const int i = under(e.button.x, e.button.y); i >= 0) {
                g_focus = i;
                press();
            }
        break;
    case SDL_MOUSEWHEEL: {
        if (g_page == Page::read) {
            read_on(-3 * e.wheel.y);
            break;
        }
        const int length = list_length();
        g_scroll = std::clamp(g_scroll - e.wheel.y, 0, std::max(0, length - (kListBottom - kListTop) / kRowHeight));
        if (g_focus < length) g_focus = std::clamp(g_focus, g_scroll, g_scroll + (kListBottom - kListTop) / kRowHeight - 1);
        break;
    }
    case SDL_KEYDOWN:
        switch (e.key.keysym.sym) {
        case SDLK_UP: case SDLK_LEFT: move(-1); break;
        case SDLK_DOWN: case SDLK_RIGHT: case SDLK_TAB: move(1); break;
        case SDLK_PAGEUP: move(-5); break;
        case SDLK_PAGEDOWN: move(5); break;
        case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE:
            if (!e.key.repeat) press();
            break;
        case SDLK_ESCAPE: case SDLK_BACKSPACE: back(); break;
        default: break;
        }
        break;
    case SDL_CONTROLLERDEVICEADDED: SDL_GameControllerOpen(e.cdevice.which); break;
    case SDL_CONTROLLERBUTTONDOWN:
        switch (e.cbutton.button) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: case SDL_CONTROLLER_BUTTON_DPAD_LEFT: move(-1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: move(1); break;
        case SDL_CONTROLLER_BUTTON_A: press(); break;
        case SDL_CONTROLLER_BUTTON_B: back(); break;
        default: break;
        }
        break;
    case SDL_CONTROLLERAXISMOTION:
        if (e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
            const int way = e.caxis.value > 18000 ? 1 : e.caxis.value < -18000 ? -1 : 0;
            if (way && way != stick) move(way);
            if (way || std::abs(e.caxis.value) < 9000) stick = way;
        }
        break;
    default: break;
    }
}

}  // namespace

int main(int argc, char **argv) {
    if (argc != 4) return std::fprintf(stderr, "usage: %s <kit> <folder of the game> <font>\n", argv[0]), 2;
    g_kit = argv[1];
    g_game = argv[2];
    std::signal(SIGPIPE, SIG_IGN);
    if (SDL_Init(SDL_INIT_VIDEO) != 0) return std::fprintf(stderr, "no window: %s\n", SDL_GetError()), 1;
    SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER);
    g_window = SDL_CreateWindow("Blaze on Frame", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, kWidth, kHeight, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (g_window) g_draw = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_PRESENTVSYNC);
    if (g_window && !g_draw) g_draw = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_SOFTWARE);
    if (!g_draw) return std::fprintf(stderr, "no window: %s\n", SDL_GetError()), 1;
    SDL_RenderSetLogicalSize(g_draw, kWidth, kHeight);
    if (!load_font(argv[3])) return std::fprintf(stderr, "%s: not a font\n", argv[3]), 1;
    search(g_discs, g_pack);
    show(installed() ? Page::home : Page::disc);
    bool first = true;
    while (!g_quit) {
        SDL_Event e;
        const bool was_open = g_job.open;
        const bool some = SDL_WaitEventTimeout(&e, first ? 0 : was_open ? 200 : 2000);
        for (bool more = some; more; more = SDL_PollEvent(&e)) handle(e);
        if (g_job.open) follow_work();
        if (!some && !was_open && !first) continue;  // nothing has changed
        first = false;
        SDL_SetRenderDrawColor(g_draw, 0, 0, 0, 255);
        SDL_RenderClear(g_draw);
        draw();
    }
    if (g_job.open) {
        g_job.stop();
        std::vector<std::string> lines;
        int code;
        for (int i = 0; i < 100 && g_job.read(lines, code); ++i) SDL_Delay(50);
    }
    SDL_Quit();
    return 0;
}
