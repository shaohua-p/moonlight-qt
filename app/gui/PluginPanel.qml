import QtQuick 2.9
import QtQuick.Controls 2.2
import QtQuick.Layouts 1.2

import PluginHost 1.0

// Generic declarative renderer for plugin-provided panels.
// The plugin only submits a JSON-like schema (see plugin_host.cpp); it never
// gets access to QML objects. Supported item types:
//   status, toggle, select, list, keybind, button, text, number, slider
ColumnLayout {
    id: panelRoot

    property var plugin: null
    property string pluginId: (plugin && plugin.id) ? plugin.id : ""
    property var panel: (plugin && plugin.panel && plugin.panel.items) ? plugin.panel : null
    property string toastText: ""
    property string toastLevel: "info"

    width: parent ? parent.width : 0
    spacing: 8
    visible: plugin !== null && plugin.enabled === true && plugin.state === "running" && panel !== null

    function showToast(level, text) {
        toastLevel = level
        toastText = text
        toastTimer.restart()
    }

    function listValues(item) {
        var out = []
        if (item && item.value !== undefined && item.value !== null) {
            for (var i = 0; i < item.value.length; ++i) {
                out.push(item.value[i])
            }
        }
        return out
    }

    function optionIndex(options, value) {
        if (!options) return -1
        for (var i = 0; i < options.length; ++i) {
            if (options[i].value === value) return i
        }
        return -1
    }

    // Translate a Qt key event into the canonical key name understood by the
    // native shortcut parser. Returns "" for modifiers (wait for the real key).
    function qtKeyName(key, text) {
        if (key >= Qt.Key_A && key <= Qt.Key_Z) return String.fromCharCode(key)
        if (key >= Qt.Key_0 && key <= Qt.Key_9) return String.fromCharCode(key)
        if (key >= Qt.Key_F1 && key <= Qt.Key_F24) return "F" + (key - Qt.Key_F1 + 1)
        switch (key) {
        case Qt.Key_Tab: return "Tab"
        case Qt.Key_Escape: return "Escape"
        case Qt.Key_Space: return "Space"
        case Qt.Key_Return: case Qt.Key_Enter: return "Enter"
        case Qt.Key_Backspace: return "Backspace"
        case Qt.Key_Delete: return "Delete"
        case Qt.Key_Insert: return "Insert"
        case Qt.Key_Home: return "Home"
        case Qt.Key_End: return "End"
        case Qt.Key_PageUp: return "PageUp"
        case Qt.Key_PageDown: return "PageDown"
        case Qt.Key_Up: return "Up"
        case Qt.Key_Down: return "Down"
        case Qt.Key_Left: return "Left"
        case Qt.Key_Right: return "Right"
        case Qt.Key_Print: return "PrintScreen"
        case Qt.Key_Pause: return "Pause"
        case Qt.Key_CapsLock: return "CapsLock"
        case Qt.Key_NumLock: return "NumLock"
        case Qt.Key_ScrollLock: return "ScrollLock"
        case Qt.Key_Menu: return "Apps"
        case Qt.Key_Minus: return "Minus"
        case Qt.Key_Equal: return "Equals"
        case Qt.Key_Comma: return "Comma"
        case Qt.Key_Period: return "Period"
        case Qt.Key_Slash: return "Slash"
        case Qt.Key_Semicolon: return "Semicolon"
        case Qt.Key_Apostrophe: return "Apostrophe"
        case Qt.Key_BracketLeft: return "BracketLeft"
        case Qt.Key_BracketRight: return "BracketRight"
        case Qt.Key_Backslash: return "Backslash"
        case Qt.Key_QuoteLeft: return "Grave"
        case Qt.Key_Control: case Qt.Key_Alt: case Qt.Key_Shift: case Qt.Key_Meta:
            return ""
        default:
            // Fall back to a printable character if one is available.
            if (text && text.length === 1) return text.toUpperCase()
            return ""
        }
    }

    Connections {
        target: PluginHost
        function onNotification(pluginId, level, text) {
            if (pluginId === panelRoot.pluginId) {
                panelRoot.showToast(level, text)
            }
        }
    }

    Timer {
        id: toastTimer
        interval: 4000
        repeat: false
        onTriggered: panelRoot.toastText = ""
    }

    Label {
        visible: panelRoot.toastText.length > 0
        text: panelRoot.toastText
        color: panelRoot.toastLevel === "warn" || panelRoot.toastLevel === "error" ? "#ff8a65" : "#90caf9"
        font.pointSize: 10
        wrapMode: Text.Wrap
        Layout.fillWidth: true
    }

    Repeater {
        model: panelRoot.panel ? panelRoot.panel.items : []

        delegate: ColumnLayout {
            id: itemRoot
            Layout.fillWidth: true
            spacing: 4

            property var itemData: modelData
            property string pluginId: panelRoot.pluginId

            // Common label (buttons show their own text on the button)
            Label {
                visible: itemRoot.itemData.type !== "button"
                text: itemRoot.itemData.label || ""
                font.pointSize: 11
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }

            Label {
                visible: itemRoot.itemData.description !== undefined && itemRoot.itemData.description.length > 0
                text: itemRoot.itemData.description !== undefined ? itemRoot.itemData.description : ""
                font.pointSize: 9
                opacity: 0.85
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }

            // ---- status: read only text --------------------------------
            Label {
                visible: itemRoot.itemData.type === "status"
                text: (itemRoot.itemData.value !== undefined && itemRoot.itemData.value !== null)
                      ? String(itemRoot.itemData.value) : ""
                font.pointSize: 10
                color: "#b0bec5"
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }

            // ---- toggle -------------------------------------------------
            CheckBox {
                visible: itemRoot.itemData.type === "toggle"
                text: itemRoot.itemData.label || ""
                checked: itemRoot.itemData.value === true
                onClicked: PluginHost.setUiValue(itemRoot.pluginId, itemRoot.itemData.id, checked)
            }

            // ---- select -------------------------------------------------
            ComboBox {
                id: selectControl
                visible: itemRoot.itemData.type === "select"
                Layout.fillWidth: true
                model: itemRoot.itemData.options || []
                textRole: "label"
                currentIndex: panelRoot.optionIndex(itemRoot.itemData.options, itemRoot.itemData.value)
                onActivated: {
                    PluginHost.setUiValue(itemRoot.pluginId, itemRoot.itemData.id,
                                          itemRoot.itemData.options[currentIndex].value)
                }
            }

            // ---- list ---------------------------------------------------
            ColumnLayout {
                visible: itemRoot.itemData.type === "list"
                Layout.fillWidth: true
                spacing: 4

                Repeater {
                    model: itemRoot.itemData.value || []

                    delegate: RowLayout {
                        Layout.fillWidth: true

                        Label {
                            text: modelData
                            font.pointSize: 10
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }

                        ToolButton {
                            text: "✕"
                            font.pointSize: 10
                            onClicked: {
                                var current = panelRoot.listValues(itemRoot.itemData)
                                current.splice(index, 1)
                                PluginHost.setUiValue(itemRoot.pluginId, itemRoot.itemData.id, current)
                            }
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true

                    TextField {
                        id: addField
                        Layout.fillWidth: true
                        placeholderText: itemRoot.itemData.placeholder || ""
                        onAccepted: addButton.add()
                    }

                    Button {
                        id: addButton
                        text: qsTr("Add")
                        enabled: addField.text.trim().length > 0

                        function add() {
                            var value = addField.text.trim()
                            if (value.length === 0) return
                            var current = panelRoot.listValues(itemRoot.itemData)
                            current.push(value)
                            addField.text = ""
                            PluginHost.setUiValue(itemRoot.pluginId, itemRoot.itemData.id, current)
                        }

                        onClicked: add()
                    }
                }
            }

            // ---- keybind: one-shot key recorder -------------------------
            Button {
                id: keybindButton
                visible: itemRoot.itemData.type === "keybind"
                Layout.fillWidth: true
                property bool recording: false
                text: recording ? qsTr("Press a key combination… (Esc cancels)")
                                 : ((itemRoot.itemData.value !== undefined && itemRoot.itemData.value.length > 0)
                                    ? itemRoot.itemData.value
                                    : (itemRoot.itemData.placeholder || qsTr("Click to record")))

                onClicked: {
                    recording = true
                    forceActiveFocus()
                }
                onActiveFocusChanged: {
                    if (!activeFocus) recording = false
                }

                Keys.onPressed: function(event) {
                    if (!recording) return
                    event.accepted = true

                    var name = panelRoot.qtKeyName(event.key, event.text)
                    if (name === "") return // modifier only: keep waiting

                    var hasMods = (event.modifiers & (Qt.ControlModifier | Qt.AltModifier |
                                                      Qt.ShiftModifier | Qt.MetaModifier)) !== 0
                    if (name === "Escape" && !hasMods) {
                        recording = false
                        return
                    }

                    var parts = []
                    if (event.modifiers & Qt.ControlModifier) parts.push("Ctrl")
                    if (event.modifiers & Qt.AltModifier) parts.push("Alt")
                    if (event.modifiers & Qt.ShiftModifier) parts.push("Shift")
                    if (event.modifiers & Qt.MetaModifier) parts.push("Win")
                    parts.push(name)

                    recording = false
                    PluginHost.setUiValue(itemRoot.pluginId, itemRoot.itemData.id, parts.join("+"))
                }
            }

            // ---- text ---------------------------------------------------
            TextField {
                visible: itemRoot.itemData.type === "text"
                Layout.fillWidth: true
                text: itemRoot.itemData.value !== undefined ? String(itemRoot.itemData.value) : ""
                placeholderText: itemRoot.itemData.placeholder || ""
                onEditingFinished: PluginHost.setUiValue(itemRoot.pluginId, itemRoot.itemData.id, text)
            }

            // ---- number (simple text input) ----------------------------
            TextField {
                visible: itemRoot.itemData.type === "number"
                Layout.fillWidth: true
                inputMethodHints: Qt.ImhFormattedNumbersOnly
                text: itemRoot.itemData.value !== undefined ? String(itemRoot.itemData.value) : ""
                onEditingFinished: {
                    var n = Number(text)
                    if (!isNaN(n)) PluginHost.setUiValue(itemRoot.pluginId, itemRoot.itemData.id, n)
                }
            }

            // ---- slider -------------------------------------------------
            Slider {
                visible: itemRoot.itemData.type === "slider"
                Layout.fillWidth: true
                from: itemRoot.itemData.min !== undefined ? itemRoot.itemData.min : 0
                to: itemRoot.itemData.max !== undefined ? itemRoot.itemData.max : 100
                stepSize: itemRoot.itemData.step !== undefined ? itemRoot.itemData.step : 1
                value: itemRoot.itemData.value !== undefined ? itemRoot.itemData.value : from
                onPressedChanged: {
                    if (!pressed) {
                        PluginHost.setUiValue(itemRoot.pluginId, itemRoot.itemData.id, value)
                    }
                }
            }

            // ---- button -------------------------------------------------
            Button {
                visible: itemRoot.itemData.type === "button"
                Layout.fillWidth: true
                text: itemRoot.itemData.label || ""
                onClicked: PluginHost.triggerAction(itemRoot.pluginId, itemRoot.itemData.id)
            }
        }
    }
}
