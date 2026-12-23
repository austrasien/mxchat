#include "fonts.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>

Fonts::Fonts(const QString &configDirectory, const QString &fcMatch, QObject *parent)
    : QObject(parent),
      m_config(configDirectory.isEmpty() ? QDir::homePath() + "/.config" : configDirectory),
      m_fcMatch(fcMatch.isEmpty() ? "fc-match" : fcMatch),
      m_themeShell(configDirectory.isEmpty() ? QDir::homePath() + "/.local/state/omarchy/current/theme/shell.toml"
                                             : configDirectory + "/theme-shell.toml") {
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(150);
    connect(&m_debounce, &QTimer::timeout, this, &Fonts::reload);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, &m_debounce, qOverload<>(&QTimer::start));
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, &m_debounce, qOverload<>(&QTimer::start));
    connect(&m_query, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        if (status != QProcess::NormalExit || code != 0)
            return;
        // fc-match lists aliases after a comma ("JetBrainsMono Nerd Font,JetBrainsMono NF").
        const QString family = QString::fromUtf8(m_query.readAllStandardOutput()).split('\n').first().split(',').first().trimmed();
        if (!family.isEmpty() && family != m_family) {
            m_family = family;
            emit changed();
        }
    });
    reload();
}

int Fonts::readBaseSize(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return 0;
    static const QRegularExpression section("^\\s*\\[(.+)\\]\\s*$");
    static const QRegularExpression key("^\\s*base-size\\s*=\\s*\"?([0-9]+)");
    bool inFont = false;
    for (const QString &line : QString::fromUtf8(file.readAll()).split('\n')) {
        if (const auto m = section.match(line); m.hasMatch()) {
            inFont = m.captured(1).trimmed() == "font";
            continue;
        }
        if (inFont)
            if (const auto m = key.match(line); m.hasMatch())
                return m.captured(1).toInt();
    }
    return 0;
}

void Fonts::reload() {
    // The user's shell.toml wins over the theme's, as in the shell itself.
    int size = readBaseSize(m_config + "/omarchy/shell.toml");
    if (size <= 0)
        size = readBaseSize(m_themeShell);
    if (size <= 0)
        size = 12;
    if (size != m_size) {
        m_size = size;
        emit changed();
    }
    if (m_query.state() == QProcess::NotRunning)
        m_query.start(m_fcMatch, {"monospace", "-f", "%{family}\n"});
    rewatch();
}

void Fonts::rewatch() {
    // Files are replaced rather than edited, so watch them again each time,
    // and their folders, so a file that appears later is seen too.
    const QStringList files = {m_config + "/omarchy/shell.toml", m_config + "/fontconfig/fonts.conf"};
    QStringList paths;
    for (const QString &f : files) {
        if (QFileInfo::exists(f))
            paths << f;
        QString dir = QFileInfo(f).absolutePath();
        while (!QFileInfo::exists(dir) && dir != "/")
            dir = QFileInfo(dir).absolutePath();
        paths << dir;
    }
    if (!m_watcher.files().isEmpty())
        m_watcher.removePaths(m_watcher.files());
    if (!m_watcher.directories().isEmpty())
        m_watcher.removePaths(m_watcher.directories());
    m_watcher.addPaths(paths);
}
