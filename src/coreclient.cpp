#include "coreclient.h"

#include "core.h"

#include <QCoreApplication>
#include <QMetaObject>
#include <QPointer>
#include <QSemaphore>

CoreClient::CoreClient(std::shared_ptr<Core> core, QObject *parent) : QObject(parent), m_core(std::move(core)) {
    m_commandWorker = new QObject;
    m_commandWorker->moveToThread(&m_commands);
    connect(&m_commands, &QThread::finished, m_commandWorker, &QObject::deleteLater);
    m_commands.setObjectName("mxchat-commands");
    m_commands.start();
}

CoreClient::~CoreClient() {
    m_stop->store(true);
    {
        QMutexLocker lock(&m_queue->mutex);
        m_queue->later.clear();
    }
    if (m_listener) {
        // The listener wakes at least every half second to see the flag.
        m_listener->wait(2000);
        delete m_listener;
    }
    QMetaObject::invokeMethod(m_commandWorker, [core = m_core] { core->close(); }, Qt::BlockingQueuedConnection);
    m_commands.quit();
    m_commands.wait(3000);
}

// Each post runs one piece of work: the first that matters now, else one that can wait.
void CoreClient::post(std::function<void()> work, Priority priority) {
    {
        QMutexLocker lock(&m_queue->mutex);
        (priority == Later ? m_queue->later : m_queue->now).enqueue(std::move(work));
    }
    QMetaObject::invokeMethod(m_commandWorker, [queue = m_queue] {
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
    post([self, core = m_core, command, rhId, reply] {
        const QJsonObject res = rhId < 0 ? core->local(command) : core->remote(rhId, command);
        if (!reply)
            return;
        QMetaObject::invokeMethod(
            qApp, [self, res, reply] {
                if (self)
                    reply(res);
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
