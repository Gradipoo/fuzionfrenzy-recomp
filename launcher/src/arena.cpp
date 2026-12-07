#include "arena.h"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>

#include "misc/cpp/imgui_stdlib.h"

namespace arena {

namespace {

namespace fs = std::filesystem;

float g_scale = 1.f;

struct Face {
    int points;
    ImFont* font;
};

Face g_sans[] = {{11, nullptr}, {12, nullptr}, {13, nullptr}, {14, nullptr},
                 {15, nullptr}, {18, nullptr}, {20, nullptr}, {26, nullptr}};
Face g_medium[] = {{20, nullptr}, {26, nullptr}};
Face g_mono[] = {{11, nullptr}, {12, nullptr}, {13, nullptr}};
ImFont* g_word = nullptr;

ImFont* Pick(Face* faces, int count, int points) {
    ImFont* best = nullptr;
    for (int i = 0; i < count; ++i) {
        if (!faces[i].font) continue;
        best = faces[i].font;
        if (faces[i].points >= points) break;
    }
    return best ? best : ImGui::GetFont();
}

// The first file of the list that exists, or empty.
std::string Find(std::initializer_list<const char*> names) {
#ifdef _WIN32
    const char* windir = std::getenv("WINDIR");
    const fs::path dirs[] = {fs::path(windir && windir[0] ? windir : "C:\\Windows") / "Fonts"};
#else
    const fs::path dirs[] = {
        "/usr/share/fonts/truetype/dejavu",  // Debian, Ubuntu
        "/usr/share/fonts/TTF",              // Arch
        "/usr/share/fonts/dejavu-sans-fonts",
        "/usr/share/fonts/dejavu-sans-mono-fonts",
        "/usr/share/fonts/dejavu",
    };
#endif
    std::error_code ec;
    for (const char* name : names) {
        for (const fs::path& dir : dirs) {
            fs::path path = dir / name;
            if (fs::exists(path, ec)) return path.string();
        }
    }
    return {};
}

ImFont* Load(const std::string& path, float pixels) {
    ImGuiIO& io = ImGui::GetIO();
    if (!path.empty()) {
        if (ImFont* font = io.Fonts->AddFontFromFileTTF(path.c_str(), pixels)) return font;
    }
    ImFontConfig cfg;
    cfg.SizePixels = pixels;
    return io.Fonts->AddFontDefault(&cfg);
}

// Honours ImGuiStyleVar_Alpha, so a dimmed group dims these too.
ImU32 U32(ImVec4 color) {
    color.w *= ImGui::GetStyle().Alpha;
    return ImGui::ColorConvertFloat4ToU32(color);
}

// Theme.swift arenaSoft(): about one 480p pixel of white under the ink, so the type reads soft.
void Soft(ImDrawList* list, ImFont* font, ImVec2 pos, ImVec4 color, const char* text, float wrap = 0.f) {
    const float size = font->FontSize;
    list->AddText(font, size, ImVec2(pos.x + S(0.28f), pos.y + S(0.32f)), U32(White(0.32f * color.w)), text,
                  nullptr, wrap);
    list->AddText(font, size, pos, U32(color), text, nullptr, wrap);
}

}  // namespace

ImVec4 Yellow(float alpha) { return ImVec4(0.98f, 0.86f, 0.02f, alpha); }
ImVec4 White(float alpha) { return ImVec4(1.f, 1.f, 1.f, alpha); }
ImVec4 Ghost(float alpha) { return ImVec4(0.55f, 0.64f, 0.78f, alpha); }
ImVec4 Hud(float alpha) { return ImVec4(0.28f, 0.45f, 0.82f, alpha); }

float Scale() { return g_scale; }

void LoadFonts(float scale) {
    g_scale = scale > 0.f ? scale : 1.f;
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
#ifdef _WIN32
    const std::string sans = Find({"segoeui.ttf", "arial.ttf"});
    const std::string medium = Find({"seguisb.ttf", "segoeuib.ttf", "arialbd.ttf"});
    const std::string mono = Find({"consola.ttf", "cour.ttf"});
    // The Mac wordmark is Helvetica Neue Condensed Black. Impact is the condensed black face
    // every Windows has.
    const std::string word = Find({"impact.ttf", "ariblk.ttf", "arialbd.ttf"});
#else
    const std::string sans = Find({"DejaVuSans.ttf"});
    const std::string medium = Find({"DejaVuSans-Bold.ttf"});
    const std::string mono = Find({"DejaVuSansMono.ttf"});
    const std::string word = Find({"DejaVuSansCondensed-Bold.ttf", "DejaVuSans-Bold.ttf"});
#endif
    // The first font loaded is ImGui's default: body text at 13 pt.
    Load(sans, S(13.f));
    for (Face& face : g_sans) face.font = Load(sans, S(float(face.points)));
    for (Face& face : g_medium) face.font = Load(medium, S(float(face.points)));
    for (Face& face : g_mono) face.font = Load(mono, S(float(face.points)));
    g_word = Load(word, S(36.f));
}

ImFont* Sans(int points) { return Pick(g_sans, int(IM_ARRAYSIZE(g_sans)), points); }
ImFont* Medium(int points) { return Pick(g_medium, int(IM_ARRAYSIZE(g_medium)), points); }
ImFont* Mono(int points) { return Pick(g_mono, int(IM_ARRAYSIZE(g_mono)), points); }

void ApplyStyle() {
    ImGuiStyle& style = ImGui::GetStyle();
    style = ImGuiStyle();
    ImGui::StyleColorsDark(&style);
    style.WindowPadding = ImVec2(0.f, 0.f);
    style.FramePadding = ImVec2(0.f, 4.f);
    style.ItemSpacing = ImVec2(10.f, 0.f);
    style.ItemInnerSpacing = ImVec2(6.f, 0.f);
    style.WindowBorderSize = 0.f;
    style.ChildBorderSize = 0.f;
    style.FrameBorderSize = 0.f;
    style.ScrollbarSize = 6.f;
    style.ScrollbarRounding = 3.f;
    style.ScaleAllSizes(g_scale);
    ImVec4* c = style.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.f, 0.f, 0.f, 0.f);
    c[ImGuiCol_ChildBg] = ImVec4(0.f, 0.f, 0.f, 0.f);
    c[ImGuiCol_Text] = White();
    c[ImGuiCol_TextDisabled] = Ghost(0.65f);
    c[ImGuiCol_TextSelectedBg] = Yellow(0.35f);
    c[ImGuiCol_FrameBg] = ImVec4(0.f, 0.f, 0.f, 0.f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.f, 0.f, 0.f, 0.f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.f, 0.f, 0.f, 0.f);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0.f, 0.f, 0.f, 0.f);
    c[ImGuiCol_ScrollbarGrab] = Ghost(0.25f);
    c[ImGuiCol_ScrollbarGrabHovered] = Ghost(0.45f);
    c[ImGuiCol_ScrollbarGrabActive] = Ghost(0.6f);
    c[ImGuiCol_NavHighlight] = Yellow(0.6f);
}

void Background(ImDrawList* list, ImVec2 min, ImVec2 max) {
    const float w = max.x - min.x;
    const float h = max.y - min.y;
    list->AddRectFilled(min, max, IM_COL32(0, 0, 0, 255));

    ImFont* digits = Sans(11);
    const ImU32 ink = U32(Hud(0.5f));
    const float origin_x = min.x + w * 0.78f;
    for (int col = 0; col < 7; ++col) {
        uint32_t state = uint32_t(90 + col * 37);
        for (float y = S(28.f); y < h - S(16.f); y += S(18.f)) {
            state = state * 1664525u + 1013904223u;
            const char* bit = ((state >> 28) & 1u) == 0 ? "0" : "1";
            const ImVec2 size = digits->CalcTextSizeA(digits->FontSize, FLT_MAX, 0.f, bit);
            const ImVec2 at(origin_x + S(26.f) * float(col) - size.x * 0.5f, min.y + y - size.y * 0.5f);
            list->AddText(digits, digits->FontSize, at, ink, bit);
        }
    }

    const ImU32 line = U32(Hud(0.62f));
    const float t = S(1.f);
    const float right = max.x - S(48.f);
    auto rect = [&](float x, float y, float rw, float rh) {
        list->AddRect(ImVec2(x, min.y + y), ImVec2(x + S(rw), min.y + y + S(rh)), line, 0.f, 0, t);
    };
    auto ring = [&](float x, float y, float d) {
        const float r = S(d) * 0.5f;
        list->AddCircle(ImVec2(x + r, min.y + y + r), r, line, 32, t);
    };
    rect(right - S(28.f), S(70.f), 34.f, 16.f);
    ring(right - S(18.f), S(110.f), 18.f);
    rect(right - S(40.f), S(156.f), 22.f, 10.f);
    ring(right - S(8.f), S(190.f), 10.f);
    rect(right - S(36.f), h * 0.55f, 40.f, 14.f);
}

void Wordmark() {
    ImDrawList* list = ImGui::GetWindowDrawList();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float height = S(78.f);
    const float mid = at.y + height * 0.5f;
    ImFont* font = g_word ? g_word : ImGui::GetFont();
    const float line = font->FontSize;
    const float gap = S(4.f);
    const float block_h = line * 2.f - gap;
    const float top = mid - block_h * 0.5f;
    const ImVec2 ring_size = font->CalcTextSizeA(line, FLT_MAX, 0.f, "RING");
    const ImVec2 host_size = font->CalcTextSizeA(line, FLT_MAX, 0.f, "HOST");
    const float block_w = ring_size.x > host_size.x ? ring_size.x : host_size.x;
    Soft(list, font, ImVec2(at.x, top), Yellow(), "RING");
    Soft(list, font, ImVec2(at.x, top + line - gap), Yellow(), "HOST");

    const float ring_d = S(30.f);
    const float rule_l = at.x + block_w + S(14.f);
    const float rule_r = at.x + width - ring_d - S(14.f);
    if (rule_r > rule_l) {
        list->AddRectFilled(ImVec2(rule_l, mid - S(1.5f)), ImVec2(rule_r, mid + S(1.5f)), U32(Yellow()));
    }
    const ImVec2 center(at.x + width - ring_d * 0.5f, mid);
    list->AddCircle(center, ring_d * 0.5f - S(2.f), U32(Yellow()), 48, S(4.f));
    list->AddCircleFilled(center, S(5.f), U32(Yellow()), 24);
    ImGui::Dummy(ImVec2(width, height));
}

bool MenuLink(const char* id, const char* title, bool active, bool enabled) {
    ImFont* font = active ? Medium(26) : Sans(26);
    const float pad = S(5.f);
    const ImVec2 text = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.f, title);
    const float width = ImGui::GetContentRegionAvail().x;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::PushID(id);
    const bool clicked = ImGui::InvisibleButton("##link", ImVec2(width > text.x ? width : text.x, text.y + pad * 2.f));
    const bool hovered = enabled && ImGui::IsItemHovered();
    ImGui::PopID();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImVec4 color = active && enabled ? White() : Ghost(enabled ? 0.85f : 0.4f);
    if (hovered && !active) color = Ghost(1.f);
    Soft(ImGui::GetWindowDrawList(), font, ImVec2(at.x, at.y + pad), color, title);
    return clicked && enabled;
}

bool Choice(const char* id, const char* title, bool on) {
    ImFont* font = on ? Medium(20) : Sans(20);
    const float pad = S(2.f);
    const ImVec2 text = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.f, title);
    const float width = ImGui::GetContentRegionAvail().x;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::PushID(id);
    const bool clicked = ImGui::InvisibleButton("##choice", ImVec2(width > text.x ? width : text.x, text.y + pad * 2.f));
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImVec4 color = on ? White() : Ghost(0.8f);
    if (hovered && !on) color = Ghost(1.f);
    Soft(ImGui::GetWindowDrawList(), font, ImVec2(at.x, at.y + pad), color, title);
    return clicked;
}

void GroupLabel(const char* title) {
    ImGui::Dummy(ImVec2(0.f, S(16.f)));
    Text(title, 13, Ghost(0.7f));
    ImGui::Dummy(ImVec2(0.f, S(2.f)));
}

void Text(const char* text, int points, ImVec4 color, float max_width, bool mono) {
    ImFont* font = mono ? Mono(points) : Sans(points);
    float wrap = ImGui::GetContentRegionAvail().x;
    if (max_width > 0.f && S(max_width) < wrap) wrap = S(max_width);
    const ImVec2 size = font->CalcTextSizeA(font->FontSize, FLT_MAX, wrap, text);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    Soft(ImGui::GetWindowDrawList(), font, at, color, text, wrap);
    ImGui::Dummy(size);
}

bool Field(const char* id, std::string* value, const char* hint, float width, int points) {
    ImGui::PushFont(Sans(points));
    ImGui::PushStyleColor(ImGuiCol_Text, White());
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, Ghost(0.55f));
    float avail = ImGui::GetContentRegionAvail().x;
    ImGui::SetNextItemWidth(S(width) < avail ? S(width) : avail);
    const bool changed = ImGui::InputTextWithHint(id, hint, value);
    ImGui::PopStyleColor(2);
    ImGui::PopFont();
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    const ImVec4 rule = ImGui::IsItemActive() ? Yellow() : Yellow(0.8f);
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(min.x, max.y - S(1.f)), max, U32(rule));
    return changed;
}

}  // namespace arena
