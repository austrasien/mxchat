import QtQuick
import QtQuick.Controls
import QtQuick.Effects

// A chat's profile picture, cut to the theme's corners; without one, its
// initials in a frame, "#" for a group and "*" for the private notes.
Item {
    id: avatar
    property string source: ""
    property string name: ""
    property string type: "direct"
    property color frame: theme.colors.muted || theme.foreground
    property color ink: theme.foreground
    property int frameWidth: 1
    readonly property int corner: Math.min(Math.round(width / 6), theme.radius)
    readonly property string initials: {
        const words = avatar.name.split(/\s+/).filter(w => w.length > 0)
        return words.length === 0 ? "?" : String(words[0].charAt(0) + (words.length > 1 ? words[1].charAt(0) : "")).toUpperCase()
    }

    // Square corners need no mask: the picture is drawn as it is.
    Image {
        id: picture
        anchors.fill: parent
        visible: avatar.corner === 0
        source: avatar.source
        sourceSize.width: Math.ceil(avatar.width * 2)
        sourceSize.height: Math.ceil(avatar.height * 2)
        fillMode: Image.PreserveAspectCrop
        asynchronous: true
        smooth: true
        mipmap: true
    }
    Rectangle {
        id: mask
        anchors.fill: parent
        radius: avatar.corner
        visible: false
        layer.enabled: avatar.corner > 0
    }
    Loader {
        anchors.fill: parent
        active: avatar.corner > 0
        visible: picture.status === Image.Ready
        sourceComponent: MultiEffect {
            source: picture
            maskEnabled: true
            maskSource: mask
        }
    }
    Rectangle {
        visible: picture.status !== Image.Ready
        anchors.fill: parent
        radius: avatar.corner
        color: "transparent"
        border.width: 1
        border.color: avatar.frame
        Label {
            anchors.centerIn: parent
            textFormat: Text.PlainText
            text: avatar.type === "group" ? "#" + avatar.initials[0] : avatar.type === "local" ? "*" : avatar.initials
            font.bold: true
            font.pixelSize: Math.max(8, Math.round(avatar.height * 0.38))
            color: avatar.ink
        }
    }
    // A ring over the picture, for the open chat or an agent that listens.
    Rectangle {
        visible: avatar.frameWidth > 1 && picture.status === Image.Ready
        anchors.fill: parent
        anchors.margins: -2
        radius: avatar.corner + 2
        color: "transparent"
        border.width: avatar.frameWidth
        border.color: avatar.frame
    }
}
