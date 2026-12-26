#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QMutex>
#include <QQueue>
#include <QString>
#include <QWaitCondition>

// The SimpleX chat core, as a few blocking calls that speak JSON. Every call
// blocks for as long as the core takes (a command to the phone takes 50-200 ms),
// so only the worker threads in CoreClient ever make them.
class Core {
public:
    virtual ~Core() = default;

    // Opens (or creates) the database at dbPrefix. Returns an empty string, or
    // what went wrong.
    virtual QString open(const QString &dbPrefix, const QString &key) = 0;
    // A command for this computer's own core (start, remote host control).
    virtual QJsonObject local(const QString &command) = 0;
    // A command run on the phone, through the remote host session rhId.
    virtual QJsonObject remote(int rhId, const QString &command) = 0;
    // The next event, or an empty object after waitMicroseconds.
    virtual QJsonObject receive(int waitMicroseconds) = 0;
    // Called once, after the last command, before the process ends.
    virtual void close() {}
};

// The real core: libsimplex.so, loaded at run time from the SimpleX desktop
// install, so the app builds and tests without it.
class SimplexCore : public Core {
public:
    explicit SimplexCore(QString libraryPath);
    ~SimplexCore() override;

    // Where the library is looked for: MXCHAT_CORE, then the MessagesX desktop
    // install, then the official Flatpak.
    static QString defaultLibraryPath();

    QString open(const QString &dbPrefix, const QString &key) override;
    QJsonObject local(const QString &command) override;
    QJsonObject remote(int rhId, const QString &command) override;
    QJsonObject receive(int waitMicroseconds) override;
    void close() override;

private:
    QJsonObject take(char *json);

    QString m_path;
    void *m_handle = nullptr;
    void *m_ctrl = nullptr;
    char *(*m_migrateInit)(const char *, const char *, const char *, void **) = nullptr;
    char *(*m_sendCmd)(void *, const char *, int) = nullptr;
    char *(*m_sendRemoteCmd)(void *, int, const char *, int) = nullptr;
    char *(*m_recvWait)(void *, int) = nullptr;
    char *(*m_closeStore)(void *) = nullptr;
};

// A core with made-up chats and an always-willing phone, for the tests and for
// `omarchy agent look app`, so neither ever touches the user's real session.
class FakeCore : public Core {
public:
    FakeCore();

    QString open(const QString &, const QString &) override { return {}; }
    QJsonObject local(const QString &command) override;
    QJsonObject remote(int rhId, const QString &command) override;
    QJsonObject receive(int waitMicroseconds) override;

    // Tests push events as the phone would send them.
    void push(const QJsonObject &event);
    // Every command the app sent, in order.
    QStringList commands() const;
    // The commands that start with prefix wait until let go, and the phone refuses the commands that start so.
    void hold(bool held, const QString &prefix = {});
    void refuse(const QString &prefix);

    // Builds a received text message event in a direct chat.
    static QJsonObject incomingFile(int contactId, const QString &name, qint64 itemId, qint64 fileId,
                                    const QString &fileName, const QString &status);
    static QJsonObject incomingText(int contactId, const QString &name, qint64 itemId, const QString &text);

private:
    QJsonArray fakeTags() const;
    QJsonArray m_tags;
    QJsonObject chatList() const;
    QJsonObject chat(const QString &ref) const;

    mutable QMutex m_mutex;
    QWaitCondition m_arrived;
    QQueue<QJsonObject> m_events;
    QStringList m_commands;
    qint64 m_nextItem = 1000;
    QWaitCondition m_released;
    bool m_held = false;
    QString m_heldPrefix;
    void waitWhileHeld(const QString &command);
    QString m_refused;
};
