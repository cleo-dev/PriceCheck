#include "ItemCopier.h"

#include "ItemParser.h"

#include <cstring>
#include <utility>
#include <vector>

namespace {

constexpr int kHotkeyId = 1;
constexpr int kCloseId = 2;
constexpr int kTypingId = 100;   // and the virtual key
constexpr int kTypingKeys[] = { '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', VK_NUMPAD0, VK_NUMPAD1, VK_NUMPAD2, VK_NUMPAD3, VK_NUMPAD4,
                                VK_NUMPAD5, VK_NUMPAD6, VK_NUMPAD7, VK_NUMPAD8, VK_NUMPAD9, VK_DECIMAL, VK_SUBTRACT, VK_OEM_PERIOD, VK_OEM_COMMA,
                                VK_OEM_MINUS, 0xC2 /* the keypad's point on Brazilian keyboards */, VK_BACK, VK_DELETE, VK_TAB, VK_RETURN };
constexpr size_t kMaxSaved = 64 * 1024 * 1024;

using SavedClipboard = std::vector<std::pair<UINT, std::vector<char>>>;

class ClipboardLock {
public:
    explicit ClipboardLock(HWND owner) {
        for (int i = 0; i < 10 && !m_open; ++i) {   // another program can hold it for a moment
            m_open = OpenClipboard(owner) != 0;
            if (!m_open) Sleep(5);
        }
    }
    ~ClipboardLock() { if (m_open) CloseClipboard(); }
    explicit operator bool() const { return m_open; }
private:
    bool m_open = false;
};

// Formats whose handle is not plain memory; Windows makes the common ones again from the others.
bool IsMemoryFormat(UINT format) {
    switch (format) {
    case CF_BITMAP: case CF_METAFILEPICT: case CF_ENHMETAFILE: case CF_PALETTE: case CF_OWNERDISPLAY:
    case CF_DSPBITMAP: case CF_DSPMETAFILEPICT: case CF_DSPENHMETAFILE:
        return false;
    default:
        return format < CF_PRIVATEFIRST || format > CF_GDIOBJLAST;
    }
}

bool Save(HWND owner, SavedClipboard& saved) {
    ClipboardLock lock(owner);
    if (!lock) return false;
    size_t total = 0;
    for (UINT format = EnumClipboardFormats(0); format; format = EnumClipboardFormats(format)) {
        if (!IsMemoryFormat(format)) continue;
        const HANDLE handle = GetClipboardData(format);
        const size_t size = handle ? GlobalSize(handle) : 0;
        if (size == 0 || total + size > kMaxSaved) continue;
        if (const void* data = GlobalLock(handle)) {
            const char* bytes = static_cast<const char*>(data);
            saved.emplace_back(format, std::vector<char>(bytes, bytes + size));
            total += size;
            GlobalUnlock(handle);
        }
    }
    return true;
}

void Restore(HWND owner, const SavedClipboard& saved) {
    ClipboardLock lock(owner);
    if (!lock) return;
    EmptyClipboard();
    for (const auto& [format, bytes] : saved) {
        const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
        if (!memory) continue;
        if (void* target = GlobalLock(memory)) {
            std::memcpy(target, bytes.data(), bytes.size());
            GlobalUnlock(memory);
            if (SetClipboardData(format, memory)) continue;   // the clipboard owns it now
        }
        GlobalFree(memory);
    }
}

std::string ReadText(HWND owner) {
    ClipboardLock lock(owner);
    if (!lock) return {};
    const HANDLE handle = GetClipboardData(CF_UNICODETEXT);
    const auto* text = handle ? static_cast<const wchar_t*>(GlobalLock(handle)) : nullptr;
    if (!text) return {};
    const int length = static_cast<int>(wcsnlen(text, GlobalSize(handle) / sizeof(wchar_t)));
    std::string out(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, text, length, nullptr, 0, nullptr, nullptr)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, length, out.data(), static_cast<int>(out.size()), nullptr, nullptr);
    GlobalUnlock(handle);
    return out;
}

bool IsDown(int key) { return (GetAsyncKeyState(key) & 0x8000) != 0; }

INPUT KeyInput(WORD vk, bool up) {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = vk;
    input.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    input.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (vk == VK_RMENU || vk == VK_RCONTROL ? KEYEVENTF_EXTENDEDKEY : 0);
    return input;
}

// The modifiers the player holds, left and right told apart.
std::vector<WORD> HeldModifiers() {
    std::vector<WORD> held;
    for (const WORD vk : { VK_LMENU, VK_RMENU, VK_LCONTROL, VK_RCONTROL, VK_LSHIFT, VK_RSHIFT })
        if (IsDown(vk)) held.push_back(vk);
    return held;
}

// Ctrl+Alt+C around the modifiers the player still holds from the hotkey.
void SendCopyKeys() {
    std::vector<INPUT> inputs;
    const auto key = [&](WORD vk, bool up) { inputs.push_back(KeyInput(vk, up)); };
    const bool ctrl = IsDown(VK_CONTROL), alt = IsDown(VK_MENU);
    if (IsDown(VK_SHIFT)) key(VK_SHIFT, true);
    if (!ctrl) key(VK_CONTROL, false);
    if (!alt) key(VK_MENU, false);
    key('C', false);
    key('C', true);
    if (!alt) key(VK_MENU, true);
    if (!ctrl) key(VK_CONTROL, true);
    SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
}

}  // namespace

ItemCopier::ItemCopier() { m_thread = std::thread([this] { Run(); }); }

ItemCopier::~ItemCopier() {
    SetEvent(m_stop);
    m_thread.join();
    CloseHandle(m_stop);
}

std::optional<std::string> ItemCopier::TakeCopy() {
    std::lock_guard lock(m_mutex);
    return std::exchange(m_copy, std::nullopt);
}

std::vector<int> ItemCopier::TakeKeys() {
    std::lock_guard lock(m_mutex);
    return std::exchange(m_keys, {});
}

// Waits while answering window messages: a program that empties the clipboard waits for its owner,
// which is this thread's window after a restore.
bool ItemCopier::Pump(DWORD milliseconds, bool* hotkey) {
    const ULONGLONG end = GetTickCount64() + milliseconds;
    while (true) {
        const ULONGLONG now = GetTickCount64();
        const DWORD left = now < end ? static_cast<DWORD>(end - now) : 0;
        if (MsgWaitForMultipleObjects(1, &m_stop, FALSE, left, QS_ALLINPUT) == WAIT_OBJECT_0) return false;
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_HOTKEY && message.wParam == kHotkeyId && hotkey) *hotkey = true;
            else if (message.message == WM_HOTKEY && message.wParam == kCloseId) m_close = true;
            else if (message.message == WM_HOTKEY && message.wParam >= kTypingId) {
                std::lock_guard lock(m_mutex);
                m_keys.push_back(static_cast<int>(message.wParam) - kTypingId);
            }
            else DispatchMessageW(&message);
        }
        if (left == 0 || (hotkey && *hotkey)) return true;
    }
}

std::string ItemCopier::CopyItem() {
    SavedClipboard saved;
    if (!Save(m_window, saved)) return {};
    const DWORD before = GetClipboardSequenceNumber();
    SendCopyKeys();
    for (int waited = 0; waited < 500; waited += 15) {
        if (!Pump(15)) break;
        if (GetClipboardSequenceNumber() == before) continue;
        std::string text = ReadText(m_window);
        if (text.empty()) continue;   // emptied, not written yet
        if (!LooksLikeItem(text)) return {};   // someone else's copy: leave it there
        Restore(m_window, saved);
        return text;
    }
    return {};
}

// Once the player has let go of the hotkey's modifiers, the game gets their release again. Nothing
// is pressed, and a release the game already had changes nothing.
void ItemCopier::ReleaseKeys(bool gameInFront) {
    if (m_release.empty()) return;
    const bool down = !HeldModifiers().empty();
    if (!down || GetTickCount64() >= m_heldUntil) m_held = false;
    if (down || !gameInFront) return;
    std::vector<INPUT> inputs;
    for (const WORD vk : m_release) inputs.push_back(KeyInput(vk, true));
    SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
    m_release.clear();
}

void ItemCopier::Run() {
    m_window = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    int registeredKey = 0;
    unsigned registeredModifiers = 0;
    bool closeRegistered = false;
    std::vector<int> typing;   // the ids registered

    while (true) {
        const HWND game = m_game;
        const HWND front = GetForegroundWindow();
        const bool active = game && front == game && !m_paused;
        // A click on the overlay can bring that window to the front.
        DWORD process = 0;
        if (game && front) GetWindowThreadProcessId(front, &process);
        const bool ours = active || (process == GetCurrentProcessId() && !m_paused);
        if (m_return.exchange(false) && ours && !active) SetForegroundWindow(game);
        ReleaseKeys(active);
        const int key = active ? m_key.load() : 0;
        const unsigned modifiers = m_modifiers;
        if (key != registeredKey || (key && modifiers != registeredModifiers)) {
            if (registeredKey) UnregisterHotKey(nullptr, kHotkeyId);
            const bool registered = key && RegisterHotKey(nullptr, kHotkeyId, modifiers | MOD_NOREPEAT, static_cast<UINT>(key));
            if (key) m_hotkeyTaken = !registered;
            registeredKey = registered ? key : 0;   // a refused key is tried again on the next round
            registeredModifiers = modifiers;
        }
        if (const bool wantClose = ours && m_closeKey; wantClose != closeRegistered) {
            if (wantClose) closeRegistered = RegisterHotKey(nullptr, kCloseId, MOD_NOREPEAT, VK_ESCAPE) != 0;
            else { UnregisterHotKey(nullptr, kCloseId); closeRegistered = false; }
        }

        if (const bool wantTyping = ours && m_typing; wantTyping == typing.empty()) {
            for (const int id : typing) UnregisterHotKey(nullptr, id);
            typing.clear();
            if (wantTyping)
                for (const int k : kTypingKeys)
                    if (RegisterHotKey(nullptr, kTypingId + k, 0, static_cast<UINT>(k))) typing.push_back(kTypingId + k);
        }

        bool pressed = false;
        if (!Pump(m_closeKey || !m_release.empty() ? 15 : 50, &pressed)) break;   // an open window may start to take keys
        if (!pressed || m_paused) continue;
        POINT cursor{};
        GetCursorPos(&cursor);
        m_pressedAt = cursor;
        m_release = HeldModifiers();
        m_held = !m_release.empty();
        m_heldUntil = GetTickCount64() + 1000;
        if (m_release.empty()) m_release.push_back(VK_LMENU);   // let go already; the copy pressed it
        std::string text = CopyItem();
        std::lock_guard lock(m_mutex);
        m_copy = std::move(text);
    }
    if (registeredKey) UnregisterHotKey(nullptr, kHotkeyId);
    if (closeRegistered) UnregisterHotKey(nullptr, kCloseId);
    for (const int id : typing) UnregisterHotKey(nullptr, id);
    if (m_window) DestroyWindow(m_window);
}
