// Keyboard and mouse as the console's pad on port 0.
//
// The game reads nothing but an XINPUT_GAMEPAD: there is no second input path to add a PC control
// scheme to, so the keyboard and the mouse are translated into the same report a controller
// produces. Port 0 is reported connected whether or not a pad is plugged in - a PC always has a
// keyboard - and a real pad on that port is merged with, never overridden: buttons are ORed in
// and an axis is only moved if the keys push it further than the stick already does.
//
// Layout (the console input each binding drives), laid out for a hand on W A S D and one on the
// mouse:
//
//   W A S D                  left stick          walk; menus that read the stick
//   arrow keys               D-pad               menu and dialog navigation
//   mouse movement           D-pad, one press    menus: about every kStepPixels of travel steps
//                            per step            the highlight once in that direction
//   mouse wheel              D-pad up / down     menus: one press per notch
//   left button, space       A                   accept, interact
//   right button, Q          B                   cancel, back (backspace still works)
//   E / R                    X / Y
//   Z / C                    left / right trigger
//   1 / 2                    black / white
//   escape                   Start               pause menu; "press Start" (enter still works)
//   tab                      Back
//   shift / ctrl, middle btn left / right stick click
//
// The right stick has no binding: this title's camera is not turned by the player, so the
// right-button drag and the wheel the sibling port used for it went to menus instead.
//
// The game has no pointer and no idea where its menu items sit on screen, so the mouse cannot
// click an item. It drives the highlight instead: movement and the wheel become D-pad presses,
// queued by the window thread and played out by Apply as press, gap, press, so each one is a
// separate press to the game. Holding a walk key drops what is queued, so a mouse nudged while
// playing does not reach the D-pad. The OS cursor shows while the mouse is in use and hides
// after kCursorIdleMs or as soon as the pad on the keyboard's port is used.
//
// The same activity times drive the button prompt style (KeyboardGlyphs): a player on Auto sees
// keyboard prompts after a key, click, wheel or mouse move, and controller prompts after a pad
// press. A player who pins a style in the F1 panel keeps it.
//
// How the state is collected is the one platform split. On Windows the SDK host owns a Win32
// window and SDL3 is initialised there for gamepads only, with no SDL window at all, so keyboard
// and mouse state comes from the host's window messages through kbm::Message (wired as
// app::GameInfo::message in game_info.cpp); held keys are released on focus loss, because an
// alt-tabbed game gets no WM_KEYUP for them. On Linux and macOS the SDL3 host's event loop feeds
// ImGui and never calls that hook, so Apply polls SDL_GetKeyboardState (documented any-thread) and,
// for the mouse, the cache kbm::NoteMouse fills on the window thread (D11:
// SDL_GetMouseState is main-thread-only and is never called here), gated
// on app::platform::HasFocus() for the real host window. Both paths fill the one State snapshot
// below, and the one Apply() under it merges that snapshot into the pad; the wheel is the one
// event-shaped input: WM_MOUSEWHEEL on Windows, kbm::NoteWheel forwarded from ImGui's wheel by
// overlay::Draw on the SDL host. While the F1 settings panel is up the overlay owns the keyboard
// and the mouse and nothing here reaches the game.
//
// FUZION_PORT2_KEYS (unset, empty, or "0" leaves this off) moves that same map onto port 2
// and does not also merge it into port 1. Port 2 stays connected with no buttons while the
// window is unfocused, so the title sees a second human. The harness records whatever Poll
// returns, so those keys land in the pads file when recording is on.
#include "common/input_kbm.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <mutex>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <SDL3/SDL.h>

#include "app/platform.h"
#endif

#include "common/overlay.h"
#include "core/log.h"

namespace kbm {

uint32_t g_glyphs[kPlayers] = {};  // settings.toml glyphs_p1..glyphs_p4, kGlyphsAuto by default

namespace {

constexpr float kStepPixels = 48.0f;  // mouse travel, in window units, for one menu step
constexpr int64_t kStepForgetMs = 300;  // travel this old no longer counts toward a step
constexpr int kMaxSteps = 3;           // a flicked mouse or spun wheel queues no more than this
constexpr int64_t kStepPressMs = 70;   // each queued step: D-pad held this long...
constexpr int64_t kStepGapMs = 70;     // ...then released this long, so the next is a new press
constexpr int64_t kCursorIdleMs = 3000;  // the cursor hides this long after the mouse stops

int64_t NowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// when each kind of input last reached the game, in steady-clock milliseconds; 0 never
std::atomic<int64_t> g_mouse_ms{0};           // mouse moved, clicked or wheeled
std::atomic<int64_t> g_keys_ms{0};            // any keyboard or mouse input
std::atomic<int64_t> g_pad_ms[kPlayers] = {};  // a controller press on that port

// menu steps from the mouse: the window thread queues them, Apply plays them out. All under the lock
std::mutex g_step_lock;
int g_steps_x = 0, g_steps_y = 0;   // queued: + right, + up
float g_travel_x = 0.0f, g_travel_y = 0.0f;  // window units toward the next step, screen y down
int64_t g_travel_ms = 0;            // when the travel last grew
uint16_t g_step_bit = 0;            // the D-pad bit of the step being pressed
int64_t g_step_until = 0, g_step_ready = 0;  // its press ends, then the next may start

void QueueSteps(int dx, int dy) {
    std::lock_guard lock(g_step_lock);
    g_steps_x = std::clamp(g_steps_x + dx, -kMaxSteps, kMaxSteps);
    g_steps_y = std::clamp(g_steps_y + dy, -kMaxSteps, kMaxSteps);
}

// window thread: the pointer moved by (dx, dy) window units while the game had focus
void NoteMotion(float dx, float dy) {
    if ((dx == 0.0f && dy == 0.0f) || overlay::SettingsOpen()) return;
    const int64_t now = NowMs();
    g_mouse_ms.store(now, std::memory_order_relaxed);
    g_keys_ms.store(now, std::memory_order_relaxed);
    std::lock_guard lock(g_step_lock);
    if (now - g_travel_ms > kStepForgetMs) g_travel_x = g_travel_y = 0.0f;  // a slow drift is not a step
    g_travel_ms = now;
    g_travel_x += dx;
    g_travel_y += dy;
    if (std::abs(g_travel_x) < kStepPixels && std::abs(g_travel_y) < kStepPixels) return;
    if (std::abs(g_travel_x) > std::abs(g_travel_y))
        g_steps_x = std::clamp(g_steps_x + (g_travel_x > 0.0f ? 1 : -1), -kMaxSteps, kMaxSteps);
    else
        g_steps_y = std::clamp(g_steps_y + (g_travel_y < 0.0f ? 1 : -1), -kMaxSteps, kMaxSteps);
    g_travel_x = g_travel_y = 0.0f;
}

// window thread: wheel notches, + away from the player (up)
void NoteWheelSteps(int notches) {
    if (notches == 0 || overlay::SettingsOpen()) return;
    const int64_t now = NowMs();
    g_mouse_ms.store(now, std::memory_order_relaxed);
    g_keys_ms.store(now, std::memory_order_relaxed);
    QueueSteps(0, notches);
}

// a mouse button went down
void NoteClick() { g_mouse_ms.store(NowMs(), std::memory_order_relaxed); }

// guest thread, from Apply: the D-pad bit a queued step holds on this poll. Walking drops the
// queue, so a mouse nudged mid-game does not press the D-pad
uint16_t StepButtons(int64_t now, bool walking) {
    std::lock_guard lock(g_step_lock);
    if (walking) {
        g_steps_x = g_steps_y = 0;
        g_travel_x = g_travel_y = 0.0f;
    }
    if (now < g_step_until) return g_step_bit;
    if (now < g_step_ready) return 0;
    uint16_t bit = 0;
    if (g_steps_y > 0) {
        bit = 0x0001;  // up
        g_steps_y--;
    } else if (g_steps_y < 0) {
        bit = 0x0002;  // down
        g_steps_y++;
    } else if (g_steps_x < 0) {
        bit = 0x0004;  // left
        g_steps_x++;
    } else if (g_steps_x > 0) {
        bit = 0x0008;  // right
        g_steps_x--;
    }
    if (bit == 0) return 0;
    g_step_bit = bit;
    g_step_until = now + kStepPressMs;
    g_step_ready = g_step_until + kStepGapMs;
    return bit;
}

// the OS cursor shows while the mouse is in use: moved, clicked or wheeled in the last
// kCursorIdleMs and not since overtaken by the pad on the keyboard's port. The settings panel
// always has one
bool CursorWanted() {
    if (overlay::SettingsOpen()) return true;
    const int64_t mouse = g_mouse_ms.load(std::memory_order_relaxed);
    if (mouse == 0 || NowMs() - mouse > kCursorIdleMs) return false;
    return g_pad_ms[KeyboardPort()].load(std::memory_order_relaxed) <= mouse;
}

// the logical keys Apply reads, whichever platform collected them
enum class Key : size_t {
    WalkLeft,   // A
    WalkRight,  // D
    WalkDown,   // S
    WalkUp,     // W
    DpadUp,
    DpadDown,
    DpadLeft,
    DpadRight,
    Start,       // escape or enter
    Back,        // tab
    LeftClick,   // shift
    RightClick,  // ctrl
    A,           // space
    B,           // Q or backspace
    X,           // E
    Y,           // R
    Black,  // 1
    White,  // 2
    LeftTrigger,   // Z
    RightTrigger,  // C
    Count,
};

// one frame's keyboard and mouse, collected by the platform path; Apply is the only reader
struct State {
    bool down[size_t(Key::Count)] = {};
    bool lmb = false;  // left mouse button: A
    bool rmb = false;  // right mouse button: B
    bool mmb = false;  // middle mouse button: right stick click

    bool Down(Key key) const { return down[size_t(key)]; }
    void Set(Key key, bool held) { down[size_t(key)] = held; }
};

// -1, 0 or +1 from a pair of keys
float Axis(bool neg, bool pos) { return float(pos ? 1 : 0) - float(neg ? 1 : 0); }

// a direction into the console's stick: clamped to the circle a real stick reaches, so a diagonal
// is not 1.41 times a cardinal, and only applied where it pushes further than the pad already does
void Deflect(float x, float y, int16_t& out_x, int16_t& out_y) {
    const float len = std::sqrt(x * x + y * y);
    if (len > 1.0f) {
        x /= len;
        y /= len;
    }
    const int vx = int(x * 32767.0f), vy = int(y * 32767.0f);
    if (std::abs(vx) > std::abs(int(out_x))) out_x = int16_t(vx);
    if (std::abs(vy) > std::abs(int(out_y))) out_y = int16_t(vy);
}

void Press(uint8_t& analog) { analog = 0xFF; }  // the Xbox pressure byte; the game tests != 0

#if defined(_WIN32)

// the window thread writes these through Message, the guest's polling threads read them
std::atomic<bool> g_down[256];      // by virtual-key code
std::atomic<bool> g_focus{false};   // the game window has the keyboard
std::atomic<bool> g_lmb{false};     // left mouse button: A
std::atomic<bool> g_rmb{false};     // right mouse button: B
std::atomic<bool> g_mmb{false};     // middle mouse button: right stick click

constexpr UINT_PTR kCursorTimer = 0x46465543;  // 'FFUC': this file's timer on the game window

bool DownVk(int vk) { return g_down[vk].load(std::memory_order_relaxed); }

void ReleaseAll() {
    for (std::atomic<bool>& key : g_down) key.store(false, std::memory_order_relaxed);
    g_lmb.store(false, std::memory_order_relaxed);
    g_rmb.store(false, std::memory_order_relaxed);
    g_mmb.store(false, std::memory_order_relaxed);
}

bool PlatformFocused() { return g_focus.load(std::memory_order_relaxed); }

bool Collect(State& state) {
    state.Set(Key::WalkLeft, DownVk('A'));
    state.Set(Key::WalkRight, DownVk('D'));
    state.Set(Key::WalkDown, DownVk('S'));
    state.Set(Key::WalkUp, DownVk('W'));
    state.Set(Key::DpadUp, DownVk(VK_UP));
    state.Set(Key::DpadDown, DownVk(VK_DOWN));
    state.Set(Key::DpadLeft, DownVk(VK_LEFT));
    state.Set(Key::DpadRight, DownVk(VK_RIGHT));
    state.Set(Key::Start, DownVk(VK_ESCAPE) || DownVk(VK_RETURN));
    state.Set(Key::Back, DownVk(VK_TAB));
    state.Set(Key::LeftClick, DownVk(VK_SHIFT));
    state.Set(Key::RightClick, DownVk(VK_CONTROL));
    state.Set(Key::A, DownVk(VK_SPACE));
    state.Set(Key::B, DownVk('Q') || DownVk(VK_BACK));
    state.Set(Key::X, DownVk('E'));
    state.Set(Key::Y, DownVk('R'));
    state.Set(Key::Black, DownVk('1'));
    state.Set(Key::White, DownVk('2'));
    state.Set(Key::LeftTrigger, DownVk('Z'));
    state.Set(Key::RightTrigger, DownVk('C'));
    state.lmb = g_lmb.load(std::memory_order_relaxed);
    state.rmb = g_rmb.load(std::memory_order_relaxed);
    state.mmb = g_mmb.load(std::memory_order_relaxed);
    return true;
}

// window thread: show or hide the cursor to match CursorWanted. Windows asks for the cursor in
// WM_SETCURSOR only when the pointer moves, so a hide with the mouse at rest is done here, from
// the timer, and only while the pointer is over the client area
void ApplyCursor(HWND hwnd) {
    static bool shown = true;
    const bool want = CursorWanted();
    if (want == shown) return;
    shown = want;
    POINT p{};
    RECT client{};
    if (!GetCursorPos(&p) || WindowFromPoint(p) != hwnd || !ScreenToClient(hwnd, &p) || !GetClientRect(hwnd, &client) ||
        !PtInRect(&client, p))
        return;
    SetCursor(want ? LoadCursorW(nullptr, IDC_ARROW) : nullptr);
}

#else

// D11: mouse state cached by the window thread through NoteMouse (below), read by
// guest polling threads here. SDL_GetMouseState is main-thread-only, so Collect
// never calls it; these atomics are the whole cross-thread surface, exactly as
// the Windows path's g_lmb / g_rmb / g_mmb above.
std::atomic<bool> g_mouse_lmb{false};  // left mouse button: A
std::atomic<bool> g_mouse_rmb{false};  // right mouse button: B
std::atomic<bool> g_mouse_mmb{false};  // middle mouse button: right stick click

bool PlatformFocused() { return app::platform::HasFocus(); }

// FUZION_KEYLOG=<path>: append one line each time a mapped key goes down or up.
// The line is "<ms> DOWN|UP <token>" with the same token names FUZION_STEP reads,
// so a play-through can be replayed. Unset: nothing is written.
void NoteKeyLog(const State& state) {
    static const char* path = std::getenv("FUZION_KEYLOG");
    if (!path || !path[0]) return;
    static const char* kName[] = {
        "LSLEFT", "LSRIGHT", "LSDOWN", "LSUP",  "UP",    "DOWN",  "LEFT", "RIGHT", "START", "BACK",
        "LTHUMB", "RTHUMB",  "A",      "B",     "X",     "Y",     "BLACK", "WHITE", "LT",   "RT",
    };
    static_assert(std::size(kName) == size_t(Key::Count));
    static std::mutex mu;
    static bool prev[size_t(Key::Count)]{};
    static FILE* out = nullptr;
    std::lock_guard lock(mu);
    if (!out) {
        out = std::fopen(path, "a");
        if (!out) return;
    }
    for (size_t i = 0; i < size_t(Key::Count); i++) {
        if (state.down[i] == prev[i]) continue;
        prev[i] = state.down[i];
        std::fprintf(out, "%lld %s %s\n", static_cast<long long>(NowMs()), state.down[i] ? "DOWN" : "UP", kName[i]);
        std::fflush(out);
    }
}

bool Collect(State& state) {
    const bool* keys = SDL_GetKeyboardState(nullptr);
    if (!keys) return false;
    auto down = [keys](SDL_Scancode scan) { return keys[scan]; };

    state.Set(Key::WalkLeft, down(SDL_SCANCODE_A));
    state.Set(Key::WalkRight, down(SDL_SCANCODE_D));
    state.Set(Key::WalkDown, down(SDL_SCANCODE_S));
    state.Set(Key::WalkUp, down(SDL_SCANCODE_W));
    state.Set(Key::DpadUp, down(SDL_SCANCODE_UP));
    state.Set(Key::DpadDown, down(SDL_SCANCODE_DOWN));
    state.Set(Key::DpadLeft, down(SDL_SCANCODE_LEFT));
    state.Set(Key::DpadRight, down(SDL_SCANCODE_RIGHT));
    state.Set(Key::Start, down(SDL_SCANCODE_ESCAPE) || down(SDL_SCANCODE_RETURN) || down(SDL_SCANCODE_KP_ENTER));
    state.Set(Key::Back, down(SDL_SCANCODE_TAB));
    state.Set(Key::LeftClick, down(SDL_SCANCODE_LSHIFT) || down(SDL_SCANCODE_RSHIFT));
    state.Set(Key::RightClick, down(SDL_SCANCODE_LCTRL) || down(SDL_SCANCODE_RCTRL));
    state.Set(Key::A, down(SDL_SCANCODE_SPACE));
    state.Set(Key::B, down(SDL_SCANCODE_Q) || down(SDL_SCANCODE_BACKSPACE));
    state.Set(Key::X, down(SDL_SCANCODE_E));
    state.Set(Key::Y, down(SDL_SCANCODE_R));
    state.Set(Key::Black, down(SDL_SCANCODE_1));
    state.Set(Key::White, down(SDL_SCANCODE_2));
    state.Set(Key::LeftTrigger, down(SDL_SCANCODE_Z));
    state.Set(Key::RightTrigger, down(SDL_SCANCODE_C));

    // D11: the window thread's cached sample, not SDL_GetMouseState on this guest thread
    state.lmb = g_mouse_lmb.load(std::memory_order_relaxed);
    state.rmb = g_mouse_rmb.load(std::memory_order_relaxed);
    state.mmb = g_mouse_mmb.load(std::memory_order_relaxed);
    NoteKeyLog(state);
    return true;
}

#endif

}  // namespace

#if defined(_WIN32)

bool Message(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result) {
    HWND window = static_cast<HWND>(hwnd);
    static bool timer = false;
    if (!timer) timer = SetTimer(window, kCursorTimer, 200, nullptr) != 0;
    switch (msg) {
        case WM_KEYDOWN:
            if (wp < 256) g_down[wp].store(true, std::memory_order_relaxed);
            break;
        case WM_KEYUP:
            if (wp < 256) g_down[wp].store(false, std::memory_order_relaxed);
            break;
        // alt is the window's (alt-tab, alt-F4): WM_SYSKEY* is deliberately not tracked
        case WM_SETFOCUS:
            g_focus.store(true, std::memory_order_relaxed);
            break;
        case WM_KILLFOCUS:
            g_focus.store(false, std::memory_order_relaxed);
            ReleaseAll();  // keys held at alt-tab get no WM_KEYUP
            break;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) {
                g_focus.store(false, std::memory_order_relaxed);
                ReleaseAll();
            } else {
                g_focus.store(true, std::memory_order_relaxed);
            }
            break;
        case WM_MOUSEMOVE: {
            // spurious repeats at the same spot move nothing
            static int last_x = INT32_MIN, last_y = 0;
            const int x = int(int16_t(lp & 0xFFFF)), y = int(int16_t((lp >> 16) & 0xFFFF));
            if (last_x != INT32_MIN && PlatformFocused()) NoteMotion(float(x - last_x), float(y - last_y));
            last_x = x;
            last_y = y;
            ApplyCursor(window);
            break;
        }
        case WM_LBUTTONDOWN:
            g_lmb.store(true, std::memory_order_relaxed);
            NoteClick();
            ApplyCursor(window);
            break;
        case WM_LBUTTONUP:
            g_lmb.store(false, std::memory_order_relaxed);
            break;
        case WM_RBUTTONDOWN:
            g_rmb.store(true, std::memory_order_relaxed);
            NoteClick();
            ApplyCursor(window);
            break;
        case WM_RBUTTONUP:
            g_rmb.store(false, std::memory_order_relaxed);
            break;
        case WM_MBUTTONDOWN:
            g_mmb.store(true, std::memory_order_relaxed);
            NoteClick();
            ApplyCursor(window);
            break;
        case WM_MBUTTONUP:
            g_mmb.store(false, std::memory_order_relaxed);
            break;
        case WM_MOUSEWHEEL: {
            // a precision touchpad sends parts of a notch: they add up to whole ones
            static int wheel = 0;
            wheel += GET_WHEEL_DELTA_WPARAM(wp);
            const int notches = wheel / WHEEL_DELTA;
            wheel -= notches * WHEEL_DELTA;
            NoteWheelSteps(notches);
            ApplyCursor(window);
            break;
        }
        case WM_SETCURSOR:
            // ImGui answers this itself while the settings panel is up
            if (LOWORD(lp) == HTCLIENT && !CursorWanted()) {
                SetCursor(nullptr);
                *result = TRUE;
                return true;
            }
            break;
        case WM_TIMER:
            if (wp != kCursorTimer) break;
            ApplyCursor(window);
            *result = 0;
            return true;
        default:
            break;
    }
    return false;
}

#else

void NoteWheel(int notches) { NoteWheelSteps(notches); }

// D11: window thread only; publishes the sample Collect reads on guest threads, and shows or
// hides the cursor here because SDL wants that on this thread
void NoteMouse(float x, float y, bool right, bool middle) {
    // the left button is not in the host's call; this is the window thread, where asking SDL is allowed
    const bool left = (SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK) != 0;
    static float last_x = 0.0f, last_y = 0.0f;
    static bool have_last = false;
    if (have_last && PlatformFocused()) NoteMotion(x - last_x, y - last_y);
    last_x = x;
    last_y = y;
    have_last = true;
    if ((left && !g_mouse_lmb.load(std::memory_order_relaxed)) || (right && !g_mouse_rmb.load(std::memory_order_relaxed)) ||
        (middle && !g_mouse_mmb.load(std::memory_order_relaxed)))
        NoteClick();
    g_mouse_lmb.store(left, std::memory_order_relaxed);
    g_mouse_rmb.store(right, std::memory_order_relaxed);
    g_mouse_mmb.store(middle, std::memory_order_relaxed);

    // ImGui's backend shows the cursor while the panel is up; on close it is set again from here
    static int shown = -1;  // -1: not known
    if (overlay::SettingsOpen()) {
        shown = -1;
        return;
    }
    const bool want = CursorWanted();
    if (shown != int(want)) {
        app::platform::SetCursorVisible(want);
        shown = int(want);
    }
}

#endif

int KeyboardPort() {
    // Same test as det::C()'s FUZION_PORT2_KEYS read. Env only: this file does not see argv.
    static const int port = [] {
        const char* v = std::getenv("FUZION_PORT2_KEYS");
        return v && v[0] && std::strcmp(v, "0") != 0 ? 1 : 0;
    }();
    return port;
}

bool KeyboardGlyphs(int port) {
    if (port < 0 || port >= kPlayers) return false;
    const uint32_t pick = std::atomic_ref<uint32_t>(g_glyphs[port]).load(std::memory_order_relaxed);
    if (pick == kGlyphsKeys) return true;
    if (pick == kGlyphsPad) return false;
    // Auto: only the keyboard's port has a keyboard. With nothing pressed yet it shows keys, as
    // a PC always has a keyboard
    if (port != KeyboardPort()) return false;
    return g_keys_ms.load(std::memory_order_relaxed) >= g_pad_ms[port].load(std::memory_order_relaxed);
}

void NotePad(int port, const input::Pad& pad) {
    if (port < 0 || port >= kPlayers || !pad.connected) return;
    constexpr int kStick = 8000;  // past a worn stick's drift
    bool active = pad.buttons != 0 || std::abs(int(pad.lx)) > kStick || std::abs(int(pad.ly)) > kStick ||
                  std::abs(int(pad.rx)) > kStick || std::abs(int(pad.ry)) > kStick;
    for (uint8_t b : pad.analog) active = active || b > 0x20;
    if (active) g_pad_ms[port].store(NowMs(), std::memory_order_relaxed);
}

void Apply(int port, input::Pad& pad) {
    if (port != KeyboardPort()) return;
    pad.connected = true;  // keyboard pad: port 0, or port 2 when FUZION_PORT2_KEYS is set
    // no focus: nothing is held. The overlay's settings panel owns both devices while it is up
    if (!PlatformFocused() || overlay::SettingsOpen()) return;

    State state;
    if (!Collect(state)) return;

    static std::atomic<bool> logged{false};

    // left stick: walk, and the menus that read the stick
    const float lx = Axis(state.Down(Key::WalkLeft), state.Down(Key::WalkRight));
    const float ly = Axis(state.Down(Key::WalkDown), state.Down(Key::WalkUp));
    if (lx != 0.0f || ly != 0.0f) Deflect(lx, ly, pad.lx, pad.ly);

    uint16_t buttons = 0;
    if (state.Down(Key::DpadUp)) buttons |= 0x0001;
    if (state.Down(Key::DpadDown)) buttons |= 0x0002;
    if (state.Down(Key::DpadLeft)) buttons |= 0x0004;
    if (state.Down(Key::DpadRight)) buttons |= 0x0008;
    if (state.Down(Key::Start)) buttons |= 0x0010;  // Start
    if (state.Down(Key::Back)) buttons |= 0x0020;   // Back
    if (state.Down(Key::LeftClick)) buttons |= 0x0040;  // left stick click
    if (state.Down(Key::RightClick) || state.mmb) buttons |= 0x0080;  // right stick click

    uint8_t analog[8] = {};
    if (state.Down(Key::A) || state.lmb) Press(analog[0]);  // A
    if (state.Down(Key::B) || state.rmb) Press(analog[1]);  // B
    if (state.Down(Key::X)) Press(analog[2]);            // X
    if (state.Down(Key::Y)) Press(analog[3]);            // Y
    if (state.Down(Key::Black)) Press(analog[4]);        // black
    if (state.Down(Key::White)) Press(analog[5]);        // white
    if (state.Down(Key::LeftTrigger)) Press(analog[6]);  // left trigger
    if (state.Down(Key::RightTrigger)) Press(analog[7]); // right trigger
    for (int i = 0; i < 8; i++)
        if (analog[i] > pad.analog[i]) pad.analog[i] = analog[i];

    const bool active = buttons != 0 || lx != 0.0f || ly != 0.0f ||
                        std::any_of(std::begin(analog), std::end(analog), [](uint8_t b) { return b != 0; });
    const int64_t now = NowMs();
    if (active) g_keys_ms.store(now, std::memory_order_relaxed);

    // the mouse's queued menu steps, after the keys so a held arrow is not counted as a step
    buttons |= StepButtons(now, lx != 0.0f || ly != 0.0f);
    pad.buttons = uint16_t(pad.buttons | buttons);

    if (active && !logged.exchange(true))
        LOGI("input: keyboard and mouse on port %d (WASD walk, mouse and wheel step menus, left click A, right click B)",
             port + 1);
}

}  // namespace kbm
