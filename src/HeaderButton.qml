import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// A small text button for the chat's header, outlined like a terminal tag.
Label {
    id: button
    property bool active: false
    property color activeColor: theme.accent
    property string hint: ""
    signal clicked()

    font.pixelSize: Math.max(9, win.font.pixelSize - 2)
    color: active ? theme.accentForeground : hover.hovered ? (theme.colors.bright_foreground || theme.foreground) : (theme.colors.dark_foreground || theme.foreground)
    leftPadding: 8
    rightPadding: 8
    topPadding: 3
    bottomPadding: 3
    background: Rectangle {
        radius: Math.min(4, theme.radius)
        color: button.active ? button.activeColor : "transparent"
        border.width: 1
        border.color: button.active ? button.activeColor : hover.hovered ? theme.accent : (theme.colors.selection || theme.foreground)
    }
    HoverHandler { id: hover; cursorShape: Qt.PointingHandCursor }
    TapHandler { onTapped: button.clicked() }
    ToolTip.visible: hover.hovered && button.hint !== ""
    ToolTip.delay: 400
    ToolTip.text: button.hint
}
