#include "coreclient.h"

#include "core.h"

#include <QCoreApplication>
#include <QMetaObject>
#include <QPointer>
#include <QSemaphore>

#include <algorithm>
#include <utility>

namespace {
std::atomic_bool s_leftBehind = false;
}

bool CoreClient::leftBehind() { return s_leftBehind; }

CoreClient::CoreClient(std::shared_ptr<Core> core, QObject *parent) : QObject(parent), m_core(std::move(core)) {
    startWorkers();
}

void CoreClient::startWorkers() {
    m_commands = new QThread;
    m_files = new QThread;
    m_commandWorker = new QObject;
    m_commandWorker->moveToThread(m_commands);
    connect(m_commands, &QThread::finished, m_commandWorker, &QObject::deleteLater);
    m_commands->setObjectName("mxchat-commands");
    m_commands->start();
    m_fileWorker = new QObject;
    m_fileWorker->moveToThread(m_files);
    connect(m_files, &QThread::finished, m_fileWorker, &QObject::deleteLater);
    m_files->setObjectName("mxchat-files");
    m_files->start();
}

// The threads end once the call they are on comes back, if it ever does.
void CoreClient::retireWorkers() {
    for (const auto &queue : {m_queue, m_fileQueue}) {
        QMutexLocker lock(&queue->mutex);
        queue->now.clear();
        queue->later.clear();
    }
    m_retired.removeIf([](QThread *thread) {
        const bool ended = thread->isFinished();
        if (ended)
            delete thread;
        return ended;
    });
    for (QThread *thread : {m_commands, m_files}) {
        thread->quit();
        m_retired << thread;
    }
    m_queue = std::make_shared<Queue>();
    m_fileQueue = std::make_shared<Queue>();
}

void CoreClient::abandon(const QString &error) {
    if (std::none_of(m_calls.begin(), m_calls.end(), [](const auto &call) { return call->phone; }))
        return;
    retireWorkers();
    startWorkers();
    const auto calls = std::exchange(m_calls, {});
    for (const auto &call : calls)
        call->done = true;
    const QJsonObject answer{{"error", QJsonObject{{"type", error}}}};
    for (const auto &call : calls)
        if (call->phone && call->reply)
            call->reply(answer);
}

CoreClient::~CoreClient() {
    m_stop->store(true);
    {
        QMutexLocker lock(&m_queue->mutex);
        m_queue->later.clear();
    }
    {
        QMutexLocker lock(&m_fileQueue->mutex);
        m_fileQueue->now.clear();
    }
    m_files->quit();
    // The phone session is stopped by now, which ends a transfer. One that still
    // hangs is left to the end of the process, with the core it is using.
    bool idle = m_files->wait(3000);
    if (idle)
        delete m_files;
    for (QThread *thread : std::as_const(m_retired)) {
        if (thread->wait(200))
            delete thread;
        else
            idle = false;
    }
    if (m_listener) {
        // The listener wakes at least every half second to see the flag.
        if (m_listener->wait(2000))
            delete m_listener;
        else
            s_leftBehind = true;
    }
    // Never wait for the core without a limit: a call that hangs would keep the
    // process alive with no window, holding the lock and the database.
    if (idle) {
        auto closed = std::make_shared<QSemaphore>();
        QMetaObject::invokeMethod(m_commandWorker, [core = m_core, closed] {
            core->close();
            closed->release();
        }, Qt::QueuedConnection);
        closed->tryAcquire(1, 3000);
    }
    m_commands->quit();
    if (m_commands->wait(500))
        delete m_commands;
    else
        s_leftBehind = true;
    if (!idle)
        s_leftBehind = true;
}

// Each post runs one piece of work: the first that matters now, else one that can wait.
void CoreClient::post(std::function<void()> work, Priority priority) {
    const std::shared_ptr<Queue> queue = priority == File ? m_fileQueue : m_queue;
    {
        QMutexLocker lock(&queue->mutex);
        (priority == Later ? queue->later : queue->now).enqueue(std::move(work));
    }
    QMetaObject::invokeMethod(priority == File ? m_fileWorker : m_commandWorker, [queue] {
        std::function<void()> next;
        {
            QMutexLocker lock(&queue->mutex);
            if (!queue->now.isEmpty())
                next = queue->now.dequeue();
            else if (!queue->later.isEmpty())
                next = queue->later.dequeue();
        }
        if (next)
            next();
    }, Qt::QueuedConnection);
}

void CoreClient::open(const QString &dbPrefix, const QString &key, std::function<void(const QString &)> done) {
    QPointer<CoreClient> self(this);
    post([self, core = m_core, dbPrefix, key, done, stop = m_stop] {
        const QString error = core->open(dbPrefix, key);
        QMetaObject::invokeMethod(
            qApp, [self, error, done, core, stop] {
                if (!self)
                    return;
                if (error.isEmpty() && !self->m_listener) {
                    self->m_listener = QThread::create([self, core, stop] {
                        while (!stop->load()) {
                            const QJsonObject ev = core->receive(500000);
                            if (ev.isEmpty())
                                continue;
                            QMetaObject::invokeMethod(qApp, [self, ev] {
                                if (self)
                                    emit self->event(ev);
                            });
                        }
                    });
                    self->m_listener->setObjectName("mxchat-events");
                    self->m_listener->start();
                }
                if (done)
                    done(error);
            },
            Qt::QueuedConnection);
    });
}

void CoreClient::send(const QString &command, int rhId, Reply reply, Priority priority) {
    QPointer<CoreClient> self(this);
    auto call = std::make_shared<Call>();
    call->reply = std::move(reply);
    call->phone = rhId >= 0 || priority == File;
    m_calls << call;
    post([self, core = m_core, command, rhId, call] {
        const QJsonObject res = rhId < 0 ? core->local(command) : core->remote(rhId, command);
        QMetaObject::invokeMethod(
            qApp, [self, res, call] {
                if (!self || call->done)
                    return;
                call->done = true;
                self->m_calls.removeOne(call);
                if (call->reply)
                    call->reply(res);
            },
            Qt::QueuedConnection);
    }, priority);
}

QJsonObject CoreClient::sendAndWait(const QString &command, int rhId, int timeoutMs) {
    auto result = std::make_shared<QJsonObject>();
    auto done = std::make_shared<QSemaphore>();
    post([core = m_core, command, rhId, result, done] {
        *result = rhId < 0 ? core->local(command) : core->remote(rhId, command);
        done->release();
    });
    done->tryAcquire(1, timeoutMs);
    return *result;
}
