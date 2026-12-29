#pragma once

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QVariantList>

// What the window shows of a chat and of a message, read from the core's JSON.

struct ChatEntry {
    QString ref;  // the core's reference: @contactId, #groupId, *noteFolderId
    QString type;  // direct, group, local
    QString name;
    QString image;  // the profile picture as a data: URL, or empty
    QString preview;
    bool previewSent = false;
    QDateTime time;
    int unread = 0;
    bool favorite = false;
    QList<qint64> tags;  // the user's lists the chat is in
    bool muted = false;   // notifications off, or for mentions only
    QJsonObject settings; // the core's chatSettings, sent back whole when one changes
};

struct Message {
    qint64 itemId = 0;
    QString text;
    bool sent = false;
    QString sender;  // who wrote it in a group; empty otherwise
    QDateTime time;
    QString status;  // the core's itemStatus type: sndSent, sndRcvd, sndError, rcvNew...
    bool edited = false;
    bool deleted = false;
    QString kind;  // text, image, video, voice, file, link, event (calls, group changes)
    QString quoteText;
    QString quoteSender;
    bool quoteSent = false;
    // [{emoji, count, mine}]
    QVariantList reactions;
    QString fileName;
    qint64 fileSize = 0;
    qint64 fileId = 0;
    QString filePath;  // where the core keeps it, relative to its files folder
    QJsonObject fileSource;  // the core's CryptoFile, as given
    bool forwarded = false;  // meta.itemForwarded: a copy from another chat
    bool mentionsMe = false;  // the core's userMention: someone named me in a group
    QString caption;  // what the sender wrote with a picture or a file, or ""
    // The text as the core split it at its markup: [{text, type, color, link}], type
    // and the rest only where there is one; empty for a text without any.
    QVariantList formatted;
    QString imagePreview;  // the small data: URI an image or video carries
    // none, offered (can be received), receiving, received, sending, sent, error
    QString fileState;

    // The text without its markup, for a line that shows no format; a secret stays one.
    QString plain() const;

    bool operator==(const Message &o) const {
        return itemId == o.itemId && text == o.text && sent == o.sent && sender == o.sender && time == o.time
               && status == o.status && edited == o.edited && deleted == o.deleted && kind == o.kind
               && quoteText == o.quoteText && quoteSender == o.quoteSender && quoteSent == o.quoteSent
               && reactions == o.reactions && fileName == o.fileName && fileSize == o.fileSize && fileId == o.fileId
               && filePath == o.filePath && fileSource == o.fileSource && forwarded == o.forwarded
               && mentionsMe == o.mentionsMe && caption == o.caption && formatted == o.formatted && imagePreview == o.imagePreview
               && fileState == o.fileState;
    }
    bool operator!=(const Message &o) const { return !(*this == o); }
};

// A message on its way has no id from the phone yet: it takes one above all of
// them, so it stays last, and still exact as a JavaScript number.
constexpr qint64 kPendingBase = qint64(1) << 52;
inline bool isPending(qint64 itemId) { return itemId >= kPendingBase; }

namespace chatdata {

// The reference the core takes in commands, from a chatInfo object; empty for
// chats the app doesn't open (pending contact requests).
QString refOf(const QJsonObject &chatInfo);
QString typeOf(const QJsonObject &chatInfo);
QString nameOf(const QJsonObject &chatInfo);
// The chat\'s profile picture, a data: URL as the core keeps it, or empty.
QString imageOf(const QJsonObject &chatInfo);

// A core's formattedText, as Message::formatted keeps it, and the text it reads as.
QVariantList formattedFrom(const QJsonArray &formattedText);
QString plainFrom(const QVariantList &formatted);

Message messageFrom(const QJsonObject &chatItem);
// The fork's filter: technical messages starting with "⚙️ MX" are never shown.
bool isHidden(const QJsonObject &chatItem);
// A text for a message that has no text of its own (a file, a call, an event).
QString describe(const QJsonObject &chatItem);

// One entry of /_get chats, or nothing (ref empty) for a chat to skip.
// Whether the chat lets a message notify: muted ones never, "mentions" only when named.
bool notifies(const QJsonObject &chatInfo, bool mentionsMe);
ChatEntry entryFrom(const QJsonObject &chat);

// The JSON a hidden "⚙️ MX-E {…}" message carries, or an empty object.
QJsonObject mxEvent(const QJsonObject &chatItem);

// The result object of a reply or event: {"result": …} or the old {"resp": …}.
QJsonObject resultOf(const QJsonObject &reply);
// A short, readable error from a failed reply; empty when it worked.
QString errorOf(const QJsonObject &reply);

}  // namespace chatdata
