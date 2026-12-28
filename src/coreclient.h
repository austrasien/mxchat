#pragma once

#include <QElapsedTimer>
#include <QJsonObject>
#include <QTimer>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QQueue>
#include <QThread>

#include <atomic>
#include <functional>
#include <memory>

class Core;

// Runs every call to the Core off the GUI thread: one thread works through the
// commands in order (those that can wait after all the others), one moves files, another waits for events. Both hand their results back to
// the GUI thread as queued signals, already parsed.
class CoreClient : public QObject {
    Q_OBJECT

public:
    explicit CoreClient(std::shared_ptr<Core> core, QObject *parent = nullptr);
    ~CoreClient() override;

    // True once a client went away with a core call that never came back. Its
    // thread still runs, so the process must end without the usual cleanup.
    static bool leftBehind();

    using Reply = std::function<void(const QJsonObject &)>;

    // Opens the database, then starts listening for events. done gets an
    // empty string or the error.
    void open(const QString &dbPrefix, const QString &key, std::function<void(const QString &)> done);
    // Later: work nobody waits for, run only when nothing else is queued.
    // File: a file to or from the phone, which may take minutes: on a thread of
    // its own, one after the other, while the commands go on. The core takes
    // calls from several threads, and its phone session runs them side by side.
    enum Priority { Now, Later, File };
    // A command for this computer's core; rhId < 0, or one run on the phone.
    void send(const QString &command, int rhId, Reply reply = {}, Priority priority = Now);
    // Runs command now and waits for it (quitting: stop the remote host cleanly).
    QJsonObject sendAndWait(const QString &command, int rhId, int timeoutMs);
    // Gives up on every command the phone has not answered: each gets this error
    // for a reply, a late answer is dropped, and what comes next runs on fresh
    // threads, since a call that hangs keeps the one it is on. This computer's own
    // commands go with them, without a reply; evenAlone gives up on those even if
    // none is the phone's.
    void abandon(const QString &error, bool evenAlone = false);

signals:
    void event(const QJsonObject &event);

private:
    struct Queue {
        QMutex mutex;
        QQueue<std::function<void()>> now;
        QQueue<std::function<void()>> later;
    };
    // A command not answered yet. Only the GUI thread looks inside.
    struct Call {
        Reply reply;
        bool phone = false;
        bool done = false;
        int number = 0;
        QString brief;       // for the log
        QElapsedTimer since;
    };
    void post(std::function<void()> work, Priority priority = Now);
    void startWorkers();
    void retireWorkers();

    std::shared_ptr<Core> m_core;
    std::shared_ptr<Queue> m_queue = std::make_shared<Queue>();
    QList<std::shared_ptr<Call>> m_calls;
    QList<QThread *> m_retired;
    int m_sent = 0;
    QTimer m_waiting;  // says in the log which commands hang
    QThread *m_files = nullptr;
    QObject *m_fileWorker = nullptr;
    std::shared_ptr<Queue> m_fileQueue = std::make_shared<Queue>();
    QThread *m_commands = nullptr;
    QObject *m_commandWorker = nullptr;
    QThread *m_listener = nullptr;
    std::shared_ptr<std::atomic_bool> m_stop = std::make_shared<std::atomic_bool>(false);
};
