#pragma once

// Button prompt art, drawn with ImGui shapes (glyphs.cpp). Original art: plain keycaps, a mouse
// outline and monochrome pad shapes, no platform's or game's assets.
namespace glyphs {

// a console input, as a prompt names it
enum class Button { A, B, X, Y, Black, White, LeftTrigger, RightTrigger, Start, Back, LeftStick, RightStick,
                    LeftClick, RightClick, Dpad };

// ImGui frame, UiLock held: one prompt at the cursor, on the current line. keys draws the keyboard
// and mouse binding for it (input_kbm.cpp's layout), otherwise the controller's
void Draw(Button button, bool keys);

}  // namespace glyphs
