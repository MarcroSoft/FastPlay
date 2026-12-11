// The arrow keys as the keyboard has them (system_keys.h): a low-level keyboard hook
// on a thread of its own. It never holds up a key or keeps one from FastPlay, and
// comes off when FastPlay's window is no longer in front.
//
// With JAWS running, it also keeps the four arrows from JAWS's own hook: it returns
// without passing them along the hook chain, so they still reach FastPlay but JAWS
// never sees them. Otherwise JAWS takes a held arrow, passes it on as a press and a
// release every quarter second, and holds the rest back to pass on long after,
// thousands of them in a while of scrubbing (Left, Right) or changing the volume
// (Up, Down), until JAWS itself freezes. Not while a JAWS key (Insert, Caps Lock)
// is held, so JAWS's commands on the arrows still work, nor in a menu. The idea is
// NVGT's keyhook (src/win.cpp, Sam Tupy, after Quentin Cosendey's for Universal
// Speech), cut down to the arrows.

#include "system_keys.h"

#include <windows.h>
#include <tlhelp32.h>

#include <atomic>
#include <future>
#include <thread>

namespace {

std::atomic<bool> g_down[2];
std::atomic<bool> g_watching{false};  // the hook is on
std::atomic<bool> g_pastJaws{false};  // the four arrows are kept from JAWS's hook
bool g_jawsKey[2] = {};               // Insert, Caps Lock held (the hook's thread)
DWORD g_uiThread = 0;                 // FastPlay's window's, to tell a menu is open
ArrowHandler g_handler = nullptr;
std::thread g_thread;
DWORD g_threadId = 0;

int ArrowIndex(DWORD vk) { return vk == VK_LEFT ? 0 : vk == VK_RIGHT ? 1 : -1; }

unsigned Modifiers() {
    unsigned modifiers = 0;
    if (GetAsyncKeyState(VK_CONTROL) & 0x8000) modifiers |= MOD_CONTROL;
    if (GetAsyncKeyState(VK_SHIFT) & 0x8000) modifiers |= MOD_SHIFT;
    if (GetAsyncKeyState(VK_MENU) & 0x8000) modifiers |= MOD_ALT;
    if ((GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000) modifiers |= MOD_WIN;
    return modifiers;
}

// JAWS's keyboard hook loader is running
bool JawsRunning() {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry = {sizeof(entry)};
    bool found = false;
    for (BOOL more = Process32FirstW(snapshot, &entry); more && !found; more = Process32NextW(snapshot, &entry)) {
        found = _wcsicmp(entry.szExeFile, L"jhookldr.exe") == 0;
    }
    CloseHandle(snapshot);
    return found;
}

bool MenuOpen() {
    GUITHREADINFO gui = {sizeof(gui)};
    return GetGUIThreadInfo(g_uiThread, &gui) && (gui.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE));
}

LRESULT CALLBACK ArrowHook(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION) {
        const KBDLLHOOKSTRUCT* key = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        const bool down = wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN;
        const bool keyboard = !(key->flags & LLKHF_INJECTED);  // not what a screen reader sends on
        if (keyboard && key->vkCode == VK_INSERT) g_jawsKey[0] = down;
        if (keyboard && key->vkCode == VK_CAPITAL) g_jawsKey[1] = down;
        const int i = ArrowIndex(key->vkCode);
        // Left or Right, for scrubbing: its going down (not its repeats) and its coming up
        if (i >= 0 && keyboard && down != g_down[i].exchange(down) && g_handler) {
            g_handler(key->vkCode, down, Modifiers());
        }
        // Any arrow: on to FastPlay, past JAWS's hook
        const bool arrow = key->vkCode == VK_LEFT || key->vkCode == VK_RIGHT || key->vkCode == VK_UP ||
                           key->vkCode == VK_DOWN;
        if (arrow && keyboard && g_pastJaws && !g_jawsKey[0] && !g_jawsKey[1] && !MenuOpen()) return 0;
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

}  // namespace

void StartWatchingArrows(ArrowHandler handler) {
    if (g_thread.joinable()) return;
    g_handler = handler;
    g_uiThread = GetCurrentThreadId();
    // (Looked for when the window comes to the front: JAWS started later is seen the next time)
    g_pastJaws = JawsRunning();
    std::promise<DWORD> started;
    std::future<DWORD> threadId = started.get_future();
    g_thread = std::thread([&started] {
        MSG msg;
        PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);  // its queue, for WM_QUIT
        // Installed after JAWS's (each time the window comes to the front), it is
        // called before it
        HHOOK hook = SetWindowsHookExW(WH_KEYBOARD_LL, ArrowHook, GetModuleHandleW(nullptr), 0);
        g_watching = hook != nullptr;
        started.set_value(GetCurrentThreadId());
        // The hook is called on this thread, while it waits here
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        }
        g_watching = false;
        if (hook) UnhookWindowsHookEx(hook);
    });
    g_threadId = threadId.get();
}

void StopWatchingArrows() {
    if (!g_thread.joinable()) return;
    PostThreadMessageW(g_threadId, WM_QUIT, 0, 0);
    g_thread.join();
    g_down[0] = false;
    g_down[1] = false;
    g_jawsKey[0] = false;
    g_jawsKey[1] = false;
}

bool WatchingArrows() { return g_watching; }
