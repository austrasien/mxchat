#pragma once

#include <QFileSystemWatcher>
#include <QObject>
#include <QProcess>
#include <QTimer>

// Follows the Omarchy font live: the monospace family fontconfig resolves
// (what `omarchy font set` changes), and the shell's text size (what
// `omarchy display text size` changes), so the window reads like the terminal.
class Fonts : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString family READ family NOTIFY changed)
    Q_PROPERTY(int size READ size NOTIFY changed)

public:
    // Tests pass a temp config directory and a fake fc-match.
    explicit Fonts(const QString &configDirectory = {}, const QString &fcMatch = {}, QObject *parent = nullptr);

    QString family() const { return m_family; }
    int size() const { return m_size; }

    // The shell's [font] base-size from shell.toml, or 0 when it sets none.
    static int readBaseSize(const QString &path);

signals:
    void changed();

private:
    void reload();
    void rewatch();

    QString m_config;
    QString m_fcMatch;
    QString m_themeShell;
    QString m_family = "monospace";
    int m_size = 12;
    QFileSystemWatcher m_watcher;
    QTimer m_debounce;
    QProcess m_query;
};
