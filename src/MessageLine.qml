import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// One message. A run of lines by one author opens with "name · time" and the
// text below takes the whole width; the lines after it are text alone, their
// time shows on the right while pointed at or picked. Our own lines are grey
// and set to the right, as in any messenger; the others' stay on the left.
Item {
    id: line
    required property int index
    required property var itemId
    required property string text
    required property bool sent
    required property string sender
    required property var time
    required property string status
    required property bool edited
    required property bool forwarded
    required property bool newDay
    required property bool sameAuthor
    required property string kind
    required property string quoteText
    required property string quoteSender
    required property bool quoteSent
    required property var reactions
    required property string fileName
    required property var fileSize
    required property string fileState
    required property var fileId
    required property bool deleted
    required property string image
    required property string caption
    // The text cut at its markup by the core, as SimpleX does; empty without any.
    required property var formatted
    // Whether a click opened what was sent as a secret.
    property bool revealed: false
    // Pictures, videos, voice and files show what was written with them, if anything.
    readonly property bool media: ["image", "video", "voice", "file"].indexOf(line.kind) >= 0
    property string chatName: ""
    property bool selected: false
    property bool unreadMark: false
    signal clicked()
    // A plain click on the line asks for the reactions.
    signal reactRequested()
    // Set while a click lands on something with its own action (a file, a link,
    // a reaction), so the line does not also open the reactions.
    property bool ownTap: false
    function markOwnTap(pressed) {
        if (pressed)
            ownTap = true
        else
            Qt.callLater(() => ownTap = false)
    }
    signal menuRequested(real x, real y)

    width: ListView.view ? ListView.view.width : 0
    height: column.implicitHeight

    readonly property color dim: theme.colors.dark_foreground || theme.foreground
    readonly property string author: line.sent ? qsTr("you") : (line.sender !== "" ? line.sender : line.chatName)
    readonly property int small: Math.max(9, win.font.pixelSize - 2)
    // Ours in grey, set apart from the people we talk with.
    readonly property color mine: Qt.alpha(theme.foreground, 0.55)

    // The text as rich text, for its links and its formats: everything else is escaped.
    function escaped(text) {
        return text.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;").replace(/\x22/g, "&quot;")
    }
    readonly property string linkColor: String(theme.colors.cyan || theme.accent)
    function anchor(url, shown) {
        return '<a href="' + escaped(url) + '" style="color:' + linkColor + '">' + escaped(shown) + '</a>'
    }
    function linked(text) {
        return escaped(text).replace(/\b(https?:\/\/[^\s<]+[^\s<.,;:!?)\]\x27])/g, '<a href="$1" style="color:' + linkColor + '">$1</a>')
    }
    function part(p) {
        switch (p.type) {
        case "bold": return "<b>" + linked(p.text) + "</b>"
        case "italic": return "<i>" + linked(p.text) + "</i>"
        case "strikeThrough": return "<s>" + linked(p.text) + "</s>"
        // The font is the terminal's already: code stands out by its background.
        case "snippet": return '<span style="background-color:' + String(theme.colors.selection || theme.colors.muted || "transparent") + '">' + escaped(p.text) + "</span>"
        case "small": return '<span style="color:' + String(line.dim) + '; font-size:' + line.small + 'px">' + linked(p.text) + "</span>"
        case "colored": return theme.colors[p.color] ? '<span style="color:' + String(theme.colors[p.color]) + '">' + linked(p.text) + "</span>" : linked(p.text)
        case "command": case "mention": return '<span style="color:' + String(theme.accent) + '">' + escaped(p.text) + "</span>"
        // Hidden until clicked, and again after another click.
        case "secret": return '<a href="mxchat:secret" style="text-decoration:none; color:' + String(line.revealed ? theme.foreground : line.dim) + '">' + (line.revealed ? escaped(p.text) : "•••") + "</a>"
        case "uri": return anchor(/^[a-z][a-z0-9+.-]*:/i.test(p.text) ? p.text : "https://" + p.text, p.text)
        case "hyperLink": return /^(https?|mailto):/i.test(p.link) ? anchor(p.link, p.text) : escaped(p.text)
        case "email": return anchor("mailto:" + p.text, p.text)
        }
        return linked(p.text)
    }
    function rich(text) {
        const parts = line.deleted || !line.formatted || line.formatted.length === 0 ? linked(text) : line.formatted.map(part).join("")
        return '<span style="white-space: pre-wrap">' + parts + '</span>'
    }

    function sizeText(bytes) {
        if (!bytes)
            return ""
        const units = ["B", "KB", "MB", "GB"]
        let n = Number(bytes)
        let u = 0
        while (n >= 1024 && u < units.length - 1) { n /= 1024; ++u }
        return n.toLocaleString(Qt.locale(), 'f', u === 0 ? 0 : 1) + " " + units[u]
    }

    ColumnLayout {
        id: column
        width: parent.width
        spacing: 0

        // A day changes: a rule with the date, like a log's separator.
        RowLayout {
            visible: line.newDay
            Layout.fillWidth: true
            Layout.topMargin: line.index === 0 ? 4 : 14
            Layout.bottomMargin: 8
            spacing: 10
            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: theme.colors.selection || line.dim }
            Label {
                text: win.dayOf(line.time)
                color: line.dim
                font.pixelSize: Math.max(9, win.font.pixelSize - 1)
            }
            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: theme.colors.selection || line.dim }
        }

        // Where the unread lines start, in the accent, so the eye finds it.
        RowLayout {
            objectName: "unreadMark"
            visible: line.unreadMark
            Layout.fillWidth: true
            Layout.topMargin: 8
            Layout.bottomMargin: 4
            spacing: 10
            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: theme.accent }
            Label {
                text: qsTr("new messages")
                color: theme.accent
                font.pixelSize: line.small
            }
            Rectangle { Layout.preferredWidth: 24; Layout.preferredHeight: 1; color: theme.accent }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.topMargin: line.sameAuthor || line.newDay || line.unreadMark ? 0 : 6
            implicitHeight: body.implicitHeight + 4
            radius: Math.min(4, theme.radius)
            color: line.selected ? (theme.colors.selection || theme.foreground)
                 : hover.hovered ? (theme.colors.lighter_background || "transparent") : "transparent"

            Rectangle {
                visible: line.selected
                width: 2
                height: parent.height
                color: theme.accent
            }

            RowLayout {
                id: body
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.topMargin: 2
                anchors.leftMargin: 6
                // The time shows on hover: its room is always kept, so the text never rewraps.
                anchors.rightMargin: line.sent ? 6 : 6 + hoverTime.implicitWidth + spacing
                spacing: 10

                ColumnLayout {
                    Layout.fillWidth: true
                    // Ours leave room on the left, so the two sides read apart.
                    Layout.leftMargin: line.sent ? Math.max(Math.round(line.width * 0.15), hoverTime.implicitWidth + body.spacing) : 0
                    spacing: 3

                    // Who and when, once for a run of lines.
                    RowLayout {
                        visible: !line.sameAuthor
                        Layout.alignment: line.sent ? Qt.AlignRight : Qt.AlignLeft
                        spacing: 8
                        // Ours need no name: the right side says it.
                        Label {
                            visible: !line.sent
                            textFormat: Text.PlainText
                            text: line.author
                            color: theme.colors.magenta || theme.foreground
                            font.bold: true
                            font.pixelSize: line.small + 1
                        }
                        Label {
                            text: win.timeOf(line.time)
                            color: line.dim
                            font.pixelSize: line.small
                        }
                    }

                    // What it answers, as a dim line with a bar.
                    RowLayout {
                        objectName: "quote"
                        visible: line.quoteText !== ""
                        // It may shrink: a long quote must not push the answer off the window.
                        Layout.fillWidth: true
                        Layout.maximumWidth: line.sent ? Math.ceil(implicitWidth) : Number.POSITIVE_INFINITY
                        Layout.alignment: line.sent ? Qt.AlignRight : Qt.AlignLeft
                        spacing: 6
                        Rectangle { Layout.preferredWidth: 2; Layout.preferredHeight: quoteLabel.implicitHeight; color: theme.colors.muted || line.dim }
                        Label {
                            id: quoteLabel
                            Layout.fillWidth: true
                            textFormat: Text.PlainText
                            text: (line.quoteSent ? qsTr("you") : (line.quoteSender !== "" ? line.quoteSender : line.chatName)) + " : " + line.quoteText
                            elide: Text.ElideRight
                            maximumLineCount: 2
                            wrapMode: Text.Wrap
                            color: line.dim
                            font.pixelSize: line.small
                        }
                    }

                    Image {
                        visible: !!line.image
                        Layout.alignment: line.sent ? Qt.AlignRight : Qt.AlignLeft
                        Layout.preferredWidth: Math.min(implicitWidth, 260)
                        Layout.preferredHeight: visible && implicitWidth > 0 ? Math.min(implicitWidth, 260) * implicitHeight / implicitWidth : 0
                        source: line.image || ""
                        fillMode: Image.PreserveAspectFit
                        asynchronous: true
                        TapHandler { onPressedChanged: line.markOwnTap(pressed); onTapped: backend.openFile(line.itemId) }
                    }

                    // The text can be selected with the mouse and copied.
                    TextEdit {
                        objectName: "messageText"
                        Layout.fillWidth: true
                        visible: line.deleted || (line.media ? line.caption !== "" : line.text !== "")
                        text: line.rich(line.deleted ? qsTr("deleted") : line.media ? line.caption : line.text)
                        readOnly: true
                        selectByMouse: true
                        wrapMode: TextEdit.Wrap
                        horizontalAlignment: line.sent ? TextEdit.AlignRight : TextEdit.AlignLeft
                        textFormat: TextEdit.RichText
                        onLinkActivated: (link) => {
                            if (link === "mxchat:secret")
                                line.revealed = !line.revealed
                            else
                                Qt.openUrlExternally(link)
                        }
                        HoverHandler { cursorShape: parent.hoveredLink !== "" ? Qt.PointingHandCursor : Qt.IBeamCursor }
                        // A click that selects nothing and follows no link asks for the reactions.
                        TapHandler {
                            onPressedChanged: line.markOwnTap(pressed)
                            onTapped: if (parent.hoveredLink === "" && parent.selectedText === "") { line.clicked(); line.reactRequested() }
                        }
                        font.family: win.font.family
                        font.pixelSize: win.font.pixelSize
                        font.italic: line.deleted || line.kind === "event"
                        color: line.deleted || line.kind === "event" ? line.dim
                             : line.sent ? line.mine : theme.foreground
                        selectionColor: theme.accent
                        selectedTextColor: theme.accentForeground
                        // Selecting text with the mouse picks the message too.
                        onActiveFocusChanged: if (activeFocus) line.clicked()
                    }

                    // A file: its name, size and where it stands; a click opens it.
                    RowLayout {
                        visible: line.fileName !== ""
                        Layout.fillWidth: true
                        Layout.maximumWidth: Math.ceil(implicitWidth)
                        Layout.alignment: line.sent ? Qt.AlignRight : Qt.AlignLeft
                        spacing: 8
                        Label {
                            Layout.fillWidth: true
                            textFormat: Text.PlainText
                            text: "▤ " + line.fileName
                            elide: Text.ElideMiddle
                            color: theme.colors.cyan || theme.accent
                            font.underline: fileHover.hovered
                            HoverHandler { id: fileHover; cursorShape: Qt.PointingHandCursor }
                            TapHandler { onPressedChanged: line.markOwnTap(pressed); onTapped: backend.openFile(line.itemId) }
                        }
                        Label {
                            text: line.sizeText(line.fileSize) + "  "
                                  + (line.fileState === "offered" ? qsTr("Ctrl+O to receive")
                                     : line.fileState === "receiving" ? qsTr("receiving…")
                                     : line.fileState === "sending" ? qsTr("sending…")
                                     : line.fileState === "error" ? qsTr("failed") : "")
                            color: line.dim
                            font.pixelSize: line.small
                        }
                    }

                    // Reactions, as small chips; ours stand out, a click toggles.
                    Flow {
                        visible: !!line.reactions && line.reactions.length > 0
                        Layout.fillWidth: true
                        layoutDirection: line.sent ? Qt.RightToLeft : Qt.LeftToRight
                        spacing: 6
                        Repeater {
                            model: line.reactions
                            delegate: Label {
                                required property var modelData
                                text: modelData.emoji + (modelData.count > 1 ? " " + modelData.count : "")
                                font.pixelSize: line.small
                                color: modelData.mine ? theme.accentForeground : theme.foreground
                                leftPadding: 6
                                rightPadding: 6
                                topPadding: 1
                                bottomPadding: 1
                                background: Rectangle {
                                    radius: Math.min(4, theme.radius)
                                    color: modelData.mine ? theme.accent : (theme.colors.selection || "transparent")
                                }
                                TapHandler { onPressedChanged: line.markOwnTap(pressed); onTapped: backend.react(line.itemId, modelData.emoji) }
                            }
                        }
                    }
                }

                Label {
                    Layout.alignment: Qt.AlignBottom
                    visible: line.sent || line.edited || line.forwarded
                    text: (line.forwarded ? qsTr("forwarded") + " " : "") + (line.edited ? qsTr("edited") + " " : "")
                          + (!line.sent ? "" : line.status === "sndError" || line.status === "sndErrorAuth" ? "!"
                             : line.status === "sndRcvd" ? "✓✓" : line.status === "sndSent" ? "✓" : "…")
                    color: line.status === "sndError" || line.status === "sndErrorAuth" ? (theme.colors.red || theme.accent) : line.dim
                    font.pixelSize: line.small
                    topPadding: 2
                }
            }

            // Outside the layout, in the room kept above: right of theirs, left of ours.
            Label {
                id: hoverTime
                objectName: "hoverTime"
                visible: line.sameAuthor && (hover.hovered || line.selected)
                x: line.sent ? 6 : parent.width - width - 6
                anchors.bottom: body.bottom
                text: win.timeOf(line.time)
                color: line.dim
                font.pixelSize: line.small
            }

            HoverHandler { id: hover }
            TapHandler {
                acceptedButtons: Qt.LeftButton
                onTapped: {
                    if (!line.ownTap) {
                        line.clicked()
                        line.reactRequested()
                    }
                }
                onPressedChanged: if (!pressed) Qt.callLater(() => line.ownTap = false)
            }
            TapHandler {
                acceptedButtons: Qt.RightButton
                onTapped: (point) => { line.clicked(); line.menuRequested(point.position.x, point.position.y) }
            }
        }
    }
}
