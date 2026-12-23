#pragma once

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QStringList>
#include <QTimer>
#include <functional>
#include <memory>

class CallServer;

// One call at a time with a contact, as the SimpleX apps do. The signalling goes
// through the phone's core (/_call …); the sound and the picture go between the
// browser page on this PC and the contact, peer to peer, as in SimpleX's desktop app.
//
//   outgoing: page capabilities → /_call invite → callOffer → page offer → page answer → /_call answer
//   incoming: callInvitation → accept → page start → page offer → /_call offer → callAnswer → page answer
//   both:     page ice ↔ /_call extra / callExtraInfo; page connection → /_call status; end ↔ /_call end
class Calls : public QObject {
    Q_OBJECT
    // "", incoming, starting, ringing, connecting, connected
    Q_PROPERTY(QString state READ state NOTIFY changed)
    Q_PROPERTY(QString ref READ ref NOTIFY changed)
    Q_PROPERTY(QString name READ name NOTIFY changed)
    Q_PROPERTY(QString media READ media NOTIFY changed)
    Q_PROPERTY(bool encrypted READ encrypted NOTIFY changed)
    Q_PROPERTY(bool mic READ mic NOTIFY changed)
    Q_PROPERTY(bool camera READ camera NOTIFY changed)
    Q_PROPERTY(QDateTime connectedAt READ connectedAt NOTIFY changed)

public:
    using Remote = std::function<void(const QString &, std::function<void(const QJsonObject &)>)>;
    Calls(Remote remote, QString cacheDir, QObject *parent = nullptr);
    ~Calls() override;

    // Where the SimpleX desktop app keeps the page (its common-desktop jar), and how
    // to open it: empty, the default, opens nothing (the tests play the page themselves).
    void setPageSource(const QString &jar) { m_jar = jar; }
    void setBrowser(const QStringList &command) { m_browser = command; }
    // The tests' own headless browsers are closed when the call ends.
    void setOwnBrowser(bool own) { m_ownBrowser = own; }
    static QStringList defaultBrowser();
    // The ring, played while a call rings in or out (none by default).
    void setRinger(const QString &player, const QString &soundDir) { m_player = player; m_sounds = soundDir; }

    QString state() const { return m_state; }
    QString ref() const { return m_ref; }
    QString name() const { return m_name; }
    QString media() const { return m_media; }
    bool encrypted() const { return m_encrypted; }
    bool mic() const { return m_mic; }
    bool camera() const { return m_camera; }
    QDateTime connectedAt() const { return m_connectedAt; }
    CallServer *server() const { return m_server.get(); }

    Q_INVOKABLE void start(const QString &ref, const QString &name, const QString &media);
    Q_INVOKABLE void accept();
    Q_INVOKABLE void reject();
    Q_INVOKABLE void end();
    Q_INVOKABLE void toggleMic();
    Q_INVOKABLE void toggleCamera();

    // From the core: callInvitation, callOffer, callAnswer, callExtraInfo, callEnded.
    void onEvent(const QJsonObject &result);
    // From the page: {"resp": {...}, "command": {...}}.
    void onPage(const QJsonObject &message);

signals:
    void changed();
    void incoming(const QString &ref, const QString &name, const QString &media);
    void notice(const QString &text);

private:
    void setState(const QString &state);
    void openPage(const QJsonObject &first);
    void servePage(const QString &root);
    void toPage(const QJsonObject &command);
    void callCommand(const QString &verb, const QString &json = {});
    void finish(bool tellContact);
    void describe();

    Remote m_remote;
    QString m_cacheDir;
    QString m_jar;
    QStringList m_browser;
    bool m_ownBrowser = false;
    QPointer<QProcess> m_browserProcess;
    std::unique_ptr<CallServer> m_server;
    QList<QJsonObject> m_queue;  // commands waiting for the page to connect
    QString m_state;
    QString m_ref;
    QString m_name;
    QString m_media = "audio";
    QString m_sharedKey;
    QJsonObject m_capabilities;
    bool m_encrypted = false;
    bool m_mic = true;
    bool m_camera = false;
    QDateTime m_connectedAt;
    QTimer m_pageTimeout;
    QTimer m_ring;
    QString m_player;
    QString m_sounds;
    QPointer<QProcess> m_ringing;
    void ring();
};
