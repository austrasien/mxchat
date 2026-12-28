#include "windows.h"

#include <QLocalSocket>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QStandardPaths>
#include <QUrl>

#include "backend.h"
#include "log.h"

Windows::Windows(QQmlEngine *engine, Backend *backend, QQuickWindow *first, QObject *parent)
    : QObject(parent), m_engine(engine), m_backend(backend) {
    adopt(first, backend);
    connect(&m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *socket = m_server.nextPendingConnection()) {
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            socket->write("ok\n");
            socket->flush();
            m_backend->openWindowFromFront();
        }
    });
}

// Before the engine and the views they are bound to.
Windows::~Windows() { qDeleteAll(m_made); }

void Windows::adopt(QQuickWindow *window, Backend *view) {
    m_entries << Entry{window, view};
    view->setWindowOpen(window->isVisible());
    connect(window, &QWindow::visibleChanged, view, &Backend::setWindowOpen);
    connect(view, &Backend::windowRequested, this, &Windows::open);
    if (Log::isOpen())
        connect(window, &QQuickWindow::frameSwapped, this, &Log::frame, Qt::DirectConnection);
}

QQuickWindow *Windows::open(const QString &ref) {
    for (const Entry &entry : std::as_const(m_entries)) {
        if (!entry.window || entry.window->isVisible())
            continue;
        entry.view->selectRef(ref);
        entry.window->show();
        entry.window->requestActivate();
        return entry.window;
    }
    Backend *view = m_backend->addView();
    view->selectRef(ref);
    auto *context = new QQmlContext(m_engine->rootContext());
    context->setContextProperty("backend", view);
    QQmlComponent component(m_engine, QUrl("qrc:/Main.qml"));
    auto *window = qobject_cast<QQuickWindow *>(component.create(context));
    if (!window) {
        qWarning("No new window: %s", qPrintable(component.errorString()));
        delete context;
        return nullptr;
    }
    context->setParent(window);
    m_made << window;
    adopt(window, view);
    window->requestActivate();
    return window;
}

QString Windows::socketPath() {
    return QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + "/mxchat-window";
}

bool Windows::askRunning(const QString &path) {
    QLocalSocket socket;
    socket.connectToServer(path);
    // Without an answer the running app hangs, and the usual message says it is open.
    return socket.waitForConnected(500) && socket.waitForReadyRead(2000);
}

bool Windows::listen(const QString &path) {
    // This app holds the database's lock: a socket still there is a dead one's.
    QLocalServer::removeServer(path);
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    return m_server.listen(path);
}
