#pragma once

#include <cstdint>

#include "core/input.h"

// keyboard and mouse as the console's pad on port 0 (input_kbm.cpp)
namespace kbm {

#if defined(_WIN32)
// app::GameInfo::message: the window thread, after ImGui. Reads key and mouse messages and takes
// only WM_SETCURSOR (to hide the cursor) and its own cursor timer, so ImGui and the host's own F3
// still see the rest. The wheel arrives here as WM_MOUSEWHEEL.
bool Message(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result);
#else
// a mouse-wheel notch (+1 up, -1 down), from whoever owns the host's event pump this frame
// (overlay::Draw forwards ImGui's wheel while the settings panel is closed). On Windows the
// wheel arrives as WM_MOUSEWHEEL in Message instead, so this exists only on the SDL host.
void NoteWheel(int notches);
// D11: the mouse position/buttons, sampled by the window thread (the only thread
// SDL_GetMouseState may be called on) and read by guest polling threads through
// atomics in input_kbm.cpp. Called from the SDL host's event loop each iteration. Also shows or
// hides the cursor, since that is the thread SDL wants it done on.
void NoteMouse(float x, float y, bool right, bool middle);
#endif

// app::GameInfo::pad: any guest thread, each poll. ORs the keyboard and mouse into port 0 and
// reports that port connected, pad or no pad. Never clears what a real controller pressed.
// FUZION_PORT2_KEYS moves the same map to port 2 and leaves port 0 to the physical pad.
void Apply(int port, input::Pad& pad);

// app::GameInfo::pad, before Apply: what the controller (or the scripted pad) reported on that
// port. Any real press counts as controller input for the button prompts and hides the cursor.
void NotePad(int port, const input::Pad& pad);

// Button prompt style, per player. Auto follows that player's last input; the other two are pinned
// and nothing automatic changes them. Stored as glyphs_p1..glyphs_p4 in settings.toml.
enum Glyphs : uint32_t { kGlyphsAuto = 0, kGlyphsPad = 1, kGlyphsKeys = 2 };
constexpr int kPlayers = 4;
extern uint32_t g_glyphs[kPlayers];

// any thread: true when player `port` (0-3) should see keyboard and mouse prompts
bool KeyboardGlyphs(int port);
// the port the keyboard and mouse drive: 0, or 1 under FUZION_PORT2_KEYS
int KeyboardPort();

}  // namespace kbm
