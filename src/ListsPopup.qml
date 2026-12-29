import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// The user's lists (SimpleX chat tags) for the open chat: ↑↓ and Space put
// it in or take it out, typing a name and Enter makes a new list with it.
Popup {
    id: popup
    modal: true
    focus: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(420, win.width - 80)
    padding: 16
    Material.roundedScale: theme.radius
    property int index: 0

    function toggle(i) {
        if (i < 0 || i >= backend.tags.length)
            return
        const id = backend.tags[i].id
        backend.setChatTag(id, backend.currentTags.indexOf(id) < 0)
    }

    onOpened: { index = 0; field.text = ""; field.forceActiveFocus() }
    onClosed: composer.focusInput()

    background: Rectangle {
        color: theme.colors.dark_background || theme.background
        border.color: theme.accent
        radius: theme.radius
    }

    contentItem: ColumnLayout {
        spacing: 8
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        Label {
            textFormat: Text.PlainText
            text: qsTr("Lists for %1").arg(backend.currentName)
            font.bold: true
            color: theme.colors.bright_foreground || theme.foreground
            elide: Text.ElideRight
            Layout.fillWidth: true
        }
        Label {
            visible: backend.tags.length === 0
            text: qsTr("No lists yet. Type a name to make one.")
            color: win.dim
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
        Repeater {
            model: backend.tags
            delegate: RowLayout {
                required property int index
                required property var modelData
                readonly property bool member: backend.currentTags.indexOf(modelData.id) >= 0
                Layout.fillWidth: true
                spacing: 10
                Label {
                    textFormat: Text.PlainText
                    text: (parent.member ? "[x] " : "[ ] ") + (modelData.emoji ? modelData.emoji + " " : "") + modelData.text
                    color: index === popup.index ? theme.accent : theme.foreground
                    font.bold: index === popup.index
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                    TapHandler { onTapped: { popup.index = index; popup.toggle(index) } }
                }
                Label {
                    visible: index < 9
                    text: "Alt+" + (index + 1)
                    color: win.dim
                    font.pixelSize: Math.max(9, win.font.pixelSize - 2)
                }
            }
        }
        TextField {
            id: field
            objectName: "newList"
            Layout.fillWidth: true
            placeholderText: qsTr("New list")
            font: win.font
            Material.roundedScale: theme.radius
            Keys.onPressed: (event) => {
                const alt = event.modifiers & Qt.AltModifier
                if (alt && event.key >= Qt.Key_1 && event.key <= Qt.Key_9) {
                    popup.toggle(event.key - Qt.Key_1); event.accepted = true
                } else if (event.key === Qt.Key_Down) {
                    popup.index = Math.min(backend.tags.length - 1, popup.index + 1); event.accepted = true
                } else if (event.key === Qt.Key_Up) {
                    popup.index = Math.max(0, popup.index - 1); event.accepted = true
                } else if (event.key === Qt.Key_Space && field.text === "") {
                    popup.toggle(popup.index); event.accepted = true
                } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                    if (field.text.trim() !== "") { backend.createTag(field.text); field.text = "" }
                    else popup.close()
                    event.accepted = true
                }
            }
        }
        Label {
            text: qsTr("↑↓ Space: in or out · a name and Enter: new list · Esc: close")
            color: win.dim
            font.pixelSize: Math.max(9, win.font.pixelSize - 2)
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
    }
}
