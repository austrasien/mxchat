#include "log.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>

#include <atomic>

#include <sys/resource.h>

namespace {
QMutex s_mutex;
QFile s_file;
qint64 s_limit = 0;
std::atomic_bool s_open = false;
std::atomic_int s_frames = 0;
QtMessageHandler s_before = nullptr;

void onQtMessage(QtMsgType type, const QMessageLogContext &context, const QString &message) {
    if (type != QtDebugMsg && type != QtInfoMsg)
        Log::line("qt", message);
    if (s_before)
        s_before(type, context, message);
}

// With s_mutex held.
bool openFile(const QString &path) {
    s_file.setFileName(path);
    if (!s_file.open(QIODevice::WriteOnly | QIODevice::Append))
        return false;
    s_file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return true;
}

void rotate() {
    const QString path = s_file.fileName();
    s_file.close();
    QFile::remove(path + ".2");
    QFile::rename(path + ".1", path + ".2");
    QFile::rename(path, path + ".1");
    if (!openFile(path))
        s_open = false;
}

double cpuSeconds() {
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return usage.ru_utime.tv_sec + usage.ru_stime.tv_sec + (usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1e6;
}
}  // namespace

bool Log::open(const QString &path, qint64 limit) {
    {
        QMutexLocker lock(&s_mutex);
        if (s_open)
            return true;
        QDir().mkpath(QFileInfo(path).path());
        s_limit = limit;
        if (!openFile(path))
            return false;
        s_open = true;
    }
    s_before = qInstallMessageHandler(onQtMessage);
    return true;
}

void Log::close() {
    if (!s_open)
        return;
    qInstallMessageHandler(s_before);
    s_before = nullptr;
    QMutexLocker lock(&s_mutex);
    s_open = false;
    s_file.close();
}

bool Log::isOpen() { return s_open; }

void Log::line(const char *area, const QString &text) {
    if (!s_open)
        return;
    QMutexLocker lock(&s_mutex);
    if (!s_file.isOpen())
        return;
    QString flat = text;
    flat.replace('\n', ' ');
    s_file.write(QStringLiteral("%1 %2 %3\n")
                     .arg(QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss.zzz"), QString::fromLatin1(area).leftJustified(7), flat)
                     .toUtf8());
    s_file.flush();
    if (s_file.size() > s_limit)
        rotate();
}

QString Log::brief(const QString &command) {
    // Only words known to say nothing private go through; the first other ends it.
    static const QSet<QString> words{"chat", "chats", "item", "tags", "tag", "remote", "host", "hosts", "file", "paths",
                                     "new", "internal", "broadcast", "invite", "offer", "answer", "extra", "status",
                                     "end", "reject", "on", "off", "set"};
    static const QRegularExpression safe("^([@#*]?\\d+(,[@#*]?\\d+)*|(count|before|after|pcc|live|ttl|sign|multicast|encrypt|port|main|approved_relays)=\\w+)$");
    const QStringList parts = command.split(' ', Qt::SkipEmptyParts);
    QStringList kept;
    for (int i = 0; i < parts.size(); ++i) {
        if (i > 0 && !words.contains(parts[i]) && !safe.match(parts[i]).hasMatch()) {
            kept << QStringLiteral("…");
            break;
        }
        kept << parts[i];
    }
    return kept.join(' ');
}

QString Log::outcome(const QJsonObject &reply) {
    if (reply.isEmpty())
        return QStringLiteral("no answer");
    if (!reply.contains("error"))
        return QStringLiteral("ok");
    QStringList kinds;
    QJsonObject at = reply.value("error").toObject();
    while (!at.isEmpty() && kinds.size() < 6) {
        if (const QString type = at.value("type").toString(); !type.isEmpty())
            kinds << type;
        QJsonObject next;
        for (const QJsonValue &v : std::as_const(at))
            if (v.isObject() && v.toObject().contains("type"))
                next = v.toObject();
        at = next;
    }
    return "error " + kinds.join('/');
}

void Log::frame() { ++s_frames; }

void Log::health(int windows, int chatsKept) {
    static QElapsedTimer since;
    static double before = 0;
    const double now = cpuSeconds();
    const double seconds = since.isValid() ? since.restart() / 1000.0 : (since.start(), 0);
    QHash<QByteArray, int> mb;
    QFile rollup("/proc/self/smaps_rollup");
    if (rollup.open(QIODevice::ReadOnly))
        for (const QByteArray &line : rollup.readAll().split('\n')) {
            const QList<QByteArray> parts = line.simplified().split(' ');
            if (parts.size() == 3)
                mb.insert(parts[0].chopped(1), parts[1].toInt() / 1024);
        }
    const int threads = int(QDir("/proc/self/task").entryList(QDir::Dirs | QDir::NoDotAndDotDot).size());
    line("health", QStringLiteral("cpu %1% · rss %2 MB · pss %3 MB · own %4 MB · swap %5 MB · %6 threads · %7 windows · %8 frames · %9 chats kept")
                       .arg(seconds > 0 ? QString::number((now - before) / seconds * 100, 'f', 1) : QStringLiteral("?"))
                       .arg(mb.value("Rss")).arg(mb.value("Pss")).arg(mb.value("Pss_Anon")).arg(mb.value("Swap"))
                       .arg(threads).arg(windows).arg(s_frames.exchange(0)).arg(chatsKept));
    before = now;
}
