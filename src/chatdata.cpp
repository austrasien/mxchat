#include "chatdata.h"

#include <QObject>
#include <QJsonArray>
#include <QJsonDocument>

QString Message::plain() const {
    // A text of our own ("[image]", a file's name) has no markup.
    return formatted.isEmpty() || text != caption ? text : chatdata::plainFrom(formatted);
}

namespace chatdata {

QString typeOf(const QJsonObject &chatInfo) { return chatInfo.value("type").toString(); }

QString refOf(const QJsonObject &chatInfo) {
    const QString type = typeOf(chatInfo);
    if (type == "direct")
        return "@" + QString::number(chatInfo.value("contact").toObject().value("contactId").toInteger());
    if (type == "group")
        return "#" + QString::number(chatInfo.value("groupInfo").toObject().value("groupId").toInteger());
    if (type == "local")
        return "*" + QString::number(chatInfo.value("noteFolder").toObject().value("noteFolderId").toInteger());
    return {};
}

QString nameOf(const QJsonObject &chatInfo) {
    const QString type = typeOf(chatInfo);
    if (type == "direct") {
        const QJsonObject contact = chatInfo.value("contact").toObject();
        const QString name = contact.value("profile").toObject().value("displayName").toString();
        return name.isEmpty() ? contact.value("localDisplayName").toString() : name;
    }
    if (type == "group") {
        const QJsonObject group = chatInfo.value("groupInfo").toObject();
        const QString name = group.value("groupProfile").toObject().value("displayName").toString();
        return name.isEmpty() ? group.value("localDisplayName").toString() : name;
    }
    if (type == "local")
        return QObject::tr("Private notes");
    return {};
}

QString imageOf(const QJsonObject &chatInfo) {
    const QString type = typeOf(chatInfo);
    if (type == "direct")
        return chatInfo.value("contact").toObject().value("profile").toObject().value("image").toString();
    if (type == "group")
        return chatInfo.value("groupInfo").toObject().value("groupProfile").toObject().value("image").toString();
    return {};
}

bool isHidden(const QJsonObject &chatItem) {
    const QJsonObject mc = chatItem.value("content").toObject().value("msgContent").toObject();
    return mc.value("type").toString() == "text" && mc.value("text").toString().startsWith(QStringLiteral("⚙️ MX"));
}

QString describe(const QJsonObject &chatItem) {
    const QJsonObject content = chatItem.value("content").toObject();
    const QJsonObject mc = content.value("msgContent").toObject();
    const QString mcType = mc.value("type").toString();
    const QString text = mc.value("text").toString();
    if (mcType == "image")
        return text.isEmpty() ? QObject::tr("[image]") : text;
    if (mcType == "video")
        return text.isEmpty() ? QObject::tr("[video]") : text;
    if (mcType == "voice")
        return QObject::tr("[voice message]");
    if (mcType == "file") {
        const QString name = chatItem.value("file").toObject().value("fileName").toString();
        return name.isEmpty() ? QObject::tr("[file]") : QStringLiteral("[%1]").arg(name);
    }
    if (!text.isEmpty())
        return text;
    // Calls, group events, deleted messages: the core's own summary.
    return chatItem.value("meta").toObject().value("itemText").toString();
}

QVariantList formattedFrom(const QJsonArray &formattedText) {
    QVariantList parts;
    for (const QJsonValue &v : formattedText) {
        const QJsonObject o = v.toObject();
        const QJsonObject format = o.value("format").toObject();
        QVariantMap part{{"text", o.value("text").toString()}};
        const QString type = format.value("type").toString();
        if (!type.isEmpty())
            part.insert("type", type);
        if (type == "colored")
            part.insert("color", format.value("color").toString());
        if (type == "hyperLink") {
            part.insert("link", format.value("linkUri").toString());
            const QString shown = format.value("showText").toString();
            if (!shown.isEmpty())
                part.insert("text", shown);
        }
        parts << part;
    }
    return parts;
}

QString plainFrom(const QVariantList &formatted) {
    QString text;
    for (const QVariant &v : formatted) {
        const QVariantMap part = v.toMap();
        text += part.value("type").toString() == "secret" ? QStringLiteral("•••") : part.value("text").toString();
    }
    return text;
}

Message messageFrom(const QJsonObject &chatItem) {
    const QJsonObject meta = chatItem.value("meta").toObject();
    const QJsonObject dir = chatItem.value("chatDir").toObject();
    const QString dirType = dir.value("type").toString();
    Message m;
    m.itemId = meta.value("itemId").toInteger();
    m.text = describe(chatItem);
    m.sent = dirType.endsWith("Snd");
    if (dirType == "groupRcv")
        m.sender = dir.value("groupMember").toObject().value("localDisplayName").toString();
    m.time = QDateTime::fromString(meta.value("itemTs").toString(), Qt::ISODateWithMs);
    m.status = meta.value("itemStatus").toObject().value("type").toString();
    m.edited = meta.value("itemEdited").toBool();
    m.mentionsMe = meta.value("userMention").toBool();
    m.forwarded = meta.value("itemForwarded").isObject();
    m.deleted = meta.contains("itemDeleted") && !meta.value("itemDeleted").isNull();

    const QJsonObject content = chatItem.value("content").toObject();
    const QString contentType = content.value("type").toString();
    const QString mcType = content.value("msgContent").toObject().value("type").toString();
    m.imagePreview = content.value("msgContent").toObject().value("image").toString();
    m.caption = content.value("msgContent").toObject().value("text").toString();
    m.formatted = formattedFrom(chatItem.value("formattedText").toArray());
    if (contentType == "sndMsgContent" || contentType == "rcvMsgContent")
        m.kind = mcType.isEmpty() ? QStringLiteral("text") : mcType;
    else
        m.kind = QStringLiteral("event");

    const QJsonObject quote = chatItem.value("quotedItem").toObject();
    if (!quote.isEmpty()) {
        const QVariantList formatted = formattedFrom(quote.value("formattedText").toArray());
        m.quoteText = formatted.isEmpty() ? quote.value("content").toObject().value("text").toString() : plainFrom(formatted);
        const QJsonObject qdir = quote.value("chatDir").toObject();
        const QString qtype = qdir.value("type").toString();
        m.quoteSent = qtype.endsWith("Snd");
        if (qtype == "groupRcv")
            m.quoteSender = qdir.value("groupMember").toObject().value("localDisplayName").toString();
    }

    for (const QJsonValue &v : chatItem.value("reactions").toArray()) {
        const QJsonObject r = v.toObject();
        const QString emoji = r.value("reaction").toObject().value("emoji").toString();
        if (emoji.isEmpty())
            continue;
        m.reactions << QVariantMap{{"emoji", emoji},
                                   {"count", r.value("totalReacted").toInt()},
                                   {"mine", r.value("userReacted").toBool()}};
    }

    const QJsonObject file = chatItem.value("file").toObject();
    if (!file.isEmpty()) {
        m.fileName = file.value("fileName").toString();
        m.fileSize = file.value("fileSize").toInteger();
        m.fileId = file.value("fileId").toInteger();
        m.fileSource = file.value("fileSource").toObject();
        m.filePath = m.fileSource.value("filePath").toString();
        const QString status = file.value("fileStatus").toObject().value("type").toString();
        if (status == "rcvInvitation" || status == "rcvAborted")
            m.fileState = "offered";
        else if (status == "rcvAccepted" || status == "rcvTransfer")
            m.fileState = "receiving";
        else if (status == "rcvComplete")
            m.fileState = "received";
        // A file kept in private notes (protocol "local") is done once stored, as in SimpleX.
        else if (status == "sndStored" && file.value("fileProtocol").toString() == "local")
            m.fileState = "sent";
        else if (status == "sndStored" || status == "sndTransfer")
            m.fileState = "sending";
        else if (status == "sndComplete")
            m.fileState = "sent";
        else if (status.contains("Error") || status.contains("Cancelled"))
            m.fileState = "error";
        else
            m.fileState = status;
    }
    return m;
}

bool notifies(const QJsonObject &chatInfo, bool mentionsMe) {
    const QString type = chatInfo.value("type").toString();
    const QJsonObject owner = chatInfo.value(type == "direct" ? "contact" : "groupInfo").toObject();
    const QString mode = owner.value("chatSettings").toObject().value("enableNtfs").toString("all");
    return mode == "all" || (mode == "mentions" && mentionsMe);
}

ChatEntry entryFrom(const QJsonObject &chat) {
    const QJsonObject info = chat.value("chatInfo").toObject();
    ChatEntry e;
    e.ref = refOf(info);
    if (e.ref.isEmpty())
        return e;
    e.type = typeOf(info);
    e.name = nameOf(info);
    e.image = imageOf(info);
    e.unread = chat.value("chatStats").toObject().value("unreadCount").toInt();
    if (chat.value("chatStats").toObject().value("unreadChat").toBool() && e.unread == 0)
        e.unread = 1;
    const QJsonObject owner = info.value(e.type == "direct" ? "contact" : "groupInfo").toObject();
    e.settings = owner.value("chatSettings").toObject();
    e.favorite = e.settings.value("favorite").toBool();
    e.muted = e.settings.value("enableNtfs").toString("all") != "all";
    for (const QJsonValue &t : owner.value("chatTags").toArray())
        e.tags << t.toInteger();
    const QJsonArray items = chat.value("chatItems").toArray();
    for (qsizetype i = items.size() - 1; i >= 0; --i) {
        const QJsonObject item = items.at(i).toObject();
        if (isHidden(item))
            continue;
        const Message m = messageFrom(item);
        e.preview = m.plain().simplified();
        e.previewSent = m.sent;
        e.time = m.time;
        break;
    }
    if (!e.time.isValid())
        e.time = QDateTime::fromString(info.value(e.type == "direct" ? "contact" : "groupInfo").toObject()
                                           .value("chatTs").toString(), Qt::ISODateWithMs);
    return e;
}

QJsonObject mxEvent(const QJsonObject &chatItem) {
    const QString text = chatItem.value("content").toObject().value("msgContent").toObject().value("text").toString();
    static const QString prefix = QStringLiteral("⚙️ MX-E ");
    if (!text.startsWith(prefix))
        return {};
    return QJsonDocument::fromJson(text.mid(prefix.size()).toUtf8()).object();
}

QJsonObject resultOf(const QJsonObject &reply) {
    if (reply.contains("result"))
        return reply.value("result").toObject();
    return reply.value("resp").toObject();
}

QString errorOf(const QJsonObject &reply) {
    if (reply.isEmpty())
        return QObject::tr("No answer from the SimpleX core");
    if (!reply.contains("error"))
        return {};
    const QJsonObject error = reply.value("error").toObject();
    const QJsonObject inner = error.value("errorType").toObject();
    QString type = inner.value("type").toString();
    if (type.isEmpty())
        type = error.value("type").toString();
    const QString message = inner.value("message").toString();
    return message.isEmpty() ? type : type + ": " + message;
}

}  // namespace chatdata
