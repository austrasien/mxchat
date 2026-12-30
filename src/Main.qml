import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtQml
import QtCore

ApplicationWindow {
    id: win
    width: 1100
    height: 720
    // Narrow enough for a column at the edge of the screen, as a Quake console.
    minimumWidth: 320
    minimumHeight: 460
    visible: true
    // The unread count leads, so the bar and the window switcher show it.
    title: (backend.chats.unreadTotal > 0 ? "(" + backend.chats.unreadTotal + ") " : "")
           + (backend.currentName !== "" ? backend.currentName + " — Messages X" : "Messages X")
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    // The whole window speaks the terminal's font, at the shell's size.
    font.family: fonts.family
    font.pixelSize: Math.round(fonts.size * 1.17)

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property color dim: theme.colors.dark_foreground || theme.foreground
    readonly property color rule: theme.colors.selection || theme.colors.muted || theme.foreground
    readonly property color panel: theme.colors.dark_background || theme.background
    readonly property bool connected: backend.state === "connected"
    readonly property int timeWidth: timeMetrics.advanceWidth + 4
    readonly property bool currentIsAgent: backend.agents.indexOf(backend.currentRef) >= 0
    // An agent answers: its sign blinks, two frames a second at most and only
    // while one shows, so it costs next to nothing.
    readonly property bool currentAnswers: win.connected && backend.busyAgents.indexOf(backend.currentRef) >= 0
    property bool blink: true
    Timer {
        interval: 600
        repeat: true
        running: win.visible && backend.busyAgents.length > 0
        onTriggered: win.blink = !win.blink
        onRunningChanged: win.blink = true
    }
    readonly property bool currentFollows: backend.followingAgents.indexOf(backend.currentRef) >= 0
    // The message picked with the keyboard or the mouse, or -1.
    // What was typed in each chat, kept while the app runs.
    property var drafts: ({})
    property string draftRef: ""
    Component.onCompleted: draftRef = backend.currentRef
    property bool draftIsEdit: false
    Connections {
        target: backend
        function onReplyChanged() { if (backend.editId !== 0) win.draftIsEdit = true }
    }
    Connections {
        target: input
        // Sent or emptied: what comes next is a draft again.
        function onTextChanged() { if (input.text === "" && backend.editId === 0) win.draftIsEdit = false }
    }
    readonly property int selectedRow: messages.activeFocus ? messages.currentIndex : -1
    readonly property bool overlayOpen: switcher.opened || help.opened || reactionPicker.opened || messageMenu.opened || lists.opened || search.opened || members.opened

    TextMetrics { id: timeMetrics; font: win.font; text: "00:00 AM" }

    // The folded list is remembered, as in MessagesX.
    Settings {
        id: prefs
        location: backend.settingsFile
        category: "window"
        property bool folded: false
    }
    // A window opened for one chat starts with its list folded.
    property bool folded: backend.firstWindow ? prefs.folded : true
    // In a narrow window the list gives way to a row of pictures above the chat,
    // and what folds it opens the switcher; what is remembered does not change.
    readonly property bool narrow: width < 640
    function fold() {
        if (win.narrow) {
            switcher.open()
            return
        }
        win.folded = !win.folded
        if (backend.firstWindow)
            prefs.folded = win.folded
    }

    onActiveChanged: {
        backend.windowActive = active
        if (active && !overlayOpen && !messages.activeFocus)
            composer.focusInput()
    }

    function timeOf(time) {
        return time && !isNaN(time.getTime()) && translator.language !== undefined
            ? time.toLocaleTimeString(Qt.locale(), Locale.ShortFormat) : ""
    }
    function dayOf(time) {
        return time && !isNaN(time.getTime()) && translator.language !== undefined
            ? time.toLocaleDateString(Qt.locale(), Locale.LongFormat) : ""
    }
    // Today shows the time, this week the day, older chats the date.
    function shortWhen(time) {
        // Reading the language makes the binding re-run when it changes.
        if (!time || isNaN(time.getTime()) || translator.language === undefined)
            return ""
        const now = new Date()
        const days = (new Date(now.getFullYear(), now.getMonth(), now.getDate()) - new Date(time.getFullYear(), time.getMonth(), time.getDate())) / 86400000
        if (days < 1)
            return time.toLocaleTimeString(Qt.locale(), Locale.ShortFormat)
        if (days < 7)
            return Qt.locale().dayName(time.getDay(), Locale.ShortFormat)
        return time.toLocaleDateString(Qt.locale(), Locale.ShortFormat)
    }

    // The selected message's id, or 0.
    function selectedId() {
        const m = selectedItem()
        return m ? m.itemId : 0
    }
    function selectedItem() {
        if (messages.currentIndex < 0 || messages.currentIndex >= messages.count)
            return null
        const m = backend.messageAt(messages.currentIndex)
        return m.itemId ? m : null
    }
    // From the field to the messages: the newest one is picked.
    function enterMessages() {
        if (messages.count === 0)
            return
        messages.currentIndex = messages.count - 1
        messages.positionViewAtIndex(messages.currentIndex, ListView.Contain)
        messages.forceActiveFocus()
    }
    function reply() {
        const id = selectedId()
        if (!id)
            return
        const editing = backend.editId !== 0
        backend.replyTo(id)
        if (editing && backend.editId === 0)
            endEdit()
        composer.focusInput()
    }
    function edit() {
        const id = selectedId()
        const item = selectedItem()
        if (!id || !item || !item.sent || item.kind !== "text")
            return
        // What was being typed waits for the edit to end.
        const typed = input.text
        const editing = backend.editId !== 0
        backend.startEdit(id)
        if (backend.editId !== id)
            return
        if (!editing)
            win.drafts[backend.currentRef] = typed
        input.text = backend.messageText(id)
        composer.focusInput()
        input.cursorPosition = input.length
    }
    // The field goes back to what was typed before the edit.
    function endEdit() {
        win.draftIsEdit = false
        input.text = win.drafts[backend.currentRef] || ""
        input.cursorPosition = input.length
    }
    function copySelected() {
        const id = selectedId()
        if (id) {
            backend.copyText(backend.messageText(id))
            notice.show(qsTr("Copied"))
        }
    }
    function react() {
        const id = selectedId()
        if (id)
            reactionPicker.openFor(id)
    }
    // Deleting asks for the same key twice, within three seconds.
    property var armedDelete: 0
    Timer { id: disarm; interval: 3000; onTriggered: win.armedDelete = 0 }
    // Unlinking the phone takes a second press too.
    property bool armedForget: false
    Timer { id: disarmForget; interval: 4000; onTriggered: win.armedForget = false }
    Shortcut {
        sequence: "Ctrl+Shift+R"
        enabled: backend.state === "waiting"
        onActivated: {
            if (win.armedForget) {
                win.armedForget = false
                backend.forgetPhone()
            } else {
                win.armedForget = true
                disarmForget.restart()
            }
        }
    }
    function remove() {
        const id = selectedId()
        if (!id)
            return
        if (win.armedDelete !== id) {
            win.armedDelete = id
            disarm.restart()
            notice.show(qsTr("Press Del again to delete this message"))
            return
        }
        win.armedDelete = 0
        disarm.stop()
        notice.close()
        const row = messages.currentIndex
        backend.deleteMessage(id)
        messages.currentIndex = Math.min(row, messages.count - 1)
    }
    function openFile() {
        const id = selectedId()
        if (id)
            backend.openFile(id)
    }

    // An app you type into: no bare-key shortcuts while the field has the
    // keyboard; actions sit on Ctrl or Alt.
    Shortcut { sequences: ["Ctrl+K", "Ctrl+P"]; onActivated: switcher.opened ? switcher.close() : switcher.open() }
    Shortcut { sequences: ["Alt+Down", "Ctrl+Tab", "Alt+J"]; onActivated: backend.nextChat(1) }
    Shortcut { sequences: ["Alt+Up", "Ctrl+Shift+Tab", "Ctrl+Backtab", "Alt+K"]; onActivated: backend.nextChat(-1) }
    Shortcut { sequence: "Ctrl+U"; onActivated: backend.nextUnread() }
    // The open favourite moves up or down among the favourites, and its number with it.
    Shortcut { sequence: "Alt+Shift+Up"; enabled: backend.currentFavorite; onActivated: backend.moveFavorite(backend.currentRef, -1) }
    Shortcut { sequence: "Alt+Shift+Down"; enabled: backend.currentFavorite; onActivated: backend.moveFavorite(backend.currentRef, 1) }
    Shortcut { sequence: "Ctrl+B"; onActivated: win.fold() }
    Shortcut { sequence: "Ctrl+G"; onActivated: backend.cycleFilter() }
    // Calls, to contacts only: Ctrl+T calls (or answers), Ctrl+D hangs up (or declines).
    readonly property var call: backend.call
    readonly property bool canCall: win.connected && backend.currentType === "direct"
    Shortcut { sequence: "Ctrl+T"; onActivated: win.call.state === "incoming" ? win.call.accept() : (win.call.state === "" && win.canCall ? backend.startCall("audio") : undefined) }
    Shortcut { sequence: "Ctrl+Shift+T"; enabled: win.canCall && win.call.state === ""; onActivated: backend.startCall("video") }
    Shortcut { sequence: "Ctrl+D"; enabled: win.call.state !== ""; onActivated: win.call.end() }
    Shortcut { sequence: "Ctrl+Shift+M"; enabled: win.call.state !== "" && win.call.state !== "incoming"; onActivated: win.call.toggleMic() }
    Shortcut { sequence: "Ctrl+Shift+C"; enabled: win.call.state !== "" && win.call.state !== "incoming"; onActivated: win.call.toggleCamera() }
    Shortcut { sequence: "Ctrl+L"; enabled: win.connected && backend.currentType !== "local"; onActivated: lists.opened ? lists.close() : lists.open() }
    Shortcut { sequence: "Ctrl+F"; enabled: win.connected && backend.currentRef !== ""; onActivated: search.opened ? search.close() : search.open() }
    Shortcut { sequence: "Ctrl+I"; enabled: win.connected && backend.currentType === "group"; onActivated: members.opened ? members.close() : members.open() }
    Shortcut { sequence: "Ctrl+Shift+F"; enabled: win.connected && backend.currentType !== "local"; onActivated: backend.toggleFavorite() }
    Shortcut { sequence: "Ctrl+Shift+U"; enabled: win.connected && backend.currentType !== "local"; onActivated: backend.markUnread() }
    Shortcut { sequence: "Ctrl+Shift+N"; enabled: win.connected && backend.currentType !== "local"; onActivated: backend.toggleMute() }
    Shortcut { sequence: "Ctrl+J"; enabled: win.currentIsAgent; onActivated: backend.toggleAgentCall() }
    Shortcut { sequence: "Ctrl+O"; enabled: win.connected; onActivated: win.selectedRow >= 0 && win.selectedItem() && win.selectedItem().fileName !== "" ? win.openFile() : backend.chooseFiles() }
    Shortcut { sequence: "Ctrl+End"; enabled: !win.overlayOpen; onActivated: messages.toEnd() }
    Shortcut { sequence: "Ctrl+R"; enabled: !win.connected || !backend.answering; onActivated: backend.reconnect() }
    Shortcut { sequences: ["F1", "Ctrl+?", "Ctrl+/"]; onActivated: help.opened ? help.close() : help.open() }
    // The open chat in a window of its own; closing the last window quits.
    Shortcut { sequence: "Ctrl+N"; enabled: win.connected; onActivated: backend.openWindow() }
    Shortcut { sequence: "Ctrl+W"; onActivated: win.close() }
    Shortcut { sequence: "Ctrl+Q"; onActivated: Qt.quit() }
    // Ctrl+1 … Ctrl+0 open chats I … X, as in MessagesX.
    Instantiator {
        model: 10
        delegate: Shortcut {
            required property int index
            sequence: "Ctrl+" + ((index + 1) % 10)
            onActivated: backend.openNumbered(index + 1)
        }
    }

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        // Files dropped anywhere go to the open chat.
        DropArea {
            anchors.fill: parent
            enabled: win.connected
            onDropped: (drop) => {
                if (!drop.hasUrls)
                    return
                backend.sendFiles(drop.urls.map(u => u.toString()))
                drop.accept()
            }
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            CallBar {
                objectName: "callBar"
                Layout.fillWidth: true
                visible: win.call.state !== ""
            }

            // ── Narrow: the latest chats, as many as fill the width ──────
            Rectangle {
                objectName: "recentBar"
                visible: win.narrow && recentList.count > 0
                Layout.fillWidth: true
                Layout.preferredHeight: 60
                color: win.panel
                ListView {
                    id: recentList
                    objectName: "recentList"
                    readonly property int shown: Math.max(1, Math.floor(width / 48))
                    anchors.fill: parent
                    anchors.margins: 4
                    orientation: ListView.Horizontal
                    interactive: false
                    clip: true
                    model: backend.recentChats
                    delegate: ChatRow {
                        width: recentList.width / recentList.shown
                        // Past the edge there is only a sliver, or nothing.
                        visible: index < recentList.shown
                        folded: true
                        strip: true
                        current: ref === backend.currentRef
                        onPicked: { backend.selectRef(ref); composer.focusInput() }
                        onPickedApart: backend.openWindow(ref)
                    }
                }
            }
            Rectangle { visible: win.narrow && recentList.count > 0; Layout.fillWidth: true; Layout.preferredHeight: 1; color: win.rule }

            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

                // ── The chats ────────────────────────────────────────────
                Rectangle {
                    id: sidebar
                    objectName: "sidebar"
                    visible: !win.narrow
                    Layout.preferredWidth: win.folded ? 64 : Math.max(260, Math.min(360, win.width * 0.28))
                    Layout.fillHeight: true
                    color: win.panel

                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 0

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.margins: 14
                            Layout.bottomMargin: 8
                            spacing: 8
                            Label {
                                text: win.folded ? "»" : "«"
                                color: theme.accent
                                font.bold: true
                                HoverHandler { cursorShape: Qt.PointingHandCursor }
                                TapHandler { onTapped: win.fold() }
                                ToolTip.visible: foldHover.hovered
                                ToolTip.text: qsTr("Fold or unfold the list (Ctrl+B)")
                                HoverHandler { id: foldHover }
                            }
                            Label {
                                visible: !win.folded
                                Layout.fillWidth: true
                                text: "Messages X"
                                font.bold: true
                                color: theme.colors.bright_foreground || theme.foreground
                            }
                            Label {
                                visible: !win.folded && backend.chats.unreadTotal > 0
                                text: qsTr("%Ln unread", "", backend.chats.unreadTotal)
                                color: theme.accent
                                font.pixelSize: Math.max(9, win.font.pixelSize - 2)
                            }
                        }

                        // The filters: all, contacts, groups, unread, then the lists (Ctrl+G).
                        Flow {
                            visible: !win.folded
                            Layout.fillWidth: true
                            Layout.leftMargin: 12
                            Layout.rightMargin: 12
                            Layout.bottomMargin: 8
                            spacing: 4
                            Repeater {
                                model: [
                                    { key: "all", label: qsTr("All") },
                                    { key: "direct", label: qsTr("Contacts") },
                                    { key: "group", label: qsTr("Groups") },
                                    { key: "unread", label: qsTr("Unread") }
                                ].concat(backend.tags.map(t => ({ key: "tag:" + t.id, label: (t.emoji ? t.emoji + " " : "") + t.text })))
                                delegate: Label {
                                    required property var modelData
                                    objectName: "filter-" + modelData.key
                                    textFormat: Text.PlainText
                                    text: modelData.label
                                    font.pixelSize: Math.max(9, win.font.pixelSize - 2)
                                    font.bold: backend.filter === modelData.key
                                    color: backend.filter === modelData.key ? theme.accentForeground : win.dim
                                    leftPadding: 7
                                    rightPadding: 7
                                    topPadding: 2
                                    bottomPadding: 2
                                    background: Rectangle {
                                        radius: Math.min(4, theme.radius)
                                        color: backend.filter === modelData.key ? theme.accent : "transparent"
                                        border.width: 1
                                        border.color: backend.filter === modelData.key ? theme.accent : win.rule
                                    }
                                    TapHandler { onTapped: backend.filter = modelData.key }
                                }
                            }
                        }
                        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: win.rule }

                        ListView {
                            id: chatList
                            objectName: "chatList"
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            Layout.margins: 6
                            clip: true
                            spacing: 2
                            model: backend.visibleChats
                            currentIndex: backend.currentIndex
                            highlightFollowsCurrentItem: false
                            boundsBehavior: Flickable.StopAtBounds
                            reuseItems: true
                            onCurrentIndexChanged: if (currentIndex >= 0) positionViewAtIndex(currentIndex, ListView.Contain)
                            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                            delegate: ChatRow {
                                width: chatList.width
                                folded: win.folded
                                current: ref === backend.currentRef
                                onPicked: { backend.selectRef(ref); composer.focusInput() }
                                onPickedApart: backend.openWindow(ref)
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            Layout.margins: 16
                            visible: chatList.count === 0 && !win.folded
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                            color: win.dim
                            text: !win.connected ? qsTr("The chats appear once the phone is connected.")
                                : backend.filter !== "all" ? qsTr("No chat here. Ctrl+G changes the filter.")
                                : qsTr("No chats on the phone yet.")
                        }
                    }
                }

                Rectangle { visible: !win.narrow; Layout.fillHeight: true; Layout.preferredWidth: 1; color: win.rule }

                // ── The open chat, or the connection ─────────────────────
                StackLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    currentIndex: win.connected ? 1 : 0

                    ConnectPane { objectName: "connectPane" }

                    Item {
                        ColumnLayout {
                            anchors.fill: parent
                            spacing: 0

                            RowLayout {
                                id: header
                                // Narrow, the buttons that only have a shortcut's worth of use step aside.
                                readonly property bool roomy: width > 560 + (win.currentIsAgent ? 190 : 0)
                                Layout.fillWidth: true
                                Layout.margins: 14
                                Layout.bottomMargin: 10
                                spacing: 8
                                Label {
                                    text: backend.currentType === "group" ? "#" : backend.currentType === "local" ? "*" : "@"
                                    color: theme.accent
                                    font.bold: true
                                }
                                Label {
                                    objectName: "chatTitle"
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 60
                                    horizontalAlignment: Text.AlignLeft
                                    textFormat: Text.PlainText
                                    text: backend.currentName
                                    elide: Text.ElideRight
                                    font.bold: true
                                    color: theme.colors.bright_foreground || theme.foreground
                                }
                                Label {
                                    visible: !win.narrow && (backend.loading || backend.loadingOlder)
                                    text: qsTr("loading…")
                                    color: win.dim
                                    font.pixelSize: Math.max(9, win.font.pixelSize - 2)
                                }
                                // MessagesX's "join my call": the agent follows
                                // the call, or the meeting in the room.
                                HeaderButton {
                                    objectName: "agentCall"
                                    visible: win.currentIsAgent
                                    text: backend.agentCallPending ? "…"
                                        : win.narrow ? (win.currentFollows ? "◉" : "◎")
                                        : win.currentFollows ? qsTr("◉ leave my call") : qsTr("◎ join my call")
                                    active: win.currentFollows
                                    activeColor: theme.colors.red || theme.accent
                                    hoverColor: win.currentFollows ? activeColor : (theme.colors.green || theme.accent)
                                    hint: !win.narrow ? "Ctrl+J" : (win.currentFollows ? qsTr("◉ leave my call") : qsTr("◎ join my call")) + " · Ctrl+J"
                                    onClicked: backend.toggleAgentCall()
                                }
                                HeaderButton {
                                    objectName: "callButton"
                                    visible: backend.currentType === "direct" && win.call.state === ""
                                    text: win.narrow ? "☏" : qsTr("☏ call")
                                    hoverColor: theme.colors.green || theme.accent
                                    hint: qsTr("Ctrl+T audio · Ctrl+Shift+T video")
                                    onClicked: backend.startCall("audio")
                                }
                                HeaderButton {
                                    visible: backend.currentType === "direct" && win.call.state === "" && header.roomy
                                    text: qsTr("▶ video")
                                    hoverColor: theme.colors.blue || theme.accent
                                    hint: "Ctrl+Shift+T"
                                    onClicked: backend.startCall("video")
                                }
                                HeaderButton {
                                    objectName: "membersButton"
                                    visible: backend.currentType === "group"
                                    text: qsTr("members")
                                    hoverColor: theme.colors.cyan || theme.accent
                                    hint: "Ctrl+I"
                                    onClicked: members.open()
                                }
                                HeaderButton {
                                    objectName: "favoriteButton"
                                    visible: backend.currentType !== "local" && header.roomy
                                    text: backend.currentFavorite ? "★" : "☆"
                                    active: backend.currentFavorite
                                    hoverColor: theme.colors.yellow || theme.accent
                                    hint: qsTr("First in the list (Ctrl+Shift+F)")
                                    onClicked: backend.toggleFavorite()
                                }
                                HeaderButton {
                                    objectName: "muteButton"
                                    visible: backend.currentType !== "local" && (header.roomy || backend.currentMuted)
                                    text: !backend.currentMuted ? "♪" : win.narrow ? "⊘" : qsTr("⊘ muted")
                                    active: backend.currentMuted
                                    hoverColor: theme.colors.orange || theme.colors.red || theme.accent
                                    hint: qsTr("Notifications on or off (Ctrl+Shift+N)")
                                    onClicked: backend.toggleMute()
                                }
                                HeaderButton {
                                    objectName: "listsButton"
                                    visible: !win.narrow && backend.currentType !== "local"
                                    text: qsTr("lists")
                                    hoverColor: theme.colors.magenta || theme.accent
                                    hint: "Ctrl+L"
                                    onClicked: lists.open()
                                }
                                HeaderButton {
                                    objectName: "attach"
                                    text: win.narrow ? "+" : qsTr("+ file")
                                    hint: win.narrow ? qsTr("+ file") + " · Ctrl+O" : "Ctrl+O"
                                    onClicked: backend.chooseFiles()
                                }
                            }
                            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: win.rule }

                            ListView {
                                id: messages
                                objectName: "messages"
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                Layout.leftMargin: 10
                                Layout.rightMargin: 8
                                clip: true
                                model: backend.messages
                                boundsBehavior: Flickable.StopAtBounds
                                // Wide enough that long lines, growing as they are laid out,
                                // do not push the newest one out of what is kept.
                                cacheBuffer: 12000
                                currentIndex: -1
                                highlightFollowsCurrentItem: false
                                keyNavigationEnabled: false
                                // Stays on the newest line unless the user scrolled up.
                                property bool stick: true
                                // The first line that was unread when the chat was opened, marked as such.
                                property var unreadFrom: -1
                                // Whether the user moved in the chat since it was opened.
                                property bool moved: false
                                onMovementStarted: moved = true
                                onCurrentIndexChanged: if (currentIndex >= 0) moved = true
                                ScrollBar.vertical: ScrollBar {
                                    policy: ScrollBar.AsNeeded
                                    onPressedChanged: if (pressed) messages.moved = true
                                }
                                delegate: MessageLine {
                                    chatName: backend.currentName
                                    unreadMark: itemId === messages.unreadFrom
                                    selected: messages.activeFocus && index === messages.currentIndex
                                    onClicked: { messages.currentIndex = index; if (!messages.activeFocus) messages.forceActiveFocus() }
                                    onMenuRequested: (x, y) => messageMenu.popup()
                                    onReactRequested: reactionPicker.openFor(itemId)
                                }
                                header: Item { height: 8; width: 1 }
                                footer: Item { height: 10; width: 1 }
                                onMovementEnded: stick = atYEnd
                                onCountChanged: if (stick) Qt.callLater(toEnd)
                                // Scrolling to the top brings the older messages.
                                onContentYChanged: if (count > 0 && contentY - originY < 200 && !backend.loadingOlder && !stick) backend.loadOlder()
                                Connections {
                                    target: backend.messages
                                    function onModelReset() { messages.currentIndex = -1; messages.moved = false; Qt.callLater(messages.openAtUnread) }
                                }
                                Connections {
                                    target: backend
                                    // The phone knew more than what showed first: open at the right line.
                                    function onChatRefreshed() { if (!messages.moved) Qt.callLater(messages.openAtUnread) }
                                    function onJumpReady(row) {
                                        messages.stick = false
                                        messages.currentIndex = row
                                        messages.positionViewAtIndex(row, ListView.Center)
                                        messages.forceActiveFocus()
                                    }
                                    function onOlderLoaded(count) {
                                        if (messages.currentIndex >= 0)
                                            messages.currentIndex += count
                                        messages.positionViewAtIndex(count, ListView.Beginning)
                                    }
                                }
                                function toEnd() { follows = 0; positionViewAtEnd(); stick = true }
                                // A chat opens at its first unread message, else at the newest.
                                function openAtUnread() {
                                    const row = backend.firstUnreadRow()
                                    unreadFrom = row < 0 ? -1 : backend.messageAt(row).itemId
                                    if (row < 0) {
                                        toEnd()
                                        return
                                    }
                                    // From the end, so a short chat shows whole; then up to the
                                    // first unread line if it is above the view.
                                    toEnd()
                                    Qt.callLater(() => {
                                        const top = indexAt(10, contentY + 10)
                                        if (top >= 0 && row < top) {
                                            stick = false
                                            positionViewAtIndex(row, ListView.Beginning)
                                        }
                                    })
                                }
                                // Lines are measured as they are made: the end moves while the
                                // newest ones settle, so the view follows it. Never from within
                                // the layout, nor once there: each move changes the estimated
                                // height again, and a resize could go round for ever.
                                onContentHeightChanged: if (stick) Qt.callLater(followEnd)
                                // Tries since the end was last reached: a list that will not
                                // settle is left where it is rather than chased for ever.
                                property int follows: 0
                                onWidthChanged: follows = 0
                                onHeightChanged: follows = 0
                                function followEnd() {
                                    if (!stick || atYEnd)
                                        follows = 0
                                    else if (++follows <= 20)
                                        positionViewAtEnd()
                                }
                                function page(direction) {
                                    moved = true
                                    contentY = Math.max(originY, Math.min(contentY + direction * height * 0.85, originY + contentHeight - height))
                                    stick = atYEnd
                                }
                                function moveBy(step) {
                                    currentIndex = Math.max(0, Math.min(count - 1, currentIndex + step))
                                    positionViewAtIndex(currentIndex, ListView.Contain)
                                    if (currentIndex === 0)
                                        backend.loadOlder()
                                }

                                // With a message picked, single keys act on it.
                                Keys.onPressed: (event) => {
                                    const ctrl = event.modifiers & Qt.ControlModifier
                                    if (win.handleKey(event)) { event.accepted = true; return }
                                    // Ctrl+C copies the text selected with the mouse, else the whole message.
                                    if (ctrl && event.key === Qt.Key_C) {
                                        const f = win.activeFocusItem as TextEdit
                                        if (f && f.selectedText !== "") f.copy(); else win.copySelected()
                                        event.accepted = true
                                        return
                                    }
                                    // Other keys with Ctrl or Alt go to the window's shortcuts.
                                    if (event.modifiers & (Qt.ControlModifier | Qt.AltModifier))
                                        return
                                    switch (event.key) {
                                    case Qt.Key_Up: case Qt.Key_K: moveBy(-1); break
                                    case Qt.Key_Down: case Qt.Key_J:
                                        if (currentIndex >= count - 1) composer.focusInput(); else moveBy(1)
                                        break
                                    case Qt.Key_Home: currentIndex = 0; positionViewAtBeginning(); backend.loadOlder(); break
                                    case Qt.Key_End: currentIndex = count - 1; toEnd(); break
                                    case Qt.Key_Return: case Qt.Key_Enter: case Qt.Key_R: win.reply(); break
                                    case Qt.Key_E: win.edit(); break
                                    case Qt.Key_C: case Qt.Key_Y: win.copySelected(); break
                                    case Qt.Key_Plus: case Qt.Key_Equal: case Qt.Key_Colon: win.react(); break
                                    case Qt.Key_O: win.openFile(); break
                                    case Qt.Key_F: if (win.selectedId()) switcher.forward(win.selectedId()); break
                                    case Qt.Key_Delete: win.remove(); break
                                    case Qt.Key_Menu: messageMenu.popup(); break
                                    case Qt.Key_Escape: composer.focusInput(); break
                                    default:
                                        // Any other letter goes back to typing.
                                        if (event.text !== "" && !ctrl && event.text.trim() !== "") {
                                            composer.focusInput()
                                            input.insert(input.cursorPosition, event.text)
                                            break
                                        }
                                        return
                                    }
                                    event.accepted = true
                                }
                            }

                            Label {
                                Layout.fillWidth: true
                                Layout.margins: 16
                                visible: messages.count === 0 && !backend.loading
                                horizontalAlignment: Text.AlignHCenter
                                color: win.dim
                                text: qsTr("No messages yet. Say hello.")
                            }

                            RowLayout {
                                objectName: "answering"
                                visible: win.currentAnswers
                                Layout.fillWidth: true
                                Layout.leftMargin: 14
                                Layout.rightMargin: 14
                                Layout.topMargin: 6
                                spacing: 8
                                Label {
                                    text: "●"
                                    color: theme.colors.orange || theme.colors.yellow || theme.accent
                                    opacity: win.blink ? 1 : 0.15
                                }
                                Label {
                                    Layout.fillWidth: true
                                    elide: Text.ElideRight
                                    color: theme.colors.orange || theme.colors.yellow || theme.accent
                                    font.pixelSize: Math.max(9, win.font.pixelSize - 1)
                                    textFormat: Text.PlainText
                                    text: qsTr("%1 is answering…").arg(backend.currentName)
                                }
                            }

                            // What the next message answers, or edits.
                            RowLayout {
                                objectName: "replyBar"
                                visible: backend.replyId !== 0 || backend.editId !== 0
                                Layout.fillWidth: true
                                Layout.leftMargin: 14
                                Layout.rightMargin: 14
                                Layout.topMargin: 6
                                spacing: 8
                                Rectangle { Layout.preferredWidth: 2; Layout.preferredHeight: replyLabel.implicitHeight; color: theme.accent }
                                Label {
                                    id: replyLabel
                                    Layout.fillWidth: true
                                    elide: Text.ElideRight
                                    color: win.dim
                                    font.pixelSize: Math.max(9, win.font.pixelSize - 1)
                                    textFormat: Text.PlainText
                                    text: backend.editId !== 0 ? qsTr("Editing: %1").arg(backend.replyText)
                                        : qsTr("Answering %1: %2").arg(backend.replyAuthor !== "" ? backend.replyAuthor : qsTr("you")).arg(backend.replyText)
                                }
                                Label {
                                    text: qsTr("Esc cancels")
                                    color: win.dim
                                    font.pixelSize: Math.max(9, win.font.pixelSize - 2)
                                    TapHandler { onTapped: win.cancelCompose() }
                                }
                            }

                            // ── The prompt ───────────────────────────────
                            Rectangle {
                                id: composer
                                objectName: "composer"
                                Layout.fillWidth: true
                                Layout.margins: 12
                                Layout.topMargin: 6
                                implicitHeight: Math.min(input.implicitHeight, win.font.pixelSize * 9) + 18
                                radius: theme.radius
                                color: "transparent"
                                border.width: 1
                                border.color: input.activeFocus ? theme.accent : win.rule

                                function focusInput() { input.forceActiveFocus() }

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 12
                                    anchors.rightMargin: 12
                                    spacing: 8
                                    Label {
                                        Layout.alignment: Qt.AlignTop
                                        Layout.topMargin: 9
                                        text: backend.editId !== 0 ? "✎" : "›"
                                        color: theme.accent
                                        font.bold: true
                                    }
                                    ScrollView {
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        TextArea {
                                            id: input
                                            objectName: "input"
                                            wrapMode: TextEdit.Wrap
                                            background: null
                                            topPadding: 9
                                            bottomPadding: 9
                                            leftPadding: 0
                                            rightPadding: 0
                                            font: win.font
                                            color: theme.colors.bright_foreground || theme.foreground
                                            selectionColor: theme.accent
                                            selectedTextColor: theme.accentForeground
                                            placeholderText: backend.currentName !== "" ? qsTr("Message %1").arg(backend.currentName) : ""
                                            placeholderTextColor: win.dim
                                            // The field claims Ctrl+K, Ctrl+U, PgUp and Ctrl+End
                                            // for itself before any Shortcut sees them.
                                            Keys.onPressed: (event) => {
                                                if (win.handleKey(event)) { event.accepted = true; return }
                                                // Up in an empty field (or Ctrl+Up) picks the newest message.
                                                if ((event.key === Qt.Key_Up && (input.text === "" || (event.modifiers & Qt.ControlModifier)))) {
                                                    win.enterMessages(); event.accepted = true; return
                                                }
                                                if (event.key === Qt.Key_Escape && (backend.replyId !== 0 || backend.editId !== 0)) {
                                                    win.cancelCompose(); event.accepted = true; return
                                                }
                                                // An image or files in the clipboard are sent; text pastes as usual.
                                                if ((event.modifiers & Qt.ControlModifier) && event.key === Qt.Key_V && backend.pasteSpecial()) {
                                                    event.accepted = true; return
                                                }
                                            }
                                            // Enter sends; Shift+Enter starts a new line.
                                            Keys.onReturnPressed: (event) => win.submit(event)
                                            Keys.onEnterPressed: (event) => win.submit(event)
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // ── The status line ──────────────────────────────────────────
            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: win.rule }
            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 14
                Layout.rightMargin: 14
                Layout.topMargin: 5
                Layout.bottomMargin: 6
                spacing: 10
                Label {
                    objectName: "status"
                    text: "●"
                    color: win.connected && backend.answering ? (theme.colors.green || theme.accent)
                         : backend.state === "error" ? (theme.colors.red || theme.accent)
                         : (theme.colors.yellow || theme.accent)
                    font.pixelSize: Math.max(9, win.font.pixelSize - 2)
                }
                Label {
                    Layout.fillWidth: true
                    // Set, so it follows the window's direction and not its own text's.
                    horizontalAlignment: Text.AlignLeft
                    elide: Text.ElideRight
                    color: win.dim
                    font.pixelSize: Math.max(9, win.font.pixelSize - 2)
                    textFormat: Text.PlainText
                    text: win.connected && !backend.answering ? qsTr("%1 does not answer · Ctrl+R for a new code").arg(backend.hostName)
                        : win.connected ? qsTr("connected to %1").arg(backend.hostName)
                        : backend.state === "error" ? qsTr("error")
                        : backend.state === "disconnected" ? qsTr("disconnected")
                        : backend.state === "starting" ? qsTr("starting")
                        : qsTr("waiting for the phone")
                }
                Label {
                    objectName: "keyHints"
                    visible: !win.narrow
                    color: win.dim
                    font.pixelSize: Math.max(9, win.font.pixelSize - 2)
                    elide: Text.ElideRight
                    text: messages.activeFocus
                        ? qsTr("↑↓ pick · Enter answer · + react · C copy · E edit · Del delete · Esc type")
                        : qsTr("Ctrl+K go to · Alt+↑↓ chats · ↑ messages · Ctrl+B list · F1 help")
                }
            }
        }
    }

    // Keys that work from the field and from the messages alike.
    function handleKey(event) {
        const ctrl = event.modifiers & Qt.ControlModifier
        if (ctrl && (event.key === Qt.Key_K || event.key === Qt.Key_P)) { switcher.open(); return true }
        if (ctrl && event.key === Qt.Key_U) { backend.nextUnread(); return true }
        if (ctrl && event.key === Qt.Key_B) { win.fold(); return true }
        // The field would read Ctrl+D as "delete": in a call it hangs up.
        if (ctrl && !(event.modifiers & Qt.ShiftModifier) && event.key === Qt.Key_D && win.call.state !== "") { win.call.end(); return true }
        if (ctrl && event.key === Qt.Key_End) { messages.toEnd(); return true }
        if (event.key === Qt.Key_PageUp) { messages.page(-1); return true }
        if (event.key === Qt.Key_PageDown) { messages.page(1); return true }
        return false
    }

    function submit(event) {
        if (event.modifiers & Qt.ShiftModifier) {
            event.accepted = false
            return
        }
        event.accepted = true
        const editing = backend.editId !== 0
        if (!backend.send(input.text))
            return
        if (editing) {
            endEdit()
        } else {
            input.clear()
            messages.toEnd()
        }
    }

    function cancelCompose() {
        const editing = backend.editId !== 0
        backend.cancelCompose()
        if (editing)
            endEdit()
    }

    Connections {
        target: backend
        // The text goes back to the chat it was for, before what was typed since.
        function onSendFailed(ref, editId, text, error) {
            notice.show(qsTr("Not sent: %1").arg(error))
            const open = ref === backend.currentRef
            if (open && editId !== 0 && input.text === "" && backend.editId === 0) {
                win.drafts[ref] = ""
                backend.startEdit(editId)
                input.text = text
                input.cursorPosition = input.length
            } else if (open && backend.editId === 0) {
                const back = input.text === "" ? text : text + "\n"
                input.insert(0, back)
            } else {
                win.drafts[ref] = win.drafts[ref] ? text + "\n" + win.drafts[ref] : text
            }
        }
        function onNotice(text) { notice.show(text) }
        function onRaiseRequested() { win.raise(); win.requestActivate() }
        function onCurrentChanged() {
            // Also said when the list only moves: the field is then left alone.
            if (win.draftRef === backend.currentRef)
                return
            // Each chat keeps what was being typed in it; an edit is not kept.
            if (win.draftRef !== "" && !win.draftIsEdit)
                win.drafts[win.draftRef] = input.text
            win.draftRef = backend.currentRef
            win.draftIsEdit = false
            input.text = win.drafts[backend.currentRef] || ""
            input.cursorPosition = input.length
            if (!win.overlayOpen && !messages.activeFocus) composer.focusInput()
        }
    }

    ToolTip {
        id: notice
        objectName: "notice"
        timeout: 4000
        x: (win.width - width) / 2
        y: win.height - height - 80
        function show(text) { notice.text = text; notice.open() }
    }

    // The message's actions, for the mouse.
    Menu {
        id: messageMenu
        Material.roundedScale: theme.radius
        onClosed: if (messages.currentIndex >= 0) messages.forceActiveFocus()
        MenuItem { text: qsTr("Answer"); onTriggered: win.reply() }
        MenuItem { text: qsTr("React…"); onTriggered: win.react() }
        MenuItem { text: qsTr("Copy"); onTriggered: win.copySelected() }
        MenuItem { text: qsTr("Forward…"); onTriggered: switcher.forward(win.selectedId()) }
        MenuItem {
            text: qsTr("Edit")
            enabled: win.selectedItem() !== null && win.selectedItem().sent && win.selectedItem().kind === "text"
            onTriggered: win.edit()
        }
        MenuItem {
            text: qsTr("Open the file")
            enabled: win.selectedItem() !== null && win.selectedItem().fileName !== ""
            onTriggered: win.openFile()
        }
        MenuItem { text: qsTr("Delete"); onTriggered: { win.armedDelete = win.selectedId(); win.remove() } }
    }

    ReactionPicker { id: reactionPicker; objectName: "reactionPicker" }
    ListsPopup { id: lists; objectName: "lists" }
    SearchPopup { id: search; objectName: "search" }
    MembersPopup { id: members; objectName: "members" }
    SwitcherPopup { id: switcher; objectName: "switcher" }
    HelpPopup { id: help; objectName: "help" }
}
