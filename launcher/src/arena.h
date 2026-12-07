#pragma once

// The Mac launcher's look (macos/launcher/Sources/Theme.swift and ArenaBackground.swift),
// drawn with Dear ImGui. Sizes are the Mac's points, times the display scale.

#include <string>

#include "imgui.h"

namespace arena {

// Theme.swift: Arena.yellow, white, ghost (unselected rows), hud (the background pattern).
ImVec4 Yellow(float alpha = 1.f);
ImVec4 White(float alpha = 1.f);
ImVec4 Ghost(float alpha = 1.f);
ImVec4 Hud(float alpha = 1.f);

// Loads the faces at this scale. Call before the first frame and when the display scale changes,
// outside a frame. Uses Segoe UI, Impact and Consolas on Windows, DejaVu on Linux, and the
// ImGui font when none is found.
void LoadFonts(float scale);
float Scale();
inline float S(float points) { return points * Scale(); }

ImFont* Sans(int points);    // 11 12 13 14 15 18 20 26
ImFont* Medium(int points);  // 20 26
ImFont* Mono(int points);    // 11 12 13

// The style the launcher window wears: black, no frames, thin scrollbar.
void ApplyStyle();

// Black field, a faint blue binary column, a few outlined shapes.
void Background(ImDrawList* list, ImVec2 min, ImVec2 max);

// RING / HOST, a yellow rule to the right edge, and the ring. Takes the full width at the cursor.
void Wordmark();

// Theme.swift MenuLink: 26 pt, white when active, ghost otherwise. Full width row.
bool MenuLink(const char* id, const char* title, bool active, bool enabled = true);
// Theme.swift Choice: 20 pt, white and medium when on.
bool Choice(const char* id, const char* title, bool on);
// Theme.swift GroupLabel: 13 pt ghost, space above.
void GroupLabel(const char* title);
// Wrapped body text at a Mac size and colour.
void Text(const char* text, int points, ImVec4 color, float max_width = 0.f, bool mono = false);
// The Mac join field: plain text over a yellow underline.
bool Field(const char* id, std::string* value, const char* hint, float width, int points = 18);

}  // namespace arena
