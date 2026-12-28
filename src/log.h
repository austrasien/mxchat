#pragma once

#include <QJsonObject>
#include <QString>

// What the app did and how long it took, in a file kept on this computer: the
// commands to the core, the phone's session, the windows, the memory and the
// processor. Never what a message, a name, a search or a file says: a command is
// written down to its verb, the chat's number and its known options.
namespace Log {
// Starts writing to path, and takes Qt's warnings too. Past limit bytes the file
// becomes path.1, and path.1 becomes path.2.
bool open(const QString &path, qint64 limit = 5 * 1024 * 1024);
void close();
bool isOpen();
// From any thread; nothing happens until open.
void line(const char *area, const QString &text);
// A command without what it carries.
QString brief(const QString &command);
// "ok", or the kinds of error the core named, without their messages.
QString outcome(const QJsonObject &reply);
// Memory and processor since the last call; frames counts what the windows drew.
void health(int windows, int chatsKept);
void frame();
}  // namespace Log
