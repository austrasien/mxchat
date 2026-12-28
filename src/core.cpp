#include "core.h"

#include <QDateTime>
#include <QDir>
#include <QBuffer>
#include <QFileInfo>
#include <QImage>
#include <QLinearGradient>
#include <QPainter>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QRegularExpression>

#include <dlfcn.h>
#include <cstdlib>

namespace {

QJsonObject parse(const QByteArray &json) {
    if (json.trimmed().isEmpty())
        return {};
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError)
        return QJsonObject{{"error", QJsonObject{{"type", "parse"}, {"message", error.errorString()}}}};
    return doc.object();
}

QJsonObject result(const QJsonObject &value) { return QJsonObject{{"result", value}}; }

}  // namespace

// ---- SimplexCore ------------------------------------------------------------

SimplexCore::SimplexCore(QString libraryPath) : m_path(std::move(libraryPath)) {}

SimplexCore::~SimplexCore() {
    // The Haskell runtime can't be shut down and started again in one process,
    // so the library stays loaded until the process ends.
}

QString SimplexCore::defaultLibraryPath() {
    if (const QString env = qEnvironmentVariable("MXCHAT_CORE"); !env.isEmpty())
        return env;
    const QStringList candidates = {
        QDir::homePath() + "/.local/opt/messagesx/lib/app/resources/libsimplex.so",
        "/var/lib/flatpak/app/chat.simplex.simplex/current/active/files/lib/app/resources/libsimplex.so",
        QDir::homePath() + "/.local/share/flatpak/app/chat.simplex.simplex/current/active/files/lib/app/resources/libsimplex.so",
    };
    for (const QString &path : candidates)
        if (QFileInfo::exists(path))
            return path;
    return candidates.first();
}

QString SimplexCore::open(const QString &dbPrefix, const QString &key) {
    if (!QFileInfo::exists(m_path))
        return QObject::tr("The SimpleX core was not found at %1").arg(m_path);
    // Its RUNPATH ends in $ORIGIN, so the Haskell libraries beside it load
    // without LD_LIBRARY_PATH.
    m_handle = dlopen(m_path.toLocal8Bit().constData(), RTLD_NOW | RTLD_GLOBAL);
    if (!m_handle)
        return QObject::tr("The SimpleX core could not be loaded: %1").arg(QString::fromLocal8Bit(dlerror()));

    auto hsInit = reinterpret_cast<void (*)(int *, char ***)>(dlsym(m_handle, "hs_init_with_rtsopts"));
    m_migrateInit = reinterpret_cast<decltype(m_migrateInit)>(dlsym(m_handle, "chat_migrate_init"));
    m_sendCmd = reinterpret_cast<decltype(m_sendCmd)>(dlsym(m_handle, "chat_send_cmd_retry"));
    m_sendRemoteCmd = reinterpret_cast<decltype(m_sendRemoteCmd)>(dlsym(m_handle, "chat_send_remote_cmd_retry"));
    m_recvWait = reinterpret_cast<decltype(m_recvWait)>(dlsym(m_handle, "chat_recv_msg_wait"));
    m_closeStore = reinterpret_cast<decltype(m_closeStore)>(dlsym(m_handle, "chat_close_store"));
    if (!hsInit || !m_migrateInit || !m_sendCmd || !m_sendRemoteCmd || !m_recvWait || !m_closeStore)
        return QObject::tr("This SimpleX core lacks the functions Messages X needs");

    // The same runtime options as the SimpleX desktop app: a larger allocation
    // area, and the non-moving collector, which keeps pauses short. Ours: at most
    // one idle collection a minute. Without it, each return of receive() at rest
    // starts a full one, twice a second: 3 % of a processor for nothing.
    static char arg0[] = "simplex", rts[] = "+RTS", a[] = "-A64m", h[] = "-H64m", xn[] = "-xn", iw[] = "-Iw60";
    static char *argv[] = {arg0, rts, a, h, xn, iw, nullptr};
    int argc = 6;
    char **pargv = argv;
    hsInit(&argc, &pargv);

    const QJsonObject res = take(m_migrateInit(dbPrefix.toUtf8().constData(), key.toUtf8().constData(), "error", &m_ctrl));
    if (res.value("type").toString() != "ok")
        return QObject::tr("The Messages X database could not be opened: %1")
            .arg(QString::fromUtf8(QJsonDocument(res).toJson(QJsonDocument::Compact)));
    return {};
}

QJsonObject SimplexCore::take(char *json) {
    if (!json)
        return {};
    const QJsonObject obj = parse(QByteArray(json));
    std::free(json);
    return obj;
}

QJsonObject SimplexCore::local(const QString &command) {
    return m_ctrl ? take(m_sendCmd(m_ctrl, command.toUtf8().constData(), 0)) : QJsonObject();
}

QJsonObject SimplexCore::remote(int rhId, const QString &command) {
    return m_ctrl ? take(m_sendRemoteCmd(m_ctrl, rhId, command.toUtf8().constData(), 0)) : QJsonObject();
}

QJsonObject SimplexCore::receive(int waitMicroseconds) {
    return m_ctrl ? take(m_recvWait(m_ctrl, waitMicroseconds)) : QJsonObject();
}

void SimplexCore::close() {
    if (m_ctrl)
        take(m_closeStore(m_ctrl));
}

// ---- FakeCore ---------------------------------------------------------------

namespace {

struct FakeMessage {
    bool sent;
    QString text;
    int minutesAgo;
};

struct FakeChat {
    QString type;  // direct, group, local
    int id;
    QString name;
    int unread;
    QList<FakeMessage> messages;
};

const QList<FakeChat> &fakeChats() {
    static const QList<FakeChat> chats = {
        {"direct", 1, "Alice Martin", 2,
         {{true, "On se voit toujours demain pour le café ?", 95},
          {false, "Oui ! 9h au même endroit.", 90},
          {false, "⚙️ MX technical message, hidden", 89},
          {true, "Parfait, à demain.", 88},
          {false, "J'apporte les plans du projet : https://example.org/plans", 12},
          {false, "Et le prototype imprimé.", 11}}},
        {"group", 2, "Atelier vélo", 0,
         {{false, "Sortie samedi, départ 8h30.", 300}, {true, "Je serai là.", 290}}},
        {"direct", 3, "Bruno Keller", 0,
         {{false, "Tu as reçu le devis ?", 1500}, {true, "Oui, je regarde ce soir.", 1440}}},
        {"local", 1, "", 0, {{true, "Idée : refaire le support du micro en PETG.", 3000}}},
        {"direct", 4, "Chloé Durand", 0, {{false, "Merci pour hier !", 5000}}},
    };
    return chats;
}

QString isoMinutesAgo(int minutes) {
    return QDateTime::currentDateTimeUtc().addSecs(-60 * minutes).toString(Qt::ISODateWithMs);
}

// A made-up profile picture: two colours and a disc, as the core keeps
// pictures, a JPEG data: URL. Bruno has none, to show the initials.
QString fakePicture(qint64 seed) {
    QImage image(96, 96, QImage::Format_RGB32);
    QPainter painter(&image);
    QLinearGradient gradient(0, 0, 96, 96);
    gradient.setColorAt(0, QColor::fromHsv(int(seed * 97 % 360), 140, 210));
    gradient.setColorAt(1, QColor::fromHsv(int(seed * 97 % 360 + 60) % 360, 170, 120));
    painter.fillRect(image.rect(), gradient);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(255, 255, 255, 150));
    painter.drawEllipse(QPoint(48, 38), 18, 18);
    painter.drawEllipse(QPoint(48, 100), 34, 30);
    painter.end();
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "JPG", 85);
    return "data:image/jpg;base64," + QString::fromLatin1(bytes.toBase64());
}

QJsonObject chatInfo(const FakeChat &c) {
    const QString picture = c.id == 3 ? QString() : fakePicture(c.id + (c.type == "group" ? 10 : 0));
    if (c.type == "direct")
        return {{"type", "direct"},
                {"contact", QJsonObject{{"contactId", c.id}, {"localDisplayName", c.name},
                                        // Alice is in the made-up "Famille" list.
                                        {"chatTags", c.id == 1 ? QJsonArray{1} : QJsonArray()},
                                        {"profile", QJsonObject{{"displayName", c.name}, {"fullName", ""}, {"image", picture}}}}}};
    if (c.type == "group")
        return {{"type", "group"},
                {"groupInfo", QJsonObject{{"groupId", c.id}, {"localDisplayName", c.name},
                                          {"groupProfile", QJsonObject{{"displayName", c.name}, {"image", picture}}}}}};
    return {{"type", "local"}, {"noteFolder", QJsonObject{{"noteFolderId", c.id}}}};
}

QJsonObject chatItem(const FakeChat &c, qint64 itemId, const FakeMessage &m) {
    QJsonObject dir;
    if (c.type == "direct")
        dir = {{"type", m.sent ? "directSnd" : "directRcv"}};
    else if (c.type == "group")
        dir = m.sent ? QJsonObject{{"type", "groupSnd"}}
                     : QJsonObject{{"type", "groupRcv"}, {"groupMember", QJsonObject{{"localDisplayName", "Marie"}}}};
    else
        dir = {{"type", "localSnd"}};
    return {{"chatDir", dir},
            {"meta", QJsonObject{{"itemId", itemId},
                                 {"itemTs", isoMinutesAgo(m.minutesAgo)},
                                 {"itemText", m.text},
                                 {"itemStatus", QJsonObject{{"type", m.sent ? "sndRcvd" : "rcvRead"}}},
                                 {"itemEdited", false}}},
            {"content", QJsonObject{{"type", m.sent ? "sndMsgContent" : "rcvMsgContent"},
                                    {"msgContent", QJsonObject{{"type", "text"}, {"text", m.text}}}}}};
}

// Alice's chat has one older page, for loading history and finding older messages.
const QList<FakeMessage> &olderOfAlice() {
    static const QList<FakeMessage> older{{false, "Le vélo est réparé, tu peux passer.", 60 * 24 * 9},
                                          {true, "Super, merci !", 60 * 24 * 9 - 5}};
    return older;
}
constexpr qint64 kOlderBase = 90;

QString refOf(const FakeChat &c) {
    return (c.type == "direct" ? "@" : c.type == "group" ? "#" : "*") + QString::number(c.id);
}

}  // namespace

FakeCore::FakeCore() = default;

QStringList FakeCore::commands() const {
    QMutexLocker lock(&m_mutex);
    return m_commands;
}

void FakeCore::hold(bool held, const QString &prefix) {
    QMutexLocker lock(&m_mutex);
    m_held = held;
    m_heldPrefix = prefix;
    m_released.wakeAll();
}

// With m_mutex held.
void FakeCore::waitWhileHeld(const QString &command) {
    while (m_held && command.startsWith(m_heldPrefix))
        m_released.wait(&m_mutex);
}

void FakeCore::refuse(const QString &prefix) {
    QMutexLocker lock(&m_mutex);
    m_refused = prefix;
}

void FakeCore::push(const QJsonObject &event) {
    QMutexLocker lock(&m_mutex);
    m_events.enqueue(event);
    m_arrived.wakeAll();
}

QJsonObject FakeCore::local(const QString &command) {
    {
        QMutexLocker lock(&m_mutex);
        m_commands << command;
        waitWhileHeld(command);
    }
    if (command.startsWith("/_start"))
        return QJsonObject{{"error", QJsonObject{{"type", "error"}, {"errorType", QJsonObject{{"type", "noActiveUser"}}}}}};
    if (command == "/list remote hosts")
        return result({{"type", "remoteHostList"},
                       {"remoteHosts", QJsonArray{QJsonObject{
                                           {"remoteHostId", 1},
                                           {"hostDeviceName", "Phone"},
                                           {"bindAddress_", QJsonObject{{"address", "127.0.0.1"}, {"interface", "lo"}}},
                                           {"bindPort_", 45601}}}}});
    if (command.startsWith("/start remote host")) {
        // The phone answers at once: a session code, then the connection.
        push(result({{"type", "remoteHostSessionCode"}, {"sessionCode", "12345 67890"}}));
        push(result({{"type", "remoteHostConnected"},
                     {"remoteHost", QJsonObject{{"remoteHostId", 1}, {"hostDeviceName", "Phone"}, {"storePath", "phone"}}}}));
        return result({{"type", "remoteHostStarted"}, {"invitation", "xrcp:/fake@127.0.0.1:45601#/?v=1"}});
    }
    if (command.startsWith("/stop remote host"))
        return result({{"type", "remoteHostStopped"}});
    if (command.startsWith("/store remote file ")) {
        // The file goes to the phone; the phone keeps it under its own name.
        const QString path = command.section(' ', 5);
        return result({{"type", "remoteFileStored"},
                       {"remoteFileSource", QJsonObject{{"filePath", QFileInfo(path).fileName()}, {"cryptoArgs", QJsonValue()}}}});
    }
    return result({{"type", "cmdOk"}});
}

QJsonObject FakeCore::chatList() const {
    QJsonArray chats;
    qint64 base = 1;
    for (const FakeChat &c : fakeChats()) {
        const FakeMessage &last = c.messages.last();
        chats.append(QJsonObject{{"chatInfo", chatInfo(c)},
                                 {"chatItems", QJsonArray{chatItem(c, base * 100 + c.messages.size() - 1, last)}},
                                 {"chatStats", QJsonObject{{"unreadCount", c.unread}}}});
        ++base;
    }
    return result({{"type", "apiChats"}, {"chats", chats}});
}

QJsonObject FakeCore::chat(const QString &ref) const {
    qint64 base = 1;
    for (const FakeChat &c : fakeChats()) {
        if (refOf(c) == ref) {
            QJsonArray items;
            for (int i = 0; i < c.messages.size(); ++i)
                items.append(chatItem(c, base * 100 + i, c.messages[i]));
            return result({{"type", "apiChat"}, {"chat", QJsonObject{{"chatInfo", chatInfo(c)}, {"chatItems", items}}}});
        }
        ++base;
    }
    return QJsonObject{{"error", QJsonObject{{"type", "chatNotFound"}}}};
}

QJsonObject FakeCore::remote(int rhId, const QString &command) {
    {
        QMutexLocker lock(&m_mutex);
        m_commands << command;
        waitWhileHeld(command);
        if (!m_refused.isEmpty() && command.startsWith(m_refused))
            return QJsonObject{{"remoteHostId", rhId}, {"error", QJsonObject{{"type", "refused"}}}};
    }
    QJsonObject reply;
    static const QRegularExpression getChat("^/_get chat ([@#*]\\d+)");
    static const QRegularExpression send("^/_(?:send|create) ([@#*]\\d+).* json (.*)$");
    static const QRegularExpression reaction("^/_reaction ([@#*]\\d+) (\\d+) (on|off) (.*)$");
    if (command.startsWith("/_unread chat ")) {
        reply = result({{"type", "cmdOk"}});
    } else if (command.startsWith("/_members #")) {
        auto member = [](const QString &name, const QString &role, const QString &status, int contact) {
            QJsonObject m{{"localDisplayName", name}, {"memberRole", role}, {"memberStatus", status},
                          {"memberProfile", QJsonObject{{"displayName", name}, {"fullName", ""}}}};
            if (contact)
                m.insert("memberContactId", contact);
            return m;
        };
        reply = result({{"type", "groupMembers"},
                        {"group", QJsonObject{{"members", QJsonArray{member("Bruno Keller", "member", "connected", 3),
                                                                    member("Chloé Durand", "admin", "connected", 4),
                                                                    member("Ancien", "member", "left", 0),
                                                                    member("Dora", "member", "connected", 0)}}}}});
    } else if (command.startsWith("/_forward ")) {
        reply = result({{"type", "newChatItems"}, {"chatItems", QJsonArray()}});
    } else if (command.startsWith("/_settings ")) {
        reply = result({{"type", "cmdOk"}});
    } else if (command.startsWith("/_get chat ") && command.contains(" search=")) {
        // A search: the messages of that chat whose text holds the words, case aside.
        const QString words = command.mid(command.indexOf(" search=") + 8);
        QJsonArray found;
        qint64 base = 1;
        for (const FakeChat &c : fakeChats()) {
            if (base == 1 && command.startsWith("/_get chat " + refOf(c) + " ")) {
                for (int i = 0; i < olderOfAlice().size(); ++i)
                    if (olderOfAlice()[i].text.contains(words, Qt::CaseInsensitive))
                        found.append(chatItem(c, kOlderBase + i, olderOfAlice()[i]));
            }
            if (command.startsWith("/_get chat " + refOf(c) + " ")) {
                for (int i = 0; i < c.messages.size(); ++i)
                    if (c.messages[i].text.contains(words, Qt::CaseInsensitive))
                        found.append(chatItem(c, base * 100 + i, c.messages[i]));
            }
            ++base;
        }
        reply = result({{"type", "apiChat"}, {"chat", QJsonObject{{"chatItems", found}}}});
    } else if (command.startsWith("/_get chat ") && command.contains("before=")) {
        // Only Alice's chat has older messages: one short page.
        QJsonArray items;
        static const QRegularExpression before("before=(\\d+)");
        const qint64 from = before.match(command).captured(1).toLongLong();
        const FakeChat &alice = fakeChats().first();
        if (command.startsWith("/_get chat " + refOf(alice) + " ") && from >= 100)
            for (int i = 0; i < olderOfAlice().size(); ++i)
                items.append(chatItem(alice, kOlderBase + i, olderOfAlice()[i]));
        reply = result({{"type", "apiChat"}, {"chat", QJsonObject{{"chatItems", items}}}});
    } else if (const auto m = reaction.match(command); m.hasMatch()) {
        const QString emoji = QJsonDocument::fromJson(m.captured(4).toUtf8()).object().value("emoji").toString();
        qint64 base = 1;
        for (const FakeChat &c : fakeChats()) {
            if (refOf(c) == m.captured(1)) {
                const qint64 id = m.captured(2).toLongLong();
                const int i = int(id - base * 100);
                if (i >= 0 && i < c.messages.size()) {
                    QJsonObject item = chatItem(c, id, c.messages[i]);
                    if (m.captured(3) == "on")
                        item.insert("reactions", QJsonArray{QJsonObject{{"reaction", QJsonObject{{"type", "emoji"}, {"emoji", emoji}}},
                                                                        {"userReacted", true}, {"totalReacted", 1}}});
                    reply = result({{"type", "chatItemReaction"},
                                    {"reaction", QJsonObject{{"chatInfo", chatInfo(c)},
                                                             {"chatReaction", QJsonObject{{"chatItem", item}}}}}});
                }
            }
            ++base;
        }
    } else if (command.startsWith("/_get tags ")) {
        reply = result({{"type", "chatTags"}, {"userTags", fakeTags()}});
    } else if (command.startsWith("/_create tag ")) {
        const QString text = QJsonDocument::fromJson(command.mid(13).toUtf8()).object().value("text").toString();
        m_tags.append(QJsonObject{{"chatTagId", m_tags.size() + 2}, {"chatTagText", text}});
        reply = result({{"type", "chatTags"}, {"userTags", fakeTags()}});
    } else if (command.startsWith("/_tags ")) {
        QJsonArray ids;
        for (const QString &id : command.section(' ', 2).split(',', Qt::SkipEmptyParts))
            ids.append(id.toLongLong());
        reply = result({{"type", "tagsUpdated"}, {"userTags", fakeTags()}, {"chatTags", ids}});
    } else if (command == "/u") {
        reply = result({{"type", "activeUser"}, {"user", QJsonObject{{"userId", 1}, {"localDisplayName", "Me"}}}});
    } else if (command.startsWith("/_get chats")) {
        reply = chatList();
    } else if (const auto m = getChat.match(command); m.hasMatch()) {
        reply = chat(m.captured(1));
    } else if (const auto m = send.match(command); m.hasMatch()) {
        const QString ref = m.captured(1);
        const QJsonArray msgs = QJsonDocument::fromJson(m.captured(2).toUtf8()).array();
        const QJsonObject composed = msgs.first().toObject();
        const QString text = composed.value("msgContent").toObject().value("text").toString();
        for (const FakeChat &c : fakeChats()) {
            if (refOf(c) != ref)
                continue;
            qint64 id;
            {
                QMutexLocker lock(&m_mutex);
                id = ++m_nextItem;
            }
            QJsonObject item = chatItem(c, id, {true, text, 0});
            if (composed.contains("fileSource")) {
                // A file: what was sent, with the file the phone stored.
                QJsonObject content = item.value("content").toObject();
                content.insert("msgContent", composed.value("msgContent"));
                item.insert("content", content);
                const QString name = composed.value("fileSource").toObject().value("filePath").toString();
                item.insert("file", QJsonObject{{"fileId", id}, {"fileName", name}, {"fileSize", 1024},
                                                {"fileSource", composed.value("fileSource")},
                                                {"fileStatus", QJsonObject{{"type", "sndComplete"}}}});
            }
            reply = result({{"type", "newChatItems"},
                            {"chatItems", QJsonArray{QJsonObject{{"chatInfo", chatInfo(c)}, {"chatItem", item}}}}});
        }
    } else {
        reply = result({{"type", "cmdOk"}});
    }
    reply.insert("remoteHostId", rhId);
    return reply;
}

QJsonObject FakeCore::receive(int waitMicroseconds) {
    QMutexLocker lock(&m_mutex);
    if (m_events.isEmpty())
        m_arrived.wait(&m_mutex, waitMicroseconds / 1000);
    return m_events.isEmpty() ? QJsonObject() : m_events.dequeue();
}

QJsonArray FakeCore::fakeTags() const {
    QJsonArray tags{QJsonObject{{"chatTagId", 1}, {"chatTagText", "Famille"}, {"chatTagEmoji", QJsonValue()}}};
    for (const QJsonValue &t : m_tags)
        tags.append(t);
    return tags;
}

QJsonObject FakeCore::incomingFile(int contactId, const QString &name, qint64 itemId, qint64 fileId,
                                   const QString &fileName, const QString &status) {
    const FakeChat c{"direct", contactId, name, 0, {}};
    QJsonObject item = chatItem(c, itemId, {false, "", 0});
    item.insert("content", QJsonObject{{"type", "rcvMsgContent"}, {"msgContent", QJsonObject{{"type", "file"}, {"text", ""}}}});
    item.insert("file", QJsonObject{{"fileId", fileId}, {"fileName", fileName}, {"fileSize", 4096},
                                    {"fileSource", QJsonObject{{"filePath", fileName}}},
                                    {"fileStatus", QJsonObject{{"type", status}}}});
    const QString type = status == "rcvComplete" ? "rcvFileComplete" : "newChatItems";
    const QJsonObject aci{{"chatInfo", chatInfo(c)}, {"chatItem", item}};
    return QJsonObject{{"remoteHostId", 1},
                       {"result", type == "newChatItems" ? QJsonObject{{"type", type}, {"chatItems", QJsonArray{aci}}}
                                                         : QJsonObject{{"type", type}, {"chatItem", aci}}}};
}

QJsonObject FakeCore::incomingText(int contactId, const QString &name, qint64 itemId, const QString &text) {
    const FakeChat c{"direct", contactId, name, 0, {}};
    return QJsonObject{{"remoteHostId", 1},
                       {"result", QJsonObject{{"type", "newChatItems"},
                                              {"chatItems", QJsonArray{QJsonObject{
                                                                {"chatInfo", chatInfo(c)},
                                                                {"chatItem", chatItem(c, itemId, {false, text, 0})}}}}}}};
}
