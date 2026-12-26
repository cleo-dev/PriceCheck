// Tests of ItemCopier without the user's clipboard, keyboard or desktop: the program starts itself
// again in a window station of its own, which has its own clipboard, and SendInput is a stand-in
// that plays the game.
#include <Windows.h>

#include <atomic>
#include <cstdio>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

static std::vector<INPUT> g_keys;
static std::function<void()> g_game;   // what the game does with the copy command
static std::thread g_gameThread;
static UINT FakeSendInput(UINT count, INPUT* inputs, int) {
    g_keys.assign(inputs, inputs + count);
    if (g_gameThread.joinable()) g_gameThread.join();
    g_gameThread = std::thread([] { Sleep(40); g_game(); });
    return count;
}
#define SendInput FakeSendInput
static std::atomic<bool> g_alt{ false };          // the player holds the right Alt
static std::atomic<HWND> g_front{ nullptr };
static SHORT FakeKeyState(int key) { return static_cast<SHORT>(g_alt && (key == VK_RMENU || key == VK_MENU) ? 0x8000 : 0); }
static HWND FakeFront() { return g_front; }
static BOOL FakeSetFront(HWND window) { g_front = window; return TRUE; }
static std::mutex g_takenMutex;
static std::set<UINT> g_taken;                    // the virtual keys registered now
static BOOL FakeRegister(HWND, int, UINT, UINT key) { std::lock_guard lock(g_takenMutex); g_taken.insert(key); return TRUE; }
static BOOL FakeUnregister(HWND, int id) {
    std::lock_guard lock(g_takenMutex);
    if (id > 100) g_taken.erase(static_cast<UINT>(id - 100));   // kTypingId and the key
    return TRUE;
}
static bool Taken(UINT key) { std::lock_guard lock(g_takenMutex); return g_taken.contains(key); }
#define RegisterHotKey FakeRegister
#define UnregisterHotKey FakeUnregister
#define GetAsyncKeyState FakeKeyState
#define GetForegroundWindow FakeFront
#define SetForegroundWindow FakeSetFront
#define private public
#include "../Plugins/PriceCheck/src/ItemCopier.cpp"
#undef private

static int g_failed = 0;
#define CHECK(condition) \
    do { if (!(condition)) { ++g_failed; std::printf("FAILED line %d: %s\n", __LINE__, #condition); } } while (0)

static const char kItem[] = "Item Class: Rings\r\nRarity: Rare\r\nRune Loop\r\nPrismatic Ring\r\n--------\r\nItem Level: 79\r\n";

static std::vector<char> Wide(const wchar_t* text) {
    const char* bytes = reinterpret_cast<const char*>(text);
    return { bytes, bytes + (wcslen(text) + 1) * sizeof(wchar_t) };
}

static std::string Press(ItemCopier& copier) {
    while (!PostThreadMessageW(GetThreadId(copier.m_thread.native_handle()), WM_HOTKEY, kHotkeyId, 0)) Sleep(5);
    for (int i = 0; i < 300; ++i) {
        if (auto copy = copier.TakeCopy()) return *copy;
        // This thread owns the clipboard at first: whoever empties it waits for this answer.
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
        Sleep(10);
    }
    return "no answer";
}

static int Inside() {
    wchar_t station[64] = {};
    GetUserObjectInformationW(GetProcessWindowStation(), UOI_NAME, station, sizeof(station), nullptr);
    if (_wcsicmp(station, L"WinSta0") == 0) { std::puts("FAILED: this is the user's clipboard"); return 1; }

    const UINT custom = RegisterClipboardFormatW(L"PriceCheckTest");
    const SavedClipboard before = { { CF_UNICODETEXT, Wide(L"my text \u00e7") }, { custom, { 1, 2, 3, 0, 5 } } };
    const HWND window = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    const auto put = [](const SavedClipboard& content) {
        const HWND owner = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
        Restore(owner, content);
        DestroyWindow(owner);
    };
    const auto unchanged = [&] {
        SavedClipboard now;
        if (!Save(nullptr, now)) return false;
        for (const auto& [format, bytes] : before) {
            bool found = false;
            for (const auto& [f, b] : now) found |= f == format && b.size() >= bytes.size() && std::equal(bytes.begin(), bytes.end(), b.begin());
            if (!found) return false;
        }
        return true;
    };

    ItemCopier copier;
    Restore(window, before);
    CHECK(unchanged());

    g_game = [&] { put({ { CF_UNICODETEXT, Wide(std::wstring(kItem, kItem + sizeof(kItem) - 1).c_str()) } }); };
    CHECK(Press(copier) == kItem);
    CHECK(unchanged());
    const WORD expected[] = { VK_CONTROL, VK_MENU, 'C', 'C', VK_MENU, VK_CONTROL };
    CHECK(g_keys.size() == 6);
    for (size_t i = 0; i < g_keys.size() && i < 6; ++i)
        CHECK(g_keys[i].ki.wVk == expected[i] && ((g_keys[i].ki.dwFlags & KEYEVENTF_KEYUP) != 0) == (i >= 3));

    g_game = [] {};                                        // the cursor is over nothing
    CHECK(Press(copier).empty());
    CHECK(unchanged());

    g_game = [&] { put({ { CF_UNICODETEXT, Wide(L"another program's copy") } }); };
    CHECK(Press(copier).empty());
    CHECK(ReadText(nullptr) == "another program's copy");  // left where it is

    // The game gets the release of the hotkey's Alt, once the player let go and it is in front.
    const HWND game = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    const auto released = [&](DWORD wait) {
        Sleep(wait);
        return g_keys.size() == 1 && g_keys[0].ki.wVk == VK_RMENU && g_keys[0].ki.dwFlags == (KEYEVENTF_KEYUP | KEYEVENTF_EXTENDEDKEY);
    };
    g_game = [&] { put({ { CF_UNICODETEXT, Wide(std::wstring(kItem, kItem + sizeof(kItem) - 1).c_str()) } }); };
    copier.SetGameWindow(game);
    g_front = game;
    g_alt = true;
    CHECK(Press(copier) == kItem);
    CHECK(g_keys.size() == 4 && g_keys[0].ki.wVk == VK_CONTROL && g_keys[3].ki.wVk == VK_CONTROL);   // the held Alt stays down
    CHECK(copier.KeysHeld() && !released(200));
    g_alt = false;
    CHECK(released(200) && !copier.KeysHeld());
    g_keys.clear();
    CHECK(!released(200));                                 // once

    g_alt = true;
    CHECK(Press(copier) == kItem);
    g_front = window;                                      // our own window took the keyboard
    g_alt = false;
    CHECK(!released(200) && !copier.KeysHeld());
    copier.ReturnToGame();
    CHECK(released(200) && g_front == game);

    g_alt = true;
    CHECK(Press(copier) == kItem);
    Sleep(1100);
    CHECK(!copier.KeysHeld() && g_keys.size() == 4);       // the window takes the mouse after a second; no release yet
    g_alt = false;
    CHECK(released(200));

    // The number keys are taken while our window is in front and never while the game is.
    copier.SetTyping(true);
    Sleep(150);
    CHECK(!Taken('1') && !Taken(VK_TAB) && !Taken(VK_RETURN) && copier.GameInFront());
    g_front = window;
    Sleep(150);
    CHECK(Taken('1') && Taken(VK_TAB) && Taken(VK_RETURN) && !copier.GameInFront());
    g_front = game;                                        // by a right click, Alt+Tab or anything else
    Sleep(150);
    CHECK(!Taken('1') && !Taken(VK_TAB) && !Taken(VK_RETURN));
    copier.SetTyping(false);
    CHECK(!Taken(VK_ESCAPE));

    if (g_gameThread.joinable()) g_gameThread.join();
    std::printf(g_failed ? "%d FAILED\n" : "clipboard: all passed\n", g_failed);
    return g_failed ? 1 : 0;
}

int main(int argc, char**) {
    if (argc > 1) return Inside();
    const HWINSTA own = GetProcessWindowStation();
    SECURITY_ATTRIBUTES inherit{ sizeof(inherit), nullptr, TRUE };
    const HWINSTA station = CreateWindowStationW(nullptr, 0, WINSTA_ALL_ACCESS, &inherit);
    if (!station || !SetProcessWindowStation(station)) { std::printf("FAILED: no window station (%lu)\n", GetLastError()); return 1; }
    const HDESK desktop = CreateDesktopW(L"Default", nullptr, nullptr, 0, GENERIC_ALL, &inherit);
    wchar_t name[128] = {};
    GetUserObjectInformationW(station, UOI_NAME, name, sizeof(name), nullptr);
    SetProcessWindowStation(own);
    if (!desktop) { std::printf("FAILED: no desktop (%lu)\n", GetLastError()); return 1; }

    std::wstring where = std::wstring(name) + L"\\Default";
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring command = L"\"" + std::wstring(path) + L"\" --inside";
    STARTUPINFOW startup{ sizeof(startup) };
    startup.lpDesktop = where.data();
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(path, command.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &process)) return 1;
    DWORD code = 1;
    if (WaitForSingleObject(process.hProcess, 30000) != WAIT_OBJECT_0) { std::puts("FAILED: timed out"); TerminateProcess(process.hProcess, 1); }
    else GetExitCodeProcess(process.hProcess, &code);
    return static_cast<int>(code);
}
