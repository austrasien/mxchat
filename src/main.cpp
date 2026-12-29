// mxchat — Messages X: a keyboard-first SimpleX client for Omarchy that drives
// the phone's chats through the SimpleX core, as the desktop app's remote host.

#include <QGuiApplication>
#include <QDir>
#include <QIcon>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

#include <cstdio>
#include <cstdlib>

#include "backend.h"
#include "core.h"
#include "coreclient.h"
#include "calls.h"
#include "fonts.h"
#include "lockwatch.h"
#include "log.h"
#include "pickup.h"
#include "portalfilepicker.h"
#include "qrcode.h"
#include "theme.h"
#include "translator.h"
#include "windows.h"

static int run(int argc, char *argv[]) {
    QGuiApplication app(argc, argv);
    app.setApplicationName("mxchat");
    app.setApplicationVersion("0.1.6");

    // Matches the window to mxchat.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName("mxchat");
    app.setWindowIcon(QIcon::fromTheme("mxchat", QIcon(":/mxchat.svg")));

    QQuickStyle::setStyle("Material");

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    Fonts fonts;

    // `omarchy agent look app` and MXCHAT_FAKE=1 get made-up chats, so a look
    // never takes over the phone's one desktop session or shows real messages.
    const bool fake = qEnvironmentVariableIsSet("OMARCHY_LOOK_SCREENSHOT") || qEnvironmentVariableIsSet("MXCHAT_FAKE");
    // Started again, the app opens a window in the one that runs, which holds the
    // phone's one session.
    const QString socket = Windows::socketPath();
    if (!fake && Windows::askRunning(socket))
        return 0;
    // Everything the app does, to look into what went wrong: no message in it.
    if (!fake) {
        Log::open(QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation) + "/mxchat/mxchat.log");
        Log::line("app", QStringLiteral("started %1, Qt %2, pid %3").arg(app.applicationVersion(), qVersion()).arg(app.applicationPid()));
        QObject::connect(&app, &QCoreApplication::aboutToQuit, [] { Log::line("app", "quitting"); });
    }
    std::shared_ptr<Core> core;
    QString dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (fake) {
        core = std::make_shared<FakeCore>();
        dataDir = QDir::tempPath() + "/mxchat-fake-" + QString::number(QCoreApplication::applicationPid());
    } else {
        core = std::make_shared<SimplexCore>(SimplexCore::defaultLibraryPath());
    }
    Backend backend(core, dataDir);
    PortalFilePicker picker;
    if (fake) {
        // Made-up chats never reach the room's microphone, the notifications or a browser.
        backend.setEcouteCommand({});
        backend.calls()->setPageSource({});
    } else {
        backend.setFilePicker(&picker);
        backend.setNotifications(true);
        backend.calls()->setBrowser(Calls::defaultBrowser());
        backend.calls()->setRinger(QStandardPaths::findExecutable("pw-play"), "/usr/share/sounds/freedesktop/stereo");
    }
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &backend, &Backend::stop);

    qmlRegisterType<QrCode>("Mxchat", 1, 0, "QrCode");

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("fonts", &fonts);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;
    Windows windows(&engine, &backend, qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()));
    // The code for a phone already linked, fetched over Tailscale instead of scanned.
    Pickup pickup;
    LockWatch lock;
    if (!fake) {
        QObject::connect(&backend, &Backend::stateChanged, &pickup, [&] {
            pickup.offer(backend.state() == "waiting" ? backend.invitation() : QString());
        });
        QObject::connect(&lock, &LockWatch::lockedChanged, &backend, &Backend::setLocked);
        lock.start();
    }
    backend.start();
    if (!fake && backend.state() != "error")
        windows.listen(socket);

    QTimer health;
    QObject::connect(&health, &QTimer::timeout, &backend, &Backend::logHealth);
    if (Log::isOpen()) {
        backend.logHealth();
        health.start(60000);
    }

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // press the keys in OMARCHY_LOOK_KEYS through the window's Shortcuts,
    // save it once it has settled, and quit.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); !shot.isEmpty()) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()); window && size.size() == 2)
            window->resize(size[0].toInt(), size[1].toInt());
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                // Shortcuts give one "sequence" or a list of "sequences".
                for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") != 0 || !shortcut->property("enabled").toBool())
                        continue;
                    QStringList sequences = shortcut->property("sequences").toStringList();
                    sequences << shortcut->property("sequence").toString();
                    if (std::any_of(sequences.cbegin(), sequences.cend(), [&](const QString &s) { return !s.isEmpty() && QKeySequence(s) == key; })) {
                        QMetaObject::invokeMethod(shortcut, "activated");
                        break;
                    }
                }
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS") ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS") : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [&engine, shot] {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
                window->grabWindow().save(shot);
            QCoreApplication::quit();
        });
    }

    return app.exec();
}

int main(int argc, char *argv[]) {
    const int code = run(argc, argv);
    Log::line("app", "ended");
    // A core call that hangs would block the exit handlers too.
    if (CoreClient::leftBehind()) {
        qWarning("The SimpleX core did not answer; quitting without closing it.");
        Log::line("app", "ended with a core call left hanging");
        std::fflush(nullptr);
        std::_Exit(code);
    }
    return code;
}
