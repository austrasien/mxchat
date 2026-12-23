#include "callserver.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QTcpSocket>
#include <QUrlQuery>

namespace {

constexpr qsizetype kMaxRequest = 64 * 1024;
constexpr qsizetype kMaxMessage = 16 * 1024 * 1024;

QByteArray mimeOf(const QString &path) {
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == "html") return "text/html; charset=utf-8";
    if (suffix == "js") return "text/javascript; charset=utf-8";
    if (suffix == "css") return "text/css; charset=utf-8";
    if (suffix == "svg") return "image/svg+xml";
    if (suffix == "png") return "image/png";
    if (suffix == "json") return "application/json";
    return "application/octet-stream";
}

}  // namespace

CallServer::CallServer(QString root, QObject *parent) : QObject(parent), m_root(std::move(root)) {
    connect(&m_server, &QTcpServer::newConnection, this, &CallServer::onConnection);
}

CallServer::~CallServer() { stop(); }

QString CallServer::jarBeside(const QString &corePath) {
    // .../lib/app/resources/libsimplex.so → .../lib/app/common-desktop-*.jar
    QDir app = QFileInfo(corePath).dir();
    app.cdUp();
    const QStringList jars = app.entryList({"common-desktop-*.jar"}, QDir::Files);
    return jars.isEmpty() ? QString() : app.filePath(jars.first());
}

bool CallServer::start(quint16 port) {
    stop();
    QByteArray bytes(32, Qt::Uninitialized);
    QRandomGenerator::system()->fillRange(reinterpret_cast<quint32 *>(bytes.data()), bytes.size() / 4);
    m_token = QString::fromLatin1(bytes.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
    if (m_server.listen(QHostAddress::LocalHost, port))
        return true;
    return m_server.listen(QHostAddress::LocalHost, 0);
}

void CallServer::stop() {
    if (m_socket) {
        writeFrame(m_socket, 0x8, QByteArray::fromHex("03e8"));
        m_socket->flush();
        m_socket->disconnectFromHost();
    }
    m_socket = nullptr;
    m_server.close();
    m_token.clear();
    m_message.clear();
}

QString CallServer::pageUrl() const {
    // 127.0.0.1 counts as a secure origin, so the page may ask for the camera.
    return QString("http://127.0.0.1:%1/simplex/call/?token=%2").arg(port()).arg(m_token);
}

void CallServer::send(const QJsonObject &message) {
    if (m_socket)
        writeFrame(m_socket, 0x1, QJsonDocument(message).toJson(QJsonDocument::Compact));
}

void CallServer::onConnection() {
    while (QTcpSocket *socket = m_server.nextPendingConnection()) {
        socket->setProperty("http", true);
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
            if (socket->property("http").toBool())
                readHttp(socket);
            else
                readFrames(socket);
        });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
            if (socket == m_socket) {
                m_socket = nullptr;
                emit pageClosed();
            }
            socket->deleteLater();
        });
    }
}

void CallServer::readHttp(QTcpSocket *socket) {
    QByteArray buffer = socket->property("buffer").toByteArray() + socket->readAll();
    const qsizetype end = buffer.indexOf("\r\n\r\n");
    if (end < 0) {
        if (buffer.size() > kMaxRequest)
            socket->abort();
        else
            socket->setProperty("buffer", buffer);
        return;
    }
    socket->setProperty("buffer", buffer.mid(end + 4));
    const QList<QByteArray> lines = buffer.left(end).split('\n');
    const QList<QByteArray> request = lines.value(0).trimmed().split(' ');
    if (request.size() < 2 || request.at(0) != "GET") {
        reply(socket, 405, "Method Not Allowed", "text/plain", "GET only");
        return;
    }
    QHash<QByteArray, QByteArray> headers;
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const qsizetype colon = lines.at(i).indexOf(':');
        if (colon > 0)
            headers.insert(lines.at(i).left(colon).trimmed().toLower(), lines.at(i).mid(colon + 1).trimmed());
    }
    const QUrl url(QString::fromLatin1(request.at(1)));
    const bool tokenOk = !m_token.isEmpty() && QUrlQuery(url).queryItemValue("token") == m_token;

    if (headers.value("upgrade").toLower() == "websocket") {
        if (!tokenOk || m_socket) {
            reply(socket, 401, "Unauthorized", "text/plain", "Unauthorized");
            return;
        }
        const QByteArray accept = QCryptographicHash::hash(headers.value("sec-websocket-key") + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11",
                                                           QCryptographicHash::Sha1).toBase64();
        socket->write("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                      "Sec-WebSocket-Accept: " + accept + "\r\n\r\n");
        socket->setProperty("http", false);
        m_socket = socket;
        emit pageConnected();
        if (!socket->property("buffer").toByteArray().isEmpty())
            readFrames(socket);
        return;
    }
    if (url.path().contains("/simplex/call/")) {
        if (!tokenOk) {
            reply(socket, 401, "Unauthorized", "text/plain", "Unauthorized");
            return;
        }
        serveFile(socket, "/desktop/call.html");
        return;
    }
    serveFile(socket, url.path());
}

void CallServer::serveFile(QTcpSocket *socket, const QString &path) {
    // Only files under the page's folder, whatever the path says.
    const QString root = QDir(m_root).canonicalPath();
    const QString file = QFileInfo(m_root + "/" + path).canonicalFilePath();
    QFile f(file);
    if (root.isEmpty() || file.isEmpty() || !file.startsWith(root + "/") || !f.open(QIODevice::ReadOnly)) {
        reply(socket, 404, "Not Found", "text/plain", "This page couldn't be found");
        return;
    }
    reply(socket, 200, "OK", mimeOf(file), f.readAll());
}

void CallServer::reply(QTcpSocket *socket, int status, const QByteArray &reason, const QByteArray &type, const QByteArray &body) {
    socket->write("HTTP/1.1 " + QByteArray::number(status) + " " + reason + "\r\nContent-Type: " + type +
                  "\r\nContent-Length: " + QByteArray::number(body.size()) +
                  "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n" + body);
    socket->disconnectFromHost();
}

void CallServer::readFrames(QTcpSocket *socket) {
    QByteArray buffer = socket->property("buffer").toByteArray() + socket->readAll();
    while (true) {
        if (buffer.size() < 2)
            break;
        const auto *b = reinterpret_cast<const quint8 *>(buffer.constData());
        const bool fin = b[0] & 0x80;
        const quint8 opcode = b[0] & 0x0f;
        const bool masked = b[1] & 0x80;
        quint64 length = b[1] & 0x7f;
        qsizetype at = 2;
        if (length == 126) {
            if (buffer.size() < 4)
                break;
            length = (quint64(b[2]) << 8) | b[3];
            at = 4;
        } else if (length == 127) {
            if (buffer.size() < 10)
                break;
            length = 0;
            for (int i = 0; i < 8; ++i)
                length = (length << 8) | b[2 + i];
            at = 10;
        }
        if (length > quint64(kMaxMessage)) {
            socket->abort();
            return;
        }
        const qsizetype maskAt = at;
        if (masked)
            at += 4;
        if (buffer.size() < at + qsizetype(length))
            break;
        QByteArray payload = buffer.mid(at, qsizetype(length));
        if (masked)
            for (qsizetype i = 0; i < payload.size(); ++i)
                payload[i] = char(payload[i] ^ buffer[maskAt + (i % 4)]);
        buffer.remove(0, at + qsizetype(length));

        if (opcode == 0x8) {  // close: answer, and the page is gone
            writeFrame(socket, 0x8, payload.left(2));
            socket->disconnectFromHost();
            break;
        }
        if (opcode == 0x9) {  // ping
            writeFrame(socket, 0xA, payload);
            continue;
        }
        if (opcode == 0x1 || opcode == 0x0) {
            m_message += payload;
            if (m_message.size() > kMaxMessage) {
                socket->abort();
                return;
            }
            if (fin) {
                const QJsonObject message = QJsonDocument::fromJson(m_message).object();
                m_message.clear();
                if (!message.isEmpty())
                    emit messageReceived(message);
            }
        }
    }
    if (socket->state() == QAbstractSocket::ConnectedState)
        socket->setProperty("buffer", buffer);
}

void CallServer::writeFrame(QTcpSocket *socket, quint8 opcode, const QByteArray &payload) {
    QByteArray frame;
    frame.append(char(0x80 | opcode));
    const qsizetype n = payload.size();
    if (n < 126) {
        frame.append(char(n));
    } else if (n < 65536) {
        frame.append(char(126));
        frame.append(char((n >> 8) & 0xff));
        frame.append(char(n & 0xff));
    } else {
        frame.append(char(127));
        for (int i = 7; i >= 0; --i)
            frame.append(char((quint64(n) >> (8 * i)) & 0xff));
    }
    socket->write(frame + payload);
}
