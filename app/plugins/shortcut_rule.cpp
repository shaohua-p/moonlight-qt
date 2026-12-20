#include "shortcut_rule.h"

#include <QJsonArray>
#include <QJsonValue>
#include <QSet>
#include <QStringList>

namespace MoonlightShortcut {

namespace {

// Windows virtual-key values. We intentionally keep our own constants instead
// of including <windows.h> so the rule engine can be unit tested and compiled
// on every platform.
constexpr quint16 kVkBack = 0x08;
constexpr quint16 kVkTab = 0x09;
constexpr quint16 kVkReturn = 0x0D;
constexpr quint16 kVkShift = 0x10;
constexpr quint16 kVkControl = 0x11;
constexpr quint16 kVkMenu = 0x12;
constexpr quint16 kVkPause = 0x13;
constexpr quint16 kVkCapital = 0x14;
constexpr quint16 kVkEscape = 0x1B;
constexpr quint16 kVkSpace = 0x20;
constexpr quint16 kVkPrior = 0x21;
constexpr quint16 kVkNext = 0x22;
constexpr quint16 kVkEnd = 0x23;
constexpr quint16 kVkHome = 0x24;
constexpr quint16 kVkLeft = 0x25;
constexpr quint16 kVkUp = 0x26;
constexpr quint16 kVkRight = 0x27;
constexpr quint16 kVkDown = 0x28;
constexpr quint16 kVkInsert = 0x2D;
constexpr quint16 kVkDelete = 0x2E;
constexpr quint16 kVkPrint = 0x2C;
constexpr quint16 kVkLWin = 0x5B;
constexpr quint16 kVkRWin = 0x5C;
constexpr quint16 kVkApps = 0x5D;
constexpr quint16 kVkMultiply = 0x6A;
constexpr quint16 kVkAdd = 0x6B;
constexpr quint16 kVkSubtract = 0x6D;
constexpr quint16 kVkDecimal = 0x6E;
constexpr quint16 kVkDivide = 0x6F;
constexpr quint16 kVkNumLock = 0x90;
constexpr quint16 kVkScroll = 0x91;
constexpr quint16 kVkLShift = 0xA0;
constexpr quint16 kVkRShift = 0xA1;
constexpr quint16 kVkLControl = 0xA2;
constexpr quint16 kVkRControl = 0xA3;
constexpr quint16 kVkLMenu = 0xA4;
constexpr quint16 kVkRMenu = 0xA5;
constexpr quint16 kVkOem1 = 0xBA;     // ;:
constexpr quint16 kVkOemPlus = 0xBB;  // =+
constexpr quint16 kVkOemComma = 0xBC; // ,<
constexpr quint16 kVkOemMinus = 0xBD;// -_
constexpr quint16 kVkOemPeriod = 0xBE;// .>
constexpr quint16 kVkOem2 = 0xBF;     // /?
constexpr quint16 kVkOem3 = 0xC0;     // `~
constexpr quint16 kVkOem4 = 0xDB;     // [{
constexpr quint16 kVkOem5 = 0xDC;     // \|
constexpr quint16 kVkOem6 = 0xDD;     // ]}
constexpr quint16 kVkOem7 = 0xDE;     // '"
constexpr quint16 kVkVolumeMute = 0xAD;
constexpr quint16 kVkVolumeDown = 0xAE;
constexpr quint16 kVkVolumeUp = 0xAF;
constexpr quint16 kVkMediaNextTrack = 0xB0;
constexpr quint16 kVkMediaPrevTrack = 0xB1;
constexpr quint16 kVkMediaStop = 0xB2;
constexpr quint16 kVkMediaPlayPause = 0xB3;

struct NamedKey {
    const char* name;
    quint16 vk;
};

const NamedKey kNamedKeys[] = {
    {"TAB", kVkTab},
    {"ESC", kVkEscape},
    {"ESCAPE", kVkEscape},
    {"SPACE", kVkSpace},
    {"SPACEBAR", kVkSpace},
    {"ENTER", kVkReturn},
    {"RETURN", kVkReturn},
    {"BACKSPACE", kVkBack},
    {"BACK", kVkBack},
    {"DELETE", kVkDelete},
    {"DEL", kVkDelete},
    {"INSERT", kVkInsert},
    {"INS", kVkInsert},
    {"HOME", kVkHome},
    {"END", kVkEnd},
    {"PAGEUP", kVkPrior},
    {"PGUP", kVkPrior},
    {"PAGEDOWN", kVkNext},
    {"PGDN", kVkNext},
    {"UP", kVkUp},
    {"ARROWUP", kVkUp},
    {"DOWN", kVkDown},
    {"ARROWDOWN", kVkDown},
    {"LEFT", kVkLeft},
    {"ARROWLEFT", kVkLeft},
    {"RIGHT", kVkRight},
    {"ARROWRIGHT", kVkRight},
    {"PRINTSCREEN", kVkPrint},
    {"PRTSC", kVkPrint},
    {"PRTSCN", kVkPrint},
    {"PAUSE", kVkPause},
    {"CAPSLOCK", kVkCapital},
    {"CAPS", kVkCapital},
    {"NUMLOCK", kVkNumLock},
    {"SCROLLLOCK", kVkScroll},
    {"APPS", kVkApps},
    {"MENU", kVkApps},
    {"CONTEXTMENU", kVkApps},
    {"CLEAR", 0x0C},
    {"MINUS", kVkOemMinus},
    {"EQUALS", kVkOemPlus},
    {"EQUAL", kVkOemPlus},
    {"COMMA", kVkOemComma},
    {"PERIOD", kVkOemPeriod},
    {"DOT", kVkOemPeriod},
    {"SLASH", kVkOem2},
    {"SEMICOLON", kVkOem1},
    {"APOSTROPHE", kVkOem7},
    {"QUOTE", kVkOem7},
    {"LEFTBRACKET", kVkOem4},
    {"LBRACKET", kVkOem4},
    {"RIGHTBRACKET", kVkOem6},
    {"RBRACKET", kVkOem6},
    {"BACKSLASH", kVkOem5},
    {"GRAVE", kVkOem3},
    {"BACKTICK", kVkOem3},
    {"NUMMULTIPLY", kVkMultiply},
    {"NUMMUL", kVkMultiply},
    {"NUMADD", kVkAdd},
    {"NUMPLUS", kVkAdd},
    {"NUMSUBTRACT", kVkSubtract},
    {"NUMMINUS", kVkSubtract},
    {"NUMDECIMAL", kVkDecimal},
    {"NUMDOT", kVkDecimal},
    {"NUMDIVIDE", kVkDivide},
    {"NUMDIV", kVkDivide},
    {"VOLUMEUP", kVkVolumeUp},
    {"VOLUMEDOWN", kVkVolumeDown},
    {"VOLUMEMUTE", kVkVolumeMute},
    {"MEDIANEXT", kVkMediaNextTrack},
    {"MEDIAPREV", kVkMediaPrevTrack},
    {"MEDIASTOP", kVkMediaStop},
    {"MEDIAPLAY", kVkMediaPlayPause},
    {"MEDIAPLAYPAUSE", kVkMediaPlayPause},
};

bool lookupNamedKey(const QString& upper, quint16* vk)
{
    // Function keys F1..F24
    if (upper.size() >= 2 && upper.size() <= 3 && upper.at(0) == QLatin1Char('F')) {
        bool ok = false;
        int n = upper.mid(1).toInt(&ok);
        if (ok && n >= 1 && n <= 24) {
            *vk = static_cast<quint16>(0x70 + n - 1);
            return true;
        }
    }

    // Numpad digits Num0..Num9
    if (upper.startsWith(QStringLiteral("NUM")) && upper.size() == 4 &&
        upper.at(3).isDigit()) {
        *vk = static_cast<quint16>(0x60 + upper.at(3).digitValue());
        return true;
    }

    if (upper.size() == 1) {
        const QChar c = upper.at(0);
        if (c >= QLatin1Char('A') && c <= QLatin1Char('Z')) {
            *vk = c.unicode();
            return true;
        }
        if (c >= QLatin1Char('0') && c <= QLatin1Char('9')) {
            *vk = c.unicode();
            return true;
        }
        switch (c.unicode()) {
        case '-': *vk = kVkOemMinus; return true;
        case '=': *vk = kVkOemPlus; return true;
        case ',': *vk = kVkOemComma; return true;
        case '.': *vk = kVkOemPeriod; return true;
        case '/': *vk = kVkOem2; return true;
        case ';': *vk = kVkOem1; return true;
        case '\'': *vk = kVkOem7; return true;
        case '[': *vk = kVkOem4; return true;
        case '\\': *vk = kVkOem5; return true;
        case ']': *vk = kVkOem6; return true;
        case '`': *vk = kVkOem3; return true;
        default: break;
        }
    }

    for (const NamedKey& named : kNamedKeys) {
        if (upper == QLatin1String(named.name)) {
            *vk = named.vk;
            return true;
        }
    }
    return false;
}

} // namespace

bool isModifierVirtualKey(quint16 vk)
{
    return modifierBitForVirtualKey(vk) != 0;
}

quint8 modifierBitForVirtualKey(quint16 vk)
{
    switch (vk) {
    case kVkShift:
    case kVkLShift:
    case kVkRShift:
        return ModShift;
    case kVkControl:
    case kVkLControl:
    case kVkRControl:
        return ModCtrl;
    case kVkMenu:
    case kVkLMenu:
    case kVkRMenu:
        return ModAlt;
    case kVkLWin:
    case kVkRWin:
        return ModWin;
    default:
        return 0;
    }
}

quint16 normalizeVirtualKey(quint16 vk)
{
    switch (vk) {
    case kVkShift:
    case kVkLShift:
        return kVkLShift;
    case kVkRShift:
        return kVkRShift;
    case kVkControl:
    case kVkLControl:
        return kVkLControl;
    case kVkRControl:
        return kVkRControl;
    case kVkMenu:
    case kVkLMenu:
        return kVkLMenu;
    case kVkRMenu:
        return kVkRMenu;
    default:
        return vk;
    }
}

bool parseShortcut(const QString& text, ShortcutCombo* out, QString* error)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        if (error) *error = QStringLiteral("Shortcut must not be empty");
        return false;
    }

    quint8 mods = 0;
    quint16 vk = 0;
    bool haveKey = false;

    const QStringList parts = trimmed.split(QLatin1Char('+'));
    for (const QString& rawPart : parts) {
        const QString part = rawPart.trimmed();
        if (part.isEmpty()) {
            if (error) *error = QStringLiteral("Invalid shortcut '%1'").arg(text);
            return false;
        }

        const QString lower = part.toLower();
        if (lower == QLatin1String("ctrl") || lower == QLatin1String("control")) {
            if (mods & ModCtrl) {
                if (error) *error = QStringLiteral("Duplicate modifier in '%1'").arg(text);
                return false;
            }
            mods |= ModCtrl;
            continue;
        }
        if (lower == QLatin1String("alt")) {
            if (mods & ModAlt) {
                if (error) *error = QStringLiteral("Duplicate modifier in '%1'").arg(text);
                return false;
            }
            mods |= ModAlt;
            continue;
        }
        if (lower == QLatin1String("shift")) {
            if (mods & ModShift) {
                if (error) *error = QStringLiteral("Duplicate modifier in '%1'").arg(text);
                return false;
            }
            mods |= ModShift;
            continue;
        }
        if (lower == QLatin1String("win") || lower == QLatin1String("windows") ||
            lower == QLatin1String("meta") || lower == QLatin1String("super") ||
            lower == QLatin1String("gui")) {
            if (mods & ModWin) {
                if (error) *error = QStringLiteral("Duplicate modifier in '%1'").arg(text);
                return false;
            }
            mods |= ModWin;
            continue;
        }

        if (haveKey) {
            if (error) *error = QStringLiteral("Shortcut '%1' has more than one key").arg(text);
            return false;
        }
        if (!lookupNamedKey(part.toUpper(), &vk)) {
            if (error) *error = QStringLiteral("Unknown key '%1' in shortcut '%2'").arg(part, text);
            return false;
        }
        haveKey = true;
    }

    if (!haveKey) {
        if (error) *error = QStringLiteral("Shortcut '%1' only contains modifiers").arg(text);
        return false;
    }
    if (isModifierVirtualKey(vk)) {
        if (error) *error = QStringLiteral("Shortcut '%1' must end with a non-modifier key").arg(text);
        return false;
    }

    if (out) {
        out->mods = mods;
        out->vk = vk;
    }
    return true;
}

QString formatShortcut(quint8 mods, quint16 vk)
{
    QStringList parts;
    if (mods & ModCtrl) parts << QStringLiteral("Ctrl");
    if (mods & ModAlt) parts << QStringLiteral("Alt");
    if (mods & ModShift) parts << QStringLiteral("Shift");
    if (mods & ModWin) parts << QStringLiteral("Win");

    QString key = QStringLiteral("VK_0x%1").arg(vk, 0, 16);
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        key = QString(QChar(vk));
    }
    else if (vk >= 0x70 && vk <= 0x87) {
        key = QStringLiteral("F%1").arg(vk - 0x70 + 1);
    }
    else if (vk >= 0x60 && vk <= 0x69) {
        key = QStringLiteral("Num%1").arg(vk - 0x60);
    }
    else {
        struct Reverse { quint16 vk; const char* name; };
        static const Reverse kReverse[] = {
            {kVkTab, "Tab"}, {kVkEscape, "Esc"}, {kVkSpace, "Space"},
            {kVkReturn, "Enter"}, {kVkBack, "Backspace"}, {kVkDelete, "Delete"},
            {kVkInsert, "Insert"}, {kVkHome, "Home"}, {kVkEnd, "End"},
            {kVkPrior, "PageUp"}, {kVkNext, "PageDown"}, {kVkUp, "Up"},
            {kVkDown, "Down"}, {kVkLeft, "Left"}, {kVkRight, "Right"},
            {kVkPrint, "PrintScreen"}, {kVkPause, "Pause"},
            {kVkCapital, "CapsLock"}, {kVkNumLock, "NumLock"},
            {kVkScroll, "ScrollLock"}, {kVkApps, "Apps"},
            {kVkOemMinus, "Minus"}, {kVkOemPlus, "Equals"}, {kVkOemComma, "Comma"},
            {kVkOemPeriod, "Period"}, {kVkOem2, "Slash"}, {kVkOem1, "Semicolon"},
            {kVkOem7, "Apostrophe"}, {kVkOem4, "BracketLeft"},
            {kVkOem6, "BracketRight"}, {kVkOem5, "Backslash"}, {kVkOem3, "Grave"},
            {kVkMultiply, "NumMultiply"}, {kVkAdd, "NumAdd"},
            {kVkSubtract, "NumSubtract"}, {kVkDecimal, "NumDecimal"},
            {kVkDivide, "NumDivide"}, {kVkVolumeUp, "VolumeUp"},
            {kVkVolumeDown, "VolumeDown"}, {kVkVolumeMute, "VolumeMute"},
            {kVkMediaNextTrack, "MediaNext"}, {kVkMediaPrevTrack, "MediaPrev"},
            {kVkMediaStop, "MediaStop"}, {kVkMediaPlayPause, "MediaPlay"},
        };
        for (const Reverse& r : kReverse) {
            if (r.vk == vk) {
                key = QLatin1String(r.name);
                break;
            }
        }
    }

    parts << key;
    return parts.join(QLatin1Char('+'));
}

ShortcutAction actionForCombo(const ShortcutRuleSet& set, quint8 heldMods, quint16 vk)
{
    const auto it = set.rules.constFind(shortcutKey(heldMods, vk));
    if (it != set.rules.constEnd()) {
        return it.value();
    }
    return set.defaultAction;
}

bool shouldPassModifier(const ShortcutRuleSet& set, quint8 modifierBit)
{
    if (!set.active) {
        return true;
    }
    if (set.defaultAction == ShortcutAction::Local) {
        // Everything is handled locally by default, so the OS must see the
        // modifiers. Rules that capture a shortcut will consume the final key.
        return true;
    }
    // Default action is remote: this mirrors SDL's keyboard grab, where
    // modifiers are swallowed. Only if the user has explicitly allowed a local
    // shortcut using this modifier do we need to let the OS see it.
    for (auto it = set.rules.constBegin(); it != set.rules.constEnd(); ++it) {
        if ((it.key() >> 16) & modifierBit) {
            if (it.value() == ShortcutAction::Local) {
                return true;
            }
        }
    }
    return false;
}

bool needsDeferredWinHandling(const ShortcutRuleSet& set)
{
    if (!set.active) {
        return false;
    }
    bool hasLocalWin = (set.defaultAction == ShortcutAction::Local);
    bool hasRemoteWin = (set.defaultAction == ShortcutAction::Remote);
    for (auto it = set.rules.constBegin(); it != set.rules.constEnd(); ++it) {
        if (!((it.key() >> 16) & ModWin)) {
            continue;
        }
        if (it.value() == ShortcutAction::Local) {
            hasLocalWin = true;
        }
        else if (it.value() == ShortcutAction::Remote) {
            hasRemoteWin = true;
        }
    }
    return hasLocalWin && hasRemoteWin;
}

QString actionToString(ShortcutAction action)
{
    switch (action) {
    case ShortcutAction::Local: return QStringLiteral("local");
    case ShortcutAction::Remote: return QStringLiteral("remote");
    case ShortcutAction::Consume: return QStringLiteral("consume");
    }
    return QString();
}

bool actionFromString(const QString& text, ShortcutAction* action)
{
    const QString lower = text.trimmed().toLower();
    if (lower == QLatin1String("local") || lower == QLatin1String("pass")) {
        *action = ShortcutAction::Local;
        return true;
    }
    if (lower == QLatin1String("remote") || lower == QLatin1String("capture")) {
        *action = ShortcutAction::Remote;
        return true;
    }
    if (lower == QLatin1String("consume") || lower == QLatin1String("block")) {
        *action = ShortcutAction::Consume;
        return true;
    }
    return false;
}

bool buildShortcutRuleSet(const QJsonObject& spec, ShortcutRuleSet* out, QString* error)
{
    ShortcutRuleSet result;
    result.active = true;

    const QJsonValue defaultVal = spec.value(QStringLiteral("default_action"));
    if (!defaultVal.isUndefined()) {
        ShortcutAction action;
        if (!defaultVal.isString() || !actionFromString(defaultVal.toString(), &action) ||
            action == ShortcutAction::Consume) {
            if (error) *error = QStringLiteral("default_action must be 'local' or 'remote'");
            return false;
        }
        result.defaultAction = action;
    }

    const QJsonValue rulesVal = spec.value(QStringLiteral("rules"));
    if (!rulesVal.isUndefined() && !rulesVal.isNull()) {
        // Lua cannot distinguish an empty table from an empty array, so accept
        // an empty object as an empty rules array as well.
        if (rulesVal.isObject() && rulesVal.toObject().isEmpty()) {
            // no rules
        }
        else if (!rulesVal.isArray()) {
            if (error) *error = QStringLiteral("rules must be an array");
            return false;
        }
        const QJsonArray rules = rulesVal.toArray();
        for (int i = 0; i < rules.size(); ++i) {
            if (!rules.at(i).isObject()) {
                if (error) *error = QStringLiteral("rules[%1] must be an object").arg(i);
                return false;
            }
            const QJsonObject obj = rules.at(i).toObject();
            const QString comboText = obj.value(QStringLiteral("combo")).toString();
            ShortcutCombo combo;
            QString parseError;
            if (!parseShortcut(comboText, &combo, &parseError)) {
                if (error) *error = QStringLiteral("rules[%1]: %2").arg(i).arg(parseError);
                return false;
            }

            ShortcutAction action;
            const QJsonValue actionVal = obj.value(QStringLiteral("action"));
            if (!actionVal.isString() || !actionFromString(actionVal.toString(), &action)) {
                if (error) *error = QStringLiteral("rules[%1] ('%2'): action must be 'local', 'remote' or 'consume'")
                                        .arg(i).arg(comboText);
                return false;
            }
            result.rules.insert(shortcutKey(combo.mods, combo.vk), action);
        }
    }

    if (out) {
        *out = std::move(result);
    }
    return true;
}

} // namespace MoonlightShortcut
