#pragma once

#include <QObject>
#include <QPointer>

class Backend;
class HostTemps;
class Options;
class QAction;
class QMenu;
class QSystemTrayIcon;

// The tray icon and its menu. The icon is the snowflake while the TEC rests, and the
// TEC temperature in a box while it cools: green, orange near the dew point, red on trouble.
// It also sends the desktop notices.
class Tray : public QObject {
    Q_OBJECT
public:
    Tray(Backend *backend, HostTemps *host, Options *options, QObject *parent = nullptr);
    ~Tray() override;
    static QString statusPath();
    // What the bar widget reads. The daemon writes it too, through this.
    static void writeStatusFile(const Backend *backend, const HostTemps *host, QByteArray &last, qint64 &lastAt);

signals:
    void showRequested(int section); // -1 keeps the current section

private:
    void setVisible(bool on);
    void refresh();
    void buildMenu();
    void writeStatus();
    void notice(const QString &key, bool condition, const QString &title, const QString &body);

    Backend *m_backend;
    HostTemps *m_host;
    Options *m_options;
    QSystemTrayIcon *m_icon = nullptr;
    QMenu *m_menu = nullptr;
    QString m_iconKey;
    QByteArray m_lastStatus;
    qint64 m_lastStatusAt = 0;
    bool m_wroteStatus = false;
    QAction *m_header = nullptr;
    QMenu *m_modeMenu = nullptr;
    QList<QAction *> m_modeActions;
    QAction *m_fanMax = nullptr;
    QAction *m_pumpMax = nullptr;
    QAction *m_off = nullptr;
    QAction *m_restart = nullptr;
    QStringList m_noticed; // conditions already announced, until they clear
    int m_fanBefore = -1;
    int m_pumpBefore = -1;
};
