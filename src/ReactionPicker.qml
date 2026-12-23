import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// The reactions SimpleX offers, picked with 1 … 8, the arrows, or a click;
// Escape or a click outside leaves without one.
Popup {
    id: popup
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    anchors.centerIn: Overlay.overlay
    padding: 12
    Material.roundedScale: theme.radius
    property var itemId: 0
    property int index: 0
    readonly property var emojis: ["👍", "👎", "😀", "😂", "😢", "❤️", "🚀", "✅"]

    function openFor(id) {
        itemId = id
        index = 0
        open()
    }
    function pick(i) {
        if (i >= 0 && i < emojis.length)
            backend.react(itemId, emojis[i])
        close()
    }
    onClosed: if (messages.currentIndex >= 0) messages.forceActiveFocus()

    background: Rectangle {
        color: theme.colors.dark_background || theme.background
        border.color: theme.accent
        radius: theme.radius
    }

    // Taken outright: after another popup closed, the overlay may hand focus elsewhere.
    onOpened: keys.forceActiveFocus()

    contentItem: RowLayout {
        id: keys
        spacing: 6
        focus: true
        Keys.onPressed: (event) => {
            if (event.key >= Qt.Key_1 && event.key <= Qt.Key_8) { popup.pick(event.key - Qt.Key_1); event.accepted = true }
            else if (event.key === Qt.Key_Left || event.key === Qt.Key_H) { popup.index = (popup.index + popup.emojis.length - 1) % popup.emojis.length; event.accepted = true }
            else if (event.key === Qt.Key_Right || event.key === Qt.Key_L) { popup.index = (popup.index + 1) % popup.emojis.length; event.accepted = true }
            else if (event.key === Qt.Key_Escape) { popup.close(); event.accepted = true }
            else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Space) { popup.pick(popup.index); event.accepted = true }
        }
        Repeater {
            model: popup.emojis
            delegate: Label {
                required property int index
                required property string modelData
                text: modelData + "\n" + (index + 1)
                horizontalAlignment: Text.AlignHCenter
                font.pixelSize: win.font.pixelSize + 4
                padding: 6
                background: Rectangle {
                    radius: Math.min(4, theme.radius)
                    color: index === popup.index ? (theme.colors.selection || theme.accent) : "transparent"
                    border.width: index === popup.index ? 1 : 0
                    border.color: theme.accent
                }
                TapHandler { onTapped: popup.pick(index) }
            }
        }
    }
}
