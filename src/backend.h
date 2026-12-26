#pragma once

#include <QFileSystemWatcher>
#include <QJsonObject>
#include <QObject>
#include <QUrl>
#include <QTimer>
#include <QVariantList>

#include "cryoport.h"
#include "eventlog.h"

class QLocalServer;
class QLocalSocket;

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
    // True while this window shows the daemon's board instead of opening the port itself.
    Q_PROPERTY(bool remote READ remote NOTIFY stateChanged)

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

    // The cooling test. coolBlocker says why it can't start: "offline", "starting" (no readings yet), "power" (the board
    // doesn't see its 12 V), "pump" (nothing carries the heat away), or empty when it can.
    Q_PROPERTY(bool cooling READ cooling NOTIFY coolingChanged)
    // Seconds left in a timed test; 0 while holding a temperature with no time limit.
    Q_PROPERTY(int coolRemaining READ coolRemaining NOTIFY coolingChanged)
    // The temperature the plates are being held at now; for quiet and power it moves with
    // the dew point.
    Q_PROPERTY(double coolTarget READ coolTarget NOTIFY coolingChanged)
    // off, quiet, power, insulated, or test (a fixed bench target from startCooling).
    Q_PROPERTY(QString coolMode READ coolMode NOTIFY coolingChanged)
    // The insulated mode cools below the dew point, so it is offered only after the user says
    // the socket is insulated. Remembered between runs (the user's block stays insulated).
    // The radiator fans' duty in percent as we last set it, or -1 while the board runs them itself.
    Q_PROPERTY(int fanPwm READ fanPwm NOTIFY coolingChanged)
    // The same for the pump.
    Q_PROPERTY(int pumpPwm READ pumpPwm NOTIFY coolingChanged)
    // The custom mode's target in °C, kept between runs. Not limited by the dew point: the
    // window warns when it is below it.
    Q_PROPERTY(double customTarget READ customTarget WRITE setCustomTarget NOTIFY coolingChanged)
    Q_PROPERTY(bool socketInsulated READ socketInsulated WRITE setSocketInsulated NOTIFY coolingChanged)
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

    // Only one program may talk to the board: two at once make it reset in a loop. The daemon
    // owns the port and serve()s its state on a local socket; a window with useDaemon set
    // mirrors that state and forwards every command, and opens the port itself only when
    // no daemon answers.
    static QString daemonName() { return QStringLiteral("openkryo-daemon"); }
    void serve(const QString &name = daemonName());
    void setUseDaemon(bool use, const QString &name = daemonName()) { m_useDaemon = use; m_daemonName = name; }
    bool remote() const { return m_remote; }
    // For `openkryo --mode X`: hands one command to a running daemon. False when none answers.
    static bool sendToDaemon(const QString &method, const QVariantList &args, const QString &name = daemonName());

    // Asks the board to hold the TEC at `target` degrees (sent as an offset from the dew
    // point) and turns it on; it turns itself off after the limit. Does nothing when blocked.
    // With `timed`, it turns itself off after the limit; without, it holds `target` until
    // stopped, following the dew point as it moves.
    Q_INVOKABLE void startCooling(double target = 0.0, bool timed = true);
    Q_INVOKABLE void stopCooling(const QString &reason = QStringLiteral("user"));
    // Daily modes. quiet: 28 °C but never closer than 2 °C to the dew point; power: 1 °C above
    // the dew point, or kPowerInsulated with the socket insulated; insulated: kInsulated
    // regardless (needs socketInsulated); custom: customTarget;
    // off: TEC off.
    Q_INVOKABLE void setCoolMode(const QString &mode);
    // The daemon's mode for when the system starts: set once, as soon as the board can cool.
    // Dropped if a mode is chosen or cooling is stopped before then. "off" or empty: nothing.
    void setStartupMode(const QString &mode) { m_startupMode = mode == QLatin1String("off") ? QString() : mode; }
    // Clamped to 30-100 %, and to at least 40 % while the TEC is on: the radiator carries
    // the Peltier's heat away.
    Q_INVOKABLE void setFanPwm(int percent);
    // Clamped to 50-100 %, and to at least 80 % (Intel's fixed duty) while the TEC is on: the
    // pump carries the heat off the Peltier's hot side.
    Q_INVOKABLE void setPumpPwm(int percent);
    // Writes the log, oldest first, as tab-separated text. Returns false if the file can't be written.
    Q_INVOKABLE bool exportLog(const QUrl &to) const;
    // Empties the connection history, in the window and in the daemon's file.
    Q_INVOKABLE void clearLog();
    // Turns the TEC off and restarts the board's firmware (RESET_BOARD).
    Q_INVOKABLE void resetBoard();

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
    double coolTarget() const;
    QString coolMode() const { return m_cooling ? m_coolMode : QStringLiteral("off"); }
    bool socketInsulated() const { return m_socketInsulated; }
    int fanPwm() const { return m_fanPwm; }
    int pumpPwm() const { return m_pumpPwm; }
    void setSocketInsulated(bool insulated);
    double customTarget() const { return m_customTarget; }
    // Clamped to kCustomMin-kCustomMax; moves the target at once while the custom mode runs.
    void setCustomTarget(double celsius);
    static constexpr double kCustomMin = 0.0, kCustomMax = 40.0;
    // With the socket insulated the modes step 28 → 23 → 15 °C.
    static constexpr double kPowerInsulated = 23.0, kInsulated = 15.0;
    // The temperature a daily mode holds right now, for the window and the tray to show.
    Q_INVOKABLE double targetFor(const QString &mode) const;
    QString coolBlocker() const;
    QString coolStopReason() const { return m_coolStopReason; }

signals:
    void stateChanged();
    void readingsChanged();
    void eventsChanged();
    void coolingChanged();

private:
    QJsonObject snapshot() const;
    void applySnapshot(const QJsonObject &snapshot);
    void broadcast(const QJsonObject &message);
    void handleCall(const QJsonObject &call);
    bool forward(const QString &method, const QVariantList &args = {});
    bool tryDaemon();
    void onDaemonLost();
    QLocalServer *m_server = nullptr;
    QLocalSocket *m_daemon = nullptr;
    QByteArray m_daemonBuffer;
    bool m_useDaemon = false;
    bool m_remote = false;
    QString m_daemonName;
    qint64 m_daemonGraceUntil = 0; // after losing the daemon, wait for it before taking the port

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
    int m_idleBeats = 0; // beats in a row the board says the TEC rests while we are cooling
    int m_steadyBeats = 0;
    int m_resumes = 0; // times the TEC was turned on again since it last ran steadily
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
    bool m_coolTimed = true;
    double m_coolTarget = 0;
    QString m_coolMode = QStringLiteral("test");
    bool m_socketInsulated = false;
    double m_customTarget = 20.0;
    int m_fanPwm = -1;
    int m_pumpPwm = -1;
    void sendPwm(quint8 op, int percent);
    void beginCooling(const QString &detail);
    void sendCooling();
    void checkStillCooling();
    double m_sentDewPoint = 0; // the dew point the last offset was worked out from
    void sendTarget();
    QString m_coolStopReason;
    QString m_startupMode;
};
