import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// F1: every shortcut, as the README lists them.
Popup {
    id: popup
    modal: true
    focus: true
    anchors.centerIn: Overlay.overlay
    padding: 24
    Material.roundedScale: theme.radius
    onClosed: composer.focusInput()

    background: Rectangle {
        color: theme.colors.dark_background || theme.background
        border.color: theme.colors.selection || theme.foreground
        radius: theme.radius
    }

    contentItem: ColumnLayout {
        spacing: 8
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        Label {
            text: qsTr("Shortcuts")
            font.bold: true
            color: theme.colors.bright_foreground || theme.foreground
            Layout.bottomMargin: 6
        }
        // Two columns, so the whole list fits a short window; it scrolls if not.
        // A narrow one has room for a single column.
        ScrollView {
            id: scroller
            Layout.preferredWidth: grid.implicitWidth
            Layout.preferredHeight: Math.min(grid.implicitHeight, win.height - 120)
            contentWidth: grid.implicitWidth
            contentHeight: grid.implicitHeight
            clip: true
        GridLayout {
            id: grid
            columns: 2
            columnSpacing: 36
            rowSpacing: 6
            flow: GridLayout.TopToBottom
            rows: win.narrow ? helpRows.count : Math.ceil(helpRows.count / 2)
        Repeater {
            id: helpRows
            model: [
                { keys: "Enter", action: qsTr("Send") },
                { keys: "Shift+Enter", action: qsTr("New line") },
                { keys: "Ctrl+K", action: qsTr("Go to a chat by name") },
                { keys: "Ctrl+N", action: qsTr("The open chat in a new window") },
                { keys: "Ctrl+K Ctrl+Enter", action: qsTr("A chat in a new window (or Ctrl+click it)") },
                { keys: "Alt+↓  Alt+↑", action: qsTr("Next or previous chat") },
                { keys: "Ctrl+1 … 0", action: qsTr("Open chats I to X") },
                { keys: "Ctrl+U", action: qsTr("Next chat with unread messages") },
                { keys: "Alt+Shift+↑↓", action: qsTr("Move the open favourite up or down") },
                { keys: "Ctrl+G", action: qsTr("Filter: all, contacts, groups, unread") },
                { keys: "Ctrl+B", action: qsTr("Fold or unfold the list") },
                { keys: "Ctrl+F", action: qsTr("Search the conversation") },
                { keys: "Ctrl+I", action: qsTr("Members of the group") },
                { keys: "Ctrl+Shift+F", action: qsTr("Favourite: first in the list") },
                { keys: "Ctrl+Shift+U", action: qsTr("Mark the chat unread") },
                { keys: "Ctrl+Shift+N", action: qsTr("Mute or unmute the chat") },
                { keys: "Ctrl+L", action: qsTr("Put the chat in your lists") },
                { keys: "↑  " + qsTr("(empty field)"), action: qsTr("Pick a message: ↑↓ to move") },
                { keys: "Enter  R", action: qsTr("Answer the picked message") },
                { keys: "+", action: qsTr("React to it") },
                { keys: "C  Ctrl+C", action: qsTr("Copy it") },
                { keys: "F", action: qsTr("Forward it to another chat") },
                { keys: "E", action: qsTr("Edit it (yours)") },
                { keys: "Del Del", action: qsTr("Delete it") },
                { keys: "Ctrl+O", action: qsTr("Send files, or open the picked one") },
                { keys: "Ctrl+V", action: qsTr("Paste text, an image or files") },
                { keys: "Ctrl+T  Ctrl+Shift+T", action: qsTr("Audio or video call (answers a ringing call)") },
                { keys: "Ctrl+D", action: qsTr("Hang up or decline") },
                { keys: "Ctrl+Shift+M C", action: qsTr("In a call: microphone, camera") },
                { keys: "Ctrl+J", action: qsTr("An agent joins or leaves my call") },
                { keys: "PgUp  PgDn", action: qsTr("Scroll the conversation") },
                { keys: "Ctrl+End", action: qsTr("Back to the newest message") },
                { keys: "Ctrl+R", action: qsTr("New connection code for the phone") },
                { keys: "Esc", action: qsTr("Back to the message field") },
                { keys: "F1", action: qsTr("Show or hide the shortcuts") },
                { keys: "Ctrl+W", action: qsTr("Close the window (the last one quits)") },
                { keys: "Ctrl+Q", action: qsTr("Quit") }
            ]
            delegate: RowLayout {
                required property var modelData
                spacing: 16
                Label {
                    Layout.preferredWidth: win.narrow ? 100 : 150
                    wrapMode: Text.Wrap
                    text: modelData.keys
                    color: theme.accent
                    font.bold: true
                    font.pixelSize: Math.max(9, win.font.pixelSize - 1)
                }
                Label {
                    Layout.preferredWidth: win.narrow ? win.width - 200 : Math.min(340, Math.max(160, (win.width - 140) / 2 - 184))
                    text: modelData.action
                    wrapMode: Text.Wrap
                    font.pixelSize: Math.max(9, win.font.pixelSize - 1)
                }
            }
        }
        }
        }
    }
}
