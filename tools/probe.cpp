// A window-less Messages X on the real core, driven line by line from a FIFO, for
// checking the app against the phone without touching the desktop. Not installed.
//   mxchat-probe <fifo>   then: echo "chats" > <fifo>
// Commands: state, chats, open <ref>, history, send <text>, file <path>,
// fetch <itemId>, search <words>, tags, members, reconnect, quit.
#include "backend.h"
#include "calls.h"
#include "core.h"
#include "models.h"

#include <QAbstractItemModel>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QJsonDocument>
#include <QPainter>
#include <QSocketNotifier>
#include <QStandardPaths>
#include <QTextStream>
#include <cstdio>
#include <fcntl.h>
#include <qrencode.h>
#include <unistd.h>

static void say(const QString &line) {
    std::fprintf(stdout, "%s\n", line.toUtf8().constData());
    std::fflush(stdout);
}

static void writeQr(const QString &text, const QString &path) {
    QRcode *code = QRcode_encodeString(text.toUtf8().constData(), 0, QR_ECLEVEL_L, QR_MODE_8, 1);
    if (!code)
        return;
    const int cell = 10, margin = 4;
    const int size = (code->width + 2 * margin) * cell;
    QImage image(size, size, QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter p(&image);
    for (int y = 0; y < code->width; ++y)
        for (int x = 0; x < code->width; ++x)
            if (code->data[y * code->width + x] & 1)
                p.fillRect((x + margin) * cell, (y + margin) * cell, cell, cell, Qt::black);
    p.end();
    QRcode_free(code);
    image.save(path);
}

static QString dump(QAbstractItemModel *model, int row) {
    QJsonObject o;
    const auto roles = model->roleNames();
    for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
        const QVariant v = model->data(model->index(row, 0), it.key());
        if (it.value() == "image")
            o.insert("image", v.toString().isEmpty() ? "" : "<data>");
        else
            o.insert(QString::fromUtf8(it.value()), QJsonValue::fromVariant(v));
    }
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    app.setApplicationName("mxchat");
    if (argc < 2) {
        say("usage: mxchat-probe <fifo>");
        return 1;
    }
    const QString dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    auto core = std::make_shared<SimplexCore>(SimplexCore::defaultLibraryPath());
    Backend backend(core, dataDir);
    backend.setEcouteCommand({});
    backend.calls()->setPageSource({});
    backend.setOpener([](const QUrl &url) { say("opened " + url.toString()); });
    const QString qr = QDir::homePath() + "/Pictures/mxchat-qr.png";
    QObject::connect(&backend, &Backend::stateChanged, [&] {
        say("state " + backend.state() + (backend.errorText().isEmpty() ? QString() : " error=" + backend.errorText())
            + (backend.hostName().isEmpty() ? QString() : " host=" + backend.hostName()));
        if (!backend.invitation().isEmpty()) {
            writeQr(backend.invitation(), qr);
            say("qr " + qr);
        } else if (QFile::exists(qr) && backend.state() == "connected") {
            QFile::remove(qr);
        }
        if (!backend.sessionCode().isEmpty())
            say("code " + backend.sessionCode());
    });
    QObject::connect(&backend, &Backend::notice, [](const QString &t) { say("notice " + t); });
    QObject::connect(&backend, &Backend::sendFailed, [](const QString &, qint64, const QString &t, const QString &e) { say("sendFailed " + t + " " + e); });
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &backend, &Backend::stop);

    // The FIFO is opened read-write so it never reads end-of-file between writers.
    const int fd = ::open(argv[1], O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        say("cannot open fifo");
        return 1;
    }
    QByteArray pending;
    QSocketNotifier notifier(fd, QSocketNotifier::Read);
    QObject::connect(&notifier, &QSocketNotifier::activated, [&] {
        char buf[4096];
        const ssize_t n = ::read(fd, buf, sizeof buf);
        if (n <= 0)
            return;
        pending.append(buf, n);
        int nl;
        while ((nl = pending.indexOf('\n')) >= 0) {
            const QString line = QString::fromUtf8(pending.left(nl)).trimmed();
            pending.remove(0, nl + 1);
            const QString cmd = line.section(' ', 0, 0), arg = line.section(' ', 1);
            auto *chats = qobject_cast<QAbstractItemModel *>(backend.chats());
            if (cmd == "state") {
                say("state " + backend.state() + " host=" + backend.hostName() + " current=" + backend.currentRef());
            } else if (cmd == "chats") {
                say(QString("chats %1").arg(chats->rowCount()));
                for (int r = 0; r < chats->rowCount(); ++r) {
                    const QModelIndex i = chats->index(r, 0);
                    QString ref, type, unread;
                    const auto roles = chats->roleNames();
                    for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
                        if (it.value() == "ref") ref = chats->data(i, it.key()).toString();
                        if (it.value() == "type") type = chats->data(i, it.key()).toString();
                        if (it.value() == "unread") unread = chats->data(i, it.key()).toString();
                    }
                    say("  " + ref + " " + type + " unread=" + unread);  // no names, no previews
                }
            } else if (cmd == "open") {
                backend.selectRef(arg);
            } else if (cmd == "history") {
                say(QString("history %1 rows in %2").arg(backend.messageList().rowCount()).arg(backend.currentRef()));
            } else if (cmd == "row") {
                say(dump(&backend.messageList(), arg.toInt()));
            } else if (cmd == "send") {
                say(backend.send(arg) ? "sent" : "not sent");
            } else if (cmd == "file") {
                backend.sendFiles({arg});
            } else if (cmd == "fetch") {
                backend.openFile(arg.toLongLong());
            } else if (cmd == "search") {
                backend.search(arg);
            } else if (cmd == "results") {
                say(QString("results %1").arg(backend.searchResults().size()));
            } else if (cmd == "tags") {
                say(QString("tags %1").arg(backend.tags().size()));
            } else if (cmd == "members") {
                backend.loadMembers();
            } else if (cmd == "nmembers") {
                say(QString("members %1").arg(backend.members().size()));
            } else if (cmd == "reconnect") {
                backend.reconnect();
            } else if (cmd == "quit") {
                app.quit();
            } else if (!cmd.isEmpty()) {
                say("unknown " + cmd);
            }
        }
    });
    backend.start();
    say("started " + dataDir);
    return app.exec();
}
