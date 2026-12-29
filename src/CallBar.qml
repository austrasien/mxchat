import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// The call going on, or ringing, above everything: who, where it stands, and
// its switches. The sound and the picture are in the browser window SimpleX's
// own call page runs in.
Rectangle {
    id: bar
    readonly property var call: backend.call
    readonly property bool ringing: call.state === "incoming"
    property int seconds: 0
    implicitHeight: row.implicitHeight + 16
    color: ringing ? (theme.colors.green || theme.accent) : (theme.colors.selection || theme.accent)

    function clock(s) {
        const m = Math.floor(s / 60), r = s % 60
        return (m < 10 ? "0" : "") + m + ":" + (r < 10 ? "0" : "") + r
    }
    Timer {
        interval: 1000
        repeat: true
        running: bar.call.state === "connected"
        triggeredOnStart: true
        onTriggered: bar.seconds = Math.max(0, Math.round((Date.now() - bar.call.connectedAt.getTime()) / 1000))
    }

    readonly property color ink: ringing ? (theme.colors.background || theme.background) : (theme.colors.bright_foreground || theme.foreground)

    RowLayout {
        id: row
        anchors.fill: parent
        anchors.leftMargin: 14
        anchors.rightMargin: 14
        spacing: 10

        Label {
            text: bar.call.media === "video" ? "▶" : "☏"
            color: bar.ink
            font.bold: true
        }
        Label {
            Layout.fillWidth: true
            elide: Text.ElideRight
            color: bar.ink
            font.bold: true
            textFormat: Text.PlainText
            text: bar.ringing ? (bar.call.media === "video" ? qsTr("Video call from %1") : qsTr("Audio call from %1")).arg(bar.call.name)
                : bar.call.state === "connected" ? qsTr("In a call with %1 · %2").arg(bar.call.name).arg(bar.clock(bar.seconds))
                : bar.call.state === "ringing" ? qsTr("Calling %1…").arg(bar.call.name)
                : qsTr("Call with %1: connecting…").arg(bar.call.name)
        }
        Label {
            visible: !win.narrow && !bar.ringing && bar.call.encrypted
            text: qsTr("end-to-end encrypted")
            color: bar.ink
            font.pixelSize: Math.max(9, win.font.pixelSize - 2)
        }
        HeaderButton {
            visible: bar.ringing
            text: qsTr("Answer")
            hint: "Ctrl+T"
            active: true
            activeColor: theme.background
            color: theme.foreground
            onClicked: bar.call.accept()
        }
        HeaderButton {
            visible: !bar.ringing
            text: bar.call.mic ? qsTr("mic on") : qsTr("mic off")
            active: !bar.call.mic
            activeColor: theme.colors.red || theme.accent
            hoverColor: activeColor
            hint: "Ctrl+Shift+M"
            onClicked: bar.call.toggleMic()
        }
        HeaderButton {
            visible: !bar.ringing
            text: bar.call.camera ? qsTr("camera on") : qsTr("camera off")
            active: bar.call.camera
            hint: "Ctrl+Shift+C"
            onClicked: bar.call.toggleCamera()
        }
        Label {
            visible: !win.narrow && !bar.ringing
            text: qsTr("screen: button in the call window")
            color: bar.ink
            font.pixelSize: Math.max(9, win.font.pixelSize - 2)
        }
        HeaderButton {
            text: bar.ringing ? qsTr("Decline") : qsTr("Hang up")
            hint: "Ctrl+D"
            active: true
            activeColor: theme.colors.red || theme.accent
            onClicked: bar.call.end()
        }
    }
}
