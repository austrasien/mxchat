# Messages X

![Messages X](docs/screenshot.png)

A desktop window on the SimpleX chats of your phone, for Omarchy, keyboard first.

The app does not reimplement SimpleX. It loads the official SimpleX core (`libsimplex.so`, from a
SimpleX desktop install) and drives the phone as a *remote host*, the same way SimpleX's own desktop
app does. Your chats stay on the phone, and the PC shows them and acts on them.

It follows the Omarchy theme, font size and language live.

## Connecting the phone

On first start the window shows a QR code. On the phone, open *Use from desktop* and scan it. After
that the phone reconnects from the same screen. Ctrl+R makes a new code.

Never run it alongside another SimpleX desktop app
that uses the same phone link.

A phone already linked needs no scan: open Use from desktop on it, and it fetches the code over
Tailscale (port 45602, only while a code waits). That takes MessagesX 7.0.7.6 or later on the phone,
and one scan with it; the code is of no use to any other phone. Locking the screen lets the phone go,
after the call if there is one. If the phone forgot this computer, Ctrl+Shift+R twice links it again.

## Several windows

The app can show a chat per window, for one on each workspace: Ctrl+N gives the open chat a window of
its own, Ctrl+Enter in Ctrl+K or Ctrl+click in the list does it for any other, and starting the app
again opens one on the workspace you are on. All of them share one session with the phone. Such a
window starts with its list folded (Ctrl+B unfolds it). Its title is the chat's name, for window rules.
Closing the last window quits.

## Shortcuts

| Keys | Action |
| --- | --- |
| Enter / Shift+Enter | Send / new line |
| Ctrl+K | Go to a chat by name |
| Ctrl+N | The open chat in a new window |
| Ctrl+Enter in Ctrl+K, Ctrl+click | A chat in a new window |
| Alt+↓ / Alt+↑ (Ctrl+Tab) | Next / previous chat |
| Ctrl+1 … Ctrl+0 | Open chats I … X |
| Ctrl+U | Next chat with unread messages |
| Alt+Shift+↑ / ↓ | Move the open favourite up or down (or drag it with the mouse); its number follows |
| Ctrl+G | Filter: all, contacts, groups, unread, then your lists |
| Ctrl+L | Put the open chat in your lists, or make a new one |
| Ctrl+B | Fold or unfold the chat list |
| ↑ in the empty field | Pick a message (↑↓ to move, Esc to type again) |
| Enter or R | Answer the picked message |
| + | React to it |
| C, Ctrl+C | Copy it (Ctrl+C copies a mouse selection if there is one) |
| E | Edit it (your own messages) |
| F | Forward it to another chat |
| Del Del | Delete it |
| Ctrl+O | Send files, or open the picked message's file |
| Ctrl+V | Paste text, or send an image or files from the clipboard |
| Ctrl+F | Search the conversation (on the phone), Enter shows the message |
| Ctrl+I | Members of the group; Enter opens the chat with one |
| Ctrl+Shift+F | Favourite: the chat stays first in the list |
| Ctrl+Shift+U | Mark the chat unread, to come back to it |
| Ctrl+Shift+N | Mute or unmute the chat's notifications |
| Ctrl+T / Ctrl+Shift+T | Audio / video call to the open contact (Ctrl+T also answers) |
| Ctrl+D | Hang up, or decline a ringing call |
| Ctrl+Shift+M / C | In a call: microphone, camera |
| Ctrl+J | An agent joins or leaves your call (agents only) |
| PgUp / PgDn, Ctrl+End | Scroll, back to the newest message |
| F1 | All shortcuts |
| Ctrl+W | Close the window |
| Ctrl+Q | Quit |

With the mouse, you can click chats and filters, right-click a message for its menu, select text,
click a message to react to it (Escape leaves the choice), click a reaction to toggle it, click a file to open it, and drop files on the window to send them.

## Calls

Calls go to contacts, not groups. The sound and the picture run in SimpleX's own call page, as with
SimpleX's desktop app: Messages X unpacks it from the SimpleX install, serves it on `127.0.0.1` with a
random token, and opens it as a web app of the desktop's Chromium-based browser. The page talks to the
app over a WebSocket, and the app relays its offers, answers and ICE candidates through the phone
(`/_call …`). A bar at the top of the window shows the call from any chat. The browser asks once for
the microphone and the camera. Screen sharing is the button in the call window.

## Agents

A contact that ever sent a `⚙️ MX-E {…}` message is an agent of the hub. Those messages are never shown.
The chat list marks a busy agent with an orange dot, and an agent that follows your call with a red
ring. In an agent's chat, *join my call* (Ctrl+J) sends `⚙️ MX-A {"action":"suivre"}`. Outside a call,
it first starts the PC's microphone for a meeting in the room, with `~/.local/bin/ecoute-reunion irl`.

While an agent answers, its sign blinks in the list and a line says so above the message field.

## Log

What the app does goes to `~/.local/state/mxchat/mxchat.log` (three files of 5 MB at most, readable by
you alone): the commands to the core and how long each took, the phone's session, the windows, and the
memory and processor every minute. No message, name, search or file name is written there.

## Status

Checked without a phone: the window, keys and mouse against a fake core; two real SimpleX call pages
connecting to each other through the app in headless Chromium (`MXCHAT_BROWSER_TESTS=1`); the real
core answering the app's commands offline (`MXCHAT_REAL_CORE_DB`). Not yet tried with the phone: a
real call, a real file transfer, an agent joining for real, and the phone reconnecting to a copied
pairing.

## Building

```sh
bin/build
bin/test-isolated   # cut off from the desktop: no display, a private D-Bus
cmake --install build --prefix ~/.local
```

The core is found through `MXCHAT_CORE`, then a SimpleX desktop install in `~/.local/opt/messagesx`,
then the SimpleX Flatpak. `MXCHAT_FAKE=1` runs the window on made-up chats with no core.

## License

AGPL-3.0-or-later (see `LICENSE`), as Messages X drives the SimpleX Chat core (`libsimplex.so`) and
serves SimpleX's call page, both AGPL-3.0. `src/portalfilepicker.{h,cpp}` come from Omacut under the
MIT License, as their headers say.
