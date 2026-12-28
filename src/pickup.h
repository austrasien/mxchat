#pragma once

#include <QHostAddress>
#include <QTcpServer>

// Hands the code of the QR to the phone over Tailscale, so a phone this app is
// already linked to connects again without a scan. The phone asks; this computer
// never calls it. The code opens nothing by itself: the core lets in only the phone
// whose certificate it knows, and the phone checks the signature of the computer it
// knows. The first link still goes through the camera.
class Pickup : public QTcpServer {
    Q_OBJECT

public:
    static constexpr quint16 kPort = 45602;
    explicit Pickup(QObject *parent = nullptr);

    // The code to hand out; none closes the door. Only one for a Tailscale address is.
    void offer(const QString &code);
    void setPort(quint16 port) { m_port = port; }

    // 100.64.0.0/10, the addresses Tailscale gives.
    static bool isTailscale(const QHostAddress &address);
    // The address a code tells the phone to come to.
    static QHostAddress addressOf(const QString &code);

private:
    QString m_code;
    quint16 m_port = kPort;
};
