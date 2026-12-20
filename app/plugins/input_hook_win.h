// Moonlight Plugin Host - Windows low-level keyboard hook.
//
// When the shortcut-filter plugin is active, the plugin host takes over the
// "capture system keyboard shortcuts" feature from SDL so that individual
// shortcuts can be routed to the local OS instead of the remote host.
//
// Design notes:
//  - Only compiled on Windows (Q_OS_WIN). Other platforms keep using SDL's
//    built-in keyboard grab.
//  - The hook does an O(1) rule lookup in the callback; it never runs Lua or
//    touches the file system there.
//  - "Remote" (captured) keys are turned into SDL keyboard events and pushed
//    into SDL's regular event queue, so the existing input path (including
//    Moonlight's own Ctrl+Alt+Shift combos) is reused unchanged.
//  - "Local" shortcuts are passed to the OS. Modifiers that are part of a
//    local rule are allowed through to the OS while all other modifiers stay
//    captured. This is what makes Alt+Tab / Win+... work locally.

#pragma once

// Q_OS_WIN is defined by Qt's qglobal.h, so this include must happen before
// the #ifdef below (otherwise this header would be empty when included from
// input_hook_win.cpp's first line).
#include <QtGlobal>
#include <QHash>
#include <QSet>

#ifdef Q_OS_WIN

#include "shortcut_rule.h"

#include <functional>

class InputHookWin
{
public:
    static InputHookWin& instance();

    void setRuleSet(const MoonlightShortcut::ShortcutRuleSet& rules);
    const MoonlightShortcut::ShortcutRuleSet& ruleSet() const { return m_rules; }

    // Called by SdlInputHandler::updateKeyboardGrabState() on the SDL thread
    // when the host owns system-key capture. sdlWindow is an SDL_Window*.
    void setActive(bool active, void* sdlWindow);
    bool isActive() const { return m_active; }

    void setReleaseModifiersCallback(std::function<void()> cb) { m_releaseModifiers = std::move(cb); }
    void clearReleaseModifiersCallback() { m_releaseModifiers = nullptr; }
    void releaseModifiers();

    // Internal: called from the static WH_KEYBOARD_LL procedure.
    // message is WM_KEYDOWN/WM_SYSKEYDOWN/WM_KEYUP/WM_SYSKEYUP and kbStruct
    // points at a KBDLLHOOKSTRUCT. Returns true when the event is consumed.
    bool handleLowLevelEvent(unsigned int message, const void* kbStruct);

private:
    InputHookWin() = default;
    InputHookWin(const InputHookWin&) = delete;
    InputHookWin& operator=(const InputHookWin&) = delete;

    void synthesizeKey(bool down, quint16 vk, quint16 scanCode, bool extended, bool repeat);
    // SendInput-based local replay for buffered Win combos. Injected events
    // carry a private dwExtraInfo tag so our own hook always passes them on.
    void injectLocalWinChord(quint16 vk, quint16 scanCode, bool extended);
    void injectLocalWinTap();
    void resetState();

    void* m_hook = nullptr;          // HHOOK
    void* m_window = nullptr;        // SDL_Window*
    quint32 m_windowId = 0;
    bool m_active = false;
    MoonlightShortcut::ShortcutRuleSet m_rules;

    // Modifier mask of physically held modifiers tracked from hook events.
    quint8 m_heldMods = 0;
    // Per-vk record for key-downs that were swallowed:
    //   value true  -> synthesize a matching SDL key-up when released
    //   value false -> consume only ("consume" action)
    QHash<quint16, bool> m_swallowedKeys;

    // Deferred Win handling (see needsDeferredWinHandling in shortcut_rule.h).
    // Win down is held back until the next key decides whether the combo is
    // local (replayed to the OS with SendInput) or remote (synthesized to SDL).
    bool m_winPending = false;
    quint16 m_pendingWinVk = 0;
    quint16 m_pendingWinScan = 0;
    bool m_pendingWinExtended = false;
    bool m_pendingWinSentRemote = false;
    bool m_pendingWinDecidedLocal = false;
    QSet<quint16> m_pendingWinLocalKeys;

    std::function<void()> m_releaseModifiers;
};

#endif // Q_OS_WIN
