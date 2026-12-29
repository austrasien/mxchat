import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Ctrl+F: words to look for in the open chat, searched on the phone; ↑↓ pick a
// result and Enter shows it in the conversation.
Popup {
    id: popup
    modal: true
    focus: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(620, win.width - 80)
    padding: 16
    Material.roundedScale: theme.radius
    property int index: 0
    // A result was picked: the conversation keeps the keyboard, not the field.
    property bool picked: false
    property var pickedId: 0

    function show(i) {
        const r = backend.searchResults[i]
        if (!r)
            return
        // The jump waits for the popup to be gone: closing hands focus back on its own.
        picked = true
        pickedId = r.itemId
        close()
    }

    onOpened: { index = 0; picked = false; field.text = ""; backend.search(""); field.forceActiveFocus() }
    onClosed: if (picked) backend.jumpTo(pickedId); else composer.focusInput()

    Timer { id: typing; interval: 250; onTriggered: { popup.index = 0; backend.search(field.text) } }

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
            text: qsTr("Search in %1").arg(backend.currentName)
            font.bold: true
            color: theme.colors.bright_foreground || theme.foreground
            elide: Text.ElideRight
            Layout.fillWidth: true
        }
        TextField {
            id: field
            objectName: "searchField"
            Layout.fillWidth: true
            placeholderText: qsTr("Words to find")
            Material.roundedScale: theme.radius
            onTextChanged: typing.restart()
            Keys.onPressed: (event) => {
                const n = backend.searchResults.length
                if (event.key === Qt.Key_Down) { popup.index = Math.min(n - 1, popup.index + 1); results.positionViewAtIndex(popup.index, ListView.Contain); event.accepted = true }
                else if (event.key === Qt.Key_Up) { popup.index = Math.max(0, popup.index - 1); results.positionViewAtIndex(popup.index, ListView.Contain); event.accepted = true }
                else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                    typing.stop()
                    if (n > 0) popup.show(popup.index); else backend.search(field.text)
                    event.accepted = true
                }
            }
        }
        Label {
            visible: field.text.trim() !== "" && !typing.running && backend.searchResults.length === 0
            text: qsTr("Nothing found")
            color: win.dim
        }
        ListView {
            id: results
            objectName: "searchResults"
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, win.height - 220)
            visible: count > 0
            clip: true
            model: backend.searchResults
            delegate: Rectangle {
                id: hit
                required property int index
                required property var modelData
                width: results.width
                height: hitText.implicitHeight + 10
                radius: Math.min(4, theme.radius)
                color: hit.index === popup.index ? (theme.colors.selection || Qt.alpha(theme.accent, 0.25)) : "transparent"
                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 5
                    spacing: 10
                    Label {
                        text: hit.modelData.time ? win.shortWhen(hit.modelData.time) : ""
                        color: win.dim
                        Layout.alignment: Qt.AlignTop
                    }
                    Label {
                        textFormat: Text.PlainText
                        text: hit.modelData.sent ? qsTr("you") : (hit.modelData.sender || backend.currentName)
                        color: hit.modelData.sent ? theme.accent : (theme.colors.magenta || theme.foreground)
                        font.bold: true
                        Layout.alignment: Qt.AlignTop
                    }
                    Label {
                        id: hitText
                        textFormat: Text.PlainText
                        text: hit.modelData.text
                        wrapMode: Text.Wrap
                        maximumLineCount: 3
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: popup.show(hit.index)
                }
            }
        }
    }
}
