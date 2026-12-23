#pragma once

#include <QJsonObject>
#include <QObject>
#include <QThread>

#include <atomic>
#include <functional>
#include <memory>

class Core;

// Runs every call to the Core off the GUI thread: one thread works through the
// commands in order, another waits for events. Both hand their results back to
// the GUI thread as queued signals, already parsed.
class CoreClient : public QObject {
    Q_OBJECT

public:
    explicit CoreClient(std::shared_ptr<Core> core, QObject *parent = nullptr);
    ~CoreClient() override;

    using Reply = std::function<void(const QJsonObject &)>;

    // Opens the database, then starts listening for events. done gets an
    // empty string or the error.
    void open(const QString &dbPrefix, const QString &key, std::function<void(const QString &)> done);
    // A command for this computer's core; rhId < 0, or one run on the phone.
    void send(const QString &command, int rhId, Reply reply = {});
    // Runs command now and waits for it (quitting: stop the remote host cleanly).
    QJsonObject sendAndWait(const QString &command, int rhId, int timeoutMs);

signals:
    void event(const QJsonObject &event);

private:
    std::shared_ptr<Core> m_core;
    QThread m_commands;
    QObject *m_commandWorker = nullptr;
    QThread *m_listener = nullptr;
    std::shared_ptr<std::atomic_bool> m_stop = std::make_shared<std::atomic_bool>(false);
};
