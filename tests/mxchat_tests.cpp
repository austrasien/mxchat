#include <QSignalSpy>
#include "coreclient.h"
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QClipboard>
#include <QMimeData>
#include <QImage>
#include <QGuiApplication>
#include <QElapsedTimer>
#include <QStandardPaths>
#include <QJsonArray>
#include <QTcpSocket>
#include "calls.h"
#include "callserver.h"
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTextDocument>
#include <QTextCursor>
#include <QtTest>

#include "backend.h"
#include "chatdata.h"
#include "core.h"
#include "fonts.h"
#include "models.h"
#include "qrcode.h"
#include "theme.h"
#include "lockwatch.h"
#include "log.h"
#include "pickup.h"
#include "translator.h"
#include "windows.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

// Types ASCII text into the window's focused item, one key at a time.
void typeText(QWindow *window, const char *text) {
    for (const char *c = text; *c; ++c)
        QTest::keyClick(window, *c);
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

} // namespace


namespace ws {

// What a browser sends: a masked text frame.
QByteArray frame(const QByteArray &payload, quint8 opcode = 0x1) {
    QByteArray f;
    f.append(char(0x80 | opcode));
    const qsizetype n = payload.size();
    if (n < 126) {
        f.append(char(0x80 | n));
    } else {
        f.append(char(0x80 | 126));
        f.append(char((n >> 8) & 0xff));
        f.append(char(n & 0xff));
    }
    const QByteArray mask = QByteArray::fromHex("a1b2c3d4");
    f.append(mask);
    for (qsizetype i = 0; i < n; ++i)
        f.append(char(payload[i] ^ mask[i % 4]));
    return f;
}

// What the server sends: unmasked frames, read back one at a time.
QByteArray readFrame(QTcpSocket &socket, quint8 *opcode = nullptr) {
    QByteArray buffer;
    QElapsedTimer t;
    t.start();
    // The server answers from this thread's event loop, so it has to run.
    auto wait = [&socket] {
        QCoreApplication::processEvents();
        if (socket.bytesAvailable() == 0)
            socket.waitForReadyRead(20);
    };
    while (t.elapsed() < 3000) {
        wait();
        buffer += socket.read(2 - qMin<qsizetype>(2, buffer.size()));
        if (buffer.size() < 2)
            continue;
        if (opcode)
            *opcode = quint8(buffer[0]) & 0x0f;
        qsizetype n = quint8(buffer[1]) & 0x7f;
        QByteArray rest;
        const int extra = n == 126 ? 2 : n == 127 ? 8 : 0;
        while (rest.size() < extra && t.elapsed() < 3000) {
            wait();
            rest += socket.read(extra - rest.size());
        }
        if (extra) {
            n = 0;
            for (char c : rest)
                n = (n << 8) | quint8(c);
        }
        QByteArray payload;
        while (payload.size() < n && t.elapsed() < 3000) {
            wait();
            payload += socket.read(n - payload.size());
        }
        return payload;
    }
    return {};
}

}  // namespace ws

// Counts the message list's changes of height, and stops a loop of them.
class HeightCounter : public QObject {
    Q_OBJECT
public:
    explicit HeightCounter(int *changes) : m_changes(changes) {}
public slots:
    void count() {
        if (++*m_changes > 3000)
            qFatal("the message list never settles after a resize");
    }
private:
    int *m_changes;
};

class MessagesXTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QQuickStyle::setStyle("Material");
        qmlRegisterType<QrCode>("Mxchat", 1, 0, "QrCode");
    }

    void chatDataReadsMessages() {
        const QJsonObject item = FakeCore::incomingText(7, "Zoé", 42, "Bonjour")
                                     .value("result").toObject().value("chatItems").toArray().first().toObject();
        const Message m = chatdata::messageFrom(item.value("chatItem").toObject());
        QCOMPARE(m.itemId, 42);
        QCOMPARE(m.text, QString("Bonjour"));
        QVERIFY(!m.sent);
        QVERIFY(m.time.isValid());
        QCOMPARE(chatdata::refOf(item.value("chatInfo").toObject()), QString("@7"));
        QCOMPARE(chatdata::nameOf(item.value("chatInfo").toObject()), QString("Zoé"));
        QVERIFY(!chatdata::isHidden(item.value("chatItem").toObject()));

        // The fork's technical messages never show.
        const QJsonObject hidden = FakeCore::incomingText(7, "Zoé", 43, QStringLiteral("⚙️ MX ping"))
                                       .value("result").toObject().value("chatItems").toArray().first().toObject();
        QVERIFY(chatdata::isHidden(hidden.value("chatItem").toObject()));
    }

    void chatDataReadsFilesQuotesAndReactions() {
        // The shapes the core sends through a phone, with made-up values.
        const QJsonObject item = QJsonDocument::fromJson(R"({
          "chatDir": {"type": "directRcv"},
          "meta": {"itemId": 42, "itemTs": "2026-12-23T10:00:00.000Z", "itemText": "",
                   "itemStatus": {"type": "rcvRead"}, "itemEdited": false},
          "content": {"type": "rcvMsgContent", "msgContent": {"type": "image", "text": "", "image": "data:image/jpg;base64,AAAA"}},
          "quotedItem": {"chatDir": {"type": "directSnd"}, "itemId": 41, "content": {"type": "text", "text": "La photo ?"}},
          "reactions": [{"reaction": {"type": "emoji", "emoji": "👍"}, "userReacted": true, "totalReacted": 2}],
          "file": {"fileId": 7, "fileName": "velo.jpg", "fileSize": 2048,
                   "fileSource": {"filePath": "velo.jpg", "cryptoArgs": {"fileKey": "k", "fileNonce": "n"}},
                   "fileStatus": {"type": "rcvInvitation"}, "fileProtocol": "xftp"}
        })").object();
        const Message m = chatdata::messageFrom(item);
        QCOMPARE(m.kind, QString("image"));
        QCOMPARE(m.caption, QString());
        QCOMPARE(m.imagePreview, QString("data:image/jpg;base64,AAAA"));
        QCOMPARE(m.quoteText, QString("La photo ?"));
        QVERIFY(m.quoteSent);
        QCOMPARE(m.reactions.size(), 1);
        QCOMPARE(m.reactions.first().toMap().value("count").toInt(), 2);
        QVERIFY(m.reactions.first().toMap().value("mine").toBool());
        QCOMPARE(m.fileId, 7);
        QCOMPARE(m.fileName, QString("velo.jpg"));
        QCOMPARE(m.fileState, QString("offered"));
        QCOMPARE(m.fileSource.value("filePath").toString(), QString("velo.jpg"));
    }

    void backendSearchesFavouritesAndMutes() {
        QTemporaryDir dir;
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path());
        backend.start();
        QTRY_COMPARE(backend.messageList().rowCount(), 5);
        const QString ref = backend.currentRef();
        // Alice's chat had two unread messages: it opens at the first of them.
        QCOMPARE(backend.firstUnreadRow(), 3);
        QVERIFY(backend.messageText(backend.messageAt(3).value("itemId").toLongLong()).startsWith("J'apporte"));
        backend.selectRef("@3");
        QTRY_COMPARE(backend.currentRef(), QString("@3"));
        QCOMPARE(backend.firstUnreadRow(), -1);  // nothing unread: the newest
        backend.selectRef(ref);
        QTRY_COMPARE(backend.messageList().rowCount(), 5);

        backend.search("demain");
        QTRY_VERIFY(!backend.searchResults().isEmpty());
        const QVariantMap first = backend.searchResults().first().toMap();
        QVERIFY(first.value("text").toString().contains("demain", Qt::CaseInsensitive));
        QSignalSpy jumped(&backend, &Backend::jumpReady);
        backend.jumpTo(first.value("itemId").toLongLong());
        QTRY_COMPARE(jumped.size(), 1);
        QCOMPARE(backend.messageAt(jumped.first().first().toInt()).value("itemId").toLongLong(), first.value("itemId").toLongLong());
        // A result in an older page: the page is loaded, then shown.
        const int loaded = backend.messageList().rowCount();
        backend.search("réparé");
        QTRY_COMPARE(backend.searchResults().size(), 1);
        const qint64 older = backend.searchResults().first().toMap().value("itemId").toLongLong();
        backend.jumpTo(older);
        QTRY_COMPARE(jumped.size(), 2);
        QVERIFY(backend.messageList().rowCount() > loaded);
        QCOMPARE(backend.messageAt(jumped.last().first().toInt()).value("itemId").toLongLong(), older);
        backend.search("");
        QVERIFY(backend.searchResults().isEmpty());

        QVERIFY(!backend.currentMuted());
        backend.toggleMute();
        QTRY_VERIFY(backend.currentMuted());
        QVERIFY(core->commands().last().startsWith("/_settings " + ref + " "));
        QVERIFY(core->commands().last().contains("\"enableNtfs\":\"none\""));
        backend.toggleMute();
        QTRY_VERIFY(!backend.currentMuted());

        backend.markUnread();
        QTRY_VERIFY(core->commands().contains("/_unread chat " + ref + " on"));
        QTRY_COMPARE(backend.chats()->property("unreadTotal").toInt() > 0, true);

        const bool wasFavourite = backend.currentFavorite();
        backend.toggleFavorite();
        QTRY_COMPARE(backend.currentFavorite(), !wasFavourite);
        QCOMPARE(backend.currentRef(), ref);
        backend.toggleFavorite();
        QTRY_COMPARE(backend.currentFavorite(), wasFavourite);
    }

    void backendShowsPicturesAndOrdersFavourites() {
        QTemporaryDir dir;
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path());
        backend.start();
        QTRY_COMPARE(backend.messageList().rowCount(), 5);
        const QModelIndex alice = backend.chatList().index(backend.chatList().indexOf("@1"));
        QVERIFY(alice.data(ChatListModel::ImageRole).toString().startsWith("data:image/jpg;base64,"));
        const QModelIndex bruno = backend.chatList().index(backend.chatList().indexOf("@3"));
        QVERIFY(bruno.data(ChatListModel::ImageRole).toString().isEmpty());

        for (const QString ref : {"@1", "@3", "@4"}) {
            backend.selectRef(ref);
            QTRY_COMPARE(backend.currentRef(), ref);
            backend.toggleFavorite();
            QTRY_VERIFY(backend.currentFavorite());
        }
        // Newest first until the user orders them.
        QCOMPARE(backend.chatList().favorites(), QStringList({"@1", "@3", "@4"}));
        backend.moveFavorite("@4", -2);
        QCOMPARE(backend.chatList().favorites(), QStringList({"@4", "@1", "@3"}));
        QCOMPARE(backend.numbered().mid(0, 3), QStringList({"@4", "@1", "@3"}));
        backend.moveFavorite("@4", -1);  // already first
        backend.moveFavorite("@1", 9);   // as far down as it goes
        QCOMPARE(backend.chatList().favorites(), QStringList({"@4", "@3", "@1"}));
        QFile saved(dir.path() + "/favorites-order");
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll(), QByteArray("@4\n@3\n@1\n"));
        // A new message does not move a favourite out of its place.
        backend.selectRef("@1");
        backend.send("Encore un mot");
        QTest::qWait(100);
        QCOMPARE(backend.chatList().favorites(), QStringList({"@4", "@3", "@1"}));
    }

    void backendListsGroupMembers() {
        QTemporaryDir dir;
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path());
        backend.start();
        QTRY_COMPARE(backend.messageList().rowCount(), 5);
        backend.loadMembers();  // a contact has none
        QTest::qWait(50);
        QVERIFY(backend.members().isEmpty());
        backend.openNumbered(2);
        QTRY_COMPARE(backend.currentRef(), QString("#2"));
        backend.loadMembers();
        QTRY_COMPARE(backend.members().size(), 3);  // the one who left is not shown
        QCOMPARE(backend.members().first().toMap().value("name").toString(), QString("Chloé Durand"));  // admins first
        QCOMPARE(backend.members().at(1).toMap().value("contactRef").toString(), QString("@3"));
        QCOMPARE(backend.members().last().toMap().value("contactRef").toString(), QString());
    }

    void notesFilesAreDoneOnceStored() {
        auto item = [](const QString &protocol) {
            return QJsonObject{{"chatDir", QJsonObject{{"type", "localSnd"}}},
                               {"meta", QJsonObject{{"itemId", 8}, {"itemTs", "2026-12-23T10:00:00Z"}}},
                               {"content", QJsonObject{{"type", "sndMsgContent"}, {"msgContent", QJsonObject{{"type", "file"}, {"text", ""}}}}},
                               {"file", QJsonObject{{"fileId", 3}, {"fileName", "a.txt"}, {"fileSize", 4}, {"fileProtocol", protocol},
                                                    {"fileStatus", QJsonObject{{"type", "sndStored"}}}}}};
        };
        QCOMPARE(chatdata::messageFrom(item("local")).fileState, QString("sent"));
        QCOMPARE(chatdata::messageFrom(item("xftp")).fileState, QString("sending"));
    }

    void forwardedMessagesSaySo() {
        const QJsonObject item{{"chatDir", QJsonObject{{"type", "directRcv"}}},
                               {"meta", QJsonObject{{"itemId", 7}, {"itemTs", "2026-12-23T10:00:00Z"},
                                                    {"itemForwarded", QJsonObject{{"type", "contact"}, {"chatName", "Bruno"}, {"msgDir", "rcv"}}}}},
                               {"content", QJsonObject{{"type", "rcvMsgContent"}, {"msgContent", QJsonObject{{"type", "text"}, {"text", "Salut"}}}}}};
        QVERIFY(chatdata::messageFrom(item).forwarded);
        QJsonObject plain = item;
        QJsonObject meta = plain.value("meta").toObject();
        meta.remove("itemForwarded");
        plain.insert("meta", meta);
        QVERIFY(!chatdata::messageFrom(plain).forwarded);
    }

    void mutedChatsDoNotNotify() {
        auto info = [](const QString &mode) {
            return QJsonObject{{"type", "direct"}, {"contact", QJsonObject{{"chatSettings", QJsonObject{{"enableNtfs", mode}}}}}};
        };
        QVERIFY(chatdata::notifies(info("all"), false));
        QVERIFY(!chatdata::notifies(info("none"), true));
        QVERIFY(!chatdata::notifies(info("mentions"), false));
        QVERIFY(chatdata::notifies(info("mentions"), true));
        QVERIFY(chatdata::notifies(QJsonObject{{"type", "group"}}, false));
    }

    void switcherMatchesLoosely() {
        QVERIFY(SwitcherModel::score("chl", "Chloé Durand") >= 0);
        QVERIFY(SwitcherModel::score("chloe", "Chloé Durand") >= 0);
        QVERIFY(SwitcherModel::score("cd", "Chloé Durand") >= 0);
        QCOMPARE(SwitcherModel::score("xyz", "Chloé Durand"), -1);
        // A name that starts with what was typed beats one that only contains it.
        QVERIFY(SwitcherModel::score("bru", "Bruno Keller") > SwitcherModel::score("bru", "Atelier brun"));

        ChatListModel chats;
        QList<ChatEntry> entries;
        for (const QString &name : QStringList{"Alice Martin", "Bruno Keller", "Chloé Durand"}) {
            ChatEntry e;
            e.ref = "@" + name.left(1);
            e.name = name;
            e.time = QDateTime::currentDateTimeUtc();
            entries << e;
        }
        chats.reset(entries);
        SwitcherModel switcher;
        switcher.setSourceModel(&chats);
        switcher.setQuery("ke");
        QCOMPARE(switcher.rowCount(), 1);
        QCOMPARE(switcher.refAt(0), QString("@B"));
        switcher.setQuery("");
        QCOMPARE(switcher.rowCount(), 3);
    }

    void backendConnectsAndLoadsTheChats() {
        QTemporaryDir dir;
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path());
        backend.start();
        QTRY_COMPARE(backend.state(), QString("connected"));
        QCOMPARE(backend.hostName(), QString("Phone"));
        QTRY_COMPARE(backend.chatList().rowCount(), 5);
        // Most recent first, and the most recent opens.
        QCOMPARE(backend.chatList().at(0).name, QString("Alice Martin"));
        QTRY_COMPARE(backend.currentRef(), QString("@1"));
        // Six messages, one of them a hidden technical one.
        QTRY_COMPARE(backend.messageList().rowCount(), 5);
        // Opening it read its unread messages.
        QTRY_COMPARE(backend.chatList().at(0).unread, 0);
        QTRY_VERIFY(core->commands().contains("/_read chat @1"));
    }

    void backendKeepsTheOlderPages() {
        QTemporaryDir dir;
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path());
        backend.start();
        QTRY_COMPARE(backend.messageList().rowCount(), 5);
        backend.loadOlder();
        QTRY_COMPARE(backend.messageList().rowCount(), 7);
        // Away and back: the fresh page joins the older ones, without a reset.
        backend.selectRef("@3");
        QTRY_COMPARE(backend.messageList().rowCount(), 2);
        backend.selectRef("@1");
        QCOMPARE(backend.messageList().rowCount(), 7);
        QSignalSpy resets(&backend.messageList(), &QAbstractItemModel::modelReset);
        const auto asked = [&] { return core->commands().filter(QRegularExpression("^/_get chat @1 count=")).size(); };
        QTRY_VERIFY(asked() >= 2);
        QTest::qWait(200);
        QCOMPARE(backend.messageList().rowCount(), 7);
        QCOMPARE(resets.count(), 0);
    }

    void modelMergesInPlace() {
        const auto message = [](qint64 id, const QString &text) { Message m; m.itemId = id; m.text = text; return m; };
        const auto ids = [](const MessageModel &model) { QList<qint64> out; for (const Message &m : model.items()) out << m.itemId; return out; };
        MessageModel model;
        model.reset({message(1, "a"), message(2, "b"), message(4, "d"), message(5, "e")});
        QSignalSpy resets(&model, &QAbstractItemModel::modelReset);
        // One gone, one changed, one in the middle, one at the end.
        QVERIFY(model.merge({message(1, "a"), message(3, "c"), message(4, "D"), message(5, "e"), message(6, "f")}));
        QCOMPARE(ids(model), (QList<qint64>{1, 3, 4, 5, 6}));
        QCOMPARE(model.items().at(2).text, QString("D"));
        QVERIFY(!model.merge(model.items()));
        QCOMPARE(resets.count(), 0);
        // Nothing in common: afresh.
        QVERIFY(model.merge({message(50, "x")}));
        QCOMPARE(resets.count(), 1);
        // On its way, then known: in its place, or before what came meanwhile.
        model.upsert(message(kPendingBase, "p"));
        model.settle(kPendingBase, message(51, "p"));
        QCOMPARE(ids(model), (QList<qint64>{50, 51}));
        model.upsert(message(kPendingBase + 1, "q"));
        model.upsert(message(53, "r"));
        QCOMPARE(ids(model), (QList<qint64>{50, 51, 53, kPendingBase + 1}));
        model.settle(kPendingBase + 1, message(52, "q"));
        QCOMPARE(ids(model), (QList<qint64>{50, 51, 52, 53}));
    }

    void whatTheUserAsksGoesFirst() {
        auto core = std::make_shared<FakeCore>();
        CoreClient client(core);
        core->hold(true);
        client.send("/busy", 1);
        QTRY_COMPARE(core->commands().size(), 1);
        client.send("/later 1", 1, {}, CoreClient::Later);
        client.send("/later 2", 1, {}, CoreClient::Later);
        client.send("/now 1", 1);
        client.send("/now 2", 1);
        core->hold(false);
        QTRY_COMPARE(core->commands(), (QStringList{"/busy", "/now 1", "/now 2", "/later 1", "/later 2"}));
    }

    void aHungCoreDoesNotKeepTheAppAlive() {
        auto core = std::make_shared<FakeCore>();
        QElapsedTimer timer;
        {
            CoreClient client(core);
            core->hold(true);
            client.send("/stuck", 1);
            QTRY_COMPARE(core->commands().size(), 1);
            QVERIFY(!CoreClient::leftBehind());
            timer.start();
        }
        QVERIFY(timer.elapsed() < 6000);
        QVERIFY(CoreClient::leftBehind());
        core->hold(false);
    }

    void windowsShareOneSession() {
        QTemporaryDir dir;
        auto core = std::make_shared<FakeCore>();
        Backend first(core, dir.path());
        first.start();
        QTRY_COMPARE(first.messageList().rowCount(), 5);
        Backend *second = first.addView();
        second->setWindowOpen(true);
        QCOMPARE(second->state(), QString("connected"));
        second->selectRef("@3");
        QTRY_COMPARE(second->messageList().rowCount(), 2);
        QCOMPARE(first.currentRef(), QString("@1"));
        QCOMPARE(core->commands().filter("/start remote host").size(), 1);

        // Read where the user is: a message for the other window's chat waits there.
        first.setWindowActive(true);
        core->push(FakeCore::incomingText(3, "Bruno Keller", 9001, "Tu es là ?"));
        QTRY_COMPARE(second->messageList().rowCount(), 3);
        QCOMPARE(first.messageList().rowCount(), 5);
        QCOMPARE(first.chatList().at(0).unread, 1);
        first.setWindowActive(false);
        second->setWindowActive(true);
        QTRY_COMPARE(first.chatList().at(0).unread, 0);

        // The same chat in both: what one sends, the other shows, once.
        second->selectRef("@1");
        QTRY_COMPARE(second->messageList().rowCount(), 5);
        QVERIFY(first.send("des deux côtés"));
        QCOMPARE(second->messageList().items().last().text, QString("des deux côtés"));
        QTRY_VERIFY(!isPending(second->messageList().items().last().itemId));
        QTRY_VERIFY(!isPending(first.messageList().items().last().itemId));
        QTest::qWait(200);
        QCOMPARE(first.messageList().rowCount(), 6);
        QCOMPARE(second->messageList().rowCount(), 6);
        // Each reads back its older pages, answers and filters on its own.
        first.loadOlder();
        QTRY_COMPARE(first.messageList().rowCount(), 8);
        QCOMPARE(second->messageList().rowCount(), 6);
        second->loadOlder();
        QTRY_COMPARE(second->messageList().rowCount(), 8);
        first.replyTo(first.messageList().items().first().itemId);
        QCOMPARE(second->replyId(), 0);
        first.cancelCompose();
        second->setFilter("group");
        QCOMPARE(first.filter(), QString("all"));

        // Closed with a message on its way: the refusal shows in the window left.
        QSignalSpy here(&first, &Backend::sendFailed), gone(second, &Backend::sendFailed);
        core->hold(true, "/_send");
        core->refuse("/_send");
        QVERIFY(second->send("perdu"));
        second->setWindowOpen(false);
        core->hold(false);
        QTRY_COMPARE(here.count(), 1);
        QCOMPARE(gone.count(), 0);
        QCOMPARE(here.first().at(2).toString(), QString("perdu"));
    }

    void aSecondWindowOpensAndCloses() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Fonts fonts(dir.path(), "/bin/false");
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path() + "/data");
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fonts", &fonts);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *one = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(QTest::qWaitForWindowExposed(one));
        one->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(one));
        Windows windows(&engine, &backend, one);
        backend.start();
        QTRY_COMPARE(backend.messageList().rowCount(), 5);
        const auto shown = [] {
            QList<QQuickWindow *> list;
            for (QWindow *w : QGuiApplication::topLevelWindows())
                if (auto *quick = qobject_cast<QQuickWindow *>(w); quick && quick->isVisible() && quick->title().contains("Messages X"))
                    list << quick;
            return list;
        };
        QCOMPARE(shown().size(), 1);

        // Under the mouse, a header button takes its own color, then gives it back.
        for (const auto &[name, key] : {std::pair{"callButton", "green"}, {"listsButton", "magenta"}}) {
            auto *button = item(one->contentItem(), name);
            QTRY_VERIFY(button->isVisible());
            const auto fill = [button] { return button->property("background").value<QObject *>()->property("color").value<QColor>(); };
            QCOMPARE(fill().alpha(), 0);
            QTest::mouseMove(one, button->mapToScene(QPointF(button->width() / 2, button->height() / 2)).toPoint());
            QTRY_COMPARE(fill(), theme.colors().value(key).value<QColor>());
            QVERIFY(button->property("color").value<QColor>() != fill());
            QTest::mouseMove(one, QPoint(one->width() / 2, one->height() / 2));
            QTRY_COMPARE(fill().alpha(), 0);
        }

        // Ctrl+K, a name, Ctrl+Enter: a window for that chat, the first one unmoved.
        auto *switcher = one->findChild<QObject *>("switcher");
        QTest::keyClick(one, Qt::Key_K, Qt::ControlModifier);
        QTRY_VERIFY(switcher->property("opened").toBool());
        typeText(one, "brun");
        QTest::keyClick(one, Qt::Key_Return, Qt::ControlModifier);
        QTRY_COMPARE(shown().size(), 2);
        QQuickWindow *two = shown().at(0) == one ? shown().at(1) : shown().at(0);
        QTRY_COMPARE(two->title(), QString("Bruno Keller — Messages X"));
        QCOMPARE(one->title(), QString("Alice Martin — Messages X"));
        QVERIFY(QTest::qWaitForWindowActive(two));
        QCOMPARE(item(two->contentItem(), "sidebar")->width(), 64.0);
        QVERIFY(item(one->contentItem(), "sidebar")->width() > 200);
        auto *input = item(two->contentItem(), "input");
        QTRY_VERIFY(input->hasActiveFocus());
        typeText(two, "Bonjour");
        QTest::keyClick(two, Qt::Key_Return);
        QTRY_VERIFY(!core->commands().filter("/_send @3").isEmpty());
        // Unfolding it leaves the first window's list, and what is remembered, alone.
        QTest::keyClick(two, Qt::Key_B, Qt::ControlModifier);
        QTRY_VERIFY(item(two->contentItem(), "sidebar")->width() > 200);

        // Closed and asked for again, it comes back with what was typed.
        typeText(two, "brouillon");
        QTest::keyClick(two, Qt::Key_W, Qt::ControlModifier);
        QTRY_COMPARE(shown().size(), 1);
        QVERIFY(one->isVisible());
        backend.openWindow("@3");
        QTRY_COMPARE(shown().size(), 2);
        QVERIFY(two->isVisible());
        QCOMPARE(input->property("text").toString(), QString("brouillon"));

        // Ctrl+click in the list, and Ctrl+N, open others.
        one->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(one));
        QTRY_VERIFY(!switcher->property("visible").toBool());
        auto *list = item(one->contentItem(), "chatList");
        const QPoint second = list->mapToScene(QPointF(list->width() / 2, 0)).toPoint() + QPoint(0, 75);
        QTest::mouseClick(one, Qt::LeftButton, Qt::ControlModifier, second);
        QTRY_COMPARE(shown().size(), 3);
        QCOMPARE(backend.currentRef(), QString("@1"));
        one->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(one));
        QTest::keyClick(one, Qt::Key_N, Qt::ControlModifier);
        QTRY_COMPARE(shown().size(), 4);

        // The first window closes and the others go on.
        one->close();
        QTRY_COMPARE(shown().size(), 3);
        core->push(FakeCore::incomingText(3, "Bruno Keller", 9001, "Toujours là"));
        QTRY_VERIFY(!item(two->contentItem(), "messages")->property("count").isNull());
        QTRY_COMPARE(backend.chatList().at(0).preview, QString("Toujours là"));

        // The app started again gets its window from this one.
        const QString path = dir.path() + "/s";
        QVERIFY(!Windows::askRunning(path));
        QVERIFY(windows.listen(path));
        bool answered = false;
        QThread *other = QThread::create([&] { answered = Windows::askRunning(path); });
        other->start();
        QTRY_COMPARE(shown().size(), 4);
        QVERIFY(other->wait(3000));
        QVERIFY(answered);
        delete other;
        QCOMPARE(warnings, QStringList());
        QCOMPARE(core->commands().filter("/start remote host").size(), 1);
    }

    void comingBackToAWindowAsksThePhoneRarely() {
        QTemporaryDir dir;
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path());
        backend.setPhoneWatch(60000, 200);
        backend.start();
        QTRY_COMPARE(backend.messageList().rowCount(), 5);
        QTest::qWait(300);
        const auto comeBack = [&] {
            for (int i = 0; i < 5; ++i) {
                backend.setWindowActive(false);
                backend.setWindowActive(true);
            }
            QTest::qWait(200);
        };
        qsizetype asked = core->commands().size();
        comeBack();
        QCOMPARE(core->commands().size(), asked);
        // Notes written on the phone come with no event: those are asked for.
        backend.selectRef("*1");
        QTest::qWait(200);
        asked = core->commands().size();
        comeBack();
        QCOMPARE(core->commands().size(), asked + 5);
        // Back from a silence, the open chat is read again.
        backend.selectRef("@1");
        QTest::qWait(200);
        backend.setPhoneWatch(50, 200);
        core->hold(true, "/u");
        QTRY_VERIFY(!backend.answering());
        const auto reads = [&core] { return core->commands().filter("/_get chat @1 ").size(); };
        asked = reads();
        core->hold(false);
        QTRY_VERIFY(backend.answering());
        QTRY_COMPARE(reads(), asked + 1);
    }

    void theCodeIsHandedOutOnlyOverTailscale() {
        const auto code = [](const char *ip) { return QString("xrcp:/abc_-=@%1:45601#/?v=1&app=x").arg(ip); };
        QCOMPARE(Pickup::addressOf(code("100.64.0.9")), QHostAddress("100.64.0.9"));
        QVERIFY(Pickup::isTailscale(QHostAddress("100.127.255.1")));
        for (const char *other : {"100.128.0.1", "192.168.1.4", "127.0.0.1", "10.0.0.1", "::1"})
            QVERIFY2(!Pickup::isTailscale(QHostAddress(other)), other);
        // Off Tailscale the door stays shut.
        Pickup pickup;
        pickup.offer(code("127.0.0.1"));
        QVERIFY(!pickup.isListening());
        pickup.offer(QString());
        QVERIFY(!pickup.isListening());
        pickup.offer("not a code");
        QVERIFY(!pickup.isListening());
    }

    void aLockedScreenLetsThePhoneGo() {
        QTemporaryDir dir;
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path());
        backend.setHostWatch(5000, 50);
        backend.start();
        QTRY_COMPARE(backend.messageList().rowCount(), 5);
        const auto count = [&core](const char *what) { return core->commands().filter(what).size(); };
        backend.setLocked(true);
        QCOMPARE(backend.state(), QString("disconnected"));
        QTRY_COMPARE(count("/stop remote host 1"), 1);
        // Neither the phone's end, nor Ctrl+R, brings it back while locked.
        core->push(QJsonObject{{"result", QJsonObject{{"type", "remoteHostStopped"}, {"remoteHostId_", 1}}}});
        backend.reconnect();
        QTest::qWait(300);
        QCOMPARE(count("/start remote host"), 1);
        QCOMPARE(backend.state(), QString("disconnected"));
        backend.setLocked(false);
        QTRY_COMPARE(backend.state(), QString("connected"));
        QCOMPARE(count("/start remote host"), 2);
    }

    void theLockIsReadFromHyprland() {
        QTemporaryDir dir;
        const QString path = dir.path() + "/hypr";
        QLocalServer hyprland;
        QByteArray answer = "{\"locked\": false}";
        connect(&hyprland, &QLocalServer::newConnection, this, [&] {
            QLocalSocket *socket = hyprland.nextPendingConnection();
            connect(socket, &QLocalSocket::readyRead, socket, [&answer, socket] {
                if (socket->readAll() == "j/locked")
                    socket->write(answer);
                socket->disconnectFromServer();
            });
        });
        QVERIFY(hyprland.listen(path));
        LockWatch watch(path);
        QSignalSpy spy(&watch, &LockWatch::lockedChanged);
        watch.start(20);
        QTest::qWait(150);
        QCOMPARE(spy.count(), 0);
        answer = "{\"locked\": true}";
        QTRY_COMPARE(spy.count(), 1);
        QCOMPARE(spy.at(0).at(0).toBool(), true);
        answer = "unknown request";
        QTest::qWait(150);
        QCOMPARE(spy.count(), 1);
        answer = "{\"locked\": false}";
        QTRY_COMPARE(spy.count(), 2);
    }

    void aCodeThatNeverComesIsAskedAgain() {
        QTemporaryDir dir;
        auto core = std::make_shared<FakeCore>();
        core->hold(true, "/start remote host");
        Backend backend(core, dir.path());
        backend.setHostWatch(150, 50);
        backend.start();
        const auto starts = [&core] { return core->commands().filter("/start remote host").size(); };
        // It hangs once, then works.
        QTRY_COMPARE(starts(), 1);
        core->hold(false);
        QTRY_COMPARE(backend.state(), QString("connected"));
        // It hangs for good: three tries, then the reason; Ctrl+R starts over.
        const auto before = starts();
        core->hold(true, "/start remote host");
        core->push(QJsonObject{{"result", QJsonObject{{"type", "remoteHostStopped"}, {"remoteHostId_", 1}}}});
        QTRY_COMPARE(backend.state(), QString("disconnected"));
        QTRY_COMPARE(backend.state(), QString("error"));
        QCOMPARE(starts(), before + 3);
        QVERIFY(backend.errorText().contains("does not answer"));
        QTest::qWait(400);
        QCOMPARE(starts(), before + 3);
        core->hold(false);
        backend.reconnect();
        QTRY_COMPARE(backend.state(), QString("connected"));
        QCOMPARE(backend.chatList().rowCount(), 5);
    }

    void theLogTellsWhatHappenedButNoMessage() {
        QCOMPARE(Log::brief("/_send @3 live=off ttl=default sign=off json [{\"text\":\"secret\"}]"), QString("/_send @3 live=off ttl=default sign=off …"));
        QCOMPARE(Log::brief("/_get chat @1 count=50 search=mon secret"), QString("/_get chat @1 count=50 …"));
        QCOMPARE(Log::brief("/store remote file 1 encrypt=off /home/moi/secret.pdf"), QString("/store remote file 1 encrypt=off …"));
        QCOMPARE(Log::brief("/start remote host 1 multicast=off addr=100.64.0.1 iface=\"x\" port=45601"), QString("/start remote host 1 multicast=off …"));
        QCOMPARE(Log::outcome({{"error", QJsonObject{{"type", "error"}, {"errorType", QJsonObject{{"type", "commandError"}, {"message", "secret"}}}}}}),
                 QString("error error/commandError"));
        QTemporaryDir dir;
        const QString path = dir.path() + "/state/log";
        QVERIFY(Log::open(path));
        const auto read = [&path] {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
        };
        {
            auto core = std::make_shared<FakeCore>();
            Backend backend(core, dir.path() + "/data");
            backend.start();
            QTRY_COMPARE(backend.messageList().rowCount(), 5);
            QVERIFY(backend.send("motsecret"));
            core->push(FakeCore::incomingText(3, "Bruno Keller", 9001, "motsecret"));
            backend.search("motsecret");
            QTRY_VERIFY(!core->commands().filter("search=motsecret").isEmpty());
            QTest::qWait(200);
            backend.logHealth();
        }
        const QString log = read();
        for (const char *expected : {"/_send @1", "← ok in", "connected", "newChatItems", "health", " MB"})
            QVERIFY2(log.contains(expected), expected);
        for (const char *hidden : {"motsecret", "Bruno", "Keller", "Alice"})
            QVERIFY2(!log.contains(hidden), hidden);
        QCOMPARE(QFile::permissions(path) & (QFile::ReadGroup | QFile::ReadOther), QFile::Permissions());
        Log::close();
        // Past its size it turns over, and only two old ones stay.
        QVERIFY(Log::open(path, 200));
        for (int i = 0; i < 40; ++i)
            Log::line("test", QString("line %1").arg(i));
        Log::close();
        QVERIFY(QFileInfo(path).size() <= 260);
        QCOMPARE(QDir(dir.path() + "/state").entryList(QDir::Files).size(), 3);
    }

    void anAgentAnsweringBlinks() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Fonts fonts(dir.path(), "/bin/false");
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path() + "/data");
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fonts", &fonts);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        backend.start();
        QTRY_COMPARE(backend.messageList().rowCount(), 5);
        backend.selectRef("@4");
        auto *line = item(window->contentItem(), "answering");
        QVERIFY(!line->isVisible());
        const auto sign = [&](qint64 id, bool on) {
            core->push(FakeCore::incomingText(4, "Chloé Durand", id, QStringLiteral("⚙️ MX-E {\"type\":\"occupe\",\"occupe\":%1}").arg(on ? "true" : "false")));
        };
        sign(7001, true);
        QTRY_VERIFY(line->isVisible());
        QTRY_VERIFY(!window->property("blink").toBool());
        QTRY_VERIFY(window->property("blink").toBool());
        QVERIFY(line->isVisible());
        // Only in that agent's chat.
        backend.selectRef("@1");
        QTRY_VERIFY(!line->isVisible());
        backend.selectRef("@4");
        QTRY_VERIFY(line->isVisible());
        sign(7003, false);
        QTRY_VERIFY(!line->isVisible());
        QVERIFY(window->property("blink").toBool());
        // An older sign that comes late changes nothing.
        sign(7002, true);
        QTest::qWait(200);
        QVERIFY(!line->isVisible());
        // The phone leaves before the end: nothing blinks for ever.
        sign(7004, true);
        QTRY_VERIFY(line->isVisible());
        core->hold(true, "/start remote host");
        core->push(QJsonObject{{"result", QJsonObject{{"type", "remoteHostStopped"}, {"remoteHostId_", 1}}}});
        QTRY_VERIFY(backend.busyAgents().isEmpty());
        core->hold(false);
    }

    void aPhoneThatStopsAnsweringShows() {
        QTemporaryDir dir;
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path());
        backend.setPhoneWatch(50, 200);
        backend.start();
        QTRY_COMPARE(backend.messageList().rowCount(), 5);
        QTest::qWait(400);
        QVERIFY(backend.answering());
        // Back by itself: the same session goes on.
        core->hold(true, "/u");
        QTRY_VERIFY(!backend.answering());
        QCOMPARE(backend.state(), QString("connected"));
        core->hold(false);
        QTRY_VERIFY(backend.answering());
        // Gone for good, with a message on its way that holds up every other command.
        QSignalSpy failed(&backend, &Backend::sendFailed);
        core->hold(true, "/_send ");
        QVERIFY(backend.send("perdu"));
        QTRY_VERIFY(!backend.answering());
        const auto starts = [&core] { return core->commands().filter("/start remote host").size(); };
        QCOMPARE(starts(), 1);
        backend.reconnect();
        QCOMPARE(failed.count(), 1);
        QCOMPARE(failed.first().at(2).toString(), QString("perdu"));
        QTRY_COMPARE(starts(), 2);
        QTRY_COMPARE(backend.state(), QString("connected"));
        QVERIFY(backend.answering());
        QCOMPARE(backend.chatList().rowCount(), 5);
        // The old command's late answer changes nothing.
        core->hold(false);
        QTest::qWait(300);
        QCOMPARE(failed.count(), 1);
        QCOMPARE(backend.messageList().rowCount(), 5);
        QVERIFY(backend.answering());
        // Answering, there is nothing to reconnect.
        backend.reconnect();
        QTest::qWait(100);
        QCOMPARE(starts(), 2);
    }

    void aFileOnItsWayHoldsNothingUp() {
        QTemporaryDir dir;
        QFile file(dir.path() + "/gros.bin");
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("x");
        file.close();
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path() + "/data");
        backend.start();
        QTRY_COMPARE(backend.messageList().rowCount(), 5);
        const qint64 first = backend.messageList().items().first().itemId;
        const qint64 second = backend.messageList().items().at(1).itemId;
        core->hold(true, "/store remote file");
        backend.replyTo(first);
        backend.sendFiles({file.fileName()});
        QCOMPARE(backend.replyId(), 0);
        QTRY_VERIFY(!core->commands().filter("/store remote file").isEmpty());
        // Messages go out meanwhile, and an answer begun since stays the text's own.
        QVERIFY(backend.send("pendant ce temps"));
        QTRY_VERIFY(!isPending(backend.messageList().items().last().itemId));
        backend.replyTo(second);
        core->hold(false);
        QTRY_COMPARE(core->commands().filter("fileSource").size(), 1);
        QVERIFY(core->commands().filter("fileSource").first().contains(QString("\"quotedItemId\":%1").arg(first)));
        QCOMPARE(backend.replyId(), second);
    }

    void aRefusedAnswerKeepsItsQuote() {
        QTemporaryDir dir;
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path());
        backend.start();
        QTRY_COMPARE(backend.messageList().rowCount(), 5);
        const qint64 first = backend.messageList().items().first().itemId;
        QSignalSpy failed(&backend, &Backend::sendFailed);
        core->refuse("/_send ");
        backend.replyTo(first);
        QVERIFY(backend.send("Oui"));
        QCOMPARE(backend.replyId(), 0);
        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(backend.replyId(), first);
        // In a chat left meanwhile, it waits there.
        core->hold(true);
        QVERIFY(backend.send("Oui"));
        backend.selectRef("@3");
        core->hold(false);
        QTRY_COMPARE(failed.count(), 2);
        QCOMPARE(backend.replyId(), 0);
        backend.selectRef("@1");
        QCOMPARE(backend.replyId(), first);
        QVERIFY(!backend.replyText().isEmpty());
    }

    void sentMessagesShowAtOnce() {
        QTemporaryDir dir;
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path());
        backend.start();
        QTRY_COMPARE(backend.messageList().rowCount(), 5);
        QTest::qWait(200);
        core->hold(true);
        QVERIFY(backend.send("un"));
        QVERIFY(backend.send("deux"));
        QCOMPARE(backend.messageList().rowCount(), 7);
        const Message last = backend.messageList().items().last();
        QCOMPARE(last.text, QString("deux"));
        QCOMPARE(last.status, QString("pending"));
        // Nothing can be asked of the phone about a message it does not have.
        backend.replyTo(last.itemId);
        QCOMPARE(backend.replyId(), 0);
        // Still there after a look at another chat.
        backend.selectRef("@3");
        backend.selectRef("@1");
        QCOMPARE(backend.messageList().rowCount(), 7);
        core->hold(false);
        QTRY_VERIFY(!isPending(backend.messageList().items().last().itemId));
        QTest::qWait(200);
        QCOMPARE(backend.messageList().rowCount(), 7);
        QCOMPARE(backend.messageList().items().at(5).text, QString("un"));
        QCOMPARE(backend.messageList().items().at(6).text, QString("deux"));

        // Refused: the line goes, and the text comes back with its chat's name.
        QSignalSpy failed(&backend, &Backend::sendFailed);
        core->hold(true);
        core->refuse("/_send ");
        QVERIFY(backend.send("perdu"));
        backend.selectRef("@3");
        core->hold(false);
        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(failed.first().at(0).toString(), QString("@1"));
        QCOMPARE(failed.first().at(2).toString(), QString("perdu"));
        backend.selectRef("@1");
        QCOMPARE(backend.messageList().rowCount(), 7);
    }

    void backendSwitchesFromTheCache() {
        QTemporaryDir dir;
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path());
        backend.start();
        QTRY_COMPARE(backend.messageList().rowCount(), 5);
        backend.nextChat(1);
        QTRY_COMPARE(backend.messageList().rowCount(), 2);
        // Back to the first: its messages are there at once, before any reply.
        backend.nextChat(-1);
        QCOMPARE(backend.currentRef(), QString("@1"));
        QCOMPARE(backend.messageList().rowCount(), 5);
        QVERIFY(!backend.loading());
        // Wrapping around goes to the last chat.
        backend.nextChat(-1);
        QCOMPARE(backend.currentIndex(), 4);
    }

    void backendSendsAndReceives() {
        QTemporaryDir dir;
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path());
        backend.start();
        QTRY_COMPARE(backend.messageList().rowCount(), 5);

        QVERIFY(backend.send("  Salut  "));
        QTRY_COMPARE(backend.messageList().rowCount(), 6);
        QCOMPARE(backend.messageList().items().last().text, QString("Salut"));
        QVERIFY(backend.messageList().items().last().sent);
        QVERIFY(!backend.send("   "));
        QTRY_VERIFY(!isPending(backend.messageList().items().last().itemId));

        // A message in another chat moves it to the top, unread.
        core->push(FakeCore::incomingText(3, "Bruno Keller", 9001, "Devis signé"));
        QTRY_COMPARE(backend.chatList().at(0).ref, QString("@3"));
        QCOMPARE(backend.chatList().at(0).unread, 1);
        QCOMPARE(backend.chatList().at(0).preview, QString("Devis signé"));
        QCOMPARE(backend.currentRef(), QString("@1"));
        QVERIFY(backend.nextUnread());
        QCOMPARE(backend.currentRef(), QString("@3"));

        // One in the open chat, window in front: shown and read at once.
        core->push(FakeCore::incomingText(3, "Bruno Keller", 9002, "Merci"));
        QTRY_COMPARE(backend.messageList().items().last().text, QString("Merci"));
        QCOMPARE(backend.chatList().at(0).unread, 0);

        // With the window in the back it waits, unread, until it comes back.
        backend.setWindowActive(false);
        core->push(FakeCore::incomingText(3, "Bruno Keller", 9003, "À demain"));
        QTRY_COMPARE(backend.chatList().at(0).unread, 1);
        backend.setWindowActive(true);
        QCOMPARE(backend.chatList().at(0).unread, 0);
    }

    void backendFiltersAndNumbersTheChats() {
        QTemporaryDir dir;
        Backend backend(std::make_shared<FakeCore>(), dir.path());
        backend.start();
        QTRY_COMPARE(backend.currentRef(), QString("@1"));
        // I … X go to the chats in the pane's order, notes aside.
        QTRY_COMPARE(backend.numbered().size(), 4);
        QCOMPARE(backend.numbered().first(), QString("@1"));
        backend.openNumbered(2);
        QCOMPARE(backend.currentRef(), QString("#2"));

        // Groups only: the group stays, and so does nothing else.
        backend.setFilter("group");
        auto *visible = qobject_cast<QAbstractItemModel *>(backend.visibleChats());
        QCOMPARE(visible->rowCount(), 1);
        // Contacts: the open group still shows, so it never vanishes under the cursor.
        backend.setFilter("direct");
        QCOMPARE(visible->rowCount(), 5);
        backend.selectRef("@3");
        QCOMPARE(visible->rowCount(), 4);
        backend.cycleFilter();
        QCOMPARE(backend.filter(), QString("group"));
    }

    void backendKeepsTheLists() {
        QTemporaryDir dir;
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path());
        backend.start();
        QTRY_COMPARE(backend.tags().size(), 1);
        QCOMPARE(backend.currentTags(), QVariantList{1});
        // The list filters, and Ctrl+G reaches it after the fixed filters.
        backend.setFilter("unread");
        backend.cycleFilter();
        QCOMPARE(backend.filter(), QString("tag:1"));
        backend.selectRef("@3");
        auto *visible = qobject_cast<QAbstractItemModel *>(backend.visibleChats());
        backend.selectRef("@1");
        QTRY_COMPARE(visible->rowCount(), 1);

        // A new list takes the open chat with it.
        backend.createTag("Vélo");
        QTRY_COMPARE(backend.tags().size(), 2);
        QTRY_VERIFY(core->commands().contains("/_tags @1 1,2"));
        QTRY_COMPARE(backend.currentTags().size(), 2);
        backend.setChatTag(1, false);
        QTRY_COMPARE(backend.currentTags(), QVariantList{2});
    }

    void backendAnswersAndReacts() {
        QTemporaryDir dir;
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path());
        backend.start();
        QTRY_COMPARE(backend.messageList().rowCount(), 5);
        const qint64 first = backend.messageList().items().first().itemId;

        backend.replyTo(first);
        QCOMPARE(backend.replyId(), first);
        QVERIFY(!backend.replyText().isEmpty());
        QVERIFY(backend.send("Oui"));
        QCOMPARE(backend.replyId(), 0);
        QTRY_VERIFY(std::any_of(core->commands().cbegin(), core->commands().cend(), [&](const QString &c) {
            return c.startsWith("/_send @1") && c.contains(QString("\"quotedItemId\":%1").arg(first));
        }));

        backend.react(first, "👍");
        QTRY_VERIFY(core->commands().contains(QString("/_reaction @1 %1 on {\"emoji\":\"👍\",\"type\":\"emoji\"}").arg(first)));
        QTRY_COMPARE(backend.messageList().items().first().reactions.size(), 1);
        QVERIFY(backend.messageList().items().first().reactions.first().toMap().value("mine").toBool());

        backend.copyText("copié");
        QCOMPARE(QGuiApplication::clipboard()->text(), QString("copié"));
        QCOMPARE(backend.messageAt(0).value("itemId").toLongLong(), first);
    }

    void backendKnowsTheAgents() {
        QTemporaryDir dir;
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path());
        // An ecoute-reunion that fails: no meeting in the room to send.
        const QString ecoute = dir.path() + "/ecoute";
        QVERIFY(write(ecoute, "#!/bin/sh\nexit 1\n"));
        QFile::setPermissions(ecoute, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        backend.setEcouteCommand(ecoute);
        backend.start();
        QTRY_COMPARE(backend.currentRef(), QString("@1"));

        // A hidden MX-E message makes the contact an agent, busy here.
        core->push(FakeCore::incomingText(4, "Chloé Durand", 7001, QStringLiteral("⚙️ MX-E {\"type\":\"occupe\",\"occupe\":true}")));
        QTRY_VERIFY(backend.agents().contains("@4"));
        QVERIFY(backend.busyAgents().contains("@4"));
        // It never shows, and leaves the chat once read.
        QTRY_VERIFY(core->commands().contains("/_delete item @4 7001 internal"));
        QCOMPARE(backend.chatList().at(0).ref, QString("@1"));

        backend.selectRef("@4");
        backend.toggleAgentCall();
        QTRY_VERIFY(std::any_of(core->commands().cbegin(), core->commands().cend(), [](const QString &c) {
            return c.startsWith("/_send @4") && c.contains(QStringLiteral("⚙️ MX-A {\\\"action\\\":\\\"suivre\\\"}"));
        }));
        QVERIFY(backend.agentCallPending());
        core->push(FakeCore::incomingText(4, "Chloé Durand", 7002, QStringLiteral("⚙️ MX-E {\"type\":\"ecoute\",\"appel\":true,\"suit\":true}")));
        QTRY_VERIFY(backend.followingAgents().contains("@4"));
        QVERIFY(!backend.agentCallPending());

        // Known from the start next time.
        Backend again(std::make_shared<FakeCore>(), dir.path());
        QVERIFY(again.agents().contains("@4"));
    }


    void callServerServesThePageAndTalks() {
        QTemporaryDir dir;
        QDir().mkpath(dir.path() + "/desktop");
        QVERIFY(write(dir.path() + "/desktop/call.html", "<html>call</html>"));
        QVERIFY(write(dir.path() + "/call.js", "// js"));
        QVERIFY(write(dir.path() + "/../secret.txt", "no"));
        CallServer server(dir.path());
        QVERIFY(server.start(0));
        const QString token = server.token();
        QVERIFY(token.size() >= 40);

        auto get = [&](const QByteArray &path, const QByteArray &headers = {}) {
            QTcpSocket socket;
            socket.connectToHost(QHostAddress::LocalHost, server.port());
            if (!socket.waitForConnected(2000))
                return QByteArray();
            socket.write("GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\n" + headers + "\r\n");
            QByteArray answer;
            QElapsedTimer t;
            t.start();
            while (t.elapsed() < 2000 && socket.state() == QAbstractSocket::ConnectedState) {
                QCoreApplication::processEvents();
                socket.waitForReadyRead(50);
                answer += socket.readAll();
            }
            return answer + socket.readAll();
        };
        QVERIFY(get("/simplex/call/?token=" + token.toLatin1()).contains("<html>call</html>"));
        QVERIFY(get("/simplex/call/?token=wrong").startsWith("HTTP/1.1 401"));
        QVERIFY(get("/call.js").contains("// js"));
        QVERIFY(get("/../secret.txt").startsWith("HTTP/1.1 404"));

        // The page's WebSocket, refused without the token.
        const QByteArray upgrade = "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n";
        QVERIFY(get("/?token=nope", upgrade).startsWith("HTTP/1.1 401"));

        QTcpSocket socket;
        socket.connectToHost(QHostAddress::LocalHost, server.port());
        QVERIFY(socket.waitForConnected(2000));
        QSignalSpy connected(&server, &CallServer::pageConnected);
        QSignalSpy received(&server, &CallServer::messageReceived);
        socket.write("GET /?token=" + token.toLatin1() + " HTTP/1.1\r\nHost: 127.0.0.1\r\n" + upgrade + "\r\n");
        QTRY_COMPARE(connected.size(), 1);
        QByteArray head;
        while (!head.contains("\r\n\r\n")) {
            if (socket.bytesAvailable() == 0 && !socket.waitForReadyRead(1000))
                break;
            head += socket.read(1);
        }
        QVERIFY(head.startsWith("HTTP/1.1 101"));
        // The RFC's own example key and answer.
        QVERIFY2(head.contains("Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo="), head.constData());

        // An SDP is longer than 125 bytes: a 16-bit length, masked, in one frame.
        const QByteArray offer = QJsonDocument(QJsonObject{{"resp", QJsonObject{{"type", "offer"}, {"offer", QString(600, 'v')}}}}).toJson(QJsonDocument::Compact);
        socket.write(ws::frame(offer));
        QTRY_COMPARE(received.size(), 1);
        QCOMPARE(received.first().first().toJsonObject().value("resp").toObject().value("offer").toString().size(), 600);

        // Ping is answered with pong.
        socket.write(ws::frame("hi", 0x9));
        quint8 opcode = 0;
        QCOMPARE(ws::readFrame(socket, &opcode), QByteArray("hi"));
        QCOMPARE(opcode, quint8(0xA));

        // To the page: unmasked text, long ones with an extended length.
        server.send({{"command", QJsonObject{{"type", "ice"}, {"iceCandidates", QString(300, 'c')}}}});
        const QJsonObject back = QJsonDocument::fromJson(ws::readFrame(socket, &opcode)).object();
        QCOMPARE(opcode, quint8(0x1));
        QCOMPARE(back.value("command").toObject().value("iceCandidates").toString().size(), 300);

        // Closing the page is the end of the call.
        QSignalSpy closed(&server, &CallServer::pageClosed);
        socket.write(ws::frame(QByteArray::fromHex("03e8"), 0x8));
        QTRY_COMPARE(closed.size(), 1);
    }

    void callsBridgeThePageAndThePhone() {
        // The page's files already unpacked for a "fake" install, so nothing is extracted.
        QTemporaryDir dir;
        QDir().mkpath(dir.path() + "/cache/www-fake/assets/www/desktop");
        QVERIFY(write(dir.path() + "/cache/www-fake/assets/www/desktop/call.html", "<html></html>"));
        QStringList sent;
        Calls calls([&](const QString &command, std::function<void(const QJsonObject &)> reply) {
            sent << command;
            if (reply)
                reply(QJsonObject{{"result", QJsonObject{{"type", "cmdOk"}}}});
        }, dir.path() + "/cache");
        calls.setPageSource(dir.path() + "/fake.jar");
        calls.setBrowser({});

        // Outgoing: the page first says what it can do, then the invitation goes.
        calls.start("@4", "Chloé Durand", "video");
        QCOMPARE(calls.state(), QString("starting"));
        QTRY_VERIFY(calls.server() && calls.server()->listening());
        QVERIFY(calls.camera());
        calls.onPage({{"resp", QJsonObject{{"type", "capabilities"}, {"capabilities", QJsonObject{{"encryption", true}}}}}});
        QCOMPARE(sent.last(), QString("/_call invite @4 {\"capabilities\":{\"encryption\":true},\"media\":\"video\"}"));
        QCOMPARE(calls.state(), QString("ringing"));

        // The contact's offer goes to the page; the page's answer goes back.
        const QJsonObject contact{{"contactId", 4}, {"localDisplayName", "Chloé Durand"}};
        calls.onEvent({{"type", "callOffer"}, {"contact", contact}, {"sharedKey", "key"},
                       {"callType", QJsonObject{{"media", "video"}}},
                       {"offer", QJsonObject{{"rtcSession", "sdp-offer"}, {"rtcIceCandidates", "ice-1"}}}});
        QCOMPARE(calls.state(), QString("connecting"));
        calls.onPage({{"resp", QJsonObject{{"type", "answer"}, {"answer", "sdp-answer"}, {"iceCandidates", "ice-2"}}}});
        QCOMPARE(sent.last(), QString("/_call answer @4 {\"rtcIceCandidates\":\"ice-2\",\"rtcSession\":\"sdp-answer\"}"));
        calls.onPage({{"resp", QJsonObject{{"type", "ice"}, {"iceCandidates", "ice-3"}}}});
        QCOMPARE(sent.last(), QString("/_call extra @4 {\"rtcIceCandidates\":\"ice-3\"}"));
        calls.onPage({{"resp", QJsonObject{{"type", "connection"}, {"state", QJsonObject{{"connectionState", "connected"}}}}}});
        QCOMPARE(sent.last(), QString("/_call status @4 connected"));
        QCOMPARE(calls.state(), QString("connected"));
        QVERIFY(calls.encrypted());
        // Media switches are confirmed by the page.
        calls.onPage({{"resp", QJsonObject{{"type", "ok"}}}, {"command", QJsonObject{{"type", "media"}, {"source", "camera"}, {"enable", false}}}});
        QVERIFY(!calls.camera());
        // Another contact's events change nothing.
        calls.onEvent({{"type", "callEnded"}, {"contact", QJsonObject{{"contactId", 9}}}});
        QCOMPARE(calls.state(), QString("connected"));
        calls.end();
        QCOMPARE(sent.last(), QString("/_call end @4"));
        QCOMPARE(calls.state(), QString());

        // Incoming: ringing here, then the page starts with the shared key and offers.
        QSignalSpy incoming(&calls, &Calls::incoming);
        calls.onEvent({{"type", "callInvitation"},
                       {"callInvitation", QJsonObject{{"contact", QJsonObject{{"contactId", 1}, {"profile", QJsonObject{{"displayName", "Alice Martin"}}}}},
                                                      {"callType", QJsonObject{{"media", "audio"}}}, {"sharedKey", "k2"}}}});
        QCOMPARE(incoming.size(), 1);
        QCOMPARE(calls.state(), QString("incoming"));
        QCOMPARE(calls.name(), QString("Alice Martin"));
        calls.accept();
        QCOMPARE(calls.state(), QString("starting"));
        calls.onPage({{"resp", QJsonObject{{"type", "offer"}, {"offer", "o"}, {"iceCandidates", "i"}, {"capabilities", QJsonObject{{"encryption", true}}}}}});
        QVERIFY(sent.last().startsWith("/_call offer @1 {\"callType\":{\"capabilities\":{\"encryption\":true},\"media\":\"audio\"},\"rtcSession\":"));
        // A second call while in one is turned down.
        auto invitation = [](int contactId, const QString &media) {
            const QJsonObject invite{{"contact", QJsonObject{{"contactId", contactId}}},
                                     {"callType", QJsonObject{{"media", media}}}};
            return QJsonObject{{"type", "callInvitation"}, {"callInvitation", invite}};
        };
        calls.onEvent(invitation(3, "audio"));
        QCOMPARE(sent.last(), QString("/_call reject @3"));
        // The contact hangs up.
        calls.onEvent({{"type", "callEnded"}, {"contact", QJsonObject{{"contactId", 1}}}});
        QCOMPARE(calls.state(), QString());

        // Declining.
        calls.onEvent(invitation(1, "video"));
        calls.reject();
        QCOMPARE(sent.last(), QString("/_call reject @1"));
        QCOMPARE(calls.state(), QString());
    }

    void callPageRunsInAHeadlessBrowser() {
        // The real page from the SimpleX install, in a headless Chromium with fake
        // devices: it must load, connect, and answer the first steps of a call.
        // Skipped where there is no SimpleX desktop app or no Chromium.
        const QString jar = CallServer::jarBeside(SimplexCore::defaultLibraryPath());
        const QString chromium = QStandardPaths::findExecutable("chromium");
        // Opt-in: the page reaches SimpleX's STUN/TURN servers.
        if (!qEnvironmentVariableIsSet("MXCHAT_BROWSER_TESTS"))
            QSKIP("set MXCHAT_BROWSER_TESTS=1 to run the call page in headless Chromium");
        if (jar.isEmpty() || chromium.isEmpty())
            QFAIL("needs a SimpleX desktop install and Chromium");
        QTemporaryDir dir;
        QList<QJsonObject> page;
        QStringList sent;
        Calls calls([&](const QString &command, std::function<void(const QJsonObject &)> reply) {
            sent << command;
            if (reply)
                reply(QJsonObject{{"result", QJsonObject{{"type", "cmdOk"}}}});
        }, dir.path() + "/cache");
        calls.setPageSource(jar);
        calls.setOwnBrowser(true);
        calls.setBrowser({chromium, "--headless=new", "--no-sandbox", "--use-fake-device-for-media-stream",
                          "--use-fake-ui-for-media-stream", "--user-data-dir=" + dir.path() + "/profile",
                          "--no-first-run", "--disable-gpu"});
        calls.start("@4", "Chloé Durand", "audio");
        // The page answers "capabilities": the invitation goes to the contact.
        QTRY_VERIFY_WITH_TIMEOUT(calls.server() && calls.server()->connected(), 20000);
        QTRY_VERIFY_WITH_TIMEOUT(!sent.isEmpty() && sent.first().startsWith("/_call invite @4 {\"capabilities\":{\"encryption\":"), 20000);
        QCOMPARE(calls.state(), QString("ringing"));
        // Pretend the contact sent an offer the page can't use: it says so, and the
        // call is still in hand. A real SDP needs a second page; the next test does that.
        calls.end();
        QCOMPARE(sent.last(), QString("/_call end @4"));
        // The browser leaves once its socket closes.
        QTest::qWait(1000);
    }

    void callPagesTalkToEachOther() {
        // Two real pages in two headless Chromiums, bridged as the phone would:
        // the caller's offer reaches the callee, the answer comes back, and both
        // connect over WebRTC on this machine, with fake sound.
        const QString jar = CallServer::jarBeside(SimplexCore::defaultLibraryPath());
        const QString chromium = QStandardPaths::findExecutable("chromium");
        // Opt-in: the page reaches SimpleX's STUN/TURN servers.
        if (!qEnvironmentVariableIsSet("MXCHAT_BROWSER_TESTS"))
            QSKIP("set MXCHAT_BROWSER_TESTS=1 to run the call page in headless Chromium");
        if (jar.isEmpty() || chromium.isEmpty())
            QFAIL("needs a SimpleX desktop install and Chromium");
        QTemporaryDir dir;
        auto browser = [&](const QString &profile) {
            return QStringList{chromium, "--headless=new", "--no-sandbox", "--use-fake-device-for-media-stream",
                               "--use-fake-ui-for-media-stream", "--user-data-dir=" + dir.path() + "/" + profile,
                               "--no-first-run", "--disable-gpu"};
        };
        Calls *a = nullptr;
        Calls *b = nullptr;
        // Each side's /_call commands become the other side's core events.
        auto relay = [&](Calls *&to) {
            return [&to](const QString &command, std::function<void(const QJsonObject &)> reply) {
                if (reply)
                    reply(QJsonObject{{"result", QJsonObject{{"type", "cmdOk"}}}});
                const QStringList parts = command.split(' ');
                const QString verb = parts.value(1);
                const QJsonObject body = QJsonDocument::fromJson(command.section(' ', 3).toUtf8()).object();
                const QJsonObject contact{{"contactId", 1}, {"localDisplayName", "Other"}};
                QJsonObject event;
                if (verb == "invite")
                    event = {{"type", "callInvitation"}, {"callInvitation", QJsonObject{{"contact", contact}, {"callType", body}, {"sharedKey", "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="}}}};
                else if (verb == "offer")
                    event = {{"type", "callOffer"}, {"contact", contact}, {"callType", body.value("callType")}, {"offer", body.value("rtcSession")}, {"sharedKey", "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="}};
                else if (verb == "answer")
                    event = {{"type", "callAnswer"}, {"contact", contact}, {"answer", body}};
                else if (verb == "extra")
                    event = {{"type", "callExtraInfo"}, {"contact", contact}, {"extraInfo", body}};
                else if (verb == "end" || verb == "reject")
                    event = {{"type", "callEnded"}, {"contact", contact}};
                if (!event.isEmpty())
                    QTimer::singleShot(0, to, [&to, event] { to->onEvent(event); });
            };
        };
        Calls caller(relay(b), dir.path() + "/cache");
        Calls callee(relay(a), dir.path() + "/cache");
        a = &caller;
        b = &callee;
        caller.setPageSource(jar);
        callee.setPageSource(jar);
        caller.setBrowser(browser("a"));
        callee.setBrowser(browser("b"));
        caller.setOwnBrowser(true);
        callee.setOwnBrowser(true);

        caller.start("@1", "Other", "audio");
        QTRY_COMPARE_WITH_TIMEOUT(callee.state(), QString("incoming"), 20000);
        callee.accept();
        QTRY_COMPARE_WITH_TIMEOUT(caller.state(), QString("connected"), 30000);
        QTRY_COMPARE_WITH_TIMEOUT(callee.state(), QString("connected"), 10000);
        QVERIFY(caller.encrypted());
        // The camera turns on during an audio call, as the page confirms.
        QVERIFY(!caller.camera());
        caller.toggleCamera();
        QTRY_VERIFY_WITH_TIMEOUT(caller.camera(), 10000);
        caller.toggleMic();
        QTRY_VERIFY_WITH_TIMEOUT(!caller.mic(), 10000);
        caller.end();
        QTRY_COMPARE_WITH_TIMEOUT(callee.state(), QString(), 5000);
        QTest::qWait(1000);
    }

    void backendSendsAndOpensFiles() {
        QTemporaryDir dir;
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path() + "/data");
        QList<QUrl> opened;
        backend.setOpener([&](const QUrl &url) { opened << url; });
        backend.start();
        QTRY_COMPARE(backend.currentRef(), QString("@1"));
        QTRY_VERIFY(core->commands().contains(QString("/set file paths {\"appAssetsFolder\":\"%1/data/assets\",\"appFilesFolder\":\"%1/data/files\",\"appRemoteHostsFolder\":\"%1/data/remote_hosts\",\"appTempFolder\":\"%1/data/tmp\"}").arg(dir.path())));
        auto has = [&](const std::function<bool(const QString &)> &match) {
            const QStringList commands = core->commands();
            return std::any_of(commands.cbegin(), commands.cend(), match);
        };

        // A picture: stored on the phone, then sent with a small preview.
        QImage picture(800, 600, QImage::Format_RGB32);
        picture.fill(Qt::darkCyan);
        const QString photo = dir.path() + "/vélo photo.png";
        QVERIFY(picture.save(photo));
        QTRY_COMPARE(backend.messageList().rowCount(), 5);
        const int before = backend.messageList().rowCount();
        backend.sendFiles({QUrl::fromLocalFile(photo).toString()});
        QTRY_VERIFY(has([&](const QString &c) { return c == "/store remote file 1 encrypt=off " + photo; }));
        QTRY_VERIFY(has([](const QString &c) {
            return c.startsWith("/_send @1 ") && c.contains("\"fileSource\":{\"cryptoArgs\":null,\"filePath\":\"vélo photo.png\"}")
                && c.contains("\"type\":\"image\"") && c.contains("data:image/jpg;base64,");
        }));
        QTRY_COMPARE(backend.messageList().rowCount(), before + 1);
        const Message sentPhoto = backend.messageList().items().last();
        QCOMPARE(sentPhoto.fileName, QString("vélo photo.png"));
        QCOMPARE(sentPhoto.kind, QString("image"));
        QVERIFY(sentPhoto.imagePreview.size() <= 12500);
        // A plain file is a file, and a folder is refused.
        QVERIFY(write(dir.path() + "/notes.txt", "x"));
        backend.sendFiles({dir.path() + "/notes.txt", dir.path()});
        QTRY_VERIFY(has([](const QString &c) { return c.startsWith("/_send @1 ") && c.contains("\"type\":\"file\"") && c.contains("notes.txt"); }));

        // An image in the clipboard is sent as a file; text alongside it pastes as text.
        QGuiApplication::clipboard()->setImage(picture);
        QVERIFY(backend.pasteSpecial());
        QTRY_VERIFY(has([](const QString &c) { return c.startsWith("/store remote file 1 encrypt=off ") && c.contains("/tmp/image-"); }));
        auto *both = new QMimeData;
        both->setImageData(picture);
        both->setText("du texte");
        QGuiApplication::clipboard()->setMimeData(both);
        QVERIFY(!backend.pasteSpecial());

        // Received: offered, the phone fetches it, then it comes here and opens.
        auto stateOf = [&](qint64 id) {
            for (const Message &m : backend.messageList().items())
                if (m.itemId == id)
                    return m.fileState;
            return QString();
        };
        core->push(FakeCore::incomingFile(1, "Alice Martin", 9001, 77, "plan.pdf", "rcvInvitation"));
        QTRY_COMPARE(stateOf(9001), QString("offered"));
        backend.openFile(9001);
        QTRY_VERIFY(core->commands().contains("/freceive 77 approved_relays=on encrypt=off"));
        const QString local = dir.path() + "/data/remote_hosts/phone/simplex_v1_files/plan.pdf";
        QDir().mkpath(QFileInfo(local).absolutePath());
        QVERIFY(write(local, "%PDF"));
        core->push(FakeCore::incomingFile(1, "Alice Martin", 9001, 77, "plan.pdf", "rcvComplete"));
        QTRY_VERIFY(has([](const QString &c) { return c.startsWith("/get remote file 1 {") && c.contains("\"fileId\":77"); }));
        QTRY_COMPARE(opened.size(), 1);
        QCOMPARE(opened.first(), QUrl::fromLocalFile(local));
        QTRY_COMPARE(stateOf(9001), QString("received"));
        // Already here: it opens at once.
        backend.openFile(9001);
        QTRY_COMPARE(opened.size(), 2);
    }

    void missedCallEndWhilePhoneDisconnected() {
        QTemporaryDir dir;
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path() + "/data");
        backend.setEcouteCommand({}, dir.path() + "/irl");
        const auto marker = dir.path() + "/appel";
        QVERIFY(write(marker, "20261228-173444\n"));
        backend.start();
        QTRY_COMPARE(backend.state(), QString("connected"));
        core->push(FakeCore::incomingText(4, "Chloé Durand", 7002, QStringLiteral(R"(⚙️ MX-E {"type":"ecoute","appel":true,"suit":true})")));
        QTRY_VERIFY(backend.followingAgents().contains("@4"));
        backend.setLocked(true);
        backend.setLocked(false);
        QTRY_COMPARE(backend.state(), QString("connected"));
        QVERIFY(backend.followingAgents().contains("@4"));
        backend.setLocked(true);
        QVERIFY(QFile::remove(marker));
        backend.setLocked(false);
        QTRY_COMPARE(backend.state(), QString("connected"));
        QVERIFY(backend.followingAgents().isEmpty());
        QVERIFY(core->commands().filter("/_send @4").isEmpty());
    }

    void agentJoinsACallInProgressWithoutStoppingIt() {
        // In a call, ecoute-reunion irl finds the call's tracks already sending: it
        // exits 0 and leaves no mark. The request says irl as in the fork, and the
        // agent leaving never turns the call's tracks off.
        QTemporaryDir dir;
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path() + "/data");
        const QString log = dir.path() + "/ecoute.log";
        const QString script = dir.path() + "/ecoute";
        QVERIFY(write(script, QString("#!/bin/sh\necho \"$1\" >> '%1'\necho 20261223-180000\nexit 0\n").arg(log).toUtf8()));
        QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        backend.setEcouteCommand(script, dir.path() + "/irl");
        backend.start();
        QTRY_COMPARE(backend.currentRef(), QString("@1"));
        core->push(FakeCore::incomingText(4, "Chloé Durand", 7001, QStringLiteral("⚙️ MX-E {\"type\":\"occupe\",\"occupe\":false}")));
        QTRY_VERIFY(backend.agents().contains("@4"));
        backend.selectRef("@4");

        backend.toggleAgentCall();
        QTRY_VERIFY(std::any_of(core->commands().cbegin(), core->commands().cend(), [](const QString &c) {
            return c.startsWith("/_send @4") && c.contains(QStringLiteral("⚙️ MX-A {\\\"action\\\":\\\"suivre\\\",\\\"irl\\\":true}"));
        }));
        // The hub joins the agent to the call (appel), not to a room meeting.
        core->push(FakeCore::incomingText(4, "Chloé Durand", 7002, QStringLiteral("⚙️ MX-E {\"type\":\"ecoute\",\"appel\":true,\"suit\":true,\"reponse\":true,\"restants\":1}")));
        QTRY_VERIFY(backend.followingAgents().contains("@4"));
        backend.toggleAgentCall();
        QTRY_VERIFY(std::any_of(core->commands().cbegin(), core->commands().cend(), [](const QString &c) {
            return c.startsWith("/_send @4") && c.contains(QStringLiteral("\\\"action\\\":\\\"quitter\\\"}"));
        }));
        core->push(FakeCore::incomingText(4, "Chloé Durand", 7003, QStringLiteral("⚙️ MX-E {\"type\":\"ecoute\",\"appel\":true,\"suit\":false,\"reponse\":true,\"restants\":0}")));
        QTRY_VERIFY(!backend.followingAgents().contains("@4"));
        QTest::qWait(300);
        QFile file(log);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("irl\n"));  // never "off"
    }

    void backendLendsTheRoomMicrophoneToAnAgent() {
        // Outside a call, "join my call" first starts the PC's microphone
        // (ecoute-reunion irl), and the last agent leaving stops it.
        QTemporaryDir dir;
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path() + "/data");
        const QString log = dir.path() + "/ecoute.log";
        const QString mark = dir.path() + "/irl";
        const QString script = dir.path() + "/ecoute";
        QVERIFY(write(script, QString("#!/bin/sh\necho \"$1\" >> '%1'\n[ \"$1\" = irl ] && touch '%2'\n[ \"$1\" = off ] && rm -f '%2'\nexit 0\n").arg(log, mark).toUtf8()));
        QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        backend.setEcouteCommand(script, mark);
        backend.start();
        QTRY_COMPARE(backend.currentRef(), QString("@1"));
        core->push(FakeCore::incomingText(4, "Chloé Durand", 7001, QStringLiteral("⚙️ MX-E {\"type\":\"occupe\",\"occupe\":false}")));
        QTRY_VERIFY(backend.agents().contains("@4"));
        backend.selectRef("@4");

        QSignalSpy notices(&backend, &Backend::notice);
        backend.toggleAgentCall();
        QTRY_VERIFY(std::any_of(core->commands().cbegin(), core->commands().cend(), [](const QString &c) {
            return c.startsWith("/_send @4") && c.contains(QStringLiteral("⚙️ MX-A {\\\"action\\\":\\\"suivre\\\",\\\"irl\\\":true}"));
        }));
        QVERIFY(QFile::exists(mark));
        core->push(FakeCore::incomingText(4, "Chloé Durand", 7002, QStringLiteral("⚙️ MX-E {\"type\":\"ecoute\",\"appel\":true,\"suit\":true,\"irl\":true,\"reponse\":true,\"restants\":1}")));
        QTRY_VERIFY(backend.followingAgents().contains("@4"));
        QTRY_VERIFY(std::any_of(notices.cbegin(), notices.cend(), [](const QList<QVariant> &n) { return n.first().toString() == "Chloé Durand listens to your meeting"; }));

        // Leaving: no microphone first, and the last one out turns it off.
        backend.toggleAgentCall();
        QTRY_VERIFY(std::any_of(core->commands().cbegin(), core->commands().cend(), [](const QString &c) {
            return c.startsWith("/_send @4") && c.contains(QStringLiteral("\\\"action\\\":\\\"quitter\\\"}"));
        }));
        core->push(FakeCore::incomingText(4, "Chloé Durand", 7003, QStringLiteral("⚙️ MX-E {\"type\":\"ecoute\",\"appel\":true,\"suit\":false,\"irl\":true,\"reponse\":true,\"restants\":0}")));
        QTRY_VERIFY(!backend.followingAgents().contains("@4"));
        QTRY_VERIFY(!QFile::exists(mark));
        QFile file(log);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("irl\noff\n"));
    }

    void realCoreAnswersOffline() {
        // Opt-in, on a copy of a paired database, with no network (unshare -rn):
        // the real core through the same C++ path the app uses.
        const QString prefix = qEnvironmentVariable("MXCHAT_REAL_CORE_DB");
        if (prefix.isEmpty())
            QSKIP("set MXCHAT_REAL_CORE_DB=<copy>/simplex_v1 and run under unshare -rn");
        SimplexCore core(SimplexCore::defaultLibraryPath());
        QCOMPARE(core.open(prefix, {}), QString());
        QTemporaryDir dir;
        const QJsonObject paths{{"appFilesFolder", dir.path()}, {"appTempFolder", dir.path()},
                                {"appAssetsFolder", dir.path()}, {"appRemoteHostsFolder", dir.path()}};
        const QJsonObject set = core.local("/set file paths " + QString::fromUtf8(QJsonDocument(paths).toJson(QJsonDocument::Compact)));
        QCOMPARE(chatdata::resultOf(set).value("type").toString(), QString("cmdOk"));
        core.local("/_start main=on");
        const QJsonObject hosts = chatdata::resultOf(core.local("/list remote hosts"));
        QCOMPARE(hosts.value("type").toString(), QString("remoteHostList"));
        const QJsonObject host = hosts.value("remoteHosts").toArray().first().toObject();
        QVERIFY(host.value("remoteHostId").toInt() > 0);
        QVERIFY(!host.value("storePath").toString().isEmpty());
        qInfo() << "host keys:" << host.keys();
        core.close();
    }

    void backendKeepsOneWindowPerDatabase() {
        QTemporaryDir dir;
        Backend first(std::make_shared<FakeCore>(), dir.path());
        first.start();
        Backend second(std::make_shared<FakeCore>(), dir.path());
        second.start();
        QCOMPARE(second.state(), QString("error"));
        QVERIFY(!second.errorText().isEmpty());
    }

    void backendReportsAMissingCore() {
        QTemporaryDir dir;
        Backend backend(std::make_shared<SimplexCore>(dir.path() + "/nowhere/libsimplex.so"), dir.path());
        backend.start();
        QTRY_COMPARE(backend.state(), QString("error"));
        QVERIFY(backend.errorText().contains("nowhere"));
    }

    void fontsFollowTheShell() {
        QTemporaryDir dir;
        QDir().mkpath(dir.path() + "/omarchy");
        QVERIFY(write(dir.path() + "/omarchy/shell.toml", "[bar]\nbase-size = 30\n[font]\nbase-size = 15\n"));
        const QString fc = dir.path() + "/fc-match";
        QVERIFY(write(fc, "#!/bin/sh\ncat '" + dir.path().toUtf8() + "/family'\n"));
        QFile::setPermissions(fc, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        QVERIFY(write(dir.path() + "/family", "Fake Mono,Fake Mono Alias\n"));
        QCOMPARE(Fonts::readBaseSize(dir.path() + "/omarchy/shell.toml"), 15);

        Fonts fonts(dir.path(), fc);
        QCOMPARE(fonts.size(), 15);
        QTRY_COMPARE(fonts.family(), QString("Fake Mono"));

        // A new size, written as a replacement file the way tools save it.
        QVERIFY(write(dir.path() + "/omarchy/shell.toml.new", "[font]\nbase-size = 18\n"));
        QFile::remove(dir.path() + "/omarchy/shell.toml");
        QFile::rename(dir.path() + "/omarchy/shell.toml.new", dir.path() + "/omarchy/shell.toml");
        QTRY_COMPARE(fonts.size(), 18);
    }

    void qrCodeEncodes() {
        QrCode qr;
        qr.setText("xrcp:/fake@127.0.0.1:45601#/?v=1");
        QVERIFY(qr.modules() >= 21);
        qr.setText("");
        QCOMPARE(qr.modules(), 0);
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    // A resize once sent the message list round for ever, eating memory: moving
    // to the end from within the layout changed the height it was following.
    void resizingALongChatSettles() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        Fonts fonts(dir.path(), "/bin/false");
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path() + "/data");
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fonts", &fonts);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        backend.start();
        QTRY_COMPARE(backend.state(), QString("connected"));
        auto *messages = item(window->contentItem(), "messages");
        QVERIFY(messages);
        backend.selectRef("@1");
        // Lines of very different heights, so the estimate is often wrong.
        for (int i = 0; i < 100; ++i)
            core->push(FakeCore::incomingText(1, "Alice Martin", 20000 + i, QString("Un message assez long. ").repeated(1 + (i * 37) % 200)));
        QTRY_VERIFY(messages->property("count").toInt() >= 100);
        QVERIFY(QMetaObject::invokeMethod(messages, "toEnd"));

        // The loop never gives the hand back: only a count from inside can tell.
        int changes = 0;
        HeightCounter counter(&changes);
        connect(messages, SIGNAL(contentHeightChanged()), &counter, SLOT(count()));
        const int widths[] = {2274, 384, 1130, 760, 320, 2274, 639, 641, 320, 1130, 384};
        for (int round = 0; round < 44; ++round) {
            changes = 0;
            const QSize size(widths[round % 11], round % 3 ? 1532 : 460 + (round * 271) % 1000);
            window->resize(size);
            QTRY_COMPARE(window->size(), size);
            QTest::qWait(40);
        }
        // And it still shows the newest line.
        QTRY_VERIFY(messages->property("atYEnd").toBool());
        changes = 0;
        QTest::qWait(500);
        QVERIFY2(changes < 5, qPrintable(QString("still moving: %1 changes at rest").arg(changes)));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language, theme, font and database, so the test never depends
        // on the desktop's, and a fake core, so it never reaches a phone.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Fonts fonts(dir.path(), "/bin/false");
        auto core = std::make_shared<FakeCore>();
        Backend backend(core, dir.path() + "/data");

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("fonts", &fonts);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        backend.start();
        QTRY_COMPARE(backend.state(), QString("connected"));
        // Alice's two unread lines open under a "new messages" rule, once.
        {
            int marks = 0;
            std::function<void(QQuickItem *)> count = [&](QQuickItem *at) {
                if (at->objectName() == "unreadMark" && at->isVisible())
                    ++marks;
                for (QQuickItem *child : at->childItems())
                    count(child);
            };
            QTRY_VERIFY((marks = 0, count(window->contentItem()), marks == 1));
        }
        auto *title = item(window->contentItem(), "chatTitle");
        QVERIFY(title);
        QTRY_COMPARE(title->property("text").toString(), QString("Alice Martin"));
        auto *messages = item(window->contentItem(), "messages");
        QTRY_COMPARE(messages->property("count").toInt(), 5);

        // The message field has the keyboard: typing and Enter sends.
        auto *input = item(window->contentItem(), "input");
        QVERIFY(input);
        QTRY_VERIFY(input->hasActiveFocus());
        typeText(window, "Coucou");
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(messages->property("count").toInt(), 6);
        QCOMPARE(input->property("text").toString(), QString());

        // The window's title says how many messages wait elsewhere.
        QCOMPARE(window->title(), QString("Alice Martin — Messages X"));
        QTest::keyClick(window, Qt::Key_U, Qt::ControlModifier | Qt::ShiftModifier);  // marks it unread
        QTRY_COMPARE(window->title(), QString("(1) Alice Martin — Messages X"));

        // Alt+Down opens the next chat; Ctrl+K and a few letters open another. A draft
        // typed before that very first switch stays with Alice.
        typeText(window, "premier");
        QTest::keyClick(window, Qt::Key_Down, Qt::AltModifier);
        QTRY_COMPARE(title->property("text").toString(), QString("Atelier vélo"));
        QCOMPARE(input->property("text").toString(), QString());
        QTest::keyClick(window, Qt::Key_Up, Qt::AltModifier);
        QTRY_COMPARE(title->property("text").toString(), QString("Alice Martin"));
        QCOMPARE(input->property("text").toString(), QString("premier"));
        input->setProperty("text", QString());
        QTest::keyClick(window, Qt::Key_Down, Qt::AltModifier);
        QTRY_COMPARE(title->property("text").toString(), QString("Atelier vélo"));
        auto *switcher = window->findChild<QObject *>("switcher");
        QVERIFY(switcher);
        QTest::keyClick(window, Qt::Key_K, Qt::ControlModifier);
        QTRY_VERIFY(switcher->property("opened").toBool());
        typeText(window, "brun");
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!switcher->property("visible").toBool());
        QTRY_COMPARE(title->property("text").toString(), QString("Bruno Keller"));
        QTRY_VERIFY(input->hasActiveFocus());

        // What is typed stays with its chat.
        input->setProperty("text", QString("brouillon"));
        QTest::keyClick(window, Qt::Key_2, Qt::ControlModifier);
        QTRY_VERIFY(title->property("text").toString() != QString("Bruno Keller"));
        QCOMPARE(input->property("text").toString(), QString());
        QTest::keyClick(window, Qt::Key_3, Qt::ControlModifier);
        QTRY_COMPARE(title->property("text").toString(), QString("Bruno Keller"));
        QCOMPARE(input->property("text").toString(), QString("brouillon"));
        input->setProperty("text", QString());

        // Ctrl+1 is the first chat in the list.
        QTest::keyClick(window, Qt::Key_1, Qt::ControlModifier);
        QTRY_COMPARE(title->property("text").toString(), QString("Alice Martin"));
        QTRY_VERIFY(input->hasActiveFocus());
        // Text selected with the mouse copies as plain text with Ctrl+C.
        {
            // Delegates hang in the visual tree, not under their QObject parent.
            QQuickItem *text = nullptr;
            std::function<void(QQuickItem *)> look = [&](QQuickItem *at) {
                if (at->objectName() == "messageText" && at->isVisible() && at->property("text").toString().contains("9h au"))
                    text = at;
                for (QQuickItem *child : at->childItems())
                    look(child);
            };
            QTRY_VERIFY((look(window->contentItem()), text));
            const QPointF from = text->mapToScene(QPointF(2, text->height() / 2));
            const QPointF to = text->mapToScene(QPointF(text->width() - 2, text->height() / 2));
            QTest::mousePress(window, Qt::LeftButton, {}, from.toPoint());
            QTest::mouseMove(window, ((from + to) / 2).toPoint());
            QTest::mouseMove(window, to.toPoint());
            QTest::mouseRelease(window, Qt::LeftButton, {}, to.toPoint());
            QTRY_VERIFY(!text->property("selectedText").toString().isEmpty());
            QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
            QTRY_VERIFY(QGuiApplication::clipboard()->text().startsWith("Oui"));
            QVERIFY(!QGuiApplication::clipboard()->text().contains('<'));
            // Selecting text is not a click: the reactions stay shut.
            QVERIFY(!window->findChild<QObject *>("reactionPicker")->property("opened").toBool());
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(input->hasActiveFocus());
        }
        // Ctrl+F finds words and Enter picks the message in the conversation.
        {
            QTest::keyClick(window, Qt::Key_F, Qt::ControlModifier);
            auto *search = window->findChild<QObject *>("search");
            QVERIFY(search);
            QTRY_VERIFY(search->property("opened").toBool());
            QTest::keyClick(window, Qt::Key_9);
            QTest::keyClick(window, Qt::Key_H);
            QTRY_VERIFY(!backend.searchResults().isEmpty());
            if (qEnvironmentVariableIsSet("MXCHAT_GRAB")) {
                QTest::qWait(300);
                window->grabWindow().save(qEnvironmentVariable("MXCHAT_GRAB") + "/search.png");
            }
            QTest::keyClick(window, Qt::Key_Return);
            QTRY_VERIFY(!search->property("opened").toBool());
            QTRY_VERIFY(window->findChild<QQuickItem *>("messages")->hasActiveFocus());
            QTRY_VERIFY(backend.messageText(backend.messageAt(window->findChild<QQuickItem *>("messages")->property("currentIndex").toInt())
                                                .value("itemId").toLongLong()).contains("9h"));
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(input->hasActiveFocus());
            QTest::qWait(500);  // past the popup's closing
            QVERIFY(input->hasActiveFocus());
        }
        // Ctrl+I in a group lists its members; Enter opens the chat with one.
        {
            QTest::keyClick(window, Qt::Key_2, Qt::ControlModifier);
            QTRY_COMPARE(title->property("text").toString(), QString("Atelier vélo"));
            QTest::keyClick(window, Qt::Key_I, Qt::ControlModifier);
            auto *members = window->findChild<QObject *>("members");
            QTRY_VERIFY(members->property("opened").toBool());
            QTRY_COMPARE(backend.members().size(), 3);
            if (qEnvironmentVariableIsSet("MXCHAT_GRAB")) {
                QTest::qWait(300);
                window->grabWindow().save(qEnvironmentVariable("MXCHAT_GRAB") + "/members.png");
            }
            // Esc closes it and gives the keyboard back to the field.
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(!members->property("opened").toBool());
            QTRY_VERIFY(input->hasActiveFocus());
            QTest::keyClick(window, Qt::Key_I, Qt::ControlModifier);
            QTRY_VERIFY(members->property("opened").toBool());
            QTRY_COMPARE(backend.members().size(), 3);
            QTest::keyClick(window, Qt::Key_Down);
            QTest::keyClick(window, Qt::Key_Return);
            QTRY_COMPARE(title->property("text").toString(), QString("Bruno Keller"));
            QTRY_VERIFY(!members->property("opened").toBool());
            QTest::keyClick(window, Qt::Key_1, Qt::ControlModifier);
            QTRY_COMPARE(title->property("text").toString(), QString("Alice Martin"));
            QTRY_VERIFY(input->hasActiveFocus());
        }
        // F forwards the picked message: the switcher asks where to.
        {
            QTest::keyClick(window, Qt::Key_Up);
            QTRY_VERIFY(window->findChild<QQuickItem *>("messages")->hasActiveFocus());
            const qint64 picked = backend.messageAt(window->findChild<QQuickItem *>("messages")->property("currentIndex").toInt())
                                      .value("itemId").toLongLong();
            QTest::keyClick(window, Qt::Key_F);
            QTRY_VERIFY(switcher->property("opened").toBool());
            QTest::keyClick(window, Qt::Key_B);
            QTest::keyClick(window, Qt::Key_R);
            QTest::keyClick(window, Qt::Key_U);
            QTest::keyClick(window, Qt::Key_Return);
            QTRY_VERIFY(!switcher->property("opened").toBool());
            QTest::qWait(300);
            QTRY_VERIFY(core->commands().contains(QString("/_forward @3 @1 %1 ttl=default").arg(picked)));
            QCOMPARE(title->property("text").toString(), QString("Alice Martin"));
            QTRY_VERIFY(input->hasActiveFocus());
        }
        // MXCHAT_GRAB=<dir> keeps a picture of each step, to look at.
        const QString grabs = qEnvironmentVariable("MXCHAT_GRAB");
        auto grab = [&](const QString &name) {
            if (!grabs.isEmpty())
                window->grabWindow().save(grabs + "/" + name + ".png");
        };

        // Up in the empty field picks the newest message; Up again the one before.
        const int count = messages->property("count").toInt();
        QTest::keyClick(window, Qt::Key_Up);
        QTRY_VERIFY(messages->hasActiveFocus());
        QCOMPARE(messages->property("currentIndex").toInt(), count - 1);
        QTest::keyClick(window, Qt::Key_Up);
        QCOMPARE(messages->property("currentIndex").toInt(), count - 2);
        grab("selected");
        // Enter answers it: the bar shows, and the field takes the keyboard back.
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(backend.replyId() != 0);
        QTRY_VERIFY(input->hasActiveFocus());
        QTRY_VERIFY(item(window->contentItem(), "replyBar")->isVisible());
        grab("reply");
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(backend.replyId(), 0);

        // + opens the reactions; 1 sends the first.
        QTest::keyClick(window, Qt::Key_Up);
        QTRY_VERIFY(messages->hasActiveFocus());
        auto *picker = window->findChild<QObject *>("reactionPicker");
        QTest::keyClick(window, Qt::Key_Plus);
        QTRY_VERIFY(picker->property("opened").toBool());
        grab("react");
        QTest::keyClick(window, Qt::Key_1);
        QTRY_VERIFY(!picker->property("visible").toBool());
        QTRY_VERIFY(std::any_of(core->commands().cbegin(), core->commands().cend(),
                                [](const QString &c) { return c.startsWith("/_reaction @1 ") && c.contains(" on "); }));

        // A plain click on a message opens the reactions; Escape leaves with none.
        {
            QQuickItem *text = nullptr;
            std::function<void(QQuickItem *)> look = [&](QQuickItem *at) {
                if (at->objectName() == "messageText" && at->isVisible() && at->property("text").toString().contains("9h au"))
                    text = at;
                for (QQuickItem *child : at->childItems())
                    look(child);
            };
            look(window->contentItem());
            QVERIFY(text);
            const qsizetype sent = core->commands().size();
            QTest::mouseClick(window, Qt::LeftButton, {}, text->mapToScene(QPointF(4, text->height() / 2)).toPoint());
            QTRY_VERIFY(picker->property("opened").toBool());
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(!picker->property("visible").toBool());
            QVERIFY(std::none_of(core->commands().cbegin() + sent, core->commands().cend(),
                                 [](const QString &c) { return c.startsWith("/_reaction"); }));
            // And a second plain click opens it again.
            QTest::mouseClick(window, Qt::LeftButton, {}, text->mapToScene(QPointF(4, text->height() / 2)).toPoint());
            QTRY_VERIFY(picker->property("opened").toBool());
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(!picker->property("visible").toBool());
        }

        // Del asks first; a second Del deletes.
        QTRY_VERIFY(messages->hasActiveFocus());
        const qsizetype before = core->commands().size();
        QTest::keyClick(window, Qt::Key_Delete);
        QVERIFY(std::none_of(core->commands().cbegin() + before, core->commands().cend(),
                             [](const QString &c) { return c.startsWith("/_delete item @1"); }));
        QTest::keyClick(window, Qt::Key_Delete);
        QTRY_VERIFY(std::any_of(core->commands().cbegin() + before, core->commands().cend(),
                                [](const QString &c) { return c.startsWith("/_delete item @1"); }));

        // A letter goes back to typing.
        QTest::keyClick(window, Qt::Key_Up);
        typeText(window, "x");
        QTRY_VERIFY(input->hasActiveFocus());
        QCOMPARE(input->property("text").toString(), QString("x"));
        QTest::keyClick(window, Qt::Key_Backspace);

        // Ctrl+T calls the open contact: the bar shows, and Ctrl+D hangs up.
        backend.calls()->setPageSource({});
        QTest::keyClick(window, Qt::Key_T, Qt::ControlModifier);
        // No call page here: the call stops at once, and says why.
        QCOMPARE(backend.calls()->state(), QString());
        backend.calls()->onEvent(QJsonDocument::fromJson(R"({"type": "callInvitation", "callInvitation": {
            "contact": {"contactId": 3, "profile": {"displayName": "Bruno Keller"}},
            "callType": {"media": "audio"}, "sharedKey": "k"}})").object());
        auto *callBar = item(window->contentItem(), "callBar");
        QTRY_VERIFY(callBar->isVisible());
        grab("incoming");
        QTest::keyClick(window, Qt::Key_D, Qt::ControlModifier);
        QTRY_VERIFY(!callBar->isVisible());
        QTRY_VERIFY(core->commands().contains("/_call reject @3"));

        // Ctrl+L: the lists of the chat.
        auto *lists = window->findChild<QObject *>("lists");
        QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier);
        QTRY_VERIFY(lists->property("opened").toBool());
        grab("lists");
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!lists->property("visible").toBool());

        // Ctrl+B folds the list to a column of initials.
        auto *sidebar = item(window->contentItem(), "sidebar");
        const qreal wide = sidebar->width();
        QTest::keyClick(window, Qt::Key_B, Qt::ControlModifier);
        QTRY_VERIFY(sidebar->width() < wide / 2);
        grab("folded");
        QTest::keyClick(window, Qt::Key_B, Qt::ControlModifier);
        QTRY_COMPARE(sidebar->width(), wide);

        // A favourite dragged with the mouse above another takes its place, and its number.
        {
            backend.selectRef("@1");
            QTRY_COMPARE(backend.currentRef(), QString("@1"));
            if (!backend.currentFavorite())
                backend.toggleFavorite();
            backend.selectRef("@3");
            QTRY_COMPARE(backend.currentRef(), QString("@3"));
            if (!backend.currentFavorite())
                backend.toggleFavorite();
            QTRY_COMPARE(backend.chatList().at(1).ref, QString("@3"));
            QQuickItem *bruno = nullptr;
            std::function<void(QQuickItem *)> look = [&](QQuickItem *at) {
                if (at->property("ref").toString() == "@3" && at->property("favorite").toBool() && at->isVisible())
                    bruno = at;
                for (QQuickItem *child : at->childItems())
                    look(child);
            };
            QTRY_VERIFY((bruno = nullptr, look(window->contentItem()), bruno && bruno->property("number").toInt() == 2));
            QPoint at = bruno->mapToScene(QPointF(bruno->width() / 2, bruno->height() / 2)).toPoint();
            QTest::mousePress(window, Qt::LeftButton, {}, at);
            for (int step = 1; step <= 10; ++step) {
                at.ry() -= int(bruno->height() / 10);
                QTest::mouseMove(window, at, 16);
            }
            QTest::mouseRelease(window, Qt::LeftButton, {}, at);
            QTRY_COMPARE(backend.chatList().at(0).ref, QString("@3"));
            QTRY_COMPARE(backend.numbered().value(0), QString("@3"));
            // And back with the keyboard.
            QTest::keyClick(window, Qt::Key_Down, Qt::AltModifier | Qt::ShiftModifier);
            QTRY_COMPARE(backend.chatList().at(0).ref, QString("@1"));
        }

        // A message in another chat moves the list, never what is being typed.
        {
            QObject *field = window->findChild<QObject *>("input");
            for (const QString &ref : {QString("@1"), QString("@3")}) {
                backend.selectRef(ref);
                QTRY_COMPARE(backend.currentRef(), ref);
                QTest::qWait(100);
                if (backend.currentFavorite()) {
                    backend.toggleFavorite();
                    QTRY_VERIFY(!backend.currentFavorite());
                }
            }
            backend.selectRef("@1");
            QTRY_COMPARE(backend.currentRef(), QString("@1"));
            field->setProperty("text", "bonjour le monde");
            field->setProperty("cursorPosition", 3);
            core->push(FakeCore::incomingText(4, "Chloé Durand", 9801, "un"));
            QTRY_COMPARE(backend.chatList().at(0).ref, QString("@4"));
            QCOMPARE(field->property("cursorPosition").toInt(), 3);

            // Edit one of ours: the draft waits, and comes back after.
            auto *list = window->findChild<QQuickItem *>("messages");
            QVERIFY(QMetaObject::invokeMethod(window, "enterMessages"));
            int mine = -1;
            for (int row = 0; row < backend.messageList().rowCount(); ++row)
                if (backend.messageList().items().at(row).sent)
                    mine = row;
            QVERIFY(mine >= 0);
            list->setProperty("currentIndex", mine);
            QTest::keyClick(window, Qt::Key_E);
            QTRY_VERIFY(backend.editId() != 0);
            field->setProperty("text", "en cours de modification");
            core->push(FakeCore::incomingText(3, "Bruno Keller", 9802, "deux"));
            QTRY_COMPARE(backend.chatList().at(0).ref, QString("@3"));
            QCOMPARE(field->property("text").toString(), QString("en cours de modification"));
            QTest::keyClick(window, Qt::Key_Escape);
            QCOMPARE(backend.editId(), 0);
            QCOMPARE(field->property("text").toString(), QString("bonjour le monde"));

            // What could not be sent goes back to its own chat, before what was typed since.
            field->setProperty("text", "pour Alice");
            core->hold(true);
            core->refuse("/_send ");
            QTest::keyClick(window, Qt::Key_Return);
            QCOMPARE(field->property("text").toString(), QString());
            backend.selectRef("@3");
            field->setProperty("text", "pour Bruno");
            QSignalSpy failed(&backend, &Backend::sendFailed);
            core->hold(false);
            QTRY_COMPARE(failed.count(), 1);
            core->refuse({});
            QCOMPARE(field->property("text").toString(), QString("pour Bruno"));
            backend.selectRef("@1");
            QCOMPARE(field->property("text").toString(), QString("pour Alice"));
            field->setProperty("text", "");
            backend.selectRef("@3");
            field->setProperty("text", "");
        }

        // Markup shows as formats, cut where the core cut it, and nowhere as stars.
        {
            backend.selectRef("@3");
            QTRY_COMPARE(backend.currentRef(), QString("@3"));
            QTest::qWait(200);
            QJsonObject event = FakeCore::incomingText(3, "Bruno Keller", 9400,
                                                       "Le *café <b>* _italique_ ~barré~ `code *x*` #secret# [ici](https://example.org/x) !1 rouge!");
            QJsonObject result = event.value("result").toObject();
            QJsonArray items = result.value("chatItems").toArray();
            QJsonObject aci = items.at(0).toObject();
            QJsonObject chatItem = aci.value("chatItem").toObject();
            const auto format = [](const QString &type, const QString &text, QJsonObject more = {}) {
                more.insert("type", type);
                return QJsonObject{{"format", more}, {"text", text}};
            };
            const QJsonObject space{{"text", " "}};
            chatItem.insert("formattedText", QJsonArray{
                QJsonObject{{"text", "Le "}}, format("bold", "café <b>"), space, format("italic", "italique"), space,
                format("strikeThrough", "barré"), space, format("snippet", "code *x*"), space, format("secret", "secret"), space,
                format("hyperLink", "[ici](https://example.org/x)", {{"showText", "ici"}, {"linkUri", "https://example.org/x"}}), space,
                format("colored", "rouge", {{"color", "red"}})});
            aci.insert("chatItem", chatItem);
            items.replace(0, aci);
            result.insert("chatItems", items);
            event.insert("result", result);
            core->push(event);
            QQuickItem *shown = nullptr;
            std::function<void(QQuickItem *)> look = [&](QQuickItem *at) {
                if (at->objectName() == "messageText" && at->property("text").toString().contains("italique"))
                    shown = at;
                for (QQuickItem *child : at->childItems())
                    look(child);
            };
            QTRY_VERIFY((look(window->contentItem()), shown && shown->isVisible()));
            const auto reads = [&] {
                QTextDocument document;
                document.setHtml(shown->property("text").toString());
                return document.toPlainText();
            };
            QCOMPARE(reads(), QString("Le café <b> italique barré code *x* ••• ici rouge"));
            QTextDocument document;
            document.setHtml(shown->property("text").toString());
            const auto at = [&](const QString &word) { return document.find(word).charFormat(); };
            QVERIFY(at("café").fontWeight() > QFont::Normal);
            QVERIFY(at("Le").fontWeight() <= QFont::Normal);
            QVERIFY(at("italique").fontItalic());
            QVERIFY(at("barré").fontStrikeOut());
            QCOMPARE(at("ici").anchorHref(), QString("https://example.org/x"));
            grab("formats");
            // Elsewhere what others wrote is never read as HTML.
            int plain = 0;
            std::function<void(QQuickItem *)> check = [&](QQuickItem *item) {
                if (item->objectName() != "messageText" && item->property("text").toString().contains("café <b>")) {
                    ++plain;
                    QCOMPARE(item->property("textFormat").toInt(), int(Qt::PlainText));
                }
                for (QQuickItem *child : item->childItems())
                    check(child);
            };
            check(window->contentItem());
            QVERIFY(plain > 0);
            // A click on a secret opens it.
            QVERIFY(QMetaObject::invokeMethod(shown, "linkActivated", Q_ARG(QString, "mxchat:secret")));
            QTRY_COMPARE(reads(), QString("Le café <b> italique barré code *x* secret ici rouge"));
            // The list shows the words alone, and keeps the secret.
            auto *latest = qobject_cast<QAbstractItemModel *>(backend.recentChats());
            QTRY_COMPARE(latest->index(0, 0).data(ChatListModel::PreviewRole).toString(),
                         QString("Le café <b> italique barré code *x* ••• ici rouge"));
        }

        // An answer to a long message, written on the phone: known only by its
        // status, it still shows, whole and inside the window.
        {
            backend.selectRef("@3");
            QTRY_COMPARE(backend.currentRef(), QString("@3"));
            QTest::qWait(200);
            const int count = backend.messages()->property("count").toInt();
            QJsonObject event = FakeCore::incomingText(3, "Bruno Keller", 9500, "Ma réponse");
            QJsonObject result = event.value("result").toObject();
            QJsonArray items = result.value("chatItems").toArray();
            QJsonObject aci = items.at(0).toObject();
            QJsonObject chatItem = aci.value("chatItem").toObject();
            chatItem.insert("chatDir", QJsonObject{{"type", "directSnd"}});
            chatItem.insert("quotedItem", QJsonObject{{"chatDir", QJsonObject{{"type", "directRcv"}}},
                                                      {"content", QJsonObject{{"type", "text"}, {"text", QString("Un long message cité. ").repeated(40)}}}});
            aci.insert("chatItem", chatItem);
            items.replace(0, aci);
            result.insert("type", "chatItemsStatusesUpdated");
            result.insert("chatItems", items);
            event.insert("result", result);
            core->push(event);
            QTRY_COMPARE(backend.messages()->property("count").toInt(), count + 1);
            core->push(event);
            QTest::qWait(200);
            QCOMPARE(backend.messages()->property("count").toInt(), count + 1);
            QQuickItem *answer = nullptr;
            std::function<void(QQuickItem *)> look = [&](QQuickItem *at) {
                if (at->objectName() == "messageText" && at->property("text").toString().contains("Ma réponse"))
                    answer = at;
                for (QQuickItem *child : at->childItems())
                    look(child);
            };
            QTRY_VERIFY((look(window->contentItem()), answer && answer->isVisible()));
            // A window tiled narrower must bring the answer back in with it.
            const QSize size = window->size();
            for (const int width : {size.width(), size.width() + 600, size.width() - 200}) {
                window->resize(width, size.height());
                QTRY_COMPARE(window->width(), width);
                QTest::qWait(200);
                grab(QString("answer-%1").arg(width));
                const qreal right = answer->mapToScene(QPointF(answer->width(), 0)).x();
                QVERIFY2(right <= width, qPrintable(QString("text ends at %1 of %2").arg(right).arg(width)));
            }
            window->resize(size);
            QTRY_COMPARE(window->size(), size);
        }

        // As a column at the edge of the screen: everything shows, nothing is cut.
        {
            const QSize size = window->size();
            auto *messageList = item(window->contentItem(), "messages");
            for (const int width : {384, 320}) {
                window->resize(width, 900);
                QTRY_COMPARE(window->width(), width);
                // The latest chats in a row above, in place of the list.
                QTRY_VERIFY(!sidebar->isVisible());
                auto *recent = item(window->contentItem(), "recentList");
                QVERIFY(recent && recent->isVisible());
                auto *latest = qobject_cast<QAbstractItemModel *>(backend.recentChats());
                QCOMPARE(latest->rowCount(), backend.chats()->property("count").toInt());
                for (int row = 1; row < latest->rowCount(); ++row)
                    QVERIFY(latest->index(row - 1, 0).data(ChatListModel::TimeRole).toDateTime()
                            >= latest->index(row, 0).data(ChatListModel::TimeRole).toDateTime());
                for (const QString &ref : {QString("@1"), QString("@3")}) {
                    backend.selectRef(ref);
                    QTRY_COMPARE(backend.currentRef(), ref);
                    QTest::qWait(200);
                    grab(QString("narrow-%1-%2").arg(width).arg(ref.mid(1)));
                    for (QQuickItem *part : {messageList, item(window->contentItem(), "composer"),
                                             item(window->contentItem(), "attach"), item(window->contentItem(), "status")}) {
                        QVERIFY(part && part->isVisible());
                        const qreal right = part->mapToScene(QPointF(part->width(), 0)).x();
                        QVERIFY2(right <= width, qPrintable(QString("%1 ends at %2 of %3").arg(part->objectName()).arg(right).arg(width)));
                    }
                }
                auto *help = window->findChild<QObject *>("help");
                QTest::keyClick(window, Qt::Key_F1);
                QTRY_VERIFY(help->property("opened").toBool());
                QTest::qWait(300);
                grab(QString("narrow-%1-help").arg(width));
                QVERIFY(help->property("width").toReal() <= width);
                QTest::keyClick(window, Qt::Key_Escape);
                QTRY_VERIFY(!help->property("visible").toBool());
            }
            // Folding has no room to undo: it opens the switcher.
            QTest::keyClick(window, Qt::Key_B, Qt::ControlModifier);
            QTRY_VERIFY(switcher->property("opened").toBool());
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(!switcher->property("visible").toBool());
            window->resize(size);
            QTRY_COMPARE(window->size(), size);
            QTRY_VERIFY(sidebar->isVisible());
            QTRY_COMPARE(sidebar->width(), wide);
        }

        // The time that shows under the mouse never moves the text.
        {
            int hovered = 0;
            for (const QString &ref : {QString("@1"), QString("@3")}) {
                backend.selectRef(ref);
                QTRY_COMPARE(backend.currentRef(), ref);
                QTest::qWait(200);
                QList<QQuickItem *> times;
                std::function<void(QQuickItem *)> look = [&](QQuickItem *at) {
                    if (at->objectName() == "hoverTime")
                        times << at;
                    for (QQuickItem *child : at->childItems())
                        look(child);
                };
                look(window->contentItem());
                for (QQuickItem *time : std::as_const(times)) {
                    QQuickItem *row = time->parentItem();
                    QQuickItem *text = item(row, "messageText");
                    const QPoint middle = row->mapToScene(QPointF(row->width() / 2, row->height() / 2)).toPoint();
                    if (!text || !text->isVisible() || time->isVisible()
                        || middle.y() < 60 || middle.y() > window->height() - 120)
                        continue;
                    QTest::mouseMove(window, QPoint(5, 5));
                    QTest::qWait(30);
                    const QRectF before = text->mapRectToItem(row, text->boundingRect());
                    const qreal height = row->height();
                    QTest::mouseMove(window, middle);
                    QTest::qWait(60);
                    if (!time->isVisible())
                        continue; // The first of a run already shows its time.
                    ++hovered;
                    QCOMPARE(text->mapRectToItem(row, text->boundingRect()), before);
                    QCOMPARE(row->height(), height);
                    QVERIFY(!time->mapRectToItem(row, time->boundingRect()).intersects(before));
                }
            }
            QVERIFY(hovered > 0);
        }

        auto *help = window->findChild<QObject *>("help");
        QTest::keyClick(window, Qt::Key_F1);
        QTRY_VERIFY(help->property("opened").toBool());
        QTest::qWait(300);
        grab("help");
        // A Material popup animates out: `opened` drops at once, `visible` after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

int main(int argc, char **argv) {
    // Never on the desktop, whatever the session sets: a window there would take
    // the user's keyboard and mouse. MXCHAT_TEST_PLATFORM picks another on purpose.
    qputenv("QT_QPA_PLATFORM", qEnvironmentVariableIsSet("MXCHAT_TEST_PLATFORM") ? qgetenv("MXCHAT_TEST_PLATFORM") : QByteArray("offscreen"));
    QGuiApplication app(argc, argv);
    MessagesXTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "mxchat_tests.moc"
