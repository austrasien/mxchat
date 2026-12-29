import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Ctrl+K: type a few letters of a name, Enter opens the best match. Opened with
// a message to forward, Enter sends it there instead. Ctrl+Enter opens the chat
// in a window of its own.
Popup {
    id: popup
    modal: true
    focus: true
    x: (win.width - width) / 2
    y: Math.round(win.height * 0.14)
    width: Math.min(560, win.width - 80)
    padding: 0
    Material.roundedScale: theme.radius
    // The message being forwarded, or 0.
    property var forwardId: 0

    function forward(itemId) {
        forwardId = itemId
        open()
    }

    background: Rectangle {
        color: theme.colors.dark_background || theme.background
        border.color: theme.accent
        border.width: 1
        radius: theme.radius
    }

    onOpened: {
        field.text = ""
        backend.switcher.query = ""
        results.currentIndex = 0
        field.forceActiveFocus()
    }
    onClosed: { forwardId = 0; composer.focusInput() }

    function pick(row, apart) {
        const ref = backend.switcher.refAt(row)
        if (ref !== "" && forwardId)
            backend.forward(forwardId, ref)
        else if (ref !== "" && apart)
            backend.openWindow(ref)
        else if (ref !== "")
            backend.selectRef(ref)
        popup.close()
    }

    contentItem: ColumnLayout {
        spacing: 0
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 12
            spacing: 8
            Label { text: "›"; color: theme.accent; font.bold: true }
            TextField {
                id: field
                objectName: "switcherField"
                Layout.fillWidth: true
                background: null
                leftPadding: 0
                topPadding: 4
                bottomPadding: 4
                font: win.font
                color: theme.colors.bright_foreground || theme.foreground
                placeholderText: popup.forwardId ? qsTr("Forward to…") : qsTr("Go to a chat")
                placeholderTextColor: theme.colors.dark_foreground || theme.foreground
                onTextChanged: { backend.switcher.query = text; results.currentIndex = 0 }
                Keys.onDownPressed: results.incrementCurrentIndex()
                Keys.onUpPressed: results.decrementCurrentIndex()
                Keys.onTabPressed: results.incrementCurrentIndex()
                Keys.onBacktabPressed: results.decrementCurrentIndex()
                Keys.onReturnPressed: (event) => popup.pick(results.currentIndex, event.modifiers & Qt.ControlModifier)
                Keys.onEnterPressed: (event) => popup.pick(results.currentIndex, event.modifiers & Qt.ControlModifier)
                Keys.onEscapePressed: popup.close()
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: theme.colors.selection || theme.foreground }

        ListView {
            id: results
            objectName: "switcherResults"
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, win.height * 0.5)
            Layout.margins: 6
            clip: true
            model: backend.switcher
            keyNavigationWraps: true
            boundsBehavior: Flickable.StopAtBounds
            delegate: Rectangle {
                id: hit
                required property int index
                required property string name
                required property string type
                required property string preview
                required property int unread
                width: results.width
                height: 34
                radius: Math.min(4, theme.radius)
                color: ListView.isCurrentItem ? (theme.colors.selection || theme.foreground) : "transparent"
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    spacing: 10
                    Label {
                        text: hit.type === "group" ? "#" : hit.type === "local" ? "*" : "@"
                        color: theme.accent
                        font.bold: true
                    }
                    Label {
                        textFormat: Text.PlainText
                        text: hit.name
                        font.bold: hit.ListView.isCurrentItem
                        color: theme.colors.bright_foreground || theme.foreground
                    }
                    Label {
                        Layout.fillWidth: true
                        textFormat: Text.PlainText
                        text: hit.preview
                        elide: Text.ElideRight
                        color: theme.colors.dark_foreground || theme.foreground
                        font.pixelSize: Math.max(9, win.font.pixelSize - 2)
                    }
                    Label {
                        visible: hit.unread > 0
                        text: "●"
                        color: theme.accent
                    }
                }
                TapHandler { onTapped: popup.pick(hit.index) }
            }
        }
        Label {
            Layout.fillWidth: true
            Layout.margins: 14
            visible: results.count === 0
            text: qsTr("No chat matches.")
            color: theme.colors.dark_foreground || theme.foreground
        }
    }
}
