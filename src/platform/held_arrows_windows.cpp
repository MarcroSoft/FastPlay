// The arrow keys as the keyboard has them (system_keys.h): a low-level keyboard hook
// on a thread of its own, which only looks. It never holds up a key or keeps one
// from anyone, and comes off when FastPlay's window is no longer in front.

#include "system_keys.h"

#include <windows.h>

#include <atomic>
#include <future>
#include <thread>

namespace {

std::atomic<bool> g_down[2];
std::atomic<bool> g_watching{false};  // the hook is on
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

LRESULT CALLBACK ArrowHook(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION) {
        const KBDLLHOOKSTRUCT* key = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        const int i = ArrowIndex(key->vkCode);
        // The keyboard's own, not what a screen reader sends on: its going down (not
        // its repeats) and its coming up
        if (i >= 0 && !(key->flags & LLKHF_INJECTED)) {
            const bool down = wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN;
            if (down != g_down[i].exchange(down) && g_handler) g_handler(key->vkCode, down, Modifiers());
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

}  // namespace

void StartWatchingArrows(ArrowHandler handler) {
    if (g_thread.joinable()) return;
    g_handler = handler;
    std::promise<DWORD> started;
    std::future<DWORD> threadId = started.get_future();
    g_thread = std::thread([&started] {
        MSG msg;
        PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);  // its queue, for WM_QUIT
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
}

bool WatchingArrows() { return g_watching; }
