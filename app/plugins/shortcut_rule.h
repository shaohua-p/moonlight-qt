// Moonlight Plugin Host - shortcut filter rule model
//
// This file contains the pure, platform-independent part of the Windows
// low-level keyboard hook: combo parsing and the fast rule lookup table.
// Keeping it free of Win32/SDL dependencies lets us unit test the matching
// logic without installing a global keyboard hook.

#pragma once

#include <QHash>
#include <QJsonObject>
#include <QString>

namespace MoonlightShortcut {

enum class ShortcutAction {
    Local,      // Let the event pass through to the OS / application
    Remote,     // Consume locally and forward to the streaming host
    Consume,    // Drop the event completely
};

enum ShortcutModifier : quint8 {
    ModCtrl  = 0x01,
    ModAlt   = 0x02,
    ModShift = 0x04,
    ModWin   = 0x08,
};

struct ShortcutCombo {
    quint8 mods = 0;
    quint16 vk = 0;
};

struct ShortcutRule {
    ShortcutCombo combo;
    ShortcutAction action = ShortcutAction::Remote;
};

struct ShortcutRuleSet {
    // false means the host should leave keyboard capture entirely to SDL.
    bool active = false;
    // Action used for any combo that is not explicitly listed.
    ShortcutAction defaultAction = ShortcutAction::Local;
    // key = (mods << 16) | normalized virtual key
    QHash<quint32, ShortcutAction> rules;
};

// Parse a canonical combo string such as "Alt+Tab", "Ctrl+Shift+Esc" or
// "Win+Shift+S". Returns false and fills *error on invalid input.
bool parseShortcut(const QString& text, ShortcutCombo* out, QString* error = nullptr);

// Human readable canonical form of a combo (e.g. "Ctrl+Alt+K").
QString formatShortcut(quint8 mods, quint16 vk);

bool isModifierVirtualKey(quint16 vk);
quint8 modifierBitForVirtualKey(quint16 vk);
// Normalize left/right modifier VKs to their generic counterpart. Other keys
// are returned unchanged.
quint16 normalizeVirtualKey(quint16 vk);

inline quint32 shortcutKey(quint8 mods, quint16 vk)
{
    return (static_cast<quint32>(mods) << 16) | vk;
}

// O(1) lookup in the static fast-path table.
ShortcutAction actionForCombo(const ShortcutRuleSet& set, quint8 heldMods, quint16 vk);

// Decide whether a (non-modifier) key event should be delivered to the OS.
// This is the hysteresis used to let a pass-through shortcut actually work:
// a modifier that is part of a Local rule must remain visible to the OS so
// Windows can process the shortcut itself.
bool shouldPassModifier(const ShortcutRuleSet& set, quint8 modifierBit);

// True when Win-key combos exist for both Local and Remote outcomes. Passing
// Win straight to the OS would make a bare Win release open the Start menu
// after a captured remote combo; swallowing it would break local Win
// shortcuts. The Windows hook therefore buffers Win down/up and decides when
// the next key (or the Win release) arrives.
bool needsDeferredWinHandling(const ShortcutRuleSet& set);

QString actionToString(ShortcutAction action);
bool actionFromString(const QString& text, ShortcutAction* action);

// Compile the table passed from Lua through moonlight.input.set_shortcut_rules():
//
//   {
//     "default_action": "remote",            // "local" (default) or "remote"
//     "rules": [
//       { "combo": "Alt+Tab", "action": "local" },
//       ...
//     ]
//   }
//
// Returns false and fills *error if the spec is malformed. The whole spec is
// rejected on the first invalid rule so a partially broken config can never
// result in silently dropped input.
bool buildShortcutRuleSet(const QJsonObject& spec, ShortcutRuleSet* out, QString* error = nullptr);

} // namespace MoonlightShortcut
