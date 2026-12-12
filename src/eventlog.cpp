#include "eventlog.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTextStream>

namespace {

constexpr qint64 kMaxFileBytes = 1024 * 1024; // past this, load() keeps only the recent end
constexpr int kKeepLines = 1000;

QString clean(QString text) {
    return text.replace(QLatin1Char('\t'), QLatin1Char(' ')).replace(QLatin1Char('\n'), QLatin1Char(' ')).replace(QLatin1Char('\r'), QLatin1Char(' '));
}

} // namespace

EventLog::EventLog(QObject *parent) : QObject(parent), m_path(defaultPath()) {}

QString EventLog::defaultPath() {
    QString base = qEnvironmentVariable("XDG_STATE_HOME");
#ifdef Q_OS_WIN
    if (base.isEmpty())
        return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/events.log");
#endif
    if (base.isEmpty())
        base = QDir::homePath() + QStringLiteral("/.local/state");
    return base + QStringLiteral("/openkryo/events.log");
}

void EventLog::load(int maxEntries) {
    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return;
    QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    file.close();

    // A log that grew too large is cut back to its recent end, atomically.
    if (QFileInfo(m_path).size() > kMaxFileBytes && lines.size() > kKeepLines) {
        lines = lines.mid(lines.size() - kKeepLines);
        QSaveFile out(m_path);
        out.setDirectWriteFallback(false);
        if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
            out.write(lines.join(QLatin1Char('\n')).toUtf8() + '\n');
            out.commit();
        }
    }

    QList<Entry> history;
    for (const QString &line : lines) {
        const QStringList parts = line.split(QLatin1Char('\t'));
        if (parts.size() < 4)
            continue; // a torn or foreign line is skipped, not fatal
        const QDateTime time = QDateTime::fromString(parts[0], Qt::ISODate);
        if (!time.isValid())
            continue;
        bool ok = false;
        const double seconds = parts[2].toDouble(&ok);
        history.append({time, parts[1], parts.mid(3).join(QLatin1Char(' ')), ok ? seconds : -1});
    }
    if (history.size() > maxEntries)
        history = history.mid(history.size() - maxEntries);
    if (history.isEmpty())
        return;
    m_entries = history + m_entries;
    emit changed();
}

void EventLog::record(const QString &kind, const QString &detail, double seconds, const QDateTime &when) {
    const Entry entry{when, kind, clean(detail), seconds};
    m_entries.append(entry);
    if (m_persist) {
        QDir().mkpath(QFileInfo(m_path).absolutePath());
        QFile file(m_path);
        if (file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
            const QString line = when.toString(Qt::ISODate) + QLatin1Char('\t') + kind + QLatin1Char('\t')
                + (seconds >= 0 ? QString::number(seconds, 'f', 1) : QStringLiteral("-")) + QLatin1Char('\t') + entry.detail + QLatin1Char('\n');
            file.write(line.toUtf8());
        } else {
            qWarning().noquote() << "cannot write the event log" << m_path << file.errorString();
        }
    }
    emit changed();
}

QVariantList EventLog::entries() const {
    QVariantList list;
    for (auto it = m_entries.crbegin(); it != m_entries.crend(); ++it)
        list.append(QVariantMap{{"time", it->time}, {"kind", it->kind}, {"detail", it->detail}, {"seconds", it->seconds}});
    return list;
}

void EventLog::clear(bool emptyFile) {
    m_entries.clear();
    if (emptyFile) {
        QFile file(m_path);
        if (file.exists() && !file.resize(0))
            qWarning().noquote() << "cannot empty the event log" << m_path << file.errorString();
    }
    emit changed();
}
