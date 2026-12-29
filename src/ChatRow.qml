import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// One chat in the left pane: its picture and a two-line entry, the open one
// marked by an accent bar and the theme's selection color. Folded, only the
// picture shows, as narrow as the MessagesX folded list. A favourite can be
// dragged up or down among the favourites.
Item {
    id: row
    required property int index
    required property string ref
    required property string type
    required property string name
    required property string preview
    required property bool previewSent
    required property var time
    required property int unread
    required property bool favorite
    required property bool muted
    required property string image
    property bool current: false
    property bool folded: false
    // In the row above the chat of a narrow window: sorted by time, so not dragged.
    property bool strip: false
    signal picked()
    // Middle click or Ctrl+click: in a window of its own.
    signal pickedApart()

    readonly property int number: backend.numbered.indexOf(row.ref) + 1
    readonly property string roman: ["", "I", "II", "III", "IV", "V", "VI", "VII", "VIII", "IX", "X"][row.number] || ""
    readonly property bool agent: backend.agents.indexOf(row.ref) >= 0
    readonly property bool busy: backend.busyAgents.indexOf(row.ref) >= 0
    readonly property bool following: backend.followingAgents.indexOf(row.ref) >= 0
    readonly property color dim: theme.colors.dark_foreground || theme.foreground

    height: row.folded ? 52 : lines.implicitHeight + 14
    z: drag.active ? 2 : 0
    // While dragged, it follows the pointer; let go, it takes the place it is over.
    transform: Translate { y: drag.active ? drag.moved : 0 }
    DragHandler {
        id: drag
        target: null
        enabled: row.favorite && !row.strip
        xAxis.enabled: false
        grabPermissions: PointerHandler.TakeOverForbidden
        // The translation is back to zero once let go: keep the last one.
        property real moved: 0
        onTranslationChanged: if (active) moved = translation.y
        onActiveChanged: {
            if (active)
                moved = 0
            else
                backend.moveFavorite(row.ref, Math.round(moved / row.height))
        }
    }

    Rectangle {
        anchors.fill: parent
        color: row.current ? theme.colors.selection || theme.foreground
                           : hover.hovered ? (theme.colors.lighter_background || theme.background) : "transparent"
        radius: Math.min(4, theme.radius)
    }
    Rectangle {
        visible: row.current
        anchors.bottom: parent.bottom
        width: row.strip ? parent.width : 3
        height: row.strip ? 3 : parent.height
        color: theme.accent
    }

    // ── Folded: initials, the number, the markers ──────────────────────────
    Item {
        visible: row.folded
        anchors.fill: parent

        Avatar {
            id: square
            anchors.centerIn: parent
            width: 38
            height: 38
            source: row.image
            name: row.name
            type: row.type
            frameWidth: row.following || row.current ? 2 : 1
            frame: row.following ? (theme.colors.red || theme.accent) : row.current ? theme.accent : (theme.colors.muted || row.dim)
            ink: row.current || row.unread > 0 ? (theme.colors.bright_foreground || theme.foreground) : theme.foreground
        }
        Rectangle {
            visible: row.unread > 0
            anchors.right: square.right
            anchors.top: square.top
            anchors.margins: -3
            width: 10; height: 10; radius: 5
            color: theme.accent
        }
        Rectangle {
            visible: row.busy
            opacity: win.blink ? 1 : 0.15
            anchors.right: square.right
            anchors.bottom: square.bottom
            anchors.margins: -3
            width: 10; height: 10; radius: 5
            color: theme.colors.orange || theme.colors.yellow || theme.accent
        }
        // The number sits on the square's corner, like a badge.
        Label {
            visible: row.roman !== ""
            // The wider ones stop at the list's edge, which would cut them.
            x: Math.max(0, square.x - width / 2)
            anchors.verticalCenter: square.bottom
            text: row.roman
            color: theme.colors.bright_foreground || theme.foreground
            font.pixelSize: Math.max(8, win.font.pixelSize - 5)
            leftPadding: 2
            rightPadding: 2
            background: Rectangle { color: win.panel; radius: 2 }
        }
        ToolTip.visible: row.folded && hover.hovered
        ToolTip.delay: 300
        // A tooltip would read a name with tags as HTML.
        ToolTip.text: row.name.replace(/</g, "‹") + (row.number > 0 ? " · Ctrl+" + (row.number % 10) : "")
    }

    // ── Unfolded: the number, the picture, two lines ─────────────────────────
    RowLayout {
        id: lines
        visible: !row.folded
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.leftMargin: 10
        anchors.rightMargin: 10
        spacing: 8

        Label {
            Layout.preferredWidth: romanMetrics.advanceWidth
            horizontalAlignment: Text.AlignRight
            text: row.roman
            color: row.dim
            font.pixelSize: Math.max(8, win.font.pixelSize - 3)
            TextMetrics { id: romanMetrics; font.family: win.font.family; font.pixelSize: Math.max(8, win.font.pixelSize - 3); text: "VIII" }
        }
        Avatar {
            Layout.preferredWidth: 32
            Layout.preferredHeight: 32
            source: row.image
            name: row.name
            type: row.type
            frame: row.current ? theme.accent : (theme.colors.muted || row.dim)
            ink: row.current || row.unread > 0 ? theme.accent : row.dim
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2

            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Label {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignLeft  // the window's direction, not the name's
                    textFormat: Text.PlainText
                    text: (row.favorite ? "★ " : "") + row.name + (row.muted ? " ⊘" : "")
                    elide: Text.ElideRight
                    font.bold: row.unread > 0 || row.current
                    color: row.current || row.unread > 0 ? (theme.colors.bright_foreground || theme.foreground) : theme.foreground
                }
                Label {
                    visible: row.busy || row.following
                    text: row.following ? "◉" : "●"
                    opacity: row.busy && !win.blink ? 0.15 : 1
                    color: row.following ? (theme.colors.red || theme.accent) : (theme.colors.orange || theme.colors.yellow || theme.accent)
                    font.pixelSize: Math.max(9, win.font.pixelSize - 3)
                }
                Label {
                    visible: row.unread > 0
                    text: row.unread > 99 ? "99+" : row.unread.toLocaleString(Qt.locale(), 'f', 0)
                    color: theme.accentForeground
                    font.bold: true
                    font.pixelSize: Math.max(9, win.font.pixelSize - 2)
                    leftPadding: 6
                    rightPadding: 6
                    topPadding: 1
                    bottomPadding: 1
                    background: Rectangle { color: theme.accent; radius: Math.min(4, theme.radius) }
                }
                Label {
                    text: win.shortWhen(row.time)
                    color: row.dim
                    font.pixelSize: Math.max(9, win.font.pixelSize - 2)
                }
            }
            Label {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignLeft
                textFormat: Text.PlainText
                text: (row.previewSent ? "› " : "") + row.preview
                elide: Text.ElideRight
                maximumLineCount: 1
                color: row.dim
                font.pixelSize: Math.max(9, win.font.pixelSize - 1)
            }
        }
    }

    HoverHandler { id: hover }
    TapHandler { acceptedModifiers: Qt.NoModifier; onTapped: row.picked() }
    TapHandler { acceptedModifiers: Qt.ControlModifier; onTapped: row.pickedApart() }
    TapHandler { acceptedButtons: Qt.MiddleButton; onTapped: row.pickedApart() }
}
