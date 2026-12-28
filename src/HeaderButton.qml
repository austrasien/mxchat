import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// A small text button for the chat's header, outlined like a terminal tag. Under
// the mouse it fills with the color of what it does.
Label {
    id: button
    property bool active: false
    property color activeColor: theme.accent
    property color hoverColor: active ? activeColor : theme.accent
    property string hint: ""
    signal clicked()

    font.pixelSize: Math.max(9, win.font.pixelSize - 2)
    color: hover.hovered && !Qt.colorEqual(hoverColor, theme.accent) ? theme.background
         : active || hover.hovered ? theme.accentForeground : (theme.colors.dark_foreground || theme.foreground)
    leftPadding: 8
    rightPadding: 8
    topPadding: 3
    bottomPadding: 3
    background: Rectangle {
        radius: Math.min(4, theme.radius)
        color: hover.hovered ? button.hoverColor : button.active ? button.activeColor : "transparent"
        border.width: 1
        border.color: hover.hovered ? button.hoverColor : button.active ? button.activeColor : (theme.colors.selection || theme.foreground)
    }
    HoverHandler { id: hover; cursorShape: Qt.PointingHandCursor }
    TapHandler { onTapped: button.clicked() }
    ToolTip.visible: hover.hovered && button.hint !== ""
    ToolTip.delay: 400
    ToolTip.text: button.hint
}
