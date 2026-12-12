#include "arena.h"
#include "launcher.h"

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"
#include "misc/cpp/imgui_stdlib.h"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#ifdef _WIN32
#include <objbase.h>
#include <dwmapi.h>
#endif

namespace {

enum class Page { Play, Picture, Sound, Controls, Disc };

struct DialogResult {
    std::mutex mu;
    bool ready = false;
    std::string path;
};

struct KeyRow {
    const char* key;
    const char* pad;
};

// Same rows as the Mac controls page, which copies the map in src/common/input_kbm.cpp.
const KeyRow kKeys[] = {
    {"W A S D", "left stick"},
    {"arrows", "D-pad"},
    {"mouse, right button", "right stick"},
    {"Q / E", "right stick X"},
    {"R / F", "right stick Y"},
    {"wheel", "right stick Y"},
    {"space", "A"},
    {"esc, backspace", "B"},
    {"X / Y", "X / Y"},
    {"Z / C", "triggers"},
    {"1 / 2", "black / white"},
    {"enter", "Start"},
    {"tab", "Back"},
    {"shift / ctrl", "stick click"},
};

const char* kModes[] = {"borderless", "fullscreen", "windowed"};

struct SizeChoice {
    int width;
    int height;
    const char* label;
};

const SizeChoice kSizes[] = {
    {0, 0, "desktop"},
    {1280, 720, "1280 × 720"},
    {1280, 800, "1280 × 800"},
    {1600, 900, "1600 × 900"},
    {1920, 1080, "1920 × 1080"},
    {1920, 1200, "1920 × 1200"},
    {2560, 1440, "2560 × 1440"},
    {2560, 1080, "2560 × 1080"},
    {3440, 1440, "3440 × 1440"},
    {3840, 2160, "3840 × 2160"},
};

struct CapChoice {
    int cap;
    const char* label;
};

const CapChoice kCaps[] = {
    {30, "30 fps · low power"},
    {60, "60 fps"},
    {0, "unlimited"},
    {72, "72 fps"},
    {120, "120 fps"},
    {144, "144 fps"},
    {165, "165 fps"},
    {240, "240 fps"},
    {280, "280 fps"},
};

const int kRenderSteps[] = {50, 75, 100, 125, 150, 200};
const char* kAspects[] = {"auto", "4:3", "16:9", "16:10", "21:9", "32:9"};
const int kAniso[] = {0, 2, 4, 8, 16};

#ifdef _WIN32
// The F1 panel's HDR modes and ranges (src/common/overlay.cpp): paper white 80 to 480 nits,
// peak 0 (the display's own figure) or 100 to 2000 nits.
const char* kHdrModes[] = {"off", "auto", "on"};
const int kPaperWhite[] = {100, 200, 300, 400};
const int kPeaks[] = {0, 400, 600, 1000, 1500, 2000};
#endif

void OnDialog(void* userdata, const char* const* filelist, int) {
    auto* result = static_cast<DialogResult*>(userdata);
    std::string path;
    if (filelist && filelist[0]) path = filelist[0];
    std::lock_guard<std::mutex> lock(result->mu);
    result->path = std::move(path);
    result->ready = true;
}

std::string ReadTrimmed(const rh::fs::path& path) {
    std::ifstream in(path);
    if (!in) return {};
    std::string line;
    std::getline(in, line);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
    return line;
}

bool RequiredToolsReady(const std::vector<rh::Prereq>& prereqs) {
    for (const rh::Prereq& item : prereqs) {
        if (item.required && !item.ok) return false;
    }
    return true;
}

bool ToolsReady(const std::vector<rh::Prereq>& prereqs) {
    for (const rh::Prereq& item : prereqs) {
        if (!item.ok) return false;
    }
    return true;
}

std::string Lower(std::string text) {
    for (char& ch : text) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return text;
}

std::string PrettyPath(const std::string& path) {
    const char* home = std::getenv("HOME");
#ifdef _WIN32
    if (!home || !home[0]) home = std::getenv("USERPROFILE");
#endif
    if (!home || !home[0]) return path;
    const std::string prefix(home);
    if (path.rfind(prefix, 0) != 0) return path;
    return "~" + path.substr(prefix.size());
}

// Mac Theme.swift and ContentView.swift sizes, in points. arena:: scales them.
constexpr float kPadX = 64.f;
constexpr float kMenuW = 260.f;
constexpr float kMenuGap = 72.f;

void Gap(float points) { ImGui::Dummy(ImVec2(0.f, arena::S(points))); }

void Note(const char* text, int points = 12, float alpha = 0.65f, float width = 460.f) {
    arena::Text(text, points, arena::Ghost(alpha), width);
}

void ErrorText(const std::string& text, int points, float width) {
    arena::Text(text.c_str(), points, arena::Yellow(), width);
}

}  // namespace

int main(int, char**) {
#ifdef _WIN32
    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool com_ready = SUCCEEDED(com);
#endif

    const rh::fs::path exe_dir = rh::ExeDir();
    const rh::fs::path port_source = exe_dir / "port";
    const bool port_ok = rh::fs::exists(port_source / "build.sh") || rh::fs::exists(port_source / "build.bat");
    std::string version = ReadTrimmed(exe_dir / "port-version");
    if (version.empty()) version = "dev";

    const rh::fs::path support = rh::DefaultSupportDir();
    std::error_code ec;
    rh::fs::create_directories(support, ec);
    const rh::fs::path disc_file = support / "disc-path";
    const rh::fs::path settings_file = support / "launcher-settings.toml";

    rh::Settings settings = rh::Settings::Load(settings_file);
    // The F1 panel saves to the game's own settings.toml. Read it last so those changes win,
    // as the Mac launcher does.
    settings.Merge(rh::GameSettingsPath(support));
    std::string disc_path = ReadTrimmed(disc_file);
    rh::DiscVerdict verdict;
    std::vector<rh::Prereq> prereqs = rh::ScanPrereqs();
    std::string error;
    std::vector<std::string> log;
    if (!disc_path.empty()) {
        verdict = rh::InspectDisc(rh::FromUtf8(disc_path));
        if (!verdict.ok) error = verdict.title + "\n" + verdict.detail;
    }

    auto save_disc = [&] {
        std::ofstream out(disc_file, std::ios::binary | std::ios::trunc);
        if (out) out << disc_path << "\n";
    };
    auto save_settings = [&] { settings.Save(settings_file); };
    auto refresh_disc = [&] {
        if (disc_path.empty()) {
            verdict = {};
            error.clear();
            return;
        }
        verdict = rh::InspectDisc(rh::FromUtf8(disc_path));
        if (!verdict.ok) error = verdict.title + "\n" + verdict.detail;
        else error.clear();
    };

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
#ifdef _WIN32
        if (com_ready) CoUninitialize();
#endif
        return 1;
    }

    // Windows and X11 size windows in pixels and report a content scale. Start at the Mac
    // window's size in points.
    float scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    if (scale <= 0.f) scale = 1.f;
    SDL_Window* window = SDL_CreateWindow("Ring Host", int(1100 * scale), int(680 * scale), SDL_WINDOW_RESIZABLE);
    if (!window) {
        SDL_Log("SDL_CreateWindow failed: %s", SDL_GetError());
        SDL_Quit();
#ifdef _WIN32
        if (com_ready) CoUninitialize();
#endif
        return 1;
    }
    SDL_SetWindowMinimumSize(window, int(960 * scale), int(560 * scale));
#ifdef _WIN32
    // The Mac window hides its title bar. Here it is at least dark, and black where Windows 11
    // takes a caption colour.
    if (HWND hwnd = static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                                                             SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr))) {
        const BOOL dark = TRUE;
        DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
        const COLORREF black = RGB(0, 0, 0);
        DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &black, sizeof(black));
    }
#endif
    SDL_Renderer* renderer = SDL_CreateRenderer(window, nullptr);
    if (!renderer) {
        SDL_Log("SDL_CreateRenderer failed: %s", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
#ifdef _WIN32
        if (com_ready) CoUninitialize();
#endif
        return 1;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    const float window_scale = SDL_GetWindowDisplayScale(window);
    if (window_scale > 0.f) scale = window_scale;
    arena::LoadFonts(scale);
    arena::ApplyStyle();
    ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer3_Init(renderer);

    DialogResult dialog;
    rh::Pipeline pipeline;
    rh::Progress progress;
    bool busy = false;
    bool can_play = false;
    Page page = Page::Play;
    bool running = true;
    bool rescale = false;
    std::string last_stage;
    const rh::fs::path build_log = support / "build.log";

    auto choose_file = [&] {
        const SDL_DialogFileFilter filters[] = {
            {"Disc image", "iso;xiso"},
            {"All files", "*"},
        };
        SDL_ShowOpenFileDialog(OnDialog, &dialog, window, filters, 2, nullptr, false);
    };
    auto choose_folder = [&] { SDL_ShowOpenFolderDialog(OnDialog, &dialog, window, nullptr, false); };
    auto start = [&](bool rebuild) {
        error.clear();
        log.clear();
        prereqs = rh::ScanPrereqs();
        refresh_disc();
        if (!verdict.ok || !RequiredToolsReady(prereqs)) return;
        save_disc();
        save_settings();
        rh::Job job;
        job.disc = verdict.image ? verdict.file : verdict.folder;
        job.disc_is_image = verdict.image;
        job.support = support;
        job.port_source = port_source;
        job.version = version;
        job.settings_toml = settings.Toml();
        job.mute = !settings.sound;
        job.autostart = settings.scripted_pad;
        job.force_rebuild = rebuild;
        if (!pipeline.Start(job)) error = "A build is already running.";
    };
    // ContentView.swift `tools`: a dot, the tool, and what it needs.
    auto draw_tools = [&] {
        ImDrawList* list = ImGui::GetWindowDrawList();
        for (const rh::Prereq& item : prereqs) {
            const std::string title = Lower(item.title);
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const float dot = arena::S(6.f);
            const float line = arena::Sans(14)->FontSize;
            list->AddCircleFilled(ImVec2(at.x + dot * 0.5f, at.y + line * 0.55f), dot * 0.5f,
                                  ImGui::ColorConvertFloat4ToU32(item.ok ? arena::Ghost(0.4f) : arena::Yellow()));
            ImGui::Indent(dot + arena::S(8.f));
            arena::Text(title.c_str(), 14, item.ok ? arena::Ghost() : arena::White());
            arena::Text(item.detail.c_str(), 11, arena::Ghost(0.7f), 460.f);
            ImGui::Unindent(dot + arena::S(8.f));
            Gap(4.f);
        }
        const std::string hint = rh::InstallHint();
        if (!hint.empty()) Note(hint.c_str(), 11, 0.7f);
        Gap(4.f);
        if (arena::MenuLink("tools-again", "check tools again", false)) prereqs = rh::ScanPrereqs();
    };
    // The Mac picks a file or a folder from one panel. Windows needs one dialog for each.
    auto draw_disc_chooser = [&](bool enabled) {
        ImGui::BeginDisabled(!enabled);
        arena::Field("##disc", &disc_path, "disc image or folder", 520.f, 15);
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            refresh_disc();
            save_disc();
        }
        ImGui::EndDisabled();
        Gap(6.f);
        if (arena::MenuLink("choose-file", "choose disc image", false, enabled)) choose_file();
        if (arena::MenuLink("choose-folder", "choose disc folder", false, enabled)) choose_folder();
    };

    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_QUIT) running = false;
            if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) running = false;
            if (event.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) rescale = true;
        }
        if (rescale) {
            rescale = false;
            const float next = SDL_GetWindowDisplayScale(window);
            if (next > 0.f && next != arena::Scale()) {
                ImGui_ImplSDLRenderer3_DestroyFontsTexture();
                arena::LoadFonts(next);
                arena::ApplyStyle();
                ImGui_ImplSDLRenderer3_CreateFontsTexture();
            }
        }

        {
            std::lock_guard<std::mutex> lock(dialog.mu);
            if (dialog.ready) {
                dialog.ready = false;
                if (!dialog.path.empty()) {
                    disc_path = dialog.path;
                    refresh_disc();
                    save_disc();
                }
            }
        }

        progress = pipeline.Snapshot();
        {
            // LauncherModel.appendBuildLog: every line and stage, kept across runs.
            std::vector<std::string> lines = pipeline.DrainLog();
            const bool stage_changed = progress.busy && progress.text != last_stage;
            if (!lines.empty() || stage_changed) {
                std::ofstream out(build_log, std::ios::binary | std::ios::app);
                if (stage_changed) {
                    last_stage = progress.text;
                    if (out) out << "== " << progress.text << "\n";
                }
                for (std::string& line : lines) {
                    if (out) out << line << "\n";
                    log.push_back(std::move(line));
                }
                if (log.size() > 400) log.erase(log.begin(), log.end() - 400);
            }
        }
        if (!progress.error.empty()) error = progress.error;
        busy = progress.busy || pipeline.Busy();
        can_play = port_ok && verdict.ok && RequiredToolsReady(prereqs) && !busy;

        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        arena::Background(ImGui::GetBackgroundDrawList(), ImVec2(0, 0), io.DisplaySize);

        const float pad_x = arena::S(kPadX);
        ImGui::SetNextWindowPos(ImVec2(pad_x, 0));
        ImGui::SetNextWindowSize(ImVec2(io.DisplaySize.x - pad_x * 2.f, io.DisplaySize.y - arena::S(28.f)));
        ImGui::Begin("Ring Host", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoBringToFrontOnFocus);

        Gap(28.f);
        arena::Wordmark();

        // ContentView.swift `status`, sized first so the pages get the rest.
        const float width = ImGui::GetContentRegionAvail().x;
        const bool show_error = verdict.ok && !error.empty();
        const bool show_log = busy || !log.empty();
        std::string tail;
        if (busy) {
            const size_t from = log.size() > 3 ? log.size() - 3 : 0;
            for (size_t i = from; i < log.size(); ++i) tail += (tail.empty() ? "" : "   ") + log[i];
        }
        auto text_h = [&](ImFont* font, const std::string& text) {
            return font->CalcTextSizeA(font->FontSize, FLT_MAX, width, text.c_str()).y;
        };
        float status_h = arena::S(12.f);
        if (!port_ok) status_h += text_h(arena::Sans(13), "x") * 2.f + arena::S(6.f);
        if (show_error) {
            const float lines = arena::Sans(13)->FontSize * 4.f;
            const float h = text_h(arena::Sans(13), error);
            status_h += (h < lines ? h : lines) + arena::S(6.f);
        }
        if (show_log) {
            status_h += arena::S(16.f) + arena::S(6.f);
            if (busy && !tail.empty()) status_h += arena::Mono(11)->FontSize * 2.f;
        }
        float body_h = ImGui::GetContentRegionAvail().y - status_h;
        const float min_body = arena::S(80.f);
        if (body_h < min_body) body_h = min_body;

        if (!verdict.ok) {
            Gap(48.f);
            body_h -= arena::S(48.f);
            if (body_h < min_body) body_h = min_body;
            ImGui::BeginChild("welcome", ImVec2(0.f, body_h), ImGuiChildFlags_None);
            arena::Text("choose disc", 26, arena::White());
            Gap(10.f);
            draw_disc_chooser(true);
            Gap(18.f);
            Note("Point this at your own USA disc image, or at a folder that already holds the extracted disc. "
                 "The executable on its own is not enough. This app does not include the game.",
                 15, 0.9f, 520.f);
            if (!error.empty()) {
                Gap(18.f);
                ErrorText(error, 15, 560.f);
            }
            if (!ToolsReady(prereqs)) {
                Gap(26.f);
                draw_tools();
            }
            ImGui::EndChild();
        } else {
            Gap(36.f);
            body_h -= arena::S(36.f);
            if (body_h < min_body) body_h = min_body;
            ImGui::BeginChild("menu", ImVec2(arena::S(kMenuW), body_h), ImGuiChildFlags_None,
                              ImGuiWindowFlags_NoScrollbar);
            const Page pages[] = {Page::Play, Page::Picture, Page::Sound, Page::Controls, Page::Disc};
            const char* names[] = {"play", "picture", "sound", "controls", "disc"};
            for (int i = 0; i < 5; ++i) {
                if (arena::MenuLink(names[i], names[i], page == pages[i])) page = pages[i];
                Gap(2.f);
            }
            ImGui::EndChild();
            ImGui::SameLine(0.f, arena::S(kMenuGap));
            ImGui::BeginChild("detail", ImVec2(0.f, body_h), ImGuiChildFlags_None);
            if (page == Page::Play) {
                arena::Text(verdict.confirmed ? "usa release" : "disc image", 15, arena::Ghost());
                Gap(8.f);
                Note(verdict.detail.c_str(), 13, 0.75f);
                std::string play_label = "play";
                if (progress.running) play_label = "running";
                else if (busy) play_label = Lower(progress.text);
                Gap(16.f);
                if (arena::MenuLink("play", play_label.c_str(), true, can_play)) start(false);
                Gap(8.f);
                Note(progress.running
                         ? "The game is open. Settings were written beside it."
                         : "The first play compiles from your disc on this machine. Later plays reuse that build.",
                     13, 0.75f);
            } else if (page == Page::Picture) {
                arena::GroupLabel("window");
                for (const char* mode : kModes) {
                    if (arena::Choice(mode, mode, settings.display_mode == mode)) {
                        settings.display_mode = mode;
                        save_settings();
                    }
                }
                Gap(4.f);
                Note(settings.display_mode == "borderless"
                         ? "Borderless follows the display. The size below is kept for the other modes."
                         : "Windowed and fullscreen use the size below.");

                arena::GroupLabel("size");
                for (const SizeChoice& size : kSizes) {
                    const bool on = settings.width == size.width && settings.height == size.height;
                    if (arena::Choice(size.label, size.label, on)) {
                        settings.width = size.width;
                        settings.height = size.height;
                        save_settings();
                    }
                }

                arena::GroupLabel("frame cap");
                for (const CapChoice& cap : kCaps) {
                    if (arena::Choice(cap.label, cap.label, settings.fps_cap == cap.cap)) {
                        settings.fps_cap = cap.cap;
                        save_settings();
                    }
                }
                Note("30 is the cooler cap. Online play always runs at 60.");

                arena::GroupLabel("vsync");
                if (arena::Choice("vsync-on", "on", settings.vsync)) {
                    settings.vsync = true;
                    save_settings();
                }
                if (arena::Choice("vsync-off", "off", !settings.vsync)) {
                    settings.vsync = false;
                    save_settings();
                }

                arena::GroupLabel("render scale");
                for (int step : kRenderSteps) {
                    char label[16];
                    SDL_snprintf(label, sizeof(label), "%d%%", step);
                    if (arena::Choice(label, label, settings.render_percent == step)) {
                        settings.render_percent = step;
                        save_settings();
                    }
                }

                arena::GroupLabel("aspect");
                for (const char* aspect : kAspects) {
                    if (arena::Choice(aspect, aspect, settings.aspect == aspect)) {
                        settings.aspect = aspect;
                        save_settings();
                    }
                }

                arena::GroupLabel("ultrawide flag");
                if (arena::Choice("wide-on", "on", settings.ultrawide)) {
                    settings.ultrawide = true;
                    save_settings();
                }
                if (arena::Choice("wide-off", "off", !settings.ultrawide)) {
                    settings.ultrawide = false;
                    save_settings();
                }
                Note("Stored for the game. Extra-wide drawing stays off unless SIMSBO_HORPLUS is set.");

                arena::GroupLabel("anisotropic");
                for (int value : kAniso) {
                    char label[32];
                    char id[32];
                    if (value == 0) SDL_snprintf(label, sizeof(label), "as the game asks");
                    else SDL_snprintf(label, sizeof(label), "%dx", value);
                    SDL_snprintf(id, sizeof(id), "aniso-%d", value);
                    if (arena::Choice(id, label, settings.aniso == value)) {
                        settings.aniso = value;
                        save_settings();
                    }
                }

#ifdef _WIN32
                arena::GroupLabel("hdr");
                for (const char* mode : kHdrModes) {
                    char id[16];
                    SDL_snprintf(id, sizeof(id), "hdr-%s", mode);
                    if (arena::Choice(id, mode, settings.hdr == mode)) {
                        settings.hdr = mode;
                        save_settings();
                    }
                }
                Note("Auto uses HDR when the display is in HDR mode. On asks for it anyway. Off keeps the picture as it always was.");

                const bool hdr_off = settings.hdr == "off";
                if (hdr_off) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.4f);
                arena::GroupLabel("paper white");
                for (int nits : kPaperWhite) {
                    char label[32];
                    char id[32];
                    SDL_snprintf(label, sizeof(label), "%d nits", nits);
                    SDL_snprintf(id, sizeof(id), "paper-%d", nits);
                    if (arena::Choice(id, label, settings.hdr_paper_white == nits) && !hdr_off) {
                        settings.hdr_paper_white = nits;
                        save_settings();
                    }
                }
                Note("How bright the game's white is. Raise it if the picture looks dim next to the desktop. "
                     "F1 in the game sets it in steps of 10.");

                arena::GroupLabel("peak");
                for (int nits : kPeaks) {
                    char label[32];
                    char id[32];
                    if (nits == 0) SDL_snprintf(label, sizeof(label), "display maximum");
                    else SDL_snprintf(label, sizeof(label), "%d nits", nits);
                    SDL_snprintf(id, sizeof(id), "peak-%d", nits);
                    if (arena::Choice(id, label, settings.hdr_peak == nits) && !hdr_off) {
                        settings.hdr_peak = nits;
                        save_settings();
                    }
                }
                if (hdr_off) ImGui::PopStyleVar();

                arena::GroupLabel("movies");
                Note("The disc's movies are 640×480. There is no 4K movie option.", 13, 0.8f, 420.f);
#else
                arena::GroupLabel("not on linux");
                Note("HDR is a Windows setting and stays off. The disc's movies are 640×480. There is no 4K movie option.",
                     13, 0.8f, 420.f);
#endif
                Gap(12.f);
            } else if (page == Page::Sound) {
                arena::GroupLabel("sound");
                if (arena::Choice("sound-on", "on", settings.sound)) {
                    settings.sound = true;
                    save_settings();
                }
                if (arena::Choice("sound-off", "off", !settings.sound)) {
                    settings.sound = false;
                    save_settings();
                }
                Note("Off silences the game. This port has no volume slider.");

                arena::GroupLabel("scripted pad");
                if (arena::Choice("pad-off", "off", !settings.scripted_pad)) {
                    settings.scripted_pad = false;
                    save_settings();
                }
                if (arena::Choice("pad-on", "on", settings.scripted_pad)) {
                    settings.scripted_pad = true;
                    save_settings();
                }
                Gap(4.f);
                Note("Leave this off to play. On, the port's self-test drives Start, Up, and A through the intro, then walks. "
                     "You skip the intro yourself with Start or Enter.",
                     12, 0.65f, 440.f);

                arena::GroupLabel("system-link host");
                if (arena::Field("##join", &settings.join_ip, "address", 280.f)) save_settings();
                Gap(6.f);
                Note("Empty stays on the local network.");
            } else if (page == Page::Controls) {
                Note("A controller is an Xbox pad, in the order controllers are plugged in. This port has no button remapper. "
                     "The keyboard is fixed.",
                     14, 1.f);
                Gap(18.f);
                if (ImGui::BeginTable("keys", 2, ImGuiTableFlags_SizingStretchSame)) {
                    for (const KeyRow& row : kKeys) {
                        ImGui::TableNextColumn();
                        char line[96];
                        SDL_snprintf(line, sizeof(line), "%s   %s", row.key, row.pad);
                        arena::Text(line, 13, arena::Ghost(0.9f), 0.f, true);
                        Gap(6.f);
                    }
                    ImGui::EndTable();
                }
            } else {
                if (!disc_path.empty()) {
                    arena::Text(PrettyPath(disc_path).c_str(), 13, arena::Ghost(), 460.f, true);
                    Gap(8.f);
                }
                draw_disc_chooser(!busy);
                if (arena::MenuLink("rebuild", "rebuild", false, can_play)) start(true);
                Gap(12.f);
                if (ToolsReady(prereqs)) Note("Tools are on this machine.", 13, 0.7f);
                else draw_tools();
            }
            ImGui::EndChild();
        }

        Gap(12.f);
        if (!port_ok) {
            ErrorText("This copy of the launcher is missing its port sources (port/ beside the executable).", 13, 0.f);
            Gap(6.f);
        }
        if (show_error) {
            ErrorText(error, 13, 0.f);
            Gap(6.f);
        }
        if (show_log) {
            // stage, a 3 pt yellow bar, and the percent when there is one
            const std::string stage = Lower(progress.text);
            ImFont* stage_font = arena::Sans(12);
            ImFont* mono = arena::Mono(12);
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const float row_h = arena::S(16.f);
            const ImVec2 stage_size = stage_font->CalcTextSizeA(stage_font->FontSize, FLT_MAX, 0.f, stage.c_str());
            ImDrawList* list = ImGui::GetWindowDrawList();
            list->AddText(stage_font, stage_font->FontSize, ImVec2(at.x, at.y + (row_h - stage_size.y) * 0.5f),
                          ImGui::ColorConvertFloat4ToU32(arena::Ghost()), stage.c_str());
            char pct[16] = "";
            if (progress.fraction >= 0) SDL_snprintf(pct, sizeof(pct), "%d%%", int(progress.fraction * 100.0));
            const float pct_w = pct[0] ? mono->CalcTextSizeA(mono->FontSize, FLT_MAX, 0.f, pct).x + arena::S(10.f) : 0.f;
            const float bar_l = at.x + stage_size.x + arena::S(10.f);
            const float bar_r = at.x + width - pct_w;
            const float bar_y = at.y + row_h * 0.5f;
            if (bar_r > bar_l) {
                const float shown = progress.fraction >= 0 ? float(progress.fraction) : (busy ? 0.08f : 0.f);
                list->AddRectFilled(ImVec2(bar_l, bar_y - arena::S(1.5f)), ImVec2(bar_r, bar_y + arena::S(1.5f)),
                                    ImGui::ColorConvertFloat4ToU32(arena::Ghost(0.25f)));
                list->AddRectFilled(ImVec2(bar_l, bar_y - arena::S(1.5f)),
                                    ImVec2(bar_l + (bar_r - bar_l) * shown, bar_y + arena::S(1.5f)),
                                    ImGui::ColorConvertFloat4ToU32(arena::Yellow()));
            }
            if (pct[0]) {
                list->AddText(mono, mono->FontSize, ImVec2(bar_r + arena::S(10.f), at.y + (row_h - mono->FontSize) * 0.5f),
                              ImGui::ColorConvertFloat4ToU32(arena::Ghost()), pct);
            }
            ImGui::Dummy(ImVec2(width, row_h));
            Gap(6.f);
            if (busy && !tail.empty()) {
                ImFont* tail_font = arena::Mono(11);
                const ImVec2 tail_at = ImGui::GetCursorScreenPos();
                ImGui::PushClipRect(tail_at, ImVec2(tail_at.x + width, tail_at.y + tail_font->FontSize * 2.f), true);
                list->AddText(tail_font, tail_font->FontSize, tail_at,
                              ImGui::ColorConvertFloat4ToU32(arena::Ghost(0.65f)), tail.c_str(), nullptr, width);
                ImGui::PopClipRect();
                ImGui::Dummy(ImVec2(width, tail_font->FontSize * 2.f));
            }
        }

        ImGui::End();
        ImGui::Render();
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
        SDL_RenderPresent(renderer);
    }

    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
#ifdef _WIN32
    if (com_ready) CoUninitialize();
#endif
    return 0;
}
