#pragma once

#include <QObject>
#include <QTimer>

// Tells when the screen is locked and unlocked. Hyprland announces neither, so it
// is asked every two seconds on its own socket, which costs next to nothing.
class LockWatch : public QObject {
    Q_OBJECT

public:
    explicit LockWatch(const QString &socket = hyprlandSocket(), QObject *parent = nullptr);
    void start(int everyMs = 2000);
    static QString hyprlandSocket();

signals:
    void lockedChanged(bool locked);

private:
    void ask();

    QString m_socket;
    QTimer m_timer;
    bool m_locked = false;
};
