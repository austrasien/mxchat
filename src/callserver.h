#pragma once

#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QTcpServer>

class QTcpSocket;

// The page that runs a call's WebRTC is SimpleX's own (call.html, call.js), as
// the SimpleX desktop app serves it: over http on localhost, from the files in
// its install, talking to the app through one WebSocket. Both ask for a random
// token, so no other page on the machine can join.
//
// This is the smallest server that does that: GET for the files, and RFC 6455
// text frames (masked from the page, with 16- and 64-bit lengths, fragments,
// ping and close) for the messages.
class CallServer : public QObject {
    Q_OBJECT

public:
    explicit CallServer(QString root, QObject *parent = nullptr);
    ~CallServer() override;

    // Listens on 127.0.0.1, at the port SimpleX uses or any free one.
    bool start(quint16 port = 50395);
    void stop();
    bool listening() const { return m_server.isListening(); }
    quint16 port() const { return m_server.serverPort(); }
    QString token() const { return m_token; }
    QString pageUrl() const;
    bool connected() const { return m_socket != nullptr; }

    // To the page: {"command": {...}}.
    void send(const QJsonObject &message);

    // Where the SimpleX desktop app keeps the call page, beside its core.
    static QString jarBeside(const QString &corePath);

signals:
    void pageConnected();
    void messageReceived(const QJsonObject &message);
    void pageClosed();

private:
    void onConnection();
    void readHttp(QTcpSocket *socket);
    void readFrames(QTcpSocket *socket);
    void serveFile(QTcpSocket *socket, const QString &path);
    void reply(QTcpSocket *socket, int status, const QByteArray &reason, const QByteArray &type, const QByteArray &body);
    void writeFrame(QTcpSocket *socket, quint8 opcode, const QByteArray &payload);

    QString m_root;
    QString m_token;
    QTcpServer m_server;
    QPointer<QTcpSocket> m_socket;  // the page, once it has opened the WebSocket
    QByteArray m_message;           // a fragmented message, as it arrives
};
