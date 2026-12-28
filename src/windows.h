#pragma once

#include <QLocalServer>
#include <QObject>
#include <QPointer>
#include <QQmlContext>
#include <QQuickWindow>

class Backend;
class QQmlEngine;

// The app's windows: each shows Main.qml on its own view of the one session. A
// closed window is hidden, not destroyed, and the next one asked for reuses it,
// with what was being typed in it.
class Windows : public QObject {
    Q_OBJECT

public:
    // first is the window already loaded on backend.
    Windows(QQmlEngine *engine, Backend *backend, QQuickWindow *first, QObject *parent = nullptr);
    ~Windows() override;

    // Opens a window on a chat.
    QQuickWindow *open(const QString &ref);

    static QString socketPath();
    // Asks the app already running for a window; false when none answers.
    static bool askRunning(const QString &path);
    bool listen(const QString &path);

private:
    struct Entry {
        QPointer<QQuickWindow> window;
        Backend *view;
    };
    void adopt(QQuickWindow *window, Backend *view);

    QQmlEngine *m_engine;
    Backend *m_backend;
    QList<Entry> m_entries;
    QList<QQuickWindow *> m_made;
    QLocalServer m_server;
};
