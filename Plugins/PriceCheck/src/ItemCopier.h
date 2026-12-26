// The price check hotkey and the copy of the item under the cursor.
//
// Esc is never taken: other programs stop what they do with it.
//
// The hotkey is registered only while the game is in front, so its key reaches neither the game
// nor other programs then, and stays free everywhere else. On a press the thread sends the game's
// own copy command (Ctrl+Alt+C), reads the text and puts the previous clipboard content back.
// Then it tells the game that the hotkey's Alt is up: while the game believes that Alt is held it
// keeps the item's tooltip locked on the screen, and it can miss the release behind the window.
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

    // While a number is typed into the window its keys come here and not to the game: digits, point,
    // minus, Backspace, Delete, Tab and Enter. Only while a window of this program is in front: with
    // the game in front they are never taken.
    void SetTyping(bool typing) { m_typing = typing; }
    std::vector<int> TakeKeys();                                 // virtual keys pressed since the last call

    bool GameInFront() const { const HWND game = m_game; return game && GetForegroundWindow() == game; }

    // The hotkey's Ctrl, Alt or Shift are still down: the window leaves the mouse to the game until
    // they are up, for a second at most.
    bool KeysHeld() const { return m_held; }
    void ReturnToGame() { m_return = true; }                     // the window closed: the game gets the keyboard back

    // Where the cursor was at the last press, on the desktop.
    POINT PressedAt() const { return m_pressedAt; }

    bool HotkeyTaken() const { return m_hotkeyTaken; }           // another program holds it

    // The text copied since the last call; empty when a press found no item.
    std::optional<std::string> TakeCopy();

private:
    void Run();
    std::string CopyItem();
    void ReleaseKeys(bool gameInFront);
    bool Pump(DWORD milliseconds, bool* hotkey = nullptr);       // false when stopping

    std::atomic<int>      m_key{ 0 };
    std::atomic<unsigned> m_modifiers{ 0 };
    std::atomic<HWND>     m_game{ nullptr };
    std::atomic<bool>     m_paused{ false }, m_typing{ false }, m_hotkeyTaken{ false };
    std::atomic<bool>     m_held{ false }, m_return{ false };
    std::atomic<POINT>    m_pressedAt{ POINT{} };
    std::vector<WORD>     m_release;                             // the keys whose release the game is still to get
    ULONGLONG             m_heldUntil = 0;

    std::mutex m_mutex;
    std::optional<std::string> m_copy;
    std::vector<int> m_keys;

    HWND   m_window = nullptr;                                   // owns the clipboard while restoring
    HANDLE m_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread m_thread;
};
