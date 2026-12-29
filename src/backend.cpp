#include "backend.h"

#include "log.h"

#include <algorithm>
#include <utility>
#include <QSaveFile>

#include "core.h"
#include "coreclient.h"
#include "filepicker.h"
#include "calls.h"
#include "callserver.h"

#include <QClipboard>
#include <QBuffer>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QMimeData>
#include <QProcess>
#include <QTemporaryFile>
#include <QUrl>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QNetworkInterface>

namespace {

// The address the phone reaches this computer on: Tailscale when it is up,
// since the phone is rarely on the same network, else the first private one.
QPair<QString, QString> bindAddress() {
    QPair<QString, QString> fallback;
    for (const QNetworkInterface &iface : QNetworkInterface::allInterfaces()) {
        if (!(iface.flags() & QNetworkInterface::IsUp) || (iface.flags() & QNetworkInterface::IsLoopBack))
            continue;
        for (const QNetworkAddressEntry &entry : iface.addressEntries()) {
            if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol)
                continue;
            if (iface.name() == "tailscale0")
                return {entry.ip().toString(), iface.name()};
            if (fallback.first.isEmpty())
                fallback = {entry.ip().toString(), iface.name()};
        }
    }
    return fallback;
}

constexpr int kNewHostPort = 45601;
constexpr int kPrefetch = 12;
constexpr int kPageSize = 100;
// The longest answer the hub allows an agent is 60 min: past this its end was missed.
constexpr int kBusyMaxMs = 65 * 60 * 1000;
constexpr int kHostTries = 3;
// New messages come as events, so a chat read from the phone stays good for long.
constexpr qint64 kFreshMs = 120 * 60 * 1000;

// Nearly always the end; before the messages still on their way.
void insertInOrder(QList<Message> &items, const Message &m) {
    qsizetype at = items.size();
    while (at > 0 && items.at(at - 1).itemId > m.itemId)
        --at;
    items.insert(at, m);
}

}  // namespace

Shared::Shared() = default;
Shared::~Shared() = default;

void Backend::watchChats() {
    m_shared->views << this;
    m_switcher.setSourceModel(&m_chats);
    m_visible.setSourceModel(&m_chats);
    m_recent.setSortRole(ChatListModel::TimeRole);
    m_recent.setSourceModel(&m_chats);
    m_recent.sort(0, Qt::DescendingOrder);
    connect(&m_visible, &ChatFilterModel::countChanged, this, &Backend::currentChanged);
    connect(this, &Backend::currentChanged, this, &Backend::tagsChanged);
    connect(this, &Backend::currentChanged, this, &Backend::currentSettingsChanged);
    connect(&m_chats, &QAbstractItemModel::dataChanged, this, &Backend::currentSettingsChanged);
    connect(&m_chats, &QAbstractItemModel::modelReset, this, &Backend::currentSettingsChanged);
    connect(&m_visible, &QAbstractItemModel::rowsInserted, this, &Backend::refreshNumbered);
    connect(&m_visible, &QAbstractItemModel::rowsRemoved, this, &Backend::refreshNumbered);
    connect(&m_visible, &QAbstractItemModel::rowsMoved, this, &Backend::refreshNumbered);
    connect(&m_visible, &QAbstractItemModel::modelReset, this, &Backend::refreshNumbered);
    connect(&m_visible, &QAbstractItemModel::layoutChanged, this, &Backend::refreshNumbered);
    connect(&m_chats, &QAbstractItemModel::rowsMoved, this, &Backend::currentChanged);
    connect(&m_chats, &QAbstractItemModel::rowsInserted, this, &Backend::currentChanged);
    connect(&m_chats, &QAbstractItemModel::modelReset, this, &Backend::currentChanged);
    refreshNumbered();
}

Backend::Backend(Backend *root) : m_shared(root->m_shared), m_root(root) {
    m_windowActive = m_windowOpen = false;
    connect(root, &Backend::stateChanged, this, &Backend::stateChanged);
    connect(root, &Backend::agentsChanged, this, &Backend::agentsChanged);
    connect(root, &Backend::tagsChanged, this, &Backend::tagsChanged);
    watchChats();
}

Backend *Backend::addView() { return new Backend(m_root); }

QList<Backend *> Backend::viewsOf(const QString &ref) const {
    QList<Backend *> views;
    for (Backend *view : std::as_const(m_shared->views))
        if (view->showing(ref))
            views << view;
    return views;
}

Backend *Backend::front() const {
    if (m_shared->lastActive && m_shared->lastActive->m_windowOpen)
        return m_shared->lastActive;
    for (Backend *view : std::as_const(m_shared->views))
        if (view->m_windowOpen)
            return view;
    return m_root;
}

void Backend::tell(const QString &text) { emit (m_windowOpen ? this : front())->notice(text); }

void Backend::setWindowOpen(bool open) {
    m_windowOpen = open;
    Log::line("window", QStringLiteral("%1 %2").arg(m_shared->views.indexOf(this)).arg(open ? "opened" : "closed"));
    if (!open)
        setWindowActive(false);
}

void Backend::logHealth() const {
    Log::health(int(std::count_if(m_shared->views.cbegin(), m_shared->views.cend(), [](const Backend *v) { return v->m_windowOpen; })),
                int(m_cache.size()));
}

void Backend::openWindow(const QString &ref) { emit windowRequested(ref.isEmpty() ? m_currentRef : ref); }

Backend::Backend(std::shared_ptr<Core> core, QString dataDir, QObject *parent)
    : QObject(parent), m_shared(std::make_shared<Shared>()), m_root(this) {
    m_core = std::move(core);
    m_dataDir = std::move(dataDir);
    watchChats();
    m_calls = std::make_unique<Calls>([this](const QString &command, std::function<void(const QJsonObject &)> reply) {
        remote(command, std::move(reply));
    }, m_dataDir + "/call-page");
    m_calls->setPageSource(CallServer::jarBeside(SimplexCore::defaultLibraryPath()));
    connect(m_calls.get(), &Calls::notice, this, [this](const QString &text) { front()->tell(text); });
    connect(m_calls.get(), &Calls::incoming, this, [this](const QString &ref, const QString &name, const QString &media) {
        if (!m_notify)
            return;
        QDBusMessage call = QDBusMessage::createMethodCall("org.freedesktop.Notifications", "/org/freedesktop/Notifications",
                                                           "org.freedesktop.Notifications", "Notify");
        const QVariantMap hints{{"desktop-entry", QStringLiteral("mxchat")}, {"category", QStringLiteral("call.incoming")},
                                {"urgency", QVariant::fromValue(uchar(2))}};
        call << QStringLiteral("Messages X") << uint(0) << QStringLiteral("call-start") << name
             << (media == "video" ? tr("Video call") : tr("Audio call"))
             << QStringList{"default", tr("Open"), "accept", tr("Answer"), "reject", tr("Decline")} << hints << int(30000);
        auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(call), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, ref] {
            QDBusPendingReply<uint> reply = *watcher;
            if (!reply.isError())
                m_notified.insert(reply.value(), "call:" + ref);
            watcher->deleteLater();
        });
    });
    connect(m_calls.get(), &Calls::changed, this, &Backend::pauseWhenFree);
    m_ecoute = QDir::homePath() + "/.local/bin/ecoute-reunion";
    m_irlMark = qEnvironmentVariable("XDG_STATE_HOME", QDir::homePath() + "/.local/state") + "/ecoute-reunion/irl";
    m_shared->callWatch.setInterval(3000);
    connect(&m_shared->callWatch, &QTimer::timeout, this, &Backend::checkFollowedCall);
    QDBusConnection::sessionBus().connect("org.freedesktop.Notifications", "/org/freedesktop/Notifications",
                                          "org.freedesktop.Notifications", "ActionInvoked", this,
                                          SLOT(onNotificationAction(uint, QString)));
    m_agentAnswer.setSingleShot(true);
    m_agentAnswer.setInterval(20000);
    connect(&m_agentAnswer, &QTimer::timeout, this, [this] {
        if (!m_agentPending)
            return;
        m_agentPending = false;
        m_waiting.remove(m_agentRef);
        emit m_root->agentsChanged();
        front()->tell(tr("No answer from the hub"));
    });
    // The agents seen before, so the button shows from the first look.
    QFile known(m_dataDir + "/agents");
    if (known.open(QIODevice::ReadOnly))
        for (const QByteArray &line : known.readAll().split('\n'))
            if (!line.trimmed().isEmpty())
                m_agents.insert(QString::fromUtf8(line.trimmed()));
    // The order the user gave the favourites.
    QFile order(m_dataDir + "/favorites-order");
    if (order.open(QIODevice::ReadOnly)) {
        QStringList refs;
        for (const QByteArray &line : order.readAll().split('\n'))
            if (!line.trimmed().isEmpty())
                refs << QString::fromUtf8(line.trimmed());
        m_chats.setFavoriteOrder(refs);
    }
    m_reconnect.setSingleShot(true);
    m_reconnect.setInterval(1500);
    connect(&m_reconnect, &QTimer::timeout, this, &Backend::reconnect);
    m_shared->hostAnswer.setSingleShot(true);
    m_shared->hostAnswer.setInterval(10000);
    connect(&m_shared->hostAnswer, &QTimer::timeout, this, [this] {
        if (m_rhId >= 0 || !m_client || m_stopped)
            return;
        m_client->abandon({}, true);
        m_hostStarted = true;  // it may have started all the same: stop it first
        hostFailed(tr("the SimpleX core does not answer. Quit (Ctrl+Q) and start Messages X again."));
    });
    setPhoneWatch(30000, 10000);
    m_silence.setSingleShot(true);
    connect(&m_ping, &QTimer::timeout, this, &Backend::ping);
    connect(&m_silence, &QTimer::timeout, this, [this] { setAnswering(false); });
}

Backend::~Backend() {
    if (isFirst()) {
        stop();
        delete std::exchange(m_client, nullptr);
        for (Backend *view : QList<Backend *>(m_shared->views))
            if (view != this)
                delete view;
        m_calls.reset();
    }
    m_shared->views.removeOne(this);
}

QString Backend::currentName() const {
    const int row = m_chats.indexOf(m_currentRef);
    return row < 0 ? QString() : m_chats.at(row).name;
}

QString Backend::currentType() const {
    const int row = m_chats.indexOf(m_currentRef);
    return row < 0 ? QString() : m_chats.at(row).type;
}

void Backend::setState(const QString &state, const QString &error) {
    if (state != m_state || error != m_error)
        Log::line("session", state + (error.isEmpty() ? QString() : ": " + error));
    m_state = state;
    m_error = error;
    emit m_root->stateChanged();
}

void Backend::setLoading(bool loading) {
    if (loading == m_loading)
        return;
    m_loading = loading;
    emit loadingChanged();
}

void Backend::setWindowActive(bool active) {
    if (active == m_windowActive)
        return;
    m_windowActive = active;
    Log::line("window", QStringLiteral("%1 %2").arg(m_shared->views.indexOf(this)).arg(active ? "active" : "left"));
    if (active)
        m_shared->lastActive = this;
    emit windowActiveChanged();
    // Coming back to the window reads what arrived in the open chat meanwhile.
    if (active && !m_currentRef.isEmpty()) {
        const int row = m_chats.indexOf(m_currentRef);
        if (row >= 0 && m_chats.at(row).unread > 0)
            markRead(m_currentRef);
        if (stale())
            catchUp();
    }
}

void Backend::start() {
    if (m_client)
        return;
    QDir().mkpath(m_dataDir + "/simplex");
    // One window per database: two would fight over the phone's one session.
    m_lock = std::make_unique<QLockFile>(m_dataDir + "/mxchat.lock");
    m_lock->setStaleLockTime(0);
    if (!m_lock->tryLock(0)) {
        setState("error", tr("Messages X is already open."));
        return;
    }
    m_client = new CoreClient(m_core);
    connect(m_client, &CoreClient::event, this, &Backend::onEvent);
    m_client->open(m_dataDir + "/simplex/simplex_v1", QString(), [this](const QString &error) {
        if (!error.isEmpty()) {
            setState("error", error);
            return;
        }
        // There is no profile on this computer, only the phone's: the core
        // answers noActiveUser, which is expected.
        // Where the core keeps the files it fetches from the phone.
        const QJsonObject paths{{"appFilesFolder", m_dataDir + "/files"},
                                {"appTempFolder", m_dataDir + "/tmp"},
                                {"appAssetsFolder", m_dataDir + "/assets"},
                                {"appRemoteHostsFolder", m_dataDir + "/remote_hosts"}};
        for (const QString &key : paths.keys())
            QDir().mkpath(paths.value(key).toString());
        m_client->send("/set file paths " + QString::fromUtf8(QJsonDocument(paths).toJson(QJsonDocument::Compact)), -1);
        m_client->send("/_start main=on", -1);
        m_shared->hostAnswer.start();
        m_client->send("/list remote hosts", -1, [this](const QJsonObject &reply) { startHost(reply); });
    });
}

void Backend::setHostWatch(int limitMs, int retryMs) {
    m_shared->hostAnswer.setInterval(limitMs);
    m_reconnect.setInterval(retryMs);
}

void Backend::setLocked(bool locked) {
    if (locked == m_shared->locked)
        return;
    m_shared->locked = locked;
    Log::line("session", locked ? "the screen is locked" : "the screen is unlocked");
    if (locked) {
        pauseWhenFree();
    } else if (std::exchange(m_shared->paused, false)) {
        reconnect();
    }
}

void Backend::pauseWhenFree() {
    if (!m_shared->locked || m_shared->paused || !m_client || m_stopped || !m_calls->state().isEmpty())
        return;
    m_shared->paused = true;
    m_reconnect.stop();
    m_shared->hostAnswer.stop();
    m_shared->hostTries = 0;
    const int id = m_rhId >= 0 ? m_rhId : m_knownHost;
    const bool started = m_hostStarted || m_rhId >= 0;
    leavePhone();
    m_hostStarted = false;
    m_invitation.clear();
    setState("disconnected");
    if (started)
        m_client->send(id < 0 ? QString("/stop remote host new") : QString("/stop remote host %1").arg(id), -1);
}

void Backend::forgetPhone() {
    if (!m_client || m_rhId >= 0 || m_knownHost < 0 || m_shared->paused)
        return;
    const int id = m_knownHost;
    const QString stop = QString("/stop remote host %1").arg(id);
    m_hostStarted = false;
    m_invitation.clear();
    setState("disconnected");
    m_shared->hostAnswer.start();
    m_client->send(stop, -1, [this, id](const QJsonObject &) {
        m_client->send(QString("/delete remote host %1").arg(id), -1, [this](const QJsonObject &reply) {
            if (const QString error = chatdata::errorOf(reply); !error.isEmpty()) {
                hostFailed(error);
                return;
            }
            m_knownHost = -1;
            m_hostName.clear();
            reconnect();
        });
    });
}

void Backend::hostFailed(const QString &error) {
    m_shared->hostAnswer.stop();
    Log::line("session", QStringLiteral("no code, try %1 of %2").arg(m_shared->hostTries + 1).arg(kHostTries));
    if (++m_shared->hostTries < kHostTries) {
        m_reconnect.start();
        return;
    }
    m_shared->hostTries = 0;
    setState("error", tr("The phone session could not start: %1").arg(error));
}

void Backend::startHost(const QJsonObject &hostList) {
    if (m_shared->paused)
        return;
    // Without the list, the phone would be taken for a new one.
    if (const QString error = chatdata::errorOf(hostList); !error.isEmpty()) {
        hostFailed(error);
        return;
    }
    const QJsonArray hosts = chatdata::resultOf(hostList).value("remoteHosts").toArray();
    QString command;
    if (!hosts.isEmpty()) {
        // The phone this app was paired with; it reconnects to the same address.
        const QJsonObject host = hosts.first().toObject();
        m_knownHost = host.value("remoteHostId").toInt();
        m_hostName = host.value("hostDeviceName").toString();
        m_storePath = host.value("storePath").toString();
        QJsonObject bind = host.value("bindAddress_").toObject();
        QString address = bind.value("address").toString();
        QString iface = bind.value("interface").toString();
        if (address.isEmpty()) {
            std::tie(address, iface) = bindAddress();
        }
        const int port = host.value("bindPort_").toInt(kNewHostPort);
        command = QString("/start remote host %1 multicast=off").arg(m_knownHost);
        if (!address.isEmpty())
            command += QString(" addr=%1 iface=%2").arg(address, QString::fromUtf8(QJsonDocument(QJsonArray{iface}).toJson(QJsonDocument::Compact)).mid(1).chopped(1));
        command += QString(" port=%1").arg(port);
    } else {
        m_knownHost = -1;
        const auto [address, iface] = bindAddress();
        if (address.isEmpty()) {
            m_shared->hostAnswer.stop();
            setState("error", tr("No network to reach the phone on: connect Tailscale or a network."));
            return;
        }
        command = QString("/start remote host new addr=%1 iface=%2 port=%3")
                      .arg(address, QString::fromUtf8(QJsonDocument(QJsonArray{iface}).toJson(QJsonDocument::Compact)).mid(1).chopped(1))
                      .arg(kNewHostPort);
    }
    m_client->send(command, -1, [this](const QJsonObject &reply) {
        const QString error = chatdata::errorOf(reply);
        if (!error.isEmpty()) {
            hostFailed(error);
            return;
        }
        m_shared->hostAnswer.stop();
        m_shared->hostTries = 0;
        // Locked while the code was on its way.
        if (m_shared->paused) {
            m_client->send(m_knownHost < 0 ? QString("/stop remote host new") : QString("/stop remote host %1").arg(m_knownHost), -1);
            return;
        }
        m_hostStarted = true;
        m_invitation = chatdata::resultOf(reply).value("invitation").toString();
        m_sessionCode.clear();
        // The phone may already have connected while the reply travelled.
        if (m_rhId < 0)
            setState(m_knownHost < 0 ? "pairing" : "waiting");
    });
}

void Backend::reconnect() {
    if (!m_client || m_shared->paused || (m_rhId >= 0 && m_answering))
        return;
    m_reconnect.stop();
    if (m_rhId >= 0) {
        leavePhone();
        setState("disconnected");
    }
    m_shared->hostAnswer.start();
    auto restart = [this](const QJsonObject &) {
        m_client->send("/list remote hosts", -1, [this](const QJsonObject &reply) { startHost(reply); });
    };
    if (m_hostStarted)
        m_client->send(m_knownHost < 0 ? QString("/stop remote host new") : QString("/stop remote host %1").arg(m_knownHost), -1, restart);
    else
        restart({});
    m_hostStarted = false;
}

void Backend::stop() {
    if (!m_client || m_stopped)
        return;
    m_stopped = true;
    if (m_hostStarted || m_rhId >= 0) {
        const int id = m_rhId >= 0 ? m_rhId : m_knownHost;
        m_client->sendAndWait(id < 0 ? QString("/stop remote host new") : QString("/stop remote host %1").arg(id), -1, 1500);
    }
}

void Backend::onEvent(const QJsonObject &event) {
    const QJsonObject r = chatdata::resultOf(event);
    const QString type = r.value("type").toString();
    Log::line("event", type);

    if (type.startsWith("call")) {
        m_calls->onEvent(r);
        return;
    }
    if (type == "remoteHostSessionCode") {
        m_sessionCode = r.value("sessionCode").toString();
        if (m_rhId < 0 && !m_shared->paused)
            setState("verifying");
        return;
    }
    if (type == "remoteHostConnected") {
        const QJsonObject host = r.value("remoteHost").toObject();
        if (!host.value("storePath").toString().isEmpty())
            m_storePath = host.value("storePath").toString();
        onConnected(host.value("remoteHostId").toInt(), host.value("hostDeviceName").toString());
        return;
    }
    if (type == "remoteHostStopped") {
        if (m_stopped || m_shared->paused)
            return;
        leavePhone();
        m_hostStarted = false;
        setState("disconnected");
        // Offer a new session right away; the phone scans the new code.
        m_reconnect.start();
        return;
    }

    // Everything else is the phone's chat events, tagged with its session.
    if (m_rhId < 0 || event.value("remoteHostId").toInt(-1) != m_rhId)
        return;
    if (type == "newChatItems") {
        addItems(r.value("chatItems").toArray(), true);
    } else if (type == "chatItemUpdated") {
        const QJsonObject aci = r.value("chatItem").toObject();
        updateItem(aci.value("chatInfo").toObject(), aci.value("chatItem").toObject());
    } else if (type == "chatItemReaction") {
        // Someone reacted: the event carries the message with its new counts.
        const QJsonObject reaction = r.value("reaction").toObject();
        updateItem(reaction.value("chatInfo").toObject(),
                   reaction.value("chatReaction").toObject().value("chatItem").toObject());
    } else if (type == "chatItemsStatusesUpdated") {
        for (const QJsonValue &v : r.value("chatItems").toArray()) {
            const QJsonObject aci = v.toObject();
            // A message written on the phone itself may come only as a status, never as new.
            const QJsonObject item = aci.value("chatItem").toObject();
            if (!chatdata::isHidden(item))
                addMissing(chatdata::refOf(aci.value("chatInfo").toObject()), chatdata::messageFrom(item));
            updateItem(aci.value("chatInfo").toObject(), item);
        }
    } else if (r.value("chatItem").toObject().contains("chatInfo")) {
        // File progress and the like: the event carries the message as it is now.
        const QJsonObject aci = r.value("chatItem").toObject();
        const QJsonObject item = aci.value("chatItem").toObject();
        updateItem(aci.value("chatInfo").toObject(), item);
        const qint64 id = item.value("meta").toObject().value("itemId").toInteger();
        if (type == "rcvFileComplete" && m_openWhenReceived.contains(id)) {
            m_openWhenReceived.remove(id);
            fetchRemoteFile(chatdata::messageFrom(item), true);
        }
    } else if (type == "chatItemsDeleted") {
        for (const QJsonValue &v : r.value("chatItemDeletions").toArray()) {
            const QJsonObject d = v.toObject();
            const QJsonObject deleted = d.value("deletedChatItem").toObject();
            const QJsonObject to = d.value("toChatItem").toObject();
            if (!to.isEmpty())
                updateItem(to.value("chatInfo").toObject(), to.value("chatItem").toObject());
            else
                removeItem(deleted.value("chatInfo").toObject(), deleted.value("chatItem").toObject());
        }
    }
}

void Backend::onConnected(int rhId, const QString &name) {
    if (m_shared->paused) {
        m_client->send(QString("/stop remote host %1").arg(rhId), -1);
        return;
    }
    m_rhId = rhId;
    m_knownHost = rhId;
    m_hostStarted = true;
    if (!name.isEmpty())
        m_hostName = name;
    m_invitation.clear();
    m_shared->hostAnswer.stop();
    m_shared->hostTries = 0;
    m_answering = true;
    m_pinging = false;
    m_ping.start();
    checkFollowedCall();
    setState("connected");
    loadChats();
}

void Backend::setPhoneWatch(int everyMs, int limitMs) {
    m_ping.setInterval(everyMs);
    m_silence.setInterval(limitMs);
}

void Backend::setAnswering(bool answering) {
    if (answering == m_answering)
        return;
    m_answering = answering;
    Log::line("session", answering ? "the phone answers again" : "the phone does not answer");
    // Back from a silence: something may have been missed.
    if (answering) {
        m_shared->readAt.clear();
        for (Backend *view : std::as_const(m_shared->views))
            if (view->m_windowOpen && !view->m_currentRef.isEmpty())
                view->catchUp();
    }
    emit m_root->stateChanged();
}

// It takes its turn behind the other commands, so one that hangs shows too.
void Backend::ping() {
    if (m_rhId < 0 || m_pinging)
        return;
    m_pinging = true;
    m_silence.start();
    remote("/u", [this](const QJsonObject &reply) {
        if (m_rhId < 0)
            return;
        m_pinging = false;
        m_silence.stop();
        // The core's own word that the phone could not be reached is no answer.
        setAnswering(!reply.isEmpty()
                     && reply.value("error").toObject().value("type").toString() != "errorRemoteHost");
    });
}

void Backend::leavePhone() {
    m_rhId = -1;
    m_shared->readAt.clear();
    m_ping.stop();
    m_silence.stop();
    m_pinging = false;
    m_answering = true;
    // The end of an answer would come while the phone is away.
    if (!m_busy.isEmpty()) {
        m_busy.clear();
        emit m_root->agentsChanged();
    }
    if (m_client)
        m_client->abandon(tr("the phone does not answer"));
}

void Backend::remote(const QString &command, std::function<void(const QJsonObject &)> reply, bool later) {
    if (m_client && m_rhId >= 0)
        m_client->send(command, m_rhId, std::move(reply), later ? CoreClient::Later : CoreClient::Now);
}

void Backend::loadChats() {
    remote("/u", [this](const QJsonObject &reply) {
        if (m_rhId < 0)
            return;
        m_userId = chatdata::resultOf(reply).value("user").toObject().value("userId").toInteger(-1);
        if (m_userId < 0) {
            setState("error", tr("The phone has no active profile."));
            return;
        }
        remote(QString("/_get chats %1 pcc=on").arg(m_userId), [this](const QJsonObject &reply) {
            if (m_rhId < 0)
                return;  // the phone left first: keep the list there is
            QList<ChatEntry> entries;
            for (const QJsonValue &v : chatdata::resultOf(reply).value("chats").toArray()) {
                const ChatEntry e = chatdata::entryFrom(v.toObject());
                if (!e.ref.isEmpty())
                    entries << e;
            }
            m_chats.reset(entries);
            emit m_root->tagsChanged();
            remote(QString("/_get tags %1").arg(m_userId), [this](const QJsonObject &reply) {
                if (m_rhId < 0)
                    return;
                readTags(chatdata::resultOf(reply).value("userTags").toArray());
            });
            for (Backend *view : std::as_const(m_shared->views)) {
                if (m_chats.indexOf(view->m_currentRef) < 0 && m_chats.rowCount() > 0)
                    view->selectIndex(0);
                else if (!view->m_currentRef.isEmpty())
                    view->fetchChat(view->m_currentRef);
            }
            // The most recent chats load now, so the first switch to each is
            // already instant. Whatever the user does meanwhile goes first.
            for (int i = 0; i < qMin(kPrefetch, m_chats.rowCount()); ++i)
                if (viewsOf(m_chats.at(i).ref).isEmpty() && !m_cache.contains(m_chats.at(i).ref))
                    fetchChat(m_chats.at(i).ref, true);
        });
    });
}

void Backend::fetchChat(const QString &ref, bool later) {
    remote(QString("/_get chat %1 count=%2").arg(ref).arg(kPageSize), [this, ref](const QJsonObject &reply) {
        QList<Message> items;
        QSet<qint64> fresh;
        qint64 oldest = 0, newest = 0;
        for (const QJsonValue &v : chatdata::resultOf(reply).value("chat").toObject().value("chatItems").toArray()) {
            const QJsonObject item = v.toObject();
            const Message m = chatdata::messageFrom(item);
            oldest = oldest == 0 ? m.itemId : qMin(oldest, m.itemId);
            newest = qMax(newest, m.itemId);
            if (chatdata::isHidden(item)) {
                handleMx(ref, item, false);
                continue;
            }
            fresh.insert(m.itemId);
            items << m;
        }
        const QList<Backend *> views = viewsOf(ref);
        if (!chatdata::errorOf(reply).isEmpty() && items.isEmpty()) {
            for (Backend *view : views)
                view->setLoading(false);
            return;
        }
        if (chatdata::errorOf(reply).isEmpty())
            m_shared->readAt.insert(ref, QDateTime::currentMSecsSinceEpoch());
        // The page as it joins the lines already there; follows says whether it does.
        const auto joined = [&](const QList<Message> &before, bool *follows) {
            // The older pages already read stay, as long as this one follows on from them.
            QList<Message> all;
            const auto joint = std::find_if(before.begin(), before.end(), [&fresh](const Message &m) { return fresh.contains(m.itemId); });
            if (joint != before.end())
                for (auto it = before.begin(); it != joint; ++it)
                    if (it->itemId < oldest)
                        all << *it;
            *follows = !all.isEmpty();
            all += items;
            // Messages that arrived as events while the page travelled are newer
            // than it: keep them after it rather than lose them.
            for (const Message &m : before)
                if (m.itemId > newest)
                    all << m;
            return all;
        };
        bool follows = false;
        remember(ref, joined(showing(ref) ? m_messages.items() : m_cache.value(ref), &follows));
        if (!follows)
            m_exhausted.remove(ref);
        for (Backend *view : views) {
            const QList<Message> lines = joined(view->m_messages.items(), &follows);
            if (!follows)
                view->m_exhausted.remove(ref);
            const bool changed = view->m_messages.merge(lines);
            view->setLoading(false);
            if (changed)
                emit view->chatRefreshed();
        }
    }, later);
}

// Adds a message the open window was never told of, at its place; one older
// than what is loaded waits for its page.
void Backend::addMissing(const QString &ref, const Message &m) {
    if (ref.isEmpty() || m.itemId <= 0)
        return;
    const auto missing = [&m](const QList<Message> &items) {
        return !items.isEmpty() && m.itemId > items.first().itemId
               && std::none_of(items.begin(), items.end(), [&m](const Message &old) { return old.itemId == m.itemId; });
    };
    auto cached = m_cache.find(ref);
    if (cached != m_cache.end() && missing(*cached)) {
        insertInOrder(*cached, m);
    }
    for (Backend *view : viewsOf(ref))
        if (missing(view->m_messages.items()))
            view->m_messages.upsert(m);
    const int row = m_chats.indexOf(ref);
    if (row >= 0 && m.time > m_chats.at(row).time)
        m_chats.bump(ref, m_chats.at(row), m, false);
}

// Coming back to the window: what was written on the phone meanwhile joins the
// open chat, without resetting the view.
bool Backend::stale() const {
    // No event tells of a note written on the phone.
    return m_currentRef.startsWith('*')
           || QDateTime::currentMSecsSinceEpoch() - m_shared->readAt.value(m_currentRef) > kFreshMs;
}

void Backend::catchUp() {
    const QString ref = m_currentRef;
    remote(QString("/_get chat %1 count=%2").arg(ref).arg(kPageSize), [this, ref](const QJsonObject &reply) {
        if (chatdata::errorOf(reply).isEmpty())
            m_shared->readAt.insert(ref, QDateTime::currentMSecsSinceEpoch());
        for (const QJsonValue &v : chatdata::resultOf(reply).value("chat").toObject().value("chatItems").toArray())
            if (const QJsonObject item = v.toObject(); !chatdata::isHidden(item))
                addMissing(ref, chatdata::messageFrom(item));
    });
}

void Backend::markRead(const QString &ref) {
    m_chats.setUnread(ref, 0);
    remote(QString("/_read chat %1").arg(ref));
}

void Backend::selectRef(const QString &ref) {
    m_jumpTo = 0;
    if (!m_searchResults.isEmpty()) {
        m_searchResults.clear();
        emit searchChanged();
    }
    if (ref.isEmpty() || m_chats.indexOf(ref) < 0)
        return;
    if (ref != m_currentRef) {
        // Remembered before the chat is marked read: the view opens at the first of them.
        m_unreadOnOpen.insert(ref, m_chats.at(m_chats.indexOf(ref)).unread);
        m_currentRef = ref;
        m_visible.setKeep(ref);
        m_loadingOlder = false;
        if (m_replyId || m_editId) {
            m_replyId = m_editId = 0;
            emit replyChanged();
        }
        // What was seen last shows at once; the fresh copy replaces it.
        const auto cached = m_cache.constFind(ref);
        if (cached != m_cache.constEnd()) {
            m_messages.reset(*cached);
            setLoading(false);
        } else {
            m_messages.reset({});
            setLoading(true);
        }
        emit currentChanged();
        if (const qint64 quoted = m_repliesBack.take(ref))
            replyTo(quoted);
        fetchChat(ref);
    }
    if (m_windowActive && m_chats.at(m_chats.indexOf(ref)).unread > 0)
        markRead(ref);
}

void Backend::selectIndex(int index) {
    if (index >= 0 && index < m_visible.rowCount())
        selectRef(m_visible.refAt(index));
}

void Backend::nextChat(int step) {
    const int count = m_visible.rowCount();
    if (count == 0)
        return;
    const int row = currentIndex();
    selectIndex(row < 0 ? 0 : ((row + step) % count + count) % count);
}

bool Backend::nextUnread() {
    const int count = m_chats.rowCount();
    const int row = m_chats.indexOf(m_currentRef);
    for (int i = 1; i <= count; ++i) {
        const int candidate = (qMax(row, 0) + i) % count;
        if (m_chats.at(candidate).unread > 0) {
            const QString ref = m_chats.at(candidate).ref;
            // A chat the filter hides would open out of sight.
            if (m_visible.rowOf(ref) < 0 && m_visible.filter() != "unread")
                setFilter("all");
            selectRef(ref);
            return true;
        }
    }
    return false;
}

void Backend::setFilter(const QString &filter) {
    if (filter == m_visible.filter())
        return;
    m_visible.setFilter(filter);
    emit filterChanged();
    emit currentChanged();
}

void Backend::cycleFilter() {
    QStringList order = {"all", "direct", "group", "unread"};
    for (const QVariant &t : m_tags)
        order << "tag:" + QString::number(t.toMap().value("id").toLongLong());
    setFilter(order[(order.indexOf(m_visible.filter()) + 1) % order.size()]);
}

// ---- Lists (SimpleX chat tags) -----------------------------------------------------

void Backend::readTags(const QJsonArray &userTags) {
    QVariantList tags;
    for (const QJsonValue &v : userTags) {
        const QJsonObject t = v.toObject();
        tags << QVariantMap{{"id", t.value("chatTagId").toInteger()},
                            {"text", t.value("chatTagText").toString()},
                            {"emoji", t.value("chatTagEmoji").toString()}};
    }
    m_tags = tags;
    // A list that went away no longer filters.
    for (Backend *view : std::as_const(m_shared->views)) {
        const QString filter = view->filter();
        if (filter.startsWith("tag:") &&
            std::none_of(m_tags.cbegin(), m_tags.cend(), [&filter](const QVariant &t) {
                return "tag:" + QString::number(t.toMap().value("id").toLongLong()) == filter;
            }))
            view->setFilter("all");
    }
    emit m_root->tagsChanged();
}

QVariantList Backend::currentTags() const {
    QVariantList out;
    const int row = m_chats.indexOf(m_currentRef);
    if (row >= 0)
        for (qint64 id : m_chats.at(row).tags)
            out << id;
    return out;
}

void Backend::setChatTag(qint64 tagId, bool on) {
    const int row = m_chats.indexOf(m_currentRef);
    if (row < 0 || m_currentRef.startsWith('*'))
        return;
    QList<qint64> tags = m_chats.at(row).tags;
    tags.removeAll(tagId);
    if (on)
        tags << tagId;
    QStringList ids;
    for (qint64 id : tags)
        ids << QString::number(id);
    const QString ref = m_currentRef;
    remote(QString("/_tags %1 %2").arg(ref, ids.join(',')), [this, ref](const QJsonObject &reply) {
        const QString error = chatdata::errorOf(reply);
        if (!error.isEmpty()) {
            tell(tr("Not changed: %1").arg(error));
            return;
        }
        const QJsonObject r = chatdata::resultOf(reply);
        QList<qint64> now;
        for (const QJsonValue &t : r.value("chatTags").toArray())
            now << t.toInteger();
        m_chats.setTags(ref, now);
        readTags(r.value("userTags").toArray());
    });
}

void Backend::createTag(const QString &text) {
    const QString name = text.trimmed();
    if (name.isEmpty() || m_userId < 0)
        return;
    QSet<qint64> before;
    for (const QVariant &t : m_tags)
        before.insert(t.toMap().value("id").toLongLong());
    const QJsonObject data{{"text", name}};
    remote("/_create tag " + QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact)), [this, before](const QJsonObject &reply) {
        const QString error = chatdata::errorOf(reply);
        if (!error.isEmpty()) {
            tell(tr("Not created: %1").arg(error));
            return;
        }
        const QJsonArray userTags = chatdata::resultOf(reply).value("userTags").toArray();
        readTags(userTags);
        for (const QJsonValue &v : userTags) {
            const qint64 id = v.toObject().value("chatTagId").toInteger();
            if (!before.contains(id))
                setChatTag(id, true);
        }
    });
}

void Backend::loadOlder() {
    if (m_currentRef.isEmpty() || m_loadingOlder || m_exhausted.contains(m_currentRef) || m_messages.rowCount() == 0)
        return;
    const QString ref = m_currentRef;
    const qint64 oldest = m_messages.items().first().itemId;
    if (isPending(oldest))
        return;
    m_loadingOlder = true;
    emit loadingChanged();
    remote(QString("/_get chat %1 before=%2 count=%3").arg(ref).arg(oldest).arg(kPageSize), [this, ref](const QJsonObject &reply) {
        if (ref != m_currentRef)
            return;
        m_loadingOlder = false;
        if (!chatdata::errorOf(reply).isEmpty()) {
            m_jumpTo = 0;
            emit loadingChanged();
            return;
        }
        // Leaving the chat and coming back may have asked for the same page twice.
        QSet<qint64> known;
        for (const Message &m : m_messages.items())
            known.insert(m.itemId);
        QList<Message> items;
        for (const QJsonValue &v : chatdata::resultOf(reply).value("chat").toObject().value("chatItems").toArray()) {
            const QJsonObject item = v.toObject();
            if (chatdata::isHidden(item))
                continue;
            if (const Message m = chatdata::messageFrom(item); !known.contains(m.itemId))
                items << m;
        }
        const int raw = int(chatdata::resultOf(reply).value("chat").toObject().value("chatItems").toArray().size());
        if (raw < kPageSize)
            m_exhausted.insert(ref);
        m_messages.prepend(items);
        remember(ref, m_messages.items());
        emit loadingChanged();
        if (!items.isEmpty())
            emit olderLoaded(int(items.size()));
        if (m_jumpTo)
            QTimer::singleShot(0, this, [this] { jumpTo(m_jumpTo); });
    });
}

const Message *Backend::findMessage(qint64 itemId) const {
    for (const Message &m : m_messages.items())
        if (m.itemId == itemId)
            return &m;
    return nullptr;
}

QString Backend::messageText(qint64 itemId) const {
    const Message *m = findMessage(itemId);
    return m ? m->text : QString();
}

QVariantMap Backend::messageAt(int row) const {
    if (row < 0 || row >= m_messages.rowCount())
        return {};
    const Message &m = m_messages.items().at(row);
    return {{"itemId", m.itemId}, {"sent", m.sent}, {"kind", m.kind}, {"fileName", m.fileName}};
}

void Backend::replyTo(qint64 itemId) {
    const Message *m = findMessage(itemId);
    if (!m || isPending(itemId))
        return;
    m_editId = 0;
    m_replyId = itemId;
    m_replyText = m->plain().simplified();
    m_replyAuthor = m->sent ? QString() : (m->sender.isEmpty() ? currentName() : m->sender);
    emit replyChanged();
}

void Backend::startEdit(qint64 itemId) {
    const Message *m = findMessage(itemId);
    if (!m || isPending(itemId) || !m->sent || m->kind != "text")
        return;
    m_replyId = 0;
    m_editId = itemId;
    m_replyText = m->plain().simplified();
    m_replyAuthor.clear();
    emit replyChanged();
}

void Backend::cancelCompose() {
    if (!m_replyId && !m_editId)
        return;
    m_replyId = m_editId = 0;
    emit replyChanged();
}

void Backend::react(qint64 itemId, const QString &emoji) {
    const Message *m = findMessage(itemId);
    if (!m || isPending(itemId) || emoji.isEmpty() || m_currentRef.startsWith('*'))
        return;
    bool mine = false;
    for (const QVariant &r : m->reactions) {
        const QVariantMap map = r.toMap();
        if (map.value("emoji").toString() == emoji && map.value("mine").toBool())
            mine = true;
    }
    const QString reaction = QString::fromUtf8(
        QJsonDocument(QJsonObject{{"type", "emoji"}, {"emoji", emoji}}).toJson(QJsonDocument::Compact));
    const QString ref = m_currentRef;
    remote(QString("/_reaction %1 %2 %3 %4").arg(ref).arg(itemId).arg(mine ? "off" : "on", reaction),
           [this, ref](const QJsonObject &reply) {
               const QString error = chatdata::errorOf(reply);
               if (!error.isEmpty()) {
                   tell(tr("Reaction not sent: %1").arg(error));
                   return;
               }
               const QJsonObject r = chatdata::resultOf(reply);
               const QJsonObject item = r.value("reaction").toObject().value("chatReaction").toObject().value("chatItem").toObject();
               if (!item.isEmpty())
                   applyItem(ref, chatdata::messageFrom(item));
           });
}

void Backend::deleteMessage(qint64 itemId) {
    const Message *m = findMessage(itemId);
    if (!m || isPending(itemId))
        return;
    const QString ref = m_currentRef;
    // Our own recent messages go for everyone; the rest only from here.
    const bool everyone = m->sent && !ref.startsWith('*') && m->time.secsTo(QDateTime::currentDateTimeUtc()) < 24 * 3600;
    remote(QString("/_delete item %1 %2 %3").arg(ref).arg(itemId).arg(everyone ? "broadcast" : "internal"),
           [this, ref, itemId](const QJsonObject &reply) {
               const QString error = chatdata::errorOf(reply);
               if (!error.isEmpty()) {
                   tell(tr("Not deleted: %1").arg(error));
                   return;
               }
               // A message deleted for everyone stays as a marked line.
               bool replaced = false;
               for (const QJsonValue &v : chatdata::resultOf(reply).value("chatItemDeletions").toArray()) {
                   const QJsonObject to = v.toObject().value("toChatItem").toObject();
                   if (!to.isEmpty()) {
                       applyItem(ref, chatdata::messageFrom(to.value("chatItem").toObject()));
                       replaced = true;
                   }
               }
               if (!replaced) {
                   auto cached = m_cache.find(ref);
                   if (cached != m_cache.end())
                       cached->removeIf([itemId](const Message &m) { return m.itemId == itemId; });
                   for (Backend *view : viewsOf(ref))
                       view->m_messages.remove(itemId);
               }
           });
}

void Backend::copyText(const QString &text) {
    if (auto *clipboard = QGuiApplication::clipboard())
        clipboard->setText(text);
}

void Backend::applyItem(const QString &ref, const Message &m) {
    auto cached = m_cache.find(ref);
    if (cached != m_cache.end())
        for (Message &old : *cached)
            if (old.itemId == m.itemId)
                old = m;
    for (Backend *view : viewsOf(ref))
        if (view->findMessage(m.itemId))
            view->m_messages.upsert(m);
}

bool Backend::send(const QString &text) {
    const QString body = text.trimmed();
    if (body.isEmpty() || m_currentRef.isEmpty() || m_rhId < 0)
        return false;
    if (m_editId) {
        const qint64 id = m_editId;
        const QString ref = m_currentRef;
        const QString updated = QString::fromUtf8(QJsonDocument(QJsonObject{
            {"msgContent", QJsonObject{{"type", "text"}, {"text", body}}}, {"mentions", QJsonObject()}}).toJson(QJsonDocument::Compact));
        cancelCompose();
        remote(QString("/_update item %1 %2 live=off json %3").arg(ref).arg(id).arg(updated), [this, ref, id, body](const QJsonObject &reply) {
            const QString error = chatdata::errorOf(reply);
            if (!error.isEmpty()) {
                emit (m_windowOpen ? this : front())->sendFailed(ref, id, body, error);
                return;
            }
            const QJsonObject aci = chatdata::resultOf(reply).value("chatItem").toObject();
            if (!aci.isEmpty())
                applyItem(ref, chatdata::messageFrom(aci.value("chatItem").toObject()));
        });
        return true;
    }
    QJsonObject composed{{"msgContent", QJsonObject{{"type", "text"}, {"text", body}}}};
    // The message shows at once, with "…" for a status until the phone has it.
    const QString ref = m_currentRef;
    Message draft;
    draft.itemId = m_nextPending++;
    draft.text = draft.caption = body;
    draft.sent = true;
    draft.kind = "text";
    draft.time = QDateTime::currentDateTimeUtc();
    draft.status = "pending";
    const qint64 quotedId = m_replyId;
    if (m_replyId) {
        composed.insert("quotedItemId", m_replyId);
        if (const Message *quoted = findMessage(m_replyId)) {
            draft.quoteText = quoted->plain();
            draft.quoteSent = quoted->sent;
            draft.quoteSender = quoted->sender;
        }
    }
    cancelCompose();
    if (auto cached = m_cache.find(ref); cached != m_cache.end())
        cached->append(draft);
    for (Backend *view : viewsOf(ref))
        view->m_messages.upsert(draft);
    const QString json = QString::fromUtf8(QJsonDocument(QJsonArray{composed}).toJson(QJsonDocument::Compact));
    // Private notes are created, not sent: they never leave the phone.
    const QString command = m_currentRef.startsWith('*')
                                ? QString("/_create %1 json %2").arg(m_currentRef, json)
                                : QString("/_send %1 live=off ttl=default sign=off json %2").arg(m_currentRef, json);
    remote(command, [this, ref, body, quotedId, id = draft.itemId](const QJsonObject &reply) {
        const QString error = chatdata::errorOf(reply);
        if (!error.isEmpty()) {
            dropPending(ref, id);
            giveReplyBack(ref, quotedId);
            emit (m_windowOpen ? this : front())->sendFailed(ref, 0, body, error);
            return;
        }
        const QJsonArray sent = chatdata::resultOf(reply).value("chatItems").toArray();
        // In the open chat the line only changes its status; elsewhere the cache is enough.
        if (!sent.isEmpty())
            for (Backend *view : viewsOf(ref))
                view->m_messages.settle(id, chatdata::messageFrom(sent.first().toObject().value("chatItem").toObject()));
        dropPending(ref, id);
        addItems(sent, false);
    });
    return true;
}

void Backend::giveReplyBack(const QString &ref, qint64 quoted) {
    if (!quoted)
        return;
    if (ref != m_currentRef)
        m_repliesBack.insert(ref, quoted);
    else if (!m_replyId && !m_editId)  // else the user is on to something else
        replyTo(quoted);
}

void Backend::dropPending(const QString &ref, qint64 id) {
    if (auto cached = m_cache.find(ref); cached != m_cache.end())
        cached->removeIf([id](const Message &m) { return m.itemId == id; });
    for (Backend *view : viewsOf(ref))
        view->m_messages.remove(id);
}

void Backend::addItems(const QJsonArray &items, bool fromEvent) {
    for (const QJsonValue &v : items) {
        const QJsonObject aci = v.toObject();
        const QJsonObject info = aci.value("chatInfo").toObject();
        const QJsonObject item = aci.value("chatItem").toObject();
        const QString ref = chatdata::refOf(info);
        if (ref.isEmpty())
            continue;
        if (chatdata::isHidden(item)) {
            handleMx(ref, item, fromEvent);
            continue;
        }
        const Message m = chatdata::messageFrom(item);
        auto cached = m_cache.find(ref);
        if (cached != m_cache.end()) {
            bool replaced = false;
            for (Message &old : *cached)
                if (old.itemId == m.itemId) {
                    old = m;
                    replaced = true;
                }
            if (!replaced)
                insertInOrder(*cached, m);
        }
        bool seen = false;  // open in the window the user is in
        for (Backend *view : viewsOf(ref)) {
            view->m_messages.upsert(m);
            seen = seen || view->m_windowActive;
        }
        ChatEntry fallback;
        fallback.ref = ref;
        fallback.type = chatdata::typeOf(info);
        fallback.name = chatdata::nameOf(info);
        const bool unread = fromEvent && !m.sent && !seen;
        m_chats.bump(ref, fallback, m, unread);
        if (unread && m.kind != "event")
            notifyMessage(ref, info, m);
        if (fromEvent && !m.sent && seen)
            remote(QString("/_read chat %1").arg(ref));
    }
}

void Backend::updateItem(const QJsonObject &chatInfo, const QJsonObject &chatItem) {
    const QString ref = chatdata::refOf(chatInfo);
    if (ref.isEmpty() || chatdata::isHidden(chatItem))
        return;
    applyItem(ref, chatdata::messageFrom(chatItem));
}

void Backend::removeItem(const QJsonObject &chatInfo, const QJsonObject &chatItem) {
    const QString ref = chatdata::refOf(chatInfo);
    const qint64 id = chatItem.value("meta").toObject().value("itemId").toInteger();
    auto cached = m_cache.find(ref);
    if (cached != m_cache.end())
        cached->removeIf([id](const Message &m) { return m.itemId == id; });
    for (Backend *view : viewsOf(ref))
        view->m_messages.remove(id);
}

// ---- Numbered chats --------------------------------------------------------------

void Backend::refreshNumbered() {
    QStringList refs;
    for (int i = 0; i < m_visible.rowCount() && refs.size() < 10; ++i) {
        const QString ref = m_visible.refAt(i);
        if (!ref.startsWith('*'))
            refs << ref;
    }
    if (refs != m_numbered) {
        m_numbered = refs;
        emit numberedChanged();
    }
}

void Backend::openNumbered(int n) {
    if (n >= 1 && n <= m_numbered.size())
        selectRef(m_numbered.at(n - 1));
}

// ---- MessagesX agents ------------------------------------------------------------
// As the fork's MxAppel.kt: a contact that ever sent "⚙️ MX-E {…}" is an agent of the hub.
// Its button sends "⚙️ MX-A {"action":"suivre"|"quitter"}"; outside a call the PC's
// microphone goes first (ecoute-reunion irl) and the request says "irl":true.

void Backend::saveAgents() {
    QFile file(m_dataDir + "/agents");
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        for (const QString &ref : m_agents)
            file.write(ref.toUtf8() + "\n");
}

void Backend::stopIrl() {
    // Only the room's microphone, never the capture of a real call.
    if (!m_irlMark.isEmpty() && QFileInfo::exists(m_irlMark))
        runEcoute({"off"});
}

// ecoute-reunion writes this id before streaming and removes it on stop.
// The phone may consume the hub's end signal while the desktop is disconnected.
QByteArray Backend::localCallId() const {
    if (m_irlMark.isEmpty())
        return {};
    QFile file(QFileInfo(m_irlMark).dir().filePath("appel"));
    return file.open(QIODevice::ReadOnly) ? file.readLine().trimmed() : QByteArray();
}

void Backend::checkFollowedCall() {
    if (m_shared->followedCall.isEmpty() || localCallId() == m_shared->followedCall)
        return;
    m_shared->callWatch.stop();
    m_shared->followedCall.clear();
    m_following.clear();
    m_irlFollowing.clear();
    emit m_root->agentsChanged();
}

void Backend::handleMx(const QString &ref, const QJsonObject &chatItem, bool fresh) {
    const QJsonObject o = chatdata::mxEvent(chatItem);
    if (o.isEmpty() || !ref.startsWith('@') || chatItem.value("chatDir").toObject().value("type").toString() != "directRcv")
        return;
    // Read once, the signal goes, as on the phone.
    const qint64 id = chatItem.value("meta").toObject().value("itemId").toInteger();
    remote(QString("/_delete item %1 %2 internal").arg(ref).arg(id));
    bool changed = false;
    if (!m_agents.contains(ref)) {
        m_agents.insert(ref);
        saveAgents();
        changed = true;
    }
    if (!fresh) {
        if (changed)
            emit m_root->agentsChanged();
        return;
    }
    // Two signs received together may come in the wrong order: the newest counts.
    if (o.contains("occupe") && id >= m_shared->busySeen.value(ref)) {
        m_shared->busySeen.insert(ref, id);
        Log::line("agent", ref + (o.value("occupe").toBool() ? " is answering" : " is done"));
        if (o.value("occupe").toBool()) {
            m_busy.insert(ref);
            QTimer::singleShot(kBusyMaxMs, this, [this, ref, id] {
                if (m_shared->busySeen.value(ref) == id && m_busy.remove(ref))
                    emit m_root->agentsChanged();
            });
        } else
            m_busy.remove(ref);
        changed = true;
    }
    if (o.value("type").toString() == "ecoute") {
        const bool call = o.value("appel").toBool();
        const bool follows = o.value("suit").toBool();
        const bool irl = o.value("irl").toBool();
        const bool answer = o.value("reponse").toBool();
        checkFollowedCall();
        const bool wasFollowing = m_following.contains(ref);
        const QString name = m_chats.nameOf(ref);
        if (follows)
            m_following.insert(ref);
        else
            m_following.remove(ref);
        if (irl && follows)
            m_irlFollowing.insert(ref);
        else
            m_irlFollowing.remove(ref);

        if (follows) {
            m_shared->followedCall = localCallId();
            if (!m_shared->followedCall.isEmpty())
                m_shared->callWatch.start();
        } else if (m_following.isEmpty()) {
            m_shared->callWatch.stop();
            m_shared->followedCall.clear();
        }

        if (o.value("arreter").toString() == "silence") {
            stopIrl();
            front()->tell(tr("Nothing said for %Ln min: %1 stopped listening and the microphone is off", "",
                           o.value("minutes").toInt(10)).arg(name));
        }
        // The last agent left the meeting in the room, or it never started: the microphone stops.
        if (answer && !follows && ((irl && o.value("restants").toInt() == 0) || (!call && m_irlWaiting.remove(ref))))
            stopIrl();
        if (follows)
            m_irlWaiting.remove(ref);

        if (m_waiting.remove(ref)) {
            if (m_agentRef == ref) {
                m_agentPending = false;
                m_agentAnswer.stop();
            }
            front()->tell(!call && !irl ? tr("No call going on on this PC")
                        : irl && follows ? tr("%1 listens to your meeting").arg(name)
                        : irl ? tr("%1 no longer listens to your meeting").arg(name)
                        : follows ? tr("%1 follows your call").arg(name)
                        : tr("%1 no longer follows your call").arg(name));
        } else if (wasFollowing && !follows && call) {
            front()->tell(tr("%1 no longer follows your call").arg(name));
        }
        changed = true;
    }
    if (changed)
        emit m_root->agentsChanged();
}

void Backend::sendMx(const QString &ref, const QJsonObject &payload) {
    const QString text = QStringLiteral("⚙️ MX-A ") + QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Compact));
    const QString json = QString::fromUtf8(QJsonDocument(QJsonArray{QJsonObject{
        {"msgContent", QJsonObject{{"type", "text"}, {"text", text}}}}}).toJson(QJsonDocument::Compact));
    remote(QString("/_send %1 live=off ttl=default sign=off json %2").arg(ref, json), [this, ref](const QJsonObject &reply) {
        const QJsonArray items = chatdata::resultOf(reply).value("chatItems").toArray();
        if (!chatdata::errorOf(reply).isEmpty() || items.isEmpty()) {
            m_waiting.remove(ref);
            if (m_agentRef == ref) {
                m_agentPending = false;
                m_agentAnswer.stop();
            }
            emit m_root->agentsChanged();
            tell(tr("Not sent: try again"));
            if (m_irlWaiting.remove(ref) && m_irlFollowing.isEmpty())
                stopIrl();
            return;
        }
        // The signal is for the hub only: it leaves this chat after 3 s.
        for (const QJsonValue &v : items) {
            const qint64 id = v.toObject().value("chatItem").toObject().value("meta").toObject().value("itemId").toInteger();
            QTimer::singleShot(3000, this, [this, ref, id] { remote(QString("/_delete item %1 %2 internal").arg(ref).arg(id)); });
        }
    });
}

void Backend::runEcoute(const QStringList &args, std::function<void(bool)> done) {
    if (m_ecoute.isEmpty() || !QFileInfo(m_ecoute).isExecutable()) {
        if (done)
            done(false);
        return;
    }
    auto *process = new QProcess(this);
    process->setProcessChannelMode(QProcess::MergedChannels);
    auto finished = std::make_shared<bool>(false);
    auto finish = [process, done, finished](bool ok) {
        if (*finished)
            return;
        *finished = true;
        if (done)
            done(ok);
        process->deleteLater();
    };
    connect(process, &QProcess::finished, this, [finish](int code, QProcess::ExitStatus status) {
        finish(status == QProcess::NormalExit && code == 0);
    });
    connect(process, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finish(false);
    });
    // Past 15 s it counts as failed, as in the fork, and is stopped so it cannot start late.
    QTimer::singleShot(15000, process, [process, finish] {
        process->kill();
        finish(false);
    });
    process->start(m_ecoute, args);
}

void Backend::toggleAgentCall() {
    const QString ref = m_currentRef;
    if (!m_agents.contains(ref) || m_agentPending)
        return;
    const bool join = !m_following.contains(ref);
    m_agentPending = true;
    m_agentRef = ref;
    m_waiting.insert(ref);
    m_agentAnswer.start();
    emit m_root->agentsChanged();
    auto send = [this, ref, join](bool irl) {
        if (irl)
            m_irlWaiting.insert(ref);
        QJsonObject payload{{"action", join ? "suivre" : "quitter"}};
        if (irl)
            payload.insert("irl", true);
        sendMx(ref, payload);
    };
    // As in the fork, joining always asks for the room's microphone first. During a
    // call the script finds the call's tracks already sending (the desktop's call mode
    // started them), says so and leaves no mark, so leaving never turns them off.
    if (join)
        runEcoute({"irl"}, send);
    else
        send(false);
}

// ---- Notifications --------------------------------------------------------------------

void Backend::notifyMessage(const QString &ref, const QJsonObject &chatInfo, const Message &m) {
    if (!m_notify || !chatdata::notifies(chatInfo, m.mentionsMe))
        return;
    QString title = chatdata::nameOf(chatInfo);
    if (ref.startsWith('#') && !m.sender.isEmpty())
        title = m.sender + " · " + title;
    QString body = m.fileName.isEmpty() || m.text != "[" + m.fileName + "]" ? m.plain() : "▤ " + m.fileName;
    if (body.size() > 200)
        body = body.left(200) + "…";
    QDBusMessage call = QDBusMessage::createMethodCall("org.freedesktop.Notifications", "/org/freedesktop/Notifications",
                                                       "org.freedesktop.Notifications", "Notify");
    const QVariantMap hints{{"desktop-entry", QStringLiteral("mxchat")}, {"category", QStringLiteral("im.received")}};
    call << QStringLiteral("Messages X") << uint(0) << QStringLiteral("mxchat") << title << body
         << QStringList{"default", tr("Open")} << hints << int(-1);
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(call), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, ref] {
        QDBusPendingReply<uint> reply = *watcher;
        if (!reply.isError())
            m_notified.insert(reply.value(), ref);
        watcher->deleteLater();
    });
}

// ---- Files ------------------------------------------------------------------------

void Backend::setFilePicker(FilePicker *picker) {
    m_picker = picker;
    if (!picker)
        return;
    connect(picker, &FilePicker::openSelected, this, [this](const QUrl &url) {
        (m_shared->pickerView ? m_shared->pickerView : this)->sendFiles({url.toString()});
    });
    connect(picker, &FilePicker::failed, this, [this](const QString &text) { front()->tell(text); });
}

void Backend::chooseFiles() {
    if (m_picker && m_rhId >= 0 && !m_currentRef.isEmpty()) {
        m_shared->pickerView = this;
        m_picker->openFiles();
    }
}

void Backend::sendFiles(const QStringList &paths) {
    if (m_rhId < 0 || m_currentRef.isEmpty())
        return;
    const QString ref = m_currentRef;
    // The first file is the answer; the field is free again while it travels.
    qint64 quoted = m_replyId;
    for (const QString &p : paths) {
        const QString path = p.startsWith("file:") ? QUrl(p).toLocalFile() : p;
        if (!QFileInfo(path).isFile()) {
            tell(tr("Not a file: %1").arg(path));
            continue;
        }
        if (m_replyId)
            cancelCompose();
        // The file goes to the phone first; the phone then sends it.
        m_client->send(QString("/store remote file %1 encrypt=off %2").arg(m_rhId).arg(path), -1,
                       [this, ref, path, quoted = std::exchange(quoted, 0)](const QJsonObject &reply) {
                           const QString error = chatdata::errorOf(reply);
                           if (!error.isEmpty()) {
                               giveReplyBack(ref, quoted);
                               tell(tr("Not sent: %1").arg(error));
                               return;
                           }
                           sendStoredFile(ref, path, chatdata::resultOf(reply).value("remoteFileSource").toObject(), quoted);
                       }, CoreClient::File);
    }
}

void Backend::sendStoredFile(const QString &ref, const QString &localPath, const QJsonObject &fileSource, qint64 quoted) {
    QJsonObject content{{"type", "file"}, {"text", ""}};
    const QString suffix = QFileInfo(localPath).suffix().toLower();
    if (QStringList{"png", "jpg", "jpeg", "webp", "gif", "bmp"}.contains(suffix)) {
        // An image carries a small preview the chat shows before it loads.
        QImage image(localPath);
        if (!image.isNull()) {
            // The preview travels inside the message: SimpleX keeps it under 12 500 characters.
            QString uri;
            for (int side = 320; side >= 40; side = side * 3 / 4) {
                QByteArray bytes;
                QBuffer buffer(&bytes);
                buffer.open(QIODevice::WriteOnly);
                image.scaled(side, side, Qt::KeepAspectRatio, Qt::SmoothTransformation).save(&buffer, "JPG", 60);
                uri = "data:image/jpg;base64," + QString::fromLatin1(bytes.toBase64());
                if (uri.size() <= 12500)
                    break;
            }
            if (uri.size() <= 12500)
                content = QJsonObject{{"type", "image"}, {"text", ""}, {"image", uri}};
        }
    }
    QJsonObject composed{{"fileSource", fileSource}, {"msgContent", content}};
    if (quoted)
        composed.insert("quotedItemId", quoted);
    const QString json = QString::fromUtf8(QJsonDocument(QJsonArray{composed}).toJson(QJsonDocument::Compact));
    const QString command = ref.startsWith('*') ? QString("/_create %1 json %2").arg(ref, json)
                                                : QString("/_send %1 live=off ttl=default sign=off json %2").arg(ref, json);
    remote(command, [this, ref, quoted](const QJsonObject &reply) {
        const QString error = chatdata::errorOf(reply);
        if (!error.isEmpty()) {
            giveReplyBack(ref, quoted);
            tell(tr("Not sent: %1").arg(error));
            return;
        }
        addItems(chatdata::resultOf(reply).value("chatItems").toArray(), false);
    });
}

bool Backend::pasteSpecial() {
    const QMimeData *data = QGuiApplication::clipboard() ? QGuiApplication::clipboard()->mimeData() : nullptr;
    if (!data || m_rhId < 0 || m_currentRef.isEmpty())
        return false;
    if (data->hasUrls()) {
        QStringList files;
        for (const QUrl &url : data->urls())
            if (url.isLocalFile() && QFileInfo(url.toLocalFile()).isFile())
                files << url.toLocalFile();
        if (!files.isEmpty()) {
            sendFiles(files);
            return true;
        }
    }
    // Copied from a browser or a document, text often comes with a picture of it: paste the text.
    if (data->hasImage() && !data->hasText()) {
        const QImage image = qvariant_cast<QImage>(data->imageData());
        if (image.isNull())
            return false;
        QDir().mkpath(m_dataDir + "/tmp");
        const QString path = m_dataDir + "/tmp/" + QDateTime::currentDateTime().toString("'image-'yyyyMMdd-HHmmss'.png'");
        if (!image.save(path, "PNG"))
            return false;
        sendFiles({path});
        return true;
    }
    return false;
}

QString Backend::localFilePath(const Message &m) const {
    const QString name = m.filePath.isEmpty() ? m.fileName : QFileInfo(m.filePath).fileName();
    if (name.isEmpty() || m_storePath.isEmpty())
        return {};
    return m_dataDir + "/remote_hosts/" + m_storePath + "/simplex_v1_files/" + name;
}

void Backend::fetchRemoteFile(const Message &m, bool open) {
    if (m_rhId < 0)
        return;
    const QString local = localFilePath(m);
    const QJsonObject request{{"userId", m_userId}, {"fileId", m.fileId}, {"sent", m.sent}, {"fileSource", m.fileSource}};
    m_client->send(QString("/get remote file %1 %2").arg(m_rhId).arg(QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact))), -1,
                   [this, local, open](const QJsonObject &reply) {
                       const QString error = chatdata::errorOf(reply);
                       if (!error.isEmpty()) {
                           tell(tr("The file could not come from the phone: %1").arg(error));
                           return;
                       }
                       if (open && QFileInfo::exists(local))
                           m_open(QUrl::fromLocalFile(local));
                   }, CoreClient::File);
}

void Backend::openFile(qint64 itemId) {
    const Message *found = findMessage(itemId);
    if (!found || found->fileId == 0)
        return;
    const Message m = *found;
    const QString local = localFilePath(m);
    if (!local.isEmpty() && QFileInfo::exists(local)) {
        m_open(QUrl::fromLocalFile(local));
        return;
    }
    if (m.fileState == "offered") {
        // The phone downloads it first; it opens here once it is there.
        m_openWhenReceived.insert(itemId);
        remote(QString("/freceive %1 approved_relays=on encrypt=off").arg(m.fileId), [this](const QJsonObject &reply) {
            const QString error = chatdata::errorOf(reply);
            if (!error.isEmpty())
                tell(tr("The file could not be received: %1").arg(error));
            else
                tell(tr("Receiving the file…"));
        });
        return;
    }
    if (m.fileState == "receiving") {
        m_openWhenReceived.insert(itemId);
        tell(tr("Receiving the file…"));
        return;
    }
    fetchRemoteFile(m, true);
}

void Backend::onNotificationAction(uint id, const QString &action) {
    QString ref = m_notified.take(id);
    if (ref.startsWith("call:")) {
        ref = ref.mid(5);
        if (m_calls->ref() == ref && action == "accept")
            m_calls->accept();
        else if (m_calls->ref() == ref && action == "reject")
            m_calls->reject();
        if (action == "reject")
            return;
    }
    if (ref.isEmpty() || (action != "default" && action != "accept"))
        return;
    // The window that already shows the chat, else the last one used.
    Backend *view = front();
    if (!view->showing(ref))
        for (Backend *other : viewsOf(ref))
            if (other->m_windowOpen)
                view = other;
    view->selectRef(ref);
    emit view->raiseRequested();
}

// ---- Calls ------------------------------------------------------------------------------

QObject *Backend::call() const { return m_calls.get(); }

void Backend::startCall(const QString &media) {
    if (m_rhId < 0 || !m_currentRef.startsWith('@'))
        return;
    m_calls->start(m_currentRef, currentName(), media);
}

// ---- Chat settings and search ----------------------------------------------------------

bool Backend::currentFavorite() const {
    const int row = m_chats.indexOf(m_currentRef);
    return row >= 0 && m_chats.at(row).favorite;
}

bool Backend::currentMuted() const {
    const int row = m_chats.indexOf(m_currentRef);
    return row >= 0 && m_chats.at(row).muted;
}

void Backend::setChatSettings(const QJsonObject &settings) {
    const QString ref = m_currentRef;
    if (ref.isEmpty() || ref.startsWith('*'))
        return;
    remote(QString("/_settings %1 %2").arg(ref, QString::fromUtf8(QJsonDocument(settings).toJson(QJsonDocument::Compact))),
           [this, ref, settings](const QJsonObject &reply) {
               const QString error = chatdata::errorOf(reply);
               if (!error.isEmpty()) {
                   tell(tr("Not changed: %1").arg(error));
                   return;
               }
               m_chats.setSettings(ref, settings);
           });
}

void Backend::toggleFavorite() {
    const int row = m_chats.indexOf(m_currentRef);
    if (row < 0)
        return;
    QJsonObject settings = m_chats.at(row).settings;
    if (!settings.contains("enableNtfs"))
        settings.insert("enableNtfs", "all");
    settings.insert("favorite", !m_chats.at(row).favorite);
    setChatSettings(settings);
}

void Backend::toggleMute() {
    const int row = m_chats.indexOf(m_currentRef);
    if (row < 0)
        return;
    QJsonObject settings = m_chats.at(row).settings;
    settings.insert("favorite", m_chats.at(row).favorite);
    settings.insert("enableNtfs", m_chats.at(row).muted ? "all" : "none");
    setChatSettings(settings);
}

void Backend::search(const QString &query) {
    m_searchQuery = query.trimmed();
    if (m_searchQuery.isEmpty() || m_currentRef.isEmpty()) {
        m_searchResults.clear();
        emit searchChanged();
        return;
    }
    const QString ref = m_currentRef;
    const QString asked = m_searchQuery;
    remote(QString("/_get chat %1 count=50 search=%2").arg(ref, asked), [this, ref, asked](const QJsonObject &reply) {
        if (ref != m_currentRef || asked != m_searchQuery)
            return;  // a newer search, or another chat
        QVariantList results;
        const QJsonArray items = chatdata::resultOf(reply).value("chat").toObject().value("chatItems").toArray();
        // Newest first: what was said last is most often what is looked for.
        for (qsizetype i = items.size() - 1; i >= 0; --i) {
            const QJsonObject item = items.at(i).toObject();
            if (chatdata::isHidden(item))
                continue;
            const Message m = chatdata::messageFrom(item);
            results << QVariantMap{{"itemId", m.itemId}, {"text", m.plain()}, {"sent", m.sent},
                                   {"sender", m.sender}, {"time", m.time}};
        }
        m_searchResults = results;
        emit searchChanged();
    });
}

void Backend::jumpTo(qint64 itemId) {
    const QList<Message> &items = m_messages.items();
    for (int row = 0; row < items.size(); ++row) {
        if (items.at(row).itemId == itemId) {
            m_jumpTo = 0;
            m_jumpPages = 0;
            emit jumpReady(row);
            return;
        }
    }
    // Not loaded yet: older pages, at most 30 of them.
    if (m_jumpTo != itemId) {
        m_jumpTo = itemId;
        m_jumpPages = 0;
    }
    if (m_exhausted.contains(m_currentRef) || ++m_jumpPages > 30) {
        m_jumpTo = 0;
        tell(tr("That message is too far back to show"));
        return;
    }
    loadOlder();
}

void Backend::forward(qint64 itemId, const QString &toRef) {
    const QString from = m_currentRef;
    if (!itemId || isPending(itemId) || from.isEmpty() || toRef.isEmpty())
        return;
    const QString name = m_chats.nameOf(toRef);
    remote(QString("/_forward %1 %2 %3 ttl=default").arg(toRef, from).arg(itemId), [this, name](const QJsonObject &reply) {
        const QString error = chatdata::errorOf(reply);
        tell(error.isEmpty() ? tr("Forwarded to %1").arg(name) : tr("Not forwarded: %1").arg(error));
    });
}

void Backend::loadMembers() {
    m_members.clear();
    emit membersChanged();
    const QString ref = m_currentRef;
    if (!ref.startsWith('#'))
        return;
    remote("/_members " + ref, [this, ref](const QJsonObject &reply) {
        if (ref != m_currentRef)
            return;
        static const QStringList rank{"owner", "admin", "moderator", "member", "author", "observer"};
        static const QStringList gone{"removed", "left", "deleted", "rejected"};
        QList<QVariantMap> found;
        const QJsonArray members = chatdata::resultOf(reply).value("group").toObject().value("members").toArray();
        for (const QJsonValue &v : members) {
            const QJsonObject m = v.toObject();
            if (gone.contains(m.value("memberStatus").toString()))
                continue;
            const QJsonObject profile = m.value("memberProfile").toObject();
            const qint64 contact = m.value("memberContactId").toInteger();
            found << QVariantMap{{"name", m.value("localDisplayName").toString(profile.value("displayName").toString())},
                                 {"fullName", profile.value("fullName").toString()},
                                 {"role", m.value("memberRole").toString()},
                                 {"contactRef", contact > 0 ? QString("@%1").arg(contact) : QString()}};
        }
        std::stable_sort(found.begin(), found.end(), [](const QVariantMap &a, const QVariantMap &b) {
            const qsizetype ra = rank.indexOf(a.value("role").toString()), rb = rank.indexOf(b.value("role").toString());
            if (ra != rb)
                return (ra < 0 ? 99 : ra) < (rb < 0 ? 99 : rb);
            return a.value("name").toString().localeAwareCompare(b.value("name").toString()) < 0;
        });
        for (const QVariantMap &m : found)
            m_members << m;
        emit membersChanged();
    });
}

void Backend::markUnread() {
    const QString ref = m_currentRef;
    if (ref.isEmpty() || ref.startsWith('*'))
        return;
    remote(QString("/_unread chat %1 on").arg(ref), [this, ref](const QJsonObject &reply) {
        const QString error = chatdata::errorOf(reply);
        if (!error.isEmpty()) {
            tell(tr("Not changed: %1").arg(error));
            return;
        }
        m_chats.setUnread(ref, 1);
        tell(tr("Marked unread"));
    });
}

void Backend::remember(const QString &ref, const QList<Message> &items) {
    m_cache.insert(ref, items);
    m_cacheOrder.removeOne(ref);
    m_cacheOrder << ref;
    while (m_cacheOrder.size() > 30) {
        const QString old = m_cacheOrder.takeFirst();
        if (viewsOf(old).isEmpty())
            m_cache.remove(old);
    }
}

void Backend::moveFavorite(const QString &ref, int delta) {
    QStringList order = m_chats.favorites();
    const qsizetype at = order.indexOf(ref);
    const qsizetype to = std::clamp<qsizetype>(at + delta, 0, order.size() - 1);
    if (at < 0 || to == at)
        return;
    order.move(at, to);
    m_chats.setFavoriteOrder(order);
    QSaveFile file(m_dataDir + "/favorites-order");
    file.setDirectWriteFallback(false);
    if (file.open(QIODevice::WriteOnly)) {
        file.write(order.join('\n').toUtf8() + '\n');
        file.commit();
    }
}

int Backend::firstUnreadRow() const {
    const int unread = m_unreadOnOpen.value(m_currentRef);
    if (unread <= 0)
        return -1;
    const QList<Message> &items = m_messages.items();
    int seen = 0;
    for (int row = int(items.size()) - 1; row >= 0; --row) {
        if (!items.at(row).sent && items.at(row).kind != "event" && ++seen == unread)
            return row;
    }
    return items.isEmpty() ? -1 : 0;  // older than the page: its top
}
