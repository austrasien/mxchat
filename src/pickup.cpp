#include "pickup.h"

#include "log.h"

#include <QRegularExpression>
#include <QTcpSocket>
#include <QTimer>

Pickup::Pickup(QObject *parent) : QTcpServer(parent) {
    setMaxPendingConnections(4);
    connect(this, &QTcpServer::newConnection, this, [this] {
        while (QTcpSocket *socket = nextPendingConnection()) {
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            const bool allowed = isTailscale(socket->peerAddress()) && !m_code.isEmpty();
            Log::line("session", allowed ? "the phone fetched the code" : "a code was refused to a stranger");
            if (allowed)
                socket->write(m_code.toUtf8() + '\n');
            socket->disconnectFromHost();
            QTimer::singleShot(5000, socket, &QTcpSocket::abort);
        }
    });
}

bool Pickup::isTailscale(const QHostAddress &address) {
    bool v4 = false;
    const quint32 ip = address.toIPv4Address(&v4);
    return v4 && QHostAddress(ip).isInSubnet(QHostAddress(QStringLiteral("100.64.0.0")), 10);
}

QHostAddress Pickup::addressOf(const QString &code) {
    static const QRegularExpression form("^xrcp:/[^@/]+@([0-9.]+):\\d+#/\\?");
    return QHostAddress(form.match(code).captured(1));
}

void Pickup::offer(const QString &code) {
    const QHostAddress address = addressOf(code);
    m_code = isTailscale(address) ? code : QString();
    if (m_code.isEmpty()) {
        close();
        return;
    }
    if (isListening() && serverAddress() == address)
        return;
    close();
    if (!listen(address, m_port))
        Log::line("session", "the code cannot be fetched: " + errorString());
}
