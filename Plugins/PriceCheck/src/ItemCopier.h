// The price check hotkey and the copy of the item under the cursor.
//
// The hotkey is registered only while the game is in front, so its key reaches neither the game
// nor other programs then, and stays free everywhere else. On a press the thread sends the game's
// own copy command (Ctrl+Alt+C), reads the text and puts the previous clipboard content back.
#pragma once

#include <Windows.h>

#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

class ItemCopier {
public:
    ItemCopier();
    ~ItemCopier();
    ItemCopier(const ItemCopier&) = delete;
    ItemCopier& operator=(const ItemCopier&) = delete;

    void SetHotkey(int key, unsigned modifiers) { m_key = key; m_modifiers = modifiers; }   // MOD_*; key 0 = off
    void SetGameWindow(HWND window) { m_game = window; }
    void SetPaused(bool paused) { m_paused = paused; }           // no presses are answered
    void SetCloseKey(bool active) { m_closeKey = active; }       // take Esc for the open window

    // While a number is typed into the window its keys come here and not to the game: digits, point,
    // minus, Backspace, Delete, Tab and Enter.
    void SetTyping(bool typing) { m_typing = typing; }
    std::vector<int> TakeKeys();                                 // virtual keys pressed since the last call

    bool HotkeyTaken() const { return m_hotkeyTaken; }           // another program holds it

    // The text copied since the last call; empty when a press found no item.
    std::optional<std::string> TakeCopy();
    bool TakeClose() { return m_close.exchange(false); }         // Esc was pressed

private:
    void Run();
    std::string CopyItem();
    bool Pump(DWORD milliseconds, bool* hotkey = nullptr);       // false when stopping

    std::atomic<int>      m_key{ 0 };
    std::atomic<unsigned> m_modifiers{ 0 };
    std::atomic<HWND>     m_game{ nullptr };
    std::atomic<bool>     m_paused{ false }, m_closeKey{ false }, m_close{ false }, m_typing{ false }, m_hotkeyTaken{ false };

    std::mutex m_mutex;
    std::optional<std::string> m_copy;
    std::vector<int> m_keys;

    HWND   m_window = nullptr;                                   // owns the clipboard while restoring
    HANDLE m_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread m_thread;
};
