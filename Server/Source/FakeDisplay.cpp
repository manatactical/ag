/*
 * Copyright (c) 2026 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#include "FakeDisplay.hpp"
#include "KeyAndMouse.hpp"
#include "Utils.hpp"

#ifdef JUCE_WINDOWS
#include <windows.h>
#include <windowsx.h>
#include <oleacc.h>
#include <MinHook.h>
#endif

namespace e47::FakeDisplay {

setLogTagStatic("fakedisplay");

const Displays::Display* find(const String& id) {
    for (auto& m : getMonitors()) {
        if (m.id == id) {
            for (auto& d : Desktop::getInstance().getDisplays().displays) {
                if (!d.isMain && d.physicalBounds == m.physicalBounds) {
                    return &d;
                }
            }
        }
    }
    return nullptr;
}

#ifndef JUCE_WINDOWS

std::vector<Monitor> getMonitors() { return {}; }
const Displays::Display* findCached(const String&) { return nullptr; }
void installHooks() {}
void useRealInput() {}
void mouseEvent(const String&, MouseEvType, Point<float>, uint64_t) {}
void mouseScrollEvent(const String&, Point<float>, float, float, uint64_t) {}
void keyEvent(const String&, uint16_t, uint64_t) {}

#else

std::vector<Monitor> getMonitors() {
    std::vector<Monitor> ret;
    DISPLAY_DEVICEW adapter = {};
    adapter.cb = sizeof(adapter);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &adapter, 0); i++) {
        if (!(adapter.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) ||
            (adapter.StateFlags & (DISPLAY_DEVICE_PRIMARY_DEVICE | DISPLAY_DEVICE_MIRRORING_DRIVER))) {
            continue;
        }
        DEVMODEW mode = {};
        mode.dmSize = sizeof(mode);
        if (!EnumDisplaySettingsW(adapter.DeviceName, ENUM_CURRENT_SETTINGS, &mode)) {
            continue;
        }
        int active = 0;
        Monitor found;
        DISPLAY_DEVICEW mon = {};
        mon.cb = sizeof(mon);
        for (DWORD j = 0; EnumDisplayDevicesW(adapter.DeviceName, j, &mon, EDD_GET_DEVICE_INTERFACE_NAME); j++) {
            if (mon.StateFlags & DISPLAY_DEVICE_ACTIVE) {
                active++;
                found.id = String(mon.DeviceID);
                found.name = String(mon.DeviceString);
            }
        }
        // more than one active monitor: the picture is duplicated, somebody could see it on the other one
        if (active == 1 && found.id.isNotEmpty()) {
            found.physicalBounds = {(int)mode.dmPosition.x, (int)mode.dmPosition.y, (int)mode.dmPelsWidth,
                                    (int)mode.dmPelsHeight};
            ret.push_back(found);
        }
    }
    return ret;
}

// Marks posted input. Windows uses none of these bits; the message hook removes them before a plugin sees the message.
static constexpr WPARAM MOUSE_FAKE = 0x8000, MOUSE_ALT = 0x4000;
static constexpr LPARAM KEY_FAKE = 1 << 25, KEY_SHIFT = 1 << 26, KEY_CONTROL = 1 << 27, KEY_ALT = 1 << 28;
// Part of the repeat count, which is always 1 for a key-up.
static constexpr LPARAM KEY_REQUEUED = 1 << 8;

// Set on a window by the sender with a posted mouse move, removed by the receiver when it is ready for the next one
static constexpr const wchar_t* MOVE_PENDING = L"AudioGridderMovePending";

static constexpr int MK_BUTTONS = MK_LBUTTON | MK_RBUTTON | MK_MBUTTON;

static bool hasModifier(uint64_t flags, void (*setter)(uint64_t&)) {
    uint64_t f = 0;
    setter(f);
    return (flags & f) != 0;
}

//
// Receiver: runs in the process that owns the plugin windows. Written on the message thread, the hooked functions read
// it from any thread.
//

static std::atomic_bool g_fake{false};
static std::atomic<POINT> g_pos{POINT{0, 0}};
static std::atomic_int g_buttons{0};
static std::atomic_bool g_shift{false}, g_control{false}, g_alt{false};
static std::atomic<HWND> g_root{nullptr};   // reported as the foreground window
static std::atomic<HWND> g_leave{nullptr};  // wants a WM_MOUSELEAVE
// Plugins move the cursor while a knob is dragged. The client's cursor does not follow, so shift its positions instead.
static std::atomic<POINT> g_warp{POINT{0, 0}};

static decltype(&GetCursorPos) realGetCursorPos;
static decltype(&SetCursorPos) realSetCursorPos;
static decltype(&GetMessagePos) realGetMessagePos;
static decltype(&TrackMouseEvent) realTrackMouseEvent;
static decltype(&GetAsyncKeyState) realGetAsyncKeyState;
static decltype(&GetForegroundWindow) realGetForegroundWindow;
static decltype(&ClipCursor) realClipCursor;
static decltype(&SetActiveWindow) realSetActiveWindow;
static decltype(&SetFocus) realSetFocus;
static decltype(&SetForegroundWindow) realSetForegroundWindow;

// Modifiers per scan code: the WM_CHAR of a key arrives later than its WM_KEYDOWN and has no markers
struct Modifiers {
    bool shift = false, control = false, alt = false;
};
static Modifiers g_keyModifiers[256];

static HWND g_ackWindow = nullptr;  // got a mouse move that is not confirmed yet
static UINT_PTR g_ackTimer = 0;

static BOOL WINAPI fakeGetCursorPos(LPPOINT p) {
    if (!g_fake || nullptr == p) {
        return realGetCursorPos(p);
    }
    *p = g_pos;
    return TRUE;
}

static BOOL WINAPI fakeSetCursorPos(int x, int y) {
    if (!g_fake) {
        return realSetCursorPos(x, y);
    }
    POINT pos = g_pos, warp = g_warp;
    g_warp = POINT{warp.x + x - pos.x, warp.y + y - pos.y};
    g_pos = POINT{x, y};
    return TRUE;
}

static DWORD WINAPI fakeGetMessagePos() {
    if (!g_fake) {
        return realGetMessagePos();
    }
    POINT pos = g_pos;
    return (DWORD)MAKELONG(pos.x, pos.y);
}

static BOOL WINAPI fakeTrackMouseEvent(LPTRACKMOUSEEVENT ev) {
    if (!g_fake || nullptr == ev || (ev->dwFlags & TME_QUERY)) {
        return realTrackMouseEvent(ev);
    }
    // the real cursor is somewhere else, Windows would report at once that it left
    if (ev->dwFlags & TME_LEAVE) {
        if (!(ev->dwFlags & TME_CANCEL)) {
            g_leave = ev->hwndTrack;
        } else if (g_leave == ev->hwndTrack) {
            g_leave = nullptr;
        }
    }
    return TRUE;
}

static bool isFakeKeyDown(int vk) {
    switch (vk) {
        case VK_LBUTTON:
            return g_buttons & MK_LBUTTON;
        case VK_RBUTTON:
            return g_buttons & MK_RBUTTON;
        case VK_MBUTTON:
            return g_buttons & MK_MBUTTON;
        case VK_SHIFT:
        case VK_LSHIFT:
            return g_shift;
        case VK_CONTROL:
        case VK_LCONTROL:
            return g_control;
        case VK_MENU:
        case VK_LMENU:
            return g_alt;
        default:
            return false;
    }
}

static SHORT WINAPI fakeGetAsyncKeyState(int vk) {
    if (!g_fake) {
        return realGetAsyncKeyState(vk);
    }
    return isFakeKeyDown(vk) ? (SHORT)0x8000 : (SHORT)0;
}

static HWND WINAPI fakeGetForegroundWindow() {
    HWND root = g_root;
    return g_fake && nullptr != root ? root : realGetForegroundWindow();
}

static BOOL WINAPI fakeClipCursor(const RECT* r) { return g_fake ? TRUE : realClipCursor(r); }

// Without isolation the server's own windows are in this process too, so activating a plugin window would take the focus
// from the user of the server.
static bool stealsFocus(HWND target) {
    if (!g_fake || nullptr == target) {
        return false;
    }
    auto foreground = realGetForegroundWindow();
    DWORD pid = 0;
    return nullptr != foreground && GetWindowThreadProcessId(foreground, &pid) != 0 && pid == GetCurrentProcessId() &&
           MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST) !=
               MonitorFromWindow(target, MONITOR_DEFAULTTONEAREST);
}

static HWND WINAPI fakeSetActiveWindow(HWND hwnd) { return stealsFocus(hwnd) ? nullptr : realSetActiveWindow(hwnd); }

static HWND WINAPI fakeSetFocus(HWND hwnd) { return stealsFocus(hwnd) ? nullptr : realSetFocus(hwnd); }

static BOOL WINAPI fakeSetForegroundWindow(HWND hwnd) {
    return stealsFocus(hwnd) ? FALSE : realSetForegroundWindow(hwnd);
}

// GetKeyState and TranslateMessage use the key state of the thread
static void updateThreadKeyState() {
    BYTE keys[256];
    if (GetKeyboardState(keys)) {
        for (int vk : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_SHIFT, VK_LSHIFT, VK_RSHIFT, VK_CONTROL, VK_LCONTROL,
                       VK_RCONTROL, VK_MENU, VK_LMENU, VK_RMENU}) {
            bool down = g_fake ? isFakeKeyDown(vk) : (GetAsyncKeyState(vk) & 0x8000) != 0;
            keys[vk] = down ? 0x80 : 0;
        }
        if (g_fake) {
            keys[VK_CAPITAL] = 0;
        }
        SetKeyboardState(keys);
    }
}

static void postLeave() {
    if (auto hwnd = g_leave.exchange(nullptr)) {
        PostMessageW(hwnd, WM_MOUSELEAVE, 0, 0);
    }
}

void useRealInput() {
    bool wasFake = g_fake.exchange(false);
    g_buttons = 0;
    g_shift = g_control = g_alt = false;
    g_warp = POINT{0, 0};
    g_root = nullptr;
    if (wasFake) {
        updateThreadKeyState();
    }
    postLeave();
}

// A real message arrived. A drag of the client goes on with its next message, so keep its state.
static void yieldToRealInput() {
    if (g_buttons == 0) {
        useRealInput();
    } else if (g_fake.exchange(false)) {
        updateThreadKeyState();
    }
}

static void CALLBACK confirmMove(HWND, UINT, UINT_PTR id, DWORD) {
    KillTimer(nullptr, id);
    g_ackTimer = 0;
    if (nullptr != g_ackWindow) {
        RemovePropW(g_ackWindow, MOVE_PENDING);
        g_ackWindow = nullptr;
    }
}

// Windows delivers timers after all other messages and paints, so the plugin has shown this move before the next one
static void confirmMoveWhenIdle(HWND hwnd) {
    if (nullptr != g_ackWindow && g_ackWindow != hwnd) {
        RemovePropW(g_ackWindow, MOVE_PENDING);
    }
    g_ackWindow = hwnd;
    g_ackTimer = SetTimer(nullptr, g_ackTimer, USER_TIMER_MINIMUM, &confirmMove);
}

static void setModifiers(bool shift, bool control, bool alt) {
    g_shift = shift;
    g_control = control;
    g_alt = alt;
    g_fake = true;
    updateThreadKeyState();
}

static void receiveMouse(MSG& msg) {
    bool isWheel = msg.message == WM_MOUSEWHEEL || msg.message == WM_MOUSEHWHEEL;
    auto keys = LOWORD(msg.wParam);
    bool alt = keys & MOUSE_ALT;
    msg.wParam &= ~(MOUSE_FAKE | MOUSE_ALT);

    int buttons = keys & MK_BUTTONS;
    if (g_buttons == 0 && buttons == 0) {
        g_warp = POINT{0, 0};
    }
    POINT pos = {GET_X_LPARAM(msg.lParam), GET_Y_LPARAM(msg.lParam)};
    if (!isWheel) {
        ClientToScreen(msg.hwnd, &pos);
    }
    POINT warp = g_warp;
    pos.x += warp.x;
    pos.y += warp.y;
    g_pos = pos;
    msg.pt = pos;
    if (!isWheel) {
        ScreenToClient(msg.hwnd, &pos);
    }
    msg.lParam = MAKELPARAM(pos.x, pos.y);

    g_buttons = buttons;
    setModifiers(keys & MK_SHIFT, keys & MK_CONTROL, alt);

    if (msg.message == WM_MOUSEMOVE) {
        confirmMoveWhenIdle(msg.hwnd);
    }

    if (g_leave != msg.hwnd) {
        postLeave();
    }

    auto root = GetAncestor(msg.hwnd, GA_ROOT);
    if (!IsWindow(g_root)) {
        g_root = root;
    }

    switch (msg.message) {
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONDBLCLK:
        case WM_MBUTTONDOWN:
        case WM_MBUTTONDBLCLK: {
            // Windows does this for a real click. The window gets active in its thread only, not in the foreground.
            auto res = SendMessageW(msg.hwnd, WM_MOUSEACTIVATE, (WPARAM)root, MAKELPARAM(HTCLIENT, msg.message));
            bool activate = res != MA_NOACTIVATE && res != MA_NOACTIVATEANDEAT &&
                            !(GetWindowLongPtrW(root, GWL_EXSTYLE) & WS_EX_NOACTIVATE);
            if (activate) {
                g_root = root;
                if (GetActiveWindow() != root) {
                    SetActiveWindow(root);
                }
            }
            if (res == MA_ACTIVATEANDEAT || res == MA_NOACTIVATEANDEAT) {
                msg.message = WM_NULL;
            }
            break;
        }
        default:
            break;
    }
}

static void receiveKey(MSG& msg) {
    auto& mods = g_keyModifiers[(msg.lParam >> 16) & 0xff];
    if (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) {
        mods = {(msg.lParam & KEY_SHIFT) != 0, (msg.lParam & KEY_CONTROL) != 0, (msg.lParam & KEY_ALT) != 0};
        setModifiers(mods.shift, mods.control, mods.alt);
    } else if (!(msg.lParam & KEY_REQUEUED)) {
        // the WM_CHAR is behind this message in the queue, but the plugin has to see it before the key is released
        PostMessageW(msg.hwnd, msg.message, msg.wParam, msg.lParam | KEY_REQUEUED);
        msg.message = WM_NULL;
        return;
    } else {
        // the client sends no event for released modifiers, so they end with the key
        setModifiers(false, false, false);
    }
    msg.lParam &= ~(KEY_FAKE | KEY_SHIFT | KEY_CONTROL | KEY_ALT | KEY_REQUEUED);
}

static LRESULT CALLBACK getMessageHook(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION && (wParam & PM_REMOVE)) {
        auto& msg = *reinterpret_cast<MSG*>(lParam);
        if (msg.message >= WM_MOUSEFIRST && msg.message <= WM_MOUSELAST) {
            if (msg.wParam & MOUSE_FAKE) {
                receiveMouse(msg);
            } else {
                yieldToRealInput();
            }
        } else if (msg.message >= WM_NCMOUSEMOVE && msg.message <= WM_NCXBUTTONDBLCLK) {
            yieldToRealInput();
        } else if (msg.message == WM_KEYDOWN || msg.message == WM_KEYUP || msg.message == WM_SYSKEYDOWN ||
                   msg.message == WM_SYSKEYUP) {
            if (msg.lParam & KEY_FAKE) {
                receiveKey(msg);
            } else {
                yieldToRealInput();
            }
        } else if (g_fake && (msg.message == WM_CHAR || msg.message == WM_DEADCHAR || msg.message == WM_SYSCHAR ||
                              msg.message == WM_SYSDEADCHAR)) {
            auto& mods = g_keyModifiers[(msg.lParam >> 16) & 0xff];
            setModifiers(mods.shift, mods.control, mods.alt);
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

template <typename F>
static bool hookFunction(const char* name, F detour, F& original) {
    auto status = MH_CreateHookApi(L"user32", name, reinterpret_cast<LPVOID>(detour),
                                   reinterpret_cast<LPVOID*>(&original));
    if (status != MH_OK) {
        logln("error: can't hook " << name << ": " << MH_StatusToString(status));
    }
    return status == MH_OK;
}

void installHooks() {
    static bool done = false;
    if (done) {
        return;
    }
    done = true;

    bool ok = MH_Initialize() == MH_OK;
    ok = ok && hookFunction("GetCursorPos", &fakeGetCursorPos, realGetCursorPos);
    ok = ok && hookFunction("SetCursorPos", &fakeSetCursorPos, realSetCursorPos);
    ok = ok && hookFunction("GetMessagePos", &fakeGetMessagePos, realGetMessagePos);
    ok = ok && hookFunction("TrackMouseEvent", &fakeTrackMouseEvent, realTrackMouseEvent);
    ok = ok && hookFunction("GetAsyncKeyState", &fakeGetAsyncKeyState, realGetAsyncKeyState);
    ok = ok && hookFunction("GetForegroundWindow", &fakeGetForegroundWindow, realGetForegroundWindow);
    ok = ok && hookFunction("ClipCursor", &fakeClipCursor, realClipCursor);
    ok = ok && hookFunction("SetActiveWindow", &fakeSetActiveWindow, realSetActiveWindow);
    ok = ok && hookFunction("SetFocus", &fakeSetFocus, realSetFocus);
    ok = ok && hookFunction("SetForegroundWindow", &fakeSetForegroundWindow, realSetForegroundWindow);
    ok = ok && MH_EnableHook(MH_ALL_HOOKS) == MH_OK;
    if (!ok) {
        logln("error: input hooks failed, plugins will see the real mouse and keyboard");
    }
    // always needed, it removes the markers from the posted messages
    if (nullptr == SetWindowsHookExW(WH_GETMESSAGE, &getMessageHook, nullptr, GetCurrentThreadId())) {
        logln("error: can't install the message hook: " << (int)GetLastError());
    }
}

//
// Sender: runs in the process that talks to the client, which is not the owner of the windows with per-plugin isolation
//

static int s_held = 0;                // pressed buttons
static HWND s_heldWindow = nullptr;   // where the first one was pressed
static HWND s_lastWindow = nullptr;   // the last window that got a mouse event
static int s_swallowUp = 0;           // buttons whose press was used for a native menu

static GUITHREADINFO getThreadInfo(HWND hwnd) {
    GUITHREADINFO info = {};
    info.cbSize = sizeof(info);
    if (nullptr == hwnd || !GetGUIThreadInfo(GetWindowThreadProcessId(hwnd, nullptr), &info)) {
        info = {};
    }
    return info;
}

const Displays::Display* findCached(const String& id) {
    static String lastId;
    static uint32 lastTime = 0;
    static juce::Rectangle<int> bounds;
    auto now = Time::getMillisecondCounter();
    if (id != lastId || now - lastTime > 1000) {
        auto* d = find(id);
        bounds = nullptr != d ? d->physicalBounds : juce::Rectangle<int>();
        lastId = id;
        lastTime = now;
    }
    if (!bounds.isEmpty()) {
        for (auto& d : Desktop::getInstance().getDisplays().displays) {
            if (!d.isMain && d.physicalBounds == bounds) {
                return &d;
            }
        }
    }
    return nullptr;
}

static bool isOnDisplay(HWND hwnd, const Displays::Display& disp) {
    RECT r;
    // a hidden window keeps its position
    return nullptr != hwnd && IsWindowVisible(hwnd) && GetWindowRect(hwnd, &r) &&
           disp.physicalBounds.intersects(juce::Rectangle<int>::leftTopRightBottom(r.left, r.top, r.right, r.bottom));
}

static bool toPhysical(const Displays::Display& disp, Point<float> pos, POINT& pt) {
    auto p = Desktop::getInstance().getDisplays().logicalToPhysical(pos, &disp).roundToInt();
    pt = {p.x, p.y};
    return disp.physicalBounds.contains(p);
}

static HWND windowAt(POINT pt) {
    auto hwnd = WindowFromPoint(pt);
    if (nullptr == hwnd) {
        return nullptr;
    }
    // never click on the desktop, the taskbar or an Explorer window
    DWORD pid = 0, shellPid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    GetWindowThreadProcessId(GetShellWindow(), &shellPid);
    return pid != shellPid ? hwnd : nullptr;
}

static WPARAM getMouseKeys(uint64_t flags) {
    WPARAM keys = MOUSE_FAKE | (WPARAM)s_held;
    if (hasModifier(flags, setShiftKey)) {
        keys |= MK_SHIFT;
    }
    if (hasModifier(flags, setControlKey)) {
        keys |= MK_CONTROL;
    }
    if (hasModifier(flags, setAltKey)) {
        keys |= MOUSE_ALT;
    }
    return keys;
}

// Native menus read the real mouse, so pick the item directly
static void clickMenu(HWND hwnd, const GUITHREADINFO& info, POINT pt) {
    WCHAR cls[16] = {};
    GetClassNameW(hwnd, cls, 16);
    if (String(cls) != "#32768") {
        PostMessageW(nullptr != info.hwndMenuOwner ? info.hwndMenuOwner : hwnd, WM_CANCELMODE, 0, 0);
        return;
    }
    IAccessible* acc = nullptr;
    VARIANT child;
    VariantInit(&child);
    if (SUCCEEDED(AccessibleObjectFromPoint(pt, &acc, &child)) && nullptr != acc) {
        if (FAILED(acc->accDoDefaultAction(child))) {
            logln("can't select the menu item");
        }
        acc->Release();
    }
    VariantClear(&child);
}

// Posted moves are not merged like real ones. Only one is on its way, a newer one waits here and replaces the older.
struct Move {
    HWND hwnd;
    WPARAM keys;
    POINT pt;  // on the screen
};
static std::optional<Move> s_nextMove;
static HWND s_moveWindow = nullptr;  // got the last posted move
static DWORD s_moveTime = 0;

static bool isMovePending() {
    // the limit is for plugins that are too busy or filter the timer message
    return GetTickCount() - s_moveTime < 250 && nullptr != GetPropW(s_moveWindow, MOVE_PENDING);
}

static void postNextMove() {
    if (!s_nextMove) {
        return;
    }
    auto m = *s_nextMove;
    s_nextMove.reset();
    // a child window of another thread (web views) has no message hook that could confirm the move
    if (GetWindowThreadProcessId(m.hwnd, nullptr) ==
        GetWindowThreadProcessId(GetAncestor(m.hwnd, GA_ROOT), nullptr)) {
        SetPropW(m.hwnd, MOVE_PENDING, reinterpret_cast<HANDLE>(1));
    }
    s_moveWindow = m.hwnd;
    s_moveTime = GetTickCount();
    ScreenToClient(m.hwnd, &m.pt);
    PostMessageW(m.hwnd, WM_MOUSEMOVE, m.keys, MAKELPARAM(m.pt.x, m.pt.y));
}

static void postNextMoveWhenConfirmed() {
    static bool waiting = false;
    if (waiting) {
        return;
    }
    if (!isMovePending()) {
        postNextMove();
    } else if (s_nextMove) {
        waiting = true;
        Timer::callAfterDelay(10, [] {
            waiting = false;
            postNextMoveWhenConfirmed();
        });
    }
}

void mouseEvent(const String& id, MouseEvType t, Point<float> pos, uint64_t flags) {
    int button = 0;
    bool down = false, up = false;
    UINT message = WM_MOUSEMOVE;
    switch (t) {
        case MouseEvType::LEFT_DOWN:
        case MouseEvType::LEFT_UP:
            button = MK_LBUTTON;
            down = t == MouseEvType::LEFT_DOWN;
            message = down ? WM_LBUTTONDOWN : WM_LBUTTONUP;
            break;
        case MouseEvType::RIGHT_DOWN:
        case MouseEvType::RIGHT_UP:
            button = MK_RBUTTON;
            down = t == MouseEvType::RIGHT_DOWN;
            message = down ? WM_RBUTTONDOWN : WM_RBUTTONUP;
            break;
        case MouseEvType::OTHER_DOWN:
        case MouseEvType::OTHER_UP:
            button = MK_MBUTTON;
            down = t == MouseEvType::OTHER_DOWN;
            message = down ? WM_MBUTTONDOWN : WM_MBUTTONUP;
            break;
        case MouseEvType::MOVE:
        case MouseEvType::LEFT_DRAG:
        case MouseEvType::RIGHT_DRAG:
        case MouseEvType::OTHER_DRAG:
            break;
        default:
            // a double click arrives as two clicks as well
            return;
    }
    up = button != 0 && !down;

    if (s_held != 0 && !IsWindow(s_heldWindow)) {
        s_held = 0;
    }
    if (up && (s_swallowUp & button)) {
        s_swallowUp &= ~button;
        return;
    }
    if (up && !(s_held & button)) {
        return;
    }

    auto* disp = findCached(id);
    POINT pt = {};
    bool inside = nullptr != disp && toPhysical(*disp, pos, pt);
    if (nullptr == disp && up) {
        // the monitor is gone, but the plugin still has to see the release
        GetCursorPos(&pt);
    } else if (nullptr == disp || (!inside && s_held == 0)) {
        return;
    }

    auto hwnd = s_held != 0 ? s_heldWindow : windowAt(pt);
    if (nullptr == hwnd) {
        return;
    }
    auto info = getThreadInfo(hwnd);
    if (info.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE)) {
        if (down) {
            s_swallowUp |= button;
            clickMenu(hwnd, info, pt);
        } else if (up) {
            // the menu opened on the press
            s_held &= ~button;
        }
        return;
    }
    if (nullptr != info.hwndCapture) {
        if (nullptr != disp && isOnDisplay(info.hwndCapture, *disp)) {
            hwnd = info.hwndCapture;
        } else if (!up && s_held == 0) {
            // the user of the server is dragging something in one of our own windows
            return;
        }
    }

    if (down) {
        // posted clicks never become double clicks on their own
        static UINT lastMessage = 0;
        static HWND lastHwnd = nullptr;
        static POINT lastPt = {};
        static DWORD lastTime = 0;
        auto now = GetTickCount();
        if (message == lastMessage && hwnd == lastHwnd && now - lastTime <= GetDoubleClickTime() &&
            std::abs(pt.x - lastPt.x) <= GetSystemMetrics(SM_CXDOUBLECLK) / 2 &&
            std::abs(pt.y - lastPt.y) <= GetSystemMetrics(SM_CYDOUBLECLK) / 2) {
            lastMessage = 0;
            if (GetClassLongPtrW(hwnd, GCL_STYLE) & CS_DBLCLKS) {
                message += WM_LBUTTONDBLCLK - WM_LBUTTONDOWN;
            }
        } else {
            lastMessage = message;
            lastHwnd = hwnd;
            lastPt = pt;
            lastTime = now;
        }
        if (s_held == 0) {
            s_heldWindow = hwnd;
        }
        s_held |= button;
    } else if (up) {
        s_held &= ~button;
    }

    s_lastWindow = hwnd;
    if (button == 0) {
        s_nextMove = Move{hwnd, getMouseKeys(flags), pt};
        postNextMoveWhenConfirmed();
        return;
    }
    postNextMove();
    ScreenToClient(hwnd, &pt);
    PostMessageW(hwnd, message, getMouseKeys(flags), MAKELPARAM(pt.x, pt.y));
}

void mouseScrollEvent(const String& id, Point<float> pos, float deltaX, float deltaY, uint64_t flags) {
    auto* disp = findCached(id);
    POINT pt;
    if (nullptr == disp || !toPhysical(*disp, pos, pt)) {
        return;
    }
    auto hwnd = windowAt(pt);
    if (nullptr == hwnd) {
        return;
    }
    s_lastWindow = hwnd;
    postNextMove();
    auto post = [&](UINT message, float delta) {
        // same factor as KeyAndMouse.cpp
        auto d = (short)jlimit(-32767L, 32767L, lround(delta * 512));
        if (d != 0) {
            PostMessageW(hwnd, message, MAKEWPARAM(getMouseKeys(flags), d), MAKELPARAM(pt.x, pt.y));
        }
    };
    post(WM_MOUSEWHEEL, deltaY);
    post(WM_MOUSEHWHEEL, deltaX);
}

void keyEvent(const String& id, uint16_t keyCode, uint64_t flags) {
    auto* disp = findCached(id);
    UINT vk = getVK(keyCode);
    if (nullptr == disp || vk == 0) {
        return;
    }
    auto hwnd = getThreadInfo(s_lastWindow).hwndFocus;
    if (!isOnDisplay(hwnd, *disp)) {
        hwnd = s_lastWindow;
        if (!isOnDisplay(hwnd, *disp)) {
            return;
        }
    }

    postNextMove();

    bool control = hasModifier(flags, setControlKey);
    bool alt = hasModifier(flags, setAltKey);
    LPARAM lParam = 1 | KEY_FAKE | ((LPARAM)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC) << 16);
    switch (vk) {
        case VK_LEFT:
        case VK_RIGHT:
        case VK_UP:
        case VK_DOWN:
        case VK_HOME:
        case VK_END:
        case VK_PRIOR:
        case VK_NEXT:
        case VK_INSERT:
        case VK_DELETE:
        case VK_DIVIDE:
            lParam |= KF_EXTENDED << 16;
            break;
        default:
            break;
    }
    if (hasModifier(flags, setShiftKey)) {
        lParam |= KEY_SHIFT;
    }
    if (control) {
        lParam |= KEY_CONTROL;
    }
    if (alt) {
        lParam |= KEY_ALT;
    }
    bool sys = alt && !control;
    if (sys) {
        lParam |= KF_ALTDOWN << 16;
    }
    PostMessageW(hwnd, sys ? WM_SYSKEYDOWN : WM_KEYDOWN, vk, lParam);
    PostMessageW(hwnd, sys ? WM_SYSKEYUP : WM_KEYUP, vk, lParam | (LPARAM)0xC0000000);
}

#endif

}  // namespace e47::FakeDisplay
