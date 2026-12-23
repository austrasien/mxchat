#include "calls.h"

#include "callserver.h"
#include "chatdata.h"

#include <QDesktopServices>
#include <QLoggingCategory>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QUrl>

Q_LOGGING_CATEGORY(lcCalls, "mxchat.calls", QtWarningMsg)

namespace {

QString compact(const QJsonObject &o) { return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)); }

QString refOfContact(const QJsonObject &contact) {
    const qint64 id = contact.value("contactId").toInteger(-1);
    return id < 0 ? QString() : QStringLiteral("@%1").arg(id);
}

QString nameOfContact(const QJsonObject &contact) {
    const QString name = contact.value("profile").toObject().value("displayName").toString();
    return name.isEmpty() ? contact.value("localDisplayName").toString() : name;
}

}  // namespace

Calls::Calls(Remote remote, QString cacheDir, QObject *parent)
    : QObject(parent), m_remote(std::move(remote)), m_cacheDir(std::move(cacheDir)) {
    // A page that never connects (no browser, blocked) ends the call rather than hang.
    // The ring plays again every few seconds while it rings.
    m_ring.setInterval(3500);
    connect(&m_ring, &QTimer::timeout, this, &Calls::ring);
    connect(this, &Calls::changed, this, &Calls::ring);
    m_pageTimeout.setSingleShot(true);
    m_pageTimeout.setInterval(45000);
    connect(&m_pageTimeout, &QTimer::timeout, this, [this] {
        if (m_server && !m_server->connected()) {
            emit notice(tr("The call page did not open in the browser"));
            finish(true);
        }
    });
}

Calls::~Calls() {
    if (m_ringing)
        m_ringing->kill();
    if (m_browserProcess) {
        m_browserProcess->terminate();
        if (!m_browserProcess->waitForFinished(3000))
            m_browserProcess->kill();
    }
}

void Calls::ring() {
    const bool in = m_state == "incoming";
    const bool out = m_state == "ringing";
    if (!in && !out) {
        m_ring.stop();
        if (m_ringing)
            m_ringing->kill();
        return;
    }
    if (m_player.isEmpty() || m_ringing)
        return;
    const QString sound = m_sounds + (in ? "/phone-incoming-call.oga" : "/phone-outgoing-calling.oga");
    if (!QFileInfo::exists(sound))
        return;
    auto *process = new QProcess(this);
    m_ringing = process;
    connect(process, &QProcess::finished, process, &QObject::deleteLater);
    connect(process, &QProcess::errorOccurred, process, &QObject::deleteLater);
    process->start(m_player, {sound});
    if (!m_ring.isActive())
        m_ring.start();
}

void Calls::setState(const QString &state) {
    if (state == m_state)
        return;
    m_state = state;
    emit changed();
    describe();
}

void Calls::describe() {
    if (!m_server || m_state.isEmpty())
        return;
    const QString text = m_state == "starting" ? tr("starting…")
                       : m_state == "ringing" ? tr("waiting for an answer…")
                       : m_state == "connecting" ? tr("connecting…")
                       : m_state == "connected" ? tr("connected") : QString();
    toPage({{"type", "description"}, {"state", text},
            {"description", m_encrypted ? tr("end-to-end encrypted") : tr("not end-to-end encrypted")}});
}

void Calls::callCommand(const QString &verb, const QString &json) {
    if (m_ref.isEmpty())
        return;
    QString command = QString("/_call %1 %2").arg(verb, m_ref);
    if (!json.isEmpty())
        command += ' ' + json;
    m_remote(command, [this, verb](const QJsonObject &reply) {
        const QString error = chatdata::errorOf(reply);
        if (!error.isEmpty() && verb != "status" && verb != "end")
            emit notice(tr("Call: %1").arg(error));
    });
}

void Calls::toPage(const QJsonObject &command) {
    qCDebug(lcCalls) << this << "to page:" << command.value("type").toString();
    if (m_server && m_server->connected())
        m_server->send({{"command", command}});
    else
        m_queue << command;
}

void Calls::openPage(const QJsonObject &first) {
    m_queue.clear();
    m_queue << first;
    // The page's files come from the SimpleX install, unpacked once per version,
    // in the background so the window never waits.
    const QString folder = m_cacheDir + "/www-" + QFileInfo(m_jar).completeBaseName();
    const QString root = folder + "/assets/www";
    if (QFileInfo::exists(root + "/desktop/call.html")) {
        servePage(root);
        return;
    }
    if (m_jar.isEmpty() || !QFileInfo::exists(m_jar)) {
        emit notice(tr("Calls need the SimpleX desktop app's call page, which was not found"));
        finish(true);
        return;
    }
    QDir().mkpath(folder);
    auto *unzip = new QProcess(this);
    const QString ref = m_ref;
    connect(unzip, &QProcess::finished, this, [this, unzip, root, ref](int code) {
        unzip->deleteLater();
        if (m_ref != ref || m_state.isEmpty())
            return;  // hung up meanwhile
        if (code != 0 || !QFileInfo::exists(root + "/desktop/call.html")) {
            emit notice(tr("The call page could not be unpacked"));
            finish(true);
            return;
        }
        servePage(root);
    });
    connect(unzip, &QProcess::errorOccurred, this, [this, unzip, ref](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        unzip->deleteLater();
        if (m_ref == ref && !m_state.isEmpty()) {
            emit notice(tr("The call page could not be unpacked"));
            finish(true);
        }
    });
    unzip->start("unzip", {"-oq", m_jar, "assets/www/*", "-d", folder});
}

void Calls::servePage(const QString &root) {
    m_server = std::make_unique<CallServer>(root);
    connect(m_server.get(), &CallServer::pageConnected, this, [this] {
        m_pageTimeout.stop();
        const QList<QJsonObject> queue = std::exchange(m_queue, {});
        for (const QJsonObject &command : queue)
            m_server->send({{"command", command}});
        describe();
    });
    connect(m_server.get(), &CallServer::messageReceived, this, &Calls::onPage);
    connect(m_server.get(), &CallServer::pageClosed, this, [this] {
        // The browser window was closed: the call ends with it.
        if (!m_state.isEmpty())
            finish(true);
    });
    if (!m_server->start()) {
        emit notice(tr("The call page could not be served"));
        finish(true);
        return;
    }
    m_pageTimeout.start();
    if (m_browser.isEmpty())
        return;
    const QString url = m_server->pageUrl();
    if (m_browser.first() == "xdg-open") {
        QDesktopServices::openUrl(QUrl(url));
    } else if (m_ownBrowser) {
        m_browserProcess = new QProcess(this);
        m_browserProcess->setProcessChannelMode(QProcess::ForwardedErrorChannel);
        connect(m_browserProcess, &QProcess::finished, m_browserProcess, &QObject::deleteLater);
        m_browserProcess->start(m_browser.first(), m_browser.mid(1) << url);
    } else {
        QProcess::startDetached(m_browser.first(), m_browser.mid(1) << url);
    }
}

QStringList Calls::defaultBrowser() {
    // A web app window of the desktop's Chromium-based browser, as Omarchy opens them.
    if (const QString launcher = QStandardPaths::findExecutable("omarchy-launch-webapp"); !launcher.isEmpty())
        return {launcher};
    return {"xdg-open"};
}

void Calls::start(const QString &ref, const QString &name, const QString &media) {
    if (!m_state.isEmpty() || !ref.startsWith('@'))
        return;
    m_ref = ref;
    m_name = name;
    m_media = media == "video" ? "video" : "audio";
    m_mic = true;
    m_camera = m_media == "video";
    m_sharedKey.clear();
    setState("starting");
    openPage({{"type", "capabilities"}, {"media", m_media}});
}

void Calls::accept() {
    if (m_state != "incoming")
        return;
    m_mic = true;
    m_camera = m_media == "video";
    setState("starting");
    QJsonObject start{{"type", "start"}, {"media", m_media}};
    if (!m_sharedKey.isEmpty())
        start.insert("aesKey", m_sharedKey);
    openPage(start);
}

void Calls::reject() {
    if (m_state != "incoming")
        return;
    callCommand("reject");
    m_state.clear();
    m_ref.clear();
    emit changed();
}

void Calls::end() {
    if (m_state == "incoming")
        reject();
    else if (!m_state.isEmpty())
        finish(true);
}

void Calls::finish(bool tellContact) {
    qCDebug(lcCalls) << this << "finish, telling the contact:" << tellContact << "in state" << m_state;
    if (m_state.isEmpty())
        return;
    if (tellContact && m_state != "incoming")
        callCommand("end");
    m_pageTimeout.stop();
    if (m_server) {
        if (m_server->connected())
            m_server->send({{"command", QJsonObject{{"type", "end"}}}});
        // The page gets its last message before the socket closes.
        CallServer *server = m_server.release();
        QTimer::singleShot(500, server, [server] { delete server; });
    }
    if (m_browserProcess) {
        QProcess *browser = m_browserProcess;
        QTimer::singleShot(800, browser, [browser] { browser->terminate(); });
    }
    m_queue.clear();
    m_state.clear();
    m_ref.clear();
    m_connectedAt = {};
    emit changed();
}

void Calls::toggleMic() { toPage({{"type", "media"}, {"source", "mic"}, {"enable", !m_mic}}); }
void Calls::toggleCamera() { toPage({{"type", "media"}, {"source", "camera"}, {"enable", !m_camera}}); }

void Calls::onEvent(const QJsonObject &r) {
    const QString type = r.value("type").toString();
    qCDebug(lcCalls) << this << "core:" << type;
    if (type == "callInvitation") {
        const QJsonObject inv = r.value("callInvitation").toObject();
        const QJsonObject contact = inv.value("contact").toObject();
        if (!m_state.isEmpty()) {
            // Already in a call: the other one is turned down, as SimpleX does.
            m_remote(QString("/_call reject %1").arg(refOfContact(contact)), {});
            return;
        }
        m_ref = refOfContact(contact);
        m_name = nameOfContact(contact);
        m_media = inv.value("callType").toObject().value("media").toString("audio");
        m_sharedKey = inv.value("sharedKey").toString();
        m_encrypted = !m_sharedKey.isEmpty();
        setState("incoming");
        emit incoming(m_ref, m_name, m_media);
        return;
    }
    const QString ref = refOfContact(r.value("contact").toObject());
    if (ref.isEmpty() || ref != m_ref)
        return;
    if (type == "callOffer") {
        m_sharedKey = r.value("sharedKey").toString();
        const QJsonObject offer = r.value("offer").toObject();
        QJsonObject command{{"type", "offer"},
                            {"offer", offer.value("rtcSession").toString()},
                            {"iceCandidates", offer.value("rtcIceCandidates").toString()},
                            {"media", r.value("callType").toObject().value("media").toString(m_media)}};
        if (!m_sharedKey.isEmpty())
            command.insert("aesKey", m_sharedKey);
        m_encrypted = m_capabilities.value("encryption").toBool() && !m_sharedKey.isEmpty();
        toPage(command);
        setState("connecting");
    } else if (type == "callAnswer") {
        const QJsonObject answer = r.value("answer").toObject();
        toPage({{"type", "answer"},
                {"answer", answer.value("rtcSession").toString()},
                {"iceCandidates", answer.value("rtcIceCandidates").toString()}});
        setState("connecting");
    } else if (type == "callExtraInfo") {
        toPage({{"type", "ice"}, {"iceCandidates", r.value("extraInfo").toObject().value("rtcIceCandidates").toString()}});
    } else if (type == "callEnded") {
        if (m_state == "incoming") {
            m_state.clear();
            m_ref.clear();
            emit changed();
            emit notice(tr("Missed call from %1").arg(m_name));
        } else {
            finish(false);
        }
    }
}

void Calls::onPage(const QJsonObject &message) {
    qCDebug(lcCalls) << this << "page:" << QJsonDocument(message).toJson(QJsonDocument::Compact).left(300);
    const QJsonObject resp = message.value("resp").toObject();
    const QString type = resp.value("type").toString();
    if (m_state.isEmpty())
        return;
    if (type == "capabilities") {
        m_capabilities = resp.value("capabilities").toObject();
        callCommand("invite", compact({{"media", m_media}, {"capabilities", m_capabilities}}));
        setState("ringing");
    } else if (type == "offer") {
        m_capabilities = resp.value("capabilities").toObject();
        m_encrypted = m_capabilities.value("encryption").toBool() && !m_sharedKey.isEmpty();
        callCommand("offer", compact({{"callType", QJsonObject{{"media", m_media}, {"capabilities", m_capabilities}}},
                                      {"rtcSession", QJsonObject{{"rtcSession", resp.value("offer").toString()},
                                                                 {"rtcIceCandidates", resp.value("iceCandidates").toString()}}}}));
        setState("connecting");
    } else if (type == "answer") {
        callCommand("answer", compact({{"rtcSession", resp.value("answer").toString()},
                                       {"rtcIceCandidates", resp.value("iceCandidates").toString()}}));
        setState("connecting");
    } else if (type == "ice") {
        callCommand("extra", compact({{"rtcIceCandidates", resp.value("iceCandidates").toString()}}));
    } else if (type == "connection") {
        const QString status = resp.value("state").toObject().value("connectionState").toString();
        if (QStringList{"connected", "connecting", "disconnected", "failed"}.contains(status))
            callCommand("status", status);
        if (status == "connected" && m_state != "connected") {
            m_connectedAt = QDateTime::currentDateTime();
            setState("connected");
        }
    } else if (type == "connected") {
        if (m_state != "connected") {
            m_connectedAt = QDateTime::currentDateTime();
            setState("connected");
        }
    } else if (type == "end" || type == "ended") {
        finish(true);
    } else if (type == "ok") {
        const QJsonObject command = message.value("command").toObject();
        if (command.value("type").toString() == "media") {
            const QString source = command.value("source").toString();
            const bool on = command.value("enable").toBool();
            if (source == "mic") m_mic = on;
            else if (source == "camera") m_camera = on;
            emit changed();
        }
    } else if (type == "error") {
        const QString command = message.value("command").toObject().value("type").toString();
        if (command == "capabilities" || command == "start")
            emit notice(tr("The browser refused the microphone or the camera: allow them for this page and call again"));
        else
            emit notice(tr("Call: %1").arg(resp.value("message").toString()));
        if (command == "capabilities" || command == "start")
            finish(true);
    }
}
