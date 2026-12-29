import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Ctrl+I in a group: its members, the owners and admins first. ↑↓ pick one and
// Enter opens the chat with them, when they are a contact.
Popup {
    id: popup
    modal: true
    focus: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(480, win.width - 80)
    padding: 16
    Material.roundedScale: theme.radius
    property int index: 0
    property bool picked: false
    property string pickedRef: ""

    function roleText(role) {
        switch (role) {
        case "owner": return qsTr("owner")
        case "admin": return qsTr("admin")
        case "moderator": return qsTr("moderator")
        case "observer": return qsTr("observer")
        default: return ""
        }
    }
    function pick(i) {
        const m = backend.members[i]
        if (!m || m.contactRef === "")
            return
        picked = true
        pickedRef = m.contactRef
        close()
    }

    onOpened: { index = 0; picked = false; backend.loadMembers(); list.forceActiveFocus() }
    onClosed: { if (picked) backend.selectRef(pickedRef); composer.focusInput() }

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
            text: backend.members.length > 0
                  ? qsTr("%1 · %Ln members", "", backend.members.length).arg(backend.currentName)
                  : backend.currentName
            font.bold: true
            color: theme.colors.bright_foreground || theme.foreground
            elide: Text.ElideRight
            Layout.fillWidth: true
        }
        ListView {
            id: list
            objectName: "membersList"
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, win.height - 200)
            clip: true
            model: backend.members
            Keys.onPressed: (event) => {
                if (event.key === Qt.Key_Down || event.key === Qt.Key_J) { popup.index = Math.min(count - 1, popup.index + 1); positionViewAtIndex(popup.index, ListView.Contain); event.accepted = true }
                else if (event.key === Qt.Key_Up || event.key === Qt.Key_K) { popup.index = Math.max(0, popup.index - 1); positionViewAtIndex(popup.index, ListView.Contain); event.accepted = true }
                else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) { popup.pick(popup.index); event.accepted = true }
            }
            delegate: Rectangle {
                id: row
                required property int index
                required property var modelData
                width: list.width
                height: 30
                radius: Math.min(4, theme.radius)
                color: row.index === popup.index ? (theme.colors.selection || Qt.alpha(theme.accent, 0.25)) : "transparent"
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 8
                    spacing: 10
                    Label {
                        text: "@"
                        color: row.modelData.contactRef !== "" ? theme.accent : win.dim
                        font.bold: true
                    }
                    Label {
                        textFormat: Text.PlainText
                        text: row.modelData.name + (row.modelData.fullName !== "" && row.modelData.fullName !== row.modelData.name ? " (" + row.modelData.fullName + ")" : "")
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                    Label {
                        text: popup.roleText(row.modelData.role)
                        color: win.dim
                    }
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: { popup.index = row.index; popup.pick(row.index) }
                }
            }
        }
        Label {
            text: qsTr("Enter opens the chat with a contact")
            color: win.dim
            font.pixelSize: Math.max(9, win.font.pixelSize - 2)
        }
    }
}
