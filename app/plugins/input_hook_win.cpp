// Moonlight Plugin Host - Windows low-level keyboard hook implementation.
//
// The Windows scan-code mapping and virtual-key table below are derived from
// SDL2's src/video/windows/SDL_windowsevents.c and src/events/scancodes_windows.h
// (zlib license). Using the same mapping as SDL ensures synthesized remote
// keyboard events have exactly the scancodes Moonlight's input handler expects.

#include "input_hook_win.h"

#ifdef Q_OS_WIN

#include "SDL_compat.h"

#include <QDebug>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "scancodes_windows.h"

using namespace MoonlightShortcut;

namespace {

// Automated tests (and local debugging) can opt into feeding synthetic
// SendInput events through the same decision path as real hardware. This is
// off by default: locally injected input must never accidentally be captured
// by the shortcut filter.
bool allowSyntheticInput()
{
    static const bool allow = qEnvironmentVariableIsSet("MOONLIGHT_PLUGIN_ALLOW_SYNTHETIC_INPUT");
    return allow;
}

bool traceHookInput()
{
    static const bool trace = qEnvironmentVariableIsSet("MOONLIGHT_PLUGIN_HOOK_TRACE");
    return trace;
}

// dwExtraInfo tag for our own local-replay SendInput events. They must always
// pass through the hook, even when the synthetic-input test switch is on.
constexpr ULONG_PTR kInjectionTag = 0x4D4C504C; // 'MLPL'

void sendInjectedKey(quint16 vk, quint16 scanCode, bool extended, bool up)
{
    INPUT input = {};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = vk;
    input.ki.wScan = scanCode;
    input.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (extended ? KEYEVENTF_EXTENDEDKEY : 0);
    input.ki.dwExtraInfo = kInjectionTag;
    SendInput(1, &input, sizeof(input));
}

SDL_Scancode vkeyToScancodeFallback(WPARAM vkey)
{
    switch (vkey) {
    case VK_LEFT:
        return SDL_SCANCODE_LEFT;
    case VK_UP:
        return SDL_SCANCODE_UP;
    case VK_RIGHT:
        return SDL_SCANCODE_RIGHT;
    case VK_DOWN:
        return SDL_SCANCODE_DOWN;
    case VK_CONTROL:
        return SDL_SCANCODE_LCTRL;
    case 'V':
        return SDL_SCANCODE_V;
    default:
        return SDL_SCANCODE_UNKNOWN;
    }
}

SDL_Scancode vkeyToScancode(WPARAM vkey)
{
    switch (vkey) {
    case VK_BACK:
        return SDL_SCANCODE_BACKSPACE;
    case VK_CAPITAL:
        return SDL_SCANCODE_CAPSLOCK;
    case VK_MODECHANGE:
        return SDL_SCANCODE_MODE;
    case VK_SELECT:
        return SDL_SCANCODE_SELECT;
    case VK_EXECUTE:
        return SDL_SCANCODE_EXECUTE;
    case VK_HELP:
        return SDL_SCANCODE_HELP;
    case VK_PAUSE:
        return SDL_SCANCODE_PAUSE;
    case VK_NUMLOCK:
        return SDL_SCANCODE_NUMLOCKCLEAR;
    case VK_F13: return SDL_SCANCODE_F13;
    case VK_F14: return SDL_SCANCODE_F14;
    case VK_F15: return SDL_SCANCODE_F15;
    case VK_F16: return SDL_SCANCODE_F16;
    case VK_F17: return SDL_SCANCODE_F17;
    case VK_F18: return SDL_SCANCODE_F18;
    case VK_F19: return SDL_SCANCODE_F19;
    case VK_F20: return SDL_SCANCODE_F20;
    case VK_F21: return SDL_SCANCODE_F21;
    case VK_F22: return SDL_SCANCODE_F22;
    case VK_F23: return SDL_SCANCODE_F23;
    case VK_F24: return SDL_SCANCODE_F24;
    case VK_OEM_NEC_EQUAL: return SDL_SCANCODE_KP_EQUALS;
    case VK_BROWSER_BACK: return SDL_SCANCODE_AC_BACK;
    case VK_BROWSER_FORWARD: return SDL_SCANCODE_AC_FORWARD;
    case VK_BROWSER_REFRESH: return SDL_SCANCODE_AC_REFRESH;
    case VK_BROWSER_STOP: return SDL_SCANCODE_AC_STOP;
    case VK_BROWSER_SEARCH: return SDL_SCANCODE_AC_SEARCH;
    case VK_BROWSER_FAVORITES: return SDL_SCANCODE_AC_BOOKMARKS;
    case VK_BROWSER_HOME: return SDL_SCANCODE_AC_HOME;
    case VK_VOLUME_MUTE: return SDL_SCANCODE_MUTE;
    case VK_VOLUME_DOWN: return SDL_SCANCODE_VOLUMEDOWN;
    case VK_VOLUME_UP: return SDL_SCANCODE_VOLUMEUP;
    case VK_MEDIA_NEXT_TRACK: return SDL_SCANCODE_AUDIONEXT;
    case VK_MEDIA_PREV_TRACK: return SDL_SCANCODE_AUDIOPREV;
    case VK_MEDIA_STOP: return SDL_SCANCODE_AUDIOSTOP;
    case VK_MEDIA_PLAY_PAUSE: return SDL_SCANCODE_AUDIOPLAY;
    case VK_LAUNCH_MAIL: return SDL_SCANCODE_MAIL;
    case VK_LAUNCH_MEDIA_SELECT: return SDL_SCANCODE_MEDIASELECT;
    case VK_OEM_102: return SDL_SCANCODE_NONUSBACKSLASH;
    case VK_ATTN: return SDL_SCANCODE_SYSREQ;
    case VK_CRSEL: return SDL_SCANCODE_CRSEL;
    case VK_EXSEL: return SDL_SCANCODE_EXSEL;
    case VK_OEM_CLEAR: return SDL_SCANCODE_CLEAR;
    case VK_LAUNCH_APP1: return SDL_SCANCODE_APP1;
    case VK_LAUNCH_APP2: return SDL_SCANCODE_APP2;
    default:
        return SDL_SCANCODE_UNKNOWN;
    }
}

SDL_Scancode windowsScanCodeToSdl(WORD vkey, UINT scanCode, bool extended)
{
    SDL_Scancode code = vkeyToScancode(vkey);
    const UINT nScanCode = scanCode & 0xFF;

    if (code == SDL_SCANCODE_UNKNOWN && nScanCode <= 127) {
        code = windows_scancode_table[nScanCode];

        if (extended) {
            switch (code) {
            case SDL_SCANCODE_RETURN: code = SDL_SCANCODE_KP_ENTER; break;
            case SDL_SCANCODE_LALT: code = SDL_SCANCODE_RALT; break;
            case SDL_SCANCODE_LCTRL: code = SDL_SCANCODE_RCTRL; break;
            case SDL_SCANCODE_SLASH: code = SDL_SCANCODE_KP_DIVIDE; break;
            case SDL_SCANCODE_CAPSLOCK: code = SDL_SCANCODE_KP_PLUS; break;
            default: break;
            }
        }
        else {
            switch (code) {
            case SDL_SCANCODE_HOME: code = SDL_SCANCODE_KP_7; break;
            case SDL_SCANCODE_UP: code = SDL_SCANCODE_KP_8; break;
            case SDL_SCANCODE_PAGEUP: code = SDL_SCANCODE_KP_9; break;
            case SDL_SCANCODE_LEFT: code = SDL_SCANCODE_KP_4; break;
            case SDL_SCANCODE_RIGHT: code = SDL_SCANCODE_KP_6; break;
            case SDL_SCANCODE_END: code = SDL_SCANCODE_KP_1; break;
            case SDL_SCANCODE_DOWN: code = SDL_SCANCODE_KP_2; break;
            case SDL_SCANCODE_PAGEDOWN: code = SDL_SCANCODE_KP_3; break;
            case SDL_SCANCODE_INSERT: code = SDL_SCANCODE_KP_0; break;
            case SDL_SCANCODE_DELETE: code = SDL_SCANCODE_KP_PERIOD; break;
            case SDL_SCANCODE_PRINTSCREEN: code = SDL_SCANCODE_KP_MULTIPLY; break;
            default: break;
            }
        }
    }

    if (code == SDL_SCANCODE_UNKNOWN) {
        code = vkeyToScancodeFallback(vkey);
    }
    return code;
}

SDL_Keymod sdlModsFromMask(quint8 mask)
{
    SDL_Keymod mod = KMOD_NONE;
    if (mask & ShortcutModifier::ModShift) mod = static_cast<SDL_Keymod>(mod | KMOD_LSHIFT);
    if (mask & ShortcutModifier::ModCtrl) mod = static_cast<SDL_Keymod>(mod | KMOD_LCTRL);
    if (mask & ShortcutModifier::ModAlt) mod = static_cast<SDL_Keymod>(mod | KMOD_LALT);
    if (mask & ShortcutModifier::ModWin) mod = static_cast<SDL_Keymod>(mod | KMOD_LGUI);
    return mod;
}

LRESULT CALLBACK keyboardHookProc(int nCode, WPARAM wParam, LPARAM lParam)
{
    if (nCode == HC_ACTION) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        if (InputHookWin::instance().handleLowLevelEvent(static_cast<unsigned int>(wParam), kb)) {
            return 1;
        }
    }
    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

} // namespace

InputHookWin& InputHookWin::instance()
{
    static InputHookWin hook;
    return hook;
}

void InputHookWin::setRuleSet(const MoonlightShortcut::ShortcutRuleSet& rules)
{
    m_rules = rules;
}

void InputHookWin::resetState()
{
    m_heldMods = 0;
    m_swallowedKeys.clear();
    m_winPending = false;
    m_pendingWinVk = 0;
    m_pendingWinScan = 0;
    m_pendingWinExtended = false;
    m_pendingWinSentRemote = false;
    m_pendingWinDecidedLocal = false;
    m_pendingWinLocalKeys.clear();
}

void InputHookWin::setActive(bool active, void* sdlWindow)
{
    if (active == m_active) {
        if (active) {
            // SDL_RecreateWindow() can replace the SDL_Window object while the
            // keyboard is still grabbed; keep our cached pointer in sync.
            m_window = sdlWindow;
            m_windowId = sdlWindow ? SDL_GetWindowID(static_cast<SDL_Window*>(sdlWindow)) : 0;
        }
        return;
    }

    if (active) {
        m_window = sdlWindow;
        m_windowId = sdlWindow ? SDL_GetWindowID(static_cast<SDL_Window*>(sdlWindow)) : 0;
        resetState();

        HHOOK hook = SetWindowsHookExW(WH_KEYBOARD_LL, keyboardHookProc,
                                       GetModuleHandleW(nullptr), 0);
        if (hook == nullptr) {
            qWarning() << "InputHookWin: SetWindowsHookExW(WH_KEYBOARD_LL) failed:" << GetLastError();
            m_window = nullptr;
            m_windowId = 0;
            return;
        }
        m_hook = hook;
        m_active = true;
        qInfo() << "InputHookWin: system-key capture hook installed";
    }
    else {
        if (m_hook != nullptr) {
            UnhookWindowsHookEx(static_cast<HHOOK>(m_hook));
            m_hook = nullptr;
        }
        resetState();
        m_window = nullptr;
        m_windowId = 0;
        m_active = false;
        qInfo() << "InputHookWin: system-key capture hook removed";
    }
}

bool InputHookWin::handleLowLevelEvent(unsigned int message, const void* kbStruct)
{
    if (!m_active || m_window == nullptr || kbStruct == nullptr) {
        return false;
    }

    const auto& kb = *static_cast<const KBDLLHOOKSTRUCT*>(kbStruct);
    const bool isDown = (message == WM_KEYDOWN || message == WM_SYSKEYDOWN);
    const bool isUp = (message == WM_KEYUP || message == WM_SYSKEYUP);
    if (!isDown && !isUp) {
        return false;
    }
    // Our own SendInput local replays always pass straight through; they must
    // not be re-captured even in the synthetic-input test mode.
    if (kb.dwExtraInfo == kInjectionTag) {
        return false;
    }
    if ((kb.flags & LLKHF_INJECTED) && !allowSyntheticInput()) {
        return false;
    }

    // Never steal input from other windows. If focus is lost while our hook is
    // still installed (e.g. full-screen Alt+Tab), pass everything through.
    if (!(SDL_GetWindowFlags(static_cast<SDL_Window*>(m_window)) & SDL_WINDOW_INPUT_FOCUS)) {
        resetState();
        return false;
    }

    if (!m_rules.active) {
        return false;
    }

    const quint16 vk = static_cast<quint16>(kb.vkCode);
    const quint16 scanCode = static_cast<quint16>(kb.scanCode);
    const bool extended = (kb.flags & LLKHF_EXTENDED) != 0;
    const quint8 modBit = modifierBitForVirtualKey(vk);

    if (isDown) {
        // Deferred Win handling: when local and remote Win combos both exist,
        // hold Win back until the next key or the Win release tells us where
        // this chord belongs. Passing Win to the OS before a captured combo
        // would make Windows open the Start menu on Win release; swallowing it
        // unconditionally would break local Win shortcuts.
        if (modBit == ModWin && needsDeferredWinHandling(m_rules)) {
            if (!m_winPending) {
                m_winPending = true;
                m_pendingWinVk = vk;
                m_pendingWinScan = scanCode;
                m_pendingWinExtended = extended;
                m_pendingWinSentRemote = false;
                m_pendingWinDecidedLocal = false;
                m_pendingWinLocalKeys.clear();
                if (traceHookInput()) {
                    qInfo().noquote() << "InputHookWin trace: Win down deferred vk=" << Qt::hex << vk;
                }
            }
            m_heldMods |= modBit;
            return true;
        }

        if (modBit != 0) {
            const bool passToOs = shouldPassModifier(m_rules, modBit);
            if (traceHookInput()) {
                qInfo().noquote() << "InputHookWin trace: modifier down vk=" << Qt::hex << vk
                                  << "mods=" << Qt::hex << int(m_heldMods)
                                  << (passToOs ? "pass-to-os" : "capture");
            }
            m_heldMods |= modBit;
            if (passToOs) {
                return false;
            }
            if (!m_swallowedKeys.contains(vk)) {
                m_swallowedKeys.insert(vk, true);
            }
            synthesizeKey(true, vk, scanCode, extended, false);
            return true;
        }

        // Auto-repeat of a key we already swallowed on key-down.
        const auto swallowed = m_swallowedKeys.constFind(vk);
        if (swallowed != m_swallowedKeys.constEnd()) {
            if (swallowed.value()) {
                synthesizeKey(true, vk, scanCode, extended, true);
            }
            return true;
        }
        if (m_winPending && m_pendingWinLocalKeys.contains(vk)) {
            return true; // auto-repeat of an already replayed local Win chord
        }

        const ShortcutAction action = actionForCombo(m_rules, m_heldMods, vk);
        if (traceHookInput()) {
            qInfo().noquote() << "InputHookWin trace: key down vk=" << Qt::hex << vk
                              << "mods=" << Qt::hex << int(m_heldMods)
                              << "action=" << actionToString(action);
        }

        if (m_winPending) {
            if (action == ShortcutAction::Local) {
                if (!m_pendingWinLocalKeys.contains(vk)) {
                    m_pendingWinLocalKeys.insert(vk);
                    injectLocalWinChord(vk, scanCode, extended);
                    if (traceHookInput()) {
                        qInfo().noquote() << "InputHookWin trace: local Win chord replayed with SendInput vk="
                                          << Qt::hex << vk;
                    }
                }
                m_pendingWinDecidedLocal = true;
                return true;
            }

            // Remote (or consume): the buffered Win goes to the remote side.
            if (!m_pendingWinSentRemote) {
                m_pendingWinSentRemote = true;
                synthesizeKey(true, m_pendingWinVk, m_pendingWinScan, m_pendingWinExtended, false);
            }
            m_swallowedKeys.insert(vk, action == ShortcutAction::Remote);
            if (action == ShortcutAction::Remote) {
                synthesizeKey(true, vk, scanCode, extended, false);
            }
            return true;
        }

        switch (action) {
        case ShortcutAction::Local:
            return false;
        case ShortcutAction::Remote:
            m_swallowedKeys.insert(vk, true);
            synthesizeKey(true, vk, scanCode, extended, false);
            return true;
        case ShortcutAction::Consume:
            m_swallowedKeys.insert(vk, false);
            return true;
        }
        return false;
    }

    // Key up
    if (modBit == ModWin && m_winPending && vk == m_pendingWinVk) {
        bool sendRemoteUp = m_pendingWinSentRemote;
        if (!m_pendingWinSentRemote && !m_pendingWinDecidedLocal) {
            // A lone Win tap mirrors the rule default: remote captures it,
            // local replays a Win press so the local Start menu opens.
            if (m_rules.defaultAction == ShortcutAction::Remote) {
                synthesizeKey(true, vk, scanCode, extended, false);
                sendRemoteUp = true;
            }
            else {
                injectLocalWinTap();
            }
        }

        m_heldMods &= static_cast<quint8>(~modBit);
        if (sendRemoteUp) {
            synthesizeKey(false, vk, scanCode, extended, false);
        }
        if (traceHookInput()) {
            qInfo().noquote() << "InputHookWin trace: Win up deferred-resolved remote=" << sendRemoteUp
                              << "local=" << m_pendingWinDecidedLocal;
        }

        m_winPending = false;
        m_pendingWinVk = 0;
        m_pendingWinScan = 0;
        m_pendingWinExtended = false;
        m_pendingWinSentRemote = false;
        m_pendingWinDecidedLocal = false;
        m_pendingWinLocalKeys.clear();
        return true;
    }

    if (modBit != 0) {
        // Remove the modifier before building the event so keysym.mod matches
        // what SDL would report for a modifier key release.
        m_heldMods &= static_cast<quint8>(~modBit);
    }

    if (m_winPending && m_pendingWinLocalKeys.remove(vk)) {
        // Physical key-up of a chord we already replayed to the local OS.
        return true;
    }

    const auto swallowed = m_swallowedKeys.find(vk);
    if (swallowed != m_swallowedKeys.end()) {
        const bool synth = swallowed.value();
        m_swallowedKeys.erase(swallowed);
        if (synth) {
            synthesizeKey(false, vk, scanCode, extended, false);
        }
        return true;
    }
    return false;
}

void InputHookWin::injectLocalWinChord(quint16 vk, quint16 scanCode, bool extended)
{
    sendInjectedKey(m_pendingWinVk, m_pendingWinScan, m_pendingWinExtended, false);
    sendInjectedKey(vk, scanCode, extended, false);
    sendInjectedKey(vk, scanCode, extended, true);
    sendInjectedKey(m_pendingWinVk, m_pendingWinScan, m_pendingWinExtended, true);
}

void InputHookWin::injectLocalWinTap()
{
    sendInjectedKey(m_pendingWinVk, m_pendingWinScan, m_pendingWinExtended, false);
    sendInjectedKey(m_pendingWinVk, m_pendingWinScan, m_pendingWinExtended, true);
}

void InputHookWin::synthesizeKey(bool down, quint16 vk, quint16 scanCode, bool extended, bool repeat)
{
    const SDL_Scancode scancode = windowsScanCodeToSdl(vk, scanCode, extended);
    if (scancode == SDL_SCANCODE_UNKNOWN) {
        qWarning() << "InputHookWin: no SDL scancode mapping for vk" << Qt::hex << vk
                   << "scan" << scanCode << "extended" << extended;
        return;
    }

    SDL_Event event;
    SDL_zero(event);
    event.type = down ? SDL_KEYDOWN : SDL_KEYUP;
    event.key.timestamp = SDL_GetTicks();
    event.key.windowID = m_windowId;
    event.key.state = down ? SDL_PRESSED : SDL_RELEASED;
    event.key.repeat = (repeat && down) ? 1 : 0;
    event.key.keysym.scancode = scancode;
    event.key.keysym.sym = SDL_GetKeyFromScancode(scancode);
    event.key.keysym.mod = sdlModsFromMask(m_heldMods);

    if (SDL_PushEvent(&event) < 0) {
        qWarning() << "InputHookWin: SDL_PushEvent failed:" << SDL_GetError();
    }
}

void InputHookWin::releaseModifiers()
{
    if (m_releaseModifiers) {
        m_releaseModifiers();
    }
}

#endif // Q_OS_WIN
