#pragma once

#include <QNetworkAccessManager>
#include <QObject>
#include <QVersionNumber>

// The Options page: start with the session, keep an icon in the tray, desktop notices.
// Autostart is a file in ~/.config/autostart, so it is true exactly when that file is there.
class Options : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool autostart READ autostart WRITE setAutostart NOTIFY autostartChanged)
    Q_PROPERTY(bool tray READ tray WRITE setTray NOTIFY trayChanged)
    Q_PROPERTY(bool notices READ notices WRITE setNotices NOTIFY noticesChanged)
    // The mode the daemon sets when the system starts: off, quiet, power, insulated or custom.
    Q_PROPERTY(QString startupMode READ startupMode WRITE setStartupMode NOTIFY startupModeChanged)
    // Closing or minimizing the window hides it in the tray instead (both turn the tray icon on).
    Q_PROPERTY(bool closeToTray READ closeToTray WRITE setCloseToTray NOTIFY trayChanged)
    Q_PROPERTY(bool minimizeToTray READ minimizeToTray WRITE setMinimizeToTray NOTIFY trayChanged)
    // "", "checking", "latest", "available", "failed", "installing" or "installFailed";
    // latestVersion is set with "available" and while installing.
    Q_PROPERTY(QString updateStatus READ updateStatus NOTIFY updateChanged)
    Q_PROPERTY(QString latestVersion READ latestVersion NOTIFY updateChanged)
public:
    explicit Options(QObject *parent = nullptr);

    bool autostart() const;
    void setAutostart(bool on);
    // Windows: points the login entry at this copy, after OpenKryo moved to another folder.
    void refreshAutostart();
    bool tray() const { return m_tray; }
    void setTray(bool on);
    bool closeToTray() const { return m_tray && m_closeToTray; }
    void setCloseToTray(bool on);
    bool minimizeToTray() const { return m_tray && m_minimizeToTray; }
    void setMinimizeToTray(bool on);
    bool notices() const { return m_notices; }
    void setNotices(bool on);
    QString startupMode() const { return m_startupMode; }
    void setStartupMode(const QString &mode);
    // Read by the daemon when it starts.
    static QString savedStartupMode();

    QString updateStatus() const { return m_updateStatus; }
    QString latestVersion() const { return m_latestVersion; }
    // Asks GitHub for the published releases, without an account.
    Q_INVOKABLE void checkUpdates();
    // The highest version among GitHub's releases whose tag starts with prefix; null if none.
    static QVersionNumber newestRelease(const QByteArray &releases, const QString &prefix);
    // Windows: opens the download of the new installer in the browser.
    // Linux: builds latestVersion from its tag and installs it in ~/.local, then restarts the
    // daemon (holding the port so the board doesn't reset-loop) and reopens the window. The TEC
    // is off for those seconds. The window quits once the build is installed.
    Q_INVOKABLE void installUpdate();
    Q_PROPERTY(QString updateLog READ updateLog NOTIFY updateChanged)
    QString updateLog() const { return m_updateLog; }

    static QString autostartPath();

signals:
    void autostartChanged();
    void trayChanged();
    void noticesChanged();
    void startupModeChanged();
    void updateChanged();

private:
    bool m_tray = false;
    bool m_notices = true;
    bool m_closeToTray = true;
    bool m_minimizeToTray = false;
    QString m_startupMode;
    QString m_updateStatus;
    QString m_latestVersion;
    QNetworkAccessManager m_network;
    QString m_updateLog; // the end of the build's output when it fails
};
