#pragma once

#include <QFileSystemWatcher>
#include <QObject>
#include <QTimer>
#include <QVariantList>

#include "cryoport.h"
#include "eventlog.h"

// OpenKryo's state: what the Cryo Controller reports, and whether it is there.
// Reads the board, and on request runs a short, time-limited cooling test of the TEC.
class Backend : public QObject {
    Q_OBJECT
    // searching: no board; connecting: port open, no answer yet; online: it answers;
    // silent: port open but the board stopped answering; denied: no permission on the node.
    Q_PROPERTY(QString state READ state NOTIFY stateChanged)
    Q_PROPERTY(QString devicePath READ devicePath NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    // When the board started answering, or an invalid date while it is not connected.
    Q_PROPERTY(QDateTime connectedSince READ connectedSince NOTIFY stateChanged)
    // Connection history, newest first: { time, kind, detail, seconds }. kind is one of
    // connected, disconnected, recovered, silent, denied; seconds is how long the board had
    // been connected before the event, or negative when that isn't known.
    Q_PROPERTY(QVariantList events READ events NOTIFY eventsChanged)
    Q_PROPERTY(QString logPath READ logPath CONSTANT)

    Q_PROPERTY(bool hasReadings READ hasReadings NOTIFY readingsChanged)
    Q_PROPERTY(double boardTemp READ boardTemp NOTIFY readingsChanged)
    Q_PROPERTY(double tecTemp READ tecTemp NOTIFY readingsChanged)
    Q_PROPERTY(double humidity READ humidity NOTIFY readingsChanged)
    Q_PROPERTY(double dewPoint READ dewPoint NOTIFY readingsChanged)
    Q_PROPERTY(int fanRpm READ fanRpm NOTIFY readingsChanged)
    Q_PROPERTY(int pumpRpm READ pumpRpm NOTIFY readingsChanged)
    // How far the coldest surface we can see is above the dew point; below zero
    // means condensation. The TEC's thermistor when the board sees one, else the board.
    Q_PROPERTY(double dewMargin READ dewMargin NOTIFY readingsChanged)
    Q_PROPERTY(QString dewReference READ dewReference NOTIFY readingsChanged)

    // One entry per status bit: { id, active, kind } where kind says what "on" means:
    // "good" (expected on), "bad" (expected off) or "info".
    Q_PROPERTY(QVariantList flags READ flags NOTIFY readingsChanged)
    Q_PROPERTY(QString hwVersion READ hwVersion NOTIFY readingsChanged)
    Q_PROPERTY(QString fwVersion READ fwVersion NOTIFY readingsChanged)
    // Volts and amps through the TEC, decoded as juvgrfunex/cryo-cooler-controller does.
    Q_PROPERTY(double tecVoltage READ tecVoltage NOTIFY readingsChanged)
    Q_PROPERTY(double tecCurrent READ tecCurrent NOTIFY readingsChanged)

    // The cooling test. coolBlocker says why it can't start: "offline", "power" (the board
    // doesn't see its 12 V), "pump" (nothing carries the heat away), or empty when it can.
    Q_PROPERTY(bool cooling READ cooling NOTIFY coolingChanged)
    Q_PROPERTY(int coolRemaining READ coolRemaining NOTIFY coolingChanged)
    Q_PROPERTY(QString coolBlocker READ coolBlocker NOTIFY readingsChanged)
    Q_PROPERTY(QString coolStopReason READ coolStopReason NOTIFY coolingChanged)

public:
    explicit Backend(QObject *parent = nullptr);
    ~Backend() override;

    // For tests and for a board on an unusual node; empty means find it by its USB ids.
    void setDevicePath(const QString &path) { m_devicePathOverride = path; }
    void setPollInterval(int milliseconds) { m_poll.setInterval(milliseconds); }
    void setReplyTimeout(int milliseconds) { m_port.setReplyTimeout(milliseconds); }
    void setRetryInterval(int milliseconds) { m_retry.setInterval(milliseconds); }
    // Where the history is kept, and whether this process writes to it (the daemon does).
    void setLogPath(const QString &path) { m_log.setPath(path); }
    void setPersistLog(bool persist) { m_log.setPersist(persist); }
    void setCoolLimit(int seconds) { m_coolLimit = seconds; }
    // Starts looking for the board, and keeps looking as it comes and goes.
    void start();

    // Asks the board to hold the TEC at `target` degrees (sent as an offset from the dew
    // point) and turns it on; it turns itself off after the limit. Does nothing when blocked.
    Q_INVOKABLE void startCooling(double target = 0.0);
    Q_INVOKABLE void stopCooling(const QString &reason = QStringLiteral("user"));

    QString state() const { return m_state; }
    QString devicePath() const { return m_devicePath; }
    QString error() const { return m_error; }
    QDateTime connectedSince() const { return m_connectedSince; }
    QVariantList events() const { return m_log.entries(); }
    QString logPath() const { return m_log.path(); }
    bool hasReadings() const { return m_hasReadings; }
    double boardTemp() const { return m_boardTemp; }
    double tecTemp() const { return m_tecTemp; }
    double humidity() const { return m_humidity; }
    double dewPoint() const { return m_dewPoint; }
    int fanRpm() const { return m_fanRpm; }
    int pumpRpm() const { return m_pumpRpm; }
    double dewMargin() const;
    QString dewReference() const;
    QVariantList flags() const;
    QString hwVersion() const { return m_hwVersion; }
    QString fwVersion() const { return m_fwVersion; }
    double tecVoltage() const { return m_tecVoltage; }
    double tecCurrent() const { return m_tecCurrent; }
    bool cooling() const { return m_cooling; }
    int coolRemaining() const { return m_coolRemaining; }
    QString coolBlocker() const;
    QString coolStopReason() const { return m_coolStopReason; }

signals:
    void stateChanged();
    void readingsChanged();
    void eventsChanged();
    void coolingChanged();

private:
    void connectToBoard();
    void pollBoard();
    void onReplied(quint8 op, bool ok, const QByteArray &data, const QString &error);
    void onClosed();
    void setState(const QString &state, const QString &error = QString());
    void recordTransition(const QString &from, const QString &to, const QString &error);

    CryoPort m_port;
    EventLog m_log;
    QFileSystemWatcher m_watcher;
    QTimer m_poll;  // the board expects a heartbeat from its host; this is that beat
    QTimer m_retry; // the node can appear a moment before udev grants access to it

    QString m_devicePathOverride;
    QString m_devicePath;
    QString m_state = QStringLiteral("searching");
    QString m_error;
    QDateTime m_connectedSince;
    int m_openAttempts = 0;
    int m_missedBeats = 0;
    int m_goodBeats = 0; // heartbeats answered since the port opened
    bool m_resetSent = false; // once per connection

    bool m_hasReadings = false;
    quint32 m_register = 0;
    double m_boardTemp = 0, m_tecTemp = 0, m_humidity = 0, m_dewPoint = 0;
    int m_fanRpm = 0, m_pumpRpm = 0;
    QString m_hwVersion, m_fwVersion;
    double m_tecVoltage = 0, m_tecCurrent = 0;

    QTimer m_coolTick; // once a second: the countdown and the safety checks
    bool m_cooling = false;
    int m_coolLimit = 120;
    int m_coolRemaining = 0;
    QString m_coolStopReason;
};
