#include "lockwatch.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>

LockWatch::LockWatch(const QString &socket, QObject *parent) : QObject(parent), m_socket(socket) {
    connect(&m_timer, &QTimer::timeout, this, &LockWatch::ask);
}

QString LockWatch::hyprlandSocket() {
    const QString instance = qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE");
    return instance.isEmpty() ? QString() : qEnvironmentVariable("XDG_RUNTIME_DIR") + "/hypr/" + instance + "/.socket.sock";
}

void LockWatch::start(int everyMs) {
    if (!m_socket.isEmpty())
        m_timer.start(everyMs);
}

void LockWatch::ask() {
    auto *socket = new QLocalSocket(this);
    connect(socket, &QLocalSocket::connected, socket, [socket] { socket->write("j/locked"); });
    connect(socket, &QLocalSocket::errorOccurred, socket, &QObject::deleteLater);
    connect(socket, &QLocalSocket::disconnected, this, [this, socket] {
        const QJsonValue locked = QJsonDocument::fromJson(socket->readAll()).object().value("locked");
        socket->deleteLater();
        // Any other answer tells nothing: keep what was known.
        if (!locked.isBool() || locked.toBool() == m_locked)
            return;
        m_locked = locked.toBool();
        emit lockedChanged(m_locked);
    });
    QTimer::singleShot(1500, socket, &QObject::deleteLater);
    socket->connectToServer(m_socket);
}
