// Button prompt art. Every shape is drawn here from ImGui primitives at the current font size, so
// it scales with the overlay and needs no texture: keycaps for keys, a mouse outline with the used
// button lit, and plain monochrome shapes for the pad (round face buttons, trigger tabs, pills for
// Start and Back, a ring for a stick, a cross for the D-pad). None of it is copied from a
// platform's or a game's own prompt art.
#include "common/glyphs.h"

#include <algorithm>
#include <cfloat>

#include <imgui.h>

namespace glyphs {

namespace {

const ImU32 kFill = IM_COL32(52, 54, 62, 255);
const ImU32 kShade = IM_COL32(30, 31, 36, 255);
const ImU32 kLine = IM_COL32(205, 208, 218, 255);
const ImU32 kText = IM_COL32(240, 241, 245, 255);
const ImU32 kLit = IM_COL32(236, 178, 64, 255);  // the mouse button or stick part in use

float Height() { return ImGui::GetFontSize() * 1.4f; }

// one part of a prompt: reserve its box on the current line and hand back its top-left corner
ImVec2 Reserve(float w, bool first) {
    if (!first) ImGui::SameLine(0.0f, Height() * 0.18f);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy({w, Height()});
    return at;
}

// text centred on a point, shrunk to fit max_w
void Label(const char* text, ImVec2 centre, float max_w, ImU32 colour = kText) {
    float size = ImGui::GetFontSize();
    ImVec2 extent = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
    if (extent.x > max_w && extent.x > 0.0f) {
        size *= max_w / extent.x;
        extent = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
    }
    ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), size, {centre.x - extent.x * 0.5f, centre.y - extent.y * 0.5f},
                                        colour, text);
}

void Triangle(ImVec2 c, float r, int dir) {  // dir 0 up, 1 down, 2 left, 3 right
    ImDrawList* dl = ImGui::GetWindowDrawList();
    switch (dir) {
        case 0: dl->AddTriangleFilled({c.x, c.y - r}, {c.x + r, c.y + r * 0.7f}, {c.x - r, c.y + r * 0.7f}, kText); break;
        case 1: dl->AddTriangleFilled({c.x, c.y + r}, {c.x - r, c.y - r * 0.7f}, {c.x + r, c.y - r * 0.7f}, kText); break;
        case 2: dl->AddTriangleFilled({c.x - r, c.y}, {c.x + r * 0.7f, c.y - r}, {c.x + r * 0.7f, c.y + r}, kText); break;
        default: dl->AddTriangleFilled({c.x + r, c.y}, {c.x - r * 0.7f, c.y + r}, {c.x - r * 0.7f, c.y - r}, kText); break;
    }
}

// a keycap: a raised rounded key with its legend, or an arrow when arrow >= 0
void Key(const char* legend, bool first, int arrow = -1) {
    const float h = Height();
    const float text_w = legend ? ImGui::CalcTextSize(legend).x : 0.0f;
    const float w = std::max(h, text_w + h * 0.55f);
    const ImVec2 a = Reserve(w, first);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float r = h * 0.2f;
    dl->AddRectFilled(a, {a.x + w, a.y + h}, kShade, r);                      // the key's side
    dl->AddRectFilled(a, {a.x + w, a.y + h * 0.88f}, kFill, r);               // its top
    dl->AddRect(a, {a.x + w, a.y + h}, kLine, r, 0, std::max(1.0f, h * 0.06f));
    const ImVec2 c{a.x + w * 0.5f, a.y + h * 0.44f};
    if (arrow >= 0) Triangle(c, h * 0.2f, arrow);
    else Label(legend, c, w - h * 0.25f);
}

enum class MousePart { Left, Right, Middle, Wheel, Move };

// a mouse seen from above, the part in use lit; Move adds arrows either side
void Mouse(MousePart part, bool first) {
    const float h = Height();
    const float body_w = h * 0.68f;
    const float side = part == MousePart::Move ? h * 0.32f : 0.0f;
    const float marks = part == MousePart::Wheel ? h * 0.3f : 0.0f;  // room for the wheel's up and down marks
    const ImVec2 a = Reserve(body_w + side * 2.0f + marks, first);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 b0{a.x + side, a.y}, b1{a.x + side + body_w, a.y + h};
    const float r = body_w * 0.45f, mid_x = (b0.x + b1.x) * 0.5f, split_y = a.y + h * 0.42f;
    const float thick = std::max(1.0f, h * 0.06f);
    dl->AddRectFilled(b0, b1, kFill, r);
    if (part == MousePart::Left) dl->AddRectFilled(b0, {mid_x, split_y}, kLit, r, ImDrawFlags_RoundCornersTopLeft);
    if (part == MousePart::Right) dl->AddRectFilled({mid_x, b0.y}, {b1.x, split_y}, kLit, r, ImDrawFlags_RoundCornersTopRight);
    dl->AddRect(b0, b1, kLine, r, 0, thick);
    dl->AddLine({b0.x, split_y}, {b1.x, split_y}, kLine, thick);
    dl->AddLine({mid_x, b0.y}, {mid_x, split_y}, kLine, thick);
    if (part == MousePart::Middle || part == MousePart::Wheel) {
        const float ww = body_w * 0.18f;
        dl->AddRectFilled({mid_x - ww, a.y + h * 0.1f}, {mid_x + ww, a.y + h * 0.36f},
                          part == MousePart::Wheel ? kLit : kLine, ww);
        if (part == MousePart::Wheel) {  // up and down marks beside the wheel
            Triangle({b1.x + marks * 0.5f, a.y + h * 0.14f}, ww, 0);
            Triangle({b1.x + marks * 0.5f, a.y + h * 0.38f}, ww, 1);
        }
    }
    if (part == MousePart::Move) {
        const float tr = h * 0.12f;
        Triangle({a.x + side * 0.45f, a.y + h * 0.5f}, tr, 2);
        Triangle({b1.x + side * 0.55f, a.y + h * 0.5f}, tr, 3);
        Triangle({mid_x, a.y + h * 0.68f}, tr * 0.8f, 0);
        Triangle({mid_x, a.y + h * 0.86f}, tr * 0.8f, 1);
    }
}

// a round face button with its letter; a lettered circle, filled grey, for every one of them
void Face(const char* letter, bool first, ImU32 fill = kFill, ImU32 text = kText) {
    const float h = Height();
    const ImVec2 a = Reserve(h, first);
    const ImVec2 c{a.x + h * 0.5f, a.y + h * 0.5f};
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddCircleFilled(c, h * 0.46f, fill);
    dl->AddCircle(c, h * 0.46f, kLine, 0, std::max(1.0f, h * 0.06f));
    if (letter[0]) Label(letter, c, h * 0.7f, text);
}

// a shoulder trigger: a tab rounded on top
void Trigger(const char* legend, bool first) {
    const float h = Height(), w = h * 1.15f;
    const ImVec2 a = Reserve(w, first);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, {a.x + w, a.y + h}, kFill, h * 0.45f, ImDrawFlags_RoundCornersTop);
    dl->AddRect(a, {a.x + w, a.y + h}, kLine, h * 0.45f, ImDrawFlags_RoundCornersTop, std::max(1.0f, h * 0.06f));
    Label(legend, {a.x + w * 0.5f, a.y + h * 0.55f}, w * 0.8f);
}

// Start and Back: a small pill
void Pill(const char* legend, bool first) {
    const float h = Height();
    const float w = ImGui::CalcTextSize(legend).x * 0.8f + h * 0.7f;
    const ImVec2 a = Reserve(w, first);
    const ImVec2 p0{a.x, a.y + h * 0.18f}, p1{a.x + w, a.y + h * 0.82f};
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, kFill, h * 0.32f);
    dl->AddRect(p0, p1, kLine, h * 0.32f, 0, std::max(1.0f, h * 0.06f));
    Label(legend, {a.x + w * 0.5f, a.y + h * 0.5f}, w - h * 0.4f);
}

// a thumbstick from above: a ring round a cap; pressed in, the cap is lit
void Stick(const char* side, bool click, bool first) {
    const float h = Height();
    const ImVec2 a = Reserve(h, first);
    const ImVec2 c{a.x + h * 0.5f, a.y + h * 0.5f};
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddCircle(c, h * 0.46f, kLine, 0, std::max(1.0f, h * (click ? 0.1f : 0.06f)));
    dl->AddCircleFilled(c, h * 0.3f, click ? kLit : kFill);
    Label(side, c, h * 0.45f, click ? kShade : kText);
}

// the D-pad: a cross
void Dpad(bool first) {
    const float h = Height();
    const ImVec2 a = Reserve(h, first);
    const float t = h * 0.17f, c_x = a.x + h * 0.5f, c_y = a.y + h * 0.5f, e = h * 0.47f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled({c_x - t, c_y - e}, {c_x + t, c_y + e}, kFill, t * 0.4f);
    dl->AddRectFilled({c_x - e, c_y - t}, {c_x + e, c_y + t}, kFill, t * 0.4f);
    dl->AddRect({c_x - t, c_y - e}, {c_x + t, c_y + e}, kLine, t * 0.4f, 0, std::max(1.0f, h * 0.05f));
    dl->AddRect({c_x - e, c_y - t}, {c_x + e, c_y + t}, kLine, t * 0.4f, 0, std::max(1.0f, h * 0.05f));
    dl->AddRectFilled({c_x - t + 1.0f, c_y - t + 1.0f}, {c_x + t - 1.0f, c_y + t - 1.0f}, kFill);  // the hub
}

// "or" between two alternative bindings
void Or() {
    ImGui::SameLine(0.0f, Height() * 0.25f);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("/");
}

void DrawPad(Button button) {
    switch (button) {
        case Button::A: Face("A", true); break;
        case Button::B: Face("B", true); break;
        case Button::X: Face("X", true); break;
        case Button::Y: Face("Y", true); break;
        case Button::Black: Face("", true, IM_COL32(12, 12, 14, 255)); break;
        case Button::White: Face("", true, IM_COL32(236, 236, 240, 255)); break;
        case Button::LeftTrigger: Trigger("L", true); break;
        case Button::RightTrigger: Trigger("R", true); break;
        case Button::Start: Pill("START", true); break;
        case Button::Back: Pill("BACK", true); break;
        case Button::LeftStick: Stick("L", false, true); break;
        case Button::RightStick: Stick("R", false, true); break;
        case Button::LeftClick: Stick("L", true, true); break;
        case Button::RightClick: Stick("R", true, true); break;
        case Button::Dpad: Dpad(true); break;
    }
}

// input_kbm.cpp's layout; keep the two in step
void DrawKeys(Button button) {
    switch (button) {
        case Button::A:
            Mouse(MousePart::Left, true);
            Or();
            Key("Space", false);
            break;
        case Button::B:
            Mouse(MousePart::Right, true);
            Or();
            Key("Q", false);
            break;
        case Button::X: Key("E", true); break;
        case Button::Y: Key("R", true); break;
        case Button::Black: Key("1", true); break;
        case Button::White: Key("2", true); break;
        case Button::LeftTrigger: Key("Z", true); break;
        case Button::RightTrigger: Key("C", true); break;
        case Button::Start: Key("Esc", true); break;
        case Button::Back: Key("Tab", true); break;
        case Button::LeftStick:
            Key("W", true);
            Key("A", false);
            Key("S", false);
            Key("D", false);
            break;
        case Button::RightStick:
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("not bound");
            break;
        case Button::LeftClick: Key("Shift", true); break;
        case Button::RightClick:
            Key("Ctrl", true);
            Or();
            Mouse(MousePart::Middle, false);
            break;
        case Button::Dpad:
            Mouse(MousePart::Move, true);
            Or();
            Mouse(MousePart::Wheel, false);
            Or();
            for (int dir = 0; dir < 4; dir++) Key(nullptr, false, dir);
            break;
    }
}

}  // namespace

void Draw(Button button, bool keys) {
    if (keys) DrawKeys(button);
    else DrawPad(button);
}

}  // namespace glyphs
