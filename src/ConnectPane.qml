import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import Mxchat

// What the right side shows until the phone is connected: the QR code it
// scans, the codes to compare, or what went wrong.
Item {
    id: pane
    readonly property string phase: backend.state
    readonly property color dim: theme.colors.dark_foreground || theme.foreground

    ColumnLayout {
        anchors.centerIn: parent
        width: Math.min(parent.width - 64, 460)
        spacing: 18

        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            font.bold: true
            font.pixelSize: win.font.pixelSize + 4
            color: pane.phase === "error" ? (theme.colors.red || theme.accent) : (theme.colors.bright_foreground || theme.foreground)
            text: pane.phase === "starting" ? qsTr("Starting…")
                : pane.phase === "error" ? qsTr("Something went wrong")
                : pane.phase === "pairing" ? qsTr("Link your phone")
                : pane.phase === "verifying" ? qsTr("Compare the codes")
                : pane.phase === "disconnected" ? qsTr("The phone disconnected")
                : qsTr("Connect your phone")
        }

        // Dark modules on the lighter of the theme's two colors, so the code
        // scans on light themes and dark ones alike.
        Rectangle {
            Layout.alignment: Qt.AlignHCenter
            visible: (pane.phase === "pairing" || pane.phase === "waiting") && backend.invitation !== ""
            implicitWidth: 300
            implicitHeight: 300
            radius: Math.min(4, theme.radius)
            color: qr.light
            QrCode {
                id: qr
                objectName: "qr"
                anchors.fill: parent
                anchors.margins: 6
                text: backend.invitation
                light: theme.light ? theme.background : (theme.colors.bright_foreground || theme.foreground)
                dark: theme.light ? theme.foreground : (theme.colors.darker_background || theme.background)
            }
        }

        Label {
            Layout.fillWidth: true
            visible: pane.phase === "verifying"
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
            text: backend.sessionCode
            color: theme.accent
            font.bold: true
            font.pixelSize: win.font.pixelSize + 2
        }

        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            color: pane.phase === "error" ? theme.foreground : pane.dim
            textFormat: Text.PlainText
            text: pane.phase === "error" ? backend.errorText
                : pane.phase === "pairing" ? qsTr("On the phone, open Use from desktop, then Link a desktop, and scan this code.")
                : pane.phase === "waiting" ? qsTr("On the phone (%1), open Use from desktop: it connects by itself over Tailscale, or scan this code.").arg(backend.hostName)
                : pane.phase === "verifying" ? qsTr("Check that the phone shows the same code, then confirm there.")
                : pane.phase === "disconnected" ? qsTr("A new code is on its way.")
                : ""
        }

        Label {
            Layout.fillWidth: true
            visible: pane.phase === "error" || pane.phase === "waiting" || pane.phase === "pairing"
            horizontalAlignment: Text.AlignHCenter
            color: pane.dim
            text: qsTr("Ctrl+R for a new code")
            font.pixelSize: Math.max(9, win.font.pixelSize - 1)
        }
        Label {
            Layout.fillWidth: true
            visible: pane.phase === "waiting"
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            color: win.armedForget ? (theme.colors.red || theme.accent) : pane.dim
            text: win.armedForget ? qsTr("Ctrl+Shift+R again to unlink the phone and delete the files fetched from it here")
                                  : qsTr("If the phone forgot this computer: Ctrl+Shift+R to link it again")
            font.pixelSize: Math.max(9, win.font.pixelSize - 1)
        }
    }
}
