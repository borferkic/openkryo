#pragma once

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QString>
#include <QVariantList>

// The connection history: what happened to the board and when. Newest first for the
// window, one tab-separated line per event in the file the daemon keeps.
class EventLog : public QObject {
    Q_OBJECT

public:
    explicit EventLog(QObject *parent = nullptr);

    // $XDG_STATE_HOME/openkryo/events.log, or ~/.local/state/openkryo/events.log.
    static QString defaultPath();

    void setPath(const QString &path) { m_path = path; }
    QString path() const { return m_path; }
    // Whether record() also appends to the file. The daemon does; a window only shows.
    void setPersist(bool persist) { m_persist = persist; }

    // Reads the end of the file in as history, ahead of anything recorded since.
    void load(int maxEntries = 500);
    // `seconds` is how long the board had been connected, or negative when unknown.
    void record(const QString &kind, const QString &detail, double seconds = -1,
                const QDateTime &when = QDateTime::currentDateTime());

    // Forgets every entry, and empties the file when asked to (the daemon, or a window on its own).
    void clear(bool emptyFile);

    // Each entry: { time (a date), kind, detail, seconds }, newest first.
    QVariantList entries() const;

signals:
    void changed();

private:
    struct Entry {
        QDateTime time;
        QString kind;
        QString detail;
        double seconds;
    };

    QList<Entry> m_entries; // oldest first
    QString m_path;
    bool m_persist = false;
};
