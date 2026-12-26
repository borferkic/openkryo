#include "backend.h"

#include "cryoprotocol.h"

#include <QFile>
#include <QFileInfo>
#include <QSettings>

#include <utility>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>

#include <cerrno>
#include <cstring>


namespace {

constexpr int kMissedBeatsBeforeSilent = 3;
constexpr int kWarmupBeats = 3;
constexpr int kIdleBeatsBeforeResume = 5; // long enough for a board that has just been told to cool
constexpr int kMaxResumes = 3;
constexpr int kSteadyBeats = 60;
constexpr int kBusyRetryMs = 3000;
constexpr int kFanMin = 30;
constexpr int kFanMinCooling = 40; // Intel's own lowest duty
constexpr int kPumpMin = 50;
constexpr int kPumpMinCooling = 80; // Intel runs the pump at this
constexpr int kOpenAttempts = 30; // 30 x 100 ms: more than enough for udev to finish

// What a set bit means for each flag, so the window can color it without knowing the protocol.
const char *kindOf(CryoProtocol::Flag flag) {
    using namespace CryoProtocol;
    switch (flag) {
    case LastRxBadCrc:
    case LastRxIncomplete:
    case FailsafeActive:
    case PidValuesRejected:
    case SetPointOutOfRange:
    case OvercurrentTriggered:
        return "bad";
    case PidConstantsLoaded:
    case DefaultSetPointLoaded:
    case PidRunning:
    case LowPowerEnabled:
    case TempModeNtc:
        return "info";
    default:
        return "good";
    }
}

} // namespace

Backend::Backend(QObject *parent) : QObject(parent), m_port(this), m_log(this), m_watcher(this) {
    connect(&m_log, &EventLog::changed, this, &Backend::eventsChanged);
    m_socketInsulated = QSettings().value(QStringLiteral("socketInsulated"), false).toBool();
    m_customTarget = qBound(kCustomMin, QSettings().value(QStringLiteral("customTarget"), m_customTarget).toDouble(), kCustomMax);
    connect(this, &Backend::readingsChanged, this, [this] {
        if (m_startupMode.isEmpty() || !coolBlocker().isEmpty())
            return;
        const QString mode = std::exchange(m_startupMode, QString());
        if (!m_cooling)
            setCoolMode(mode);
    });
    m_coolTick.setInterval(1000);
    connect(&m_coolTick, &QTimer::timeout, this, [this] {
        if (m_coolTimed && --m_coolRemaining <= 0)
            return stopCooling(QStringLiteral("time"));
        if (m_hasReadings && m_pumpRpm <= 0)
            return stopCooling(QStringLiteral("pump"));
        // The firmware's target is relative to the dew point, so an absolute one drifts as the
        // air changes unless the offset follows it.
        if (m_hasReadings && qAbs(m_dewPoint - m_sentDewPoint) >= 0.3)
            sendTarget();
        emit coolingChanged();
    });
    // Within a second of enumerating, a board that hears no heartbeat resets itself (seen
    // 2026-12-03: a 1 s beat held it, 5 s did not); juvgrfunex's controller polls every 500 ms.
    m_poll.setInterval(1000);
    m_retry.setSingleShot(true);
    m_retry.setInterval(100);
    connect(&m_poll, &QTimer::timeout, this, &Backend::pollBoard);
    connect(&m_retry, &QTimer::timeout, this, &Backend::connectToBoard);
    connect(&m_port, &CryoPort::replied, this, &Backend::onReplied);
    connect(&m_port, &CryoPort::closed, this, &Backend::onClosed);
    // The board shows up as a new node every time it re-enumerates, and the sooner a
    // host opens it the better, so react to the directory changing rather than polling.
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] {
        if (!m_port.isOpen())
            connectToBoard();
    });
}

// Quitting in the middle of a test must not leave the TEC running.
Backend::~Backend() {
    if (m_cooling && !m_remote) // a window mirroring the daemon leaves the TEC to it
        m_port.sendNow(CryoProtocol::TecDisable, QByteArray("\x01\x00\x00\x00", 4));
}

QString Backend::coolBlocker() const {
    using namespace CryoProtocol;
    if (m_state != QLatin1String("online"))
        return QStringLiteral("offline");
    if (!m_hasReadings)
        return QStringLiteral("starting"); // the first seconds after connecting are heartbeats only
    if (!hasFlag(m_register, PowerSupplyDetected))
        return QStringLiteral("power");
    if (m_pumpRpm <= 0)
        return QStringLiteral("pump");
    return QString();
}

// The firmware holds the TEC at the dew point plus this offset, so an absolute target is
// sent as its distance from the dew point measured now.
double Backend::targetFor(const QString &mode) const {
    if (mode == QLatin1String("quiet"))
        return qMax(28.0, m_dewPoint + 2.0);
    if (mode == QLatin1String("power"))
        return m_socketInsulated ? kPowerInsulated : m_dewPoint + 1.0;
    if (mode == QLatin1String("insulated"))
        return kInsulated;
    if (mode == QLatin1String("custom"))
        return m_customTarget;
    return m_coolTarget;
}

double Backend::coolTarget() const {
    return targetFor(m_coolMode);
}

void Backend::sendTarget() {
    m_sentDewPoint = m_dewPoint;
    m_port.request(CryoProtocol::SetSetPointOffset, CryoProtocol::floatPayload(float(coolTarget() - m_dewPoint)));
}

// Everything a board needs to hear to cool; one that reset itself has forgotten all of it.
void Backend::sendCooling() {
    using namespace CryoProtocol;
    sendTarget();
    m_port.request(SetP, floatPayload(100.0f));
    m_port.request(SetI, floatPayload(1.0f));
    m_port.request(SetD, floatPayload(1.0f));
    m_port.request(TecDisable, QByteArray("\x00\x00\x00\x00", 4));
}

// The board can reset itself without the port closing, and then rests while we think it cools.
// Its own register says so. A board that keeps dropping the TEC has its reasons: after a few
// tries it is left alone. OvercurrentTriggered can't tell, as it stays set after an old trip.
void Backend::checkStillCooling() {
    using namespace CryoProtocol;
    const bool resting = hasFlag(m_register, FailsafeActive) || hasFlag(m_register, LowPowerEnabled);
    if (!m_cooling || !resting) {
        m_idleBeats = 0;
        if (++m_steadyBeats >= kSteadyBeats)
            m_resumes = 0;
        return;
    }
    m_steadyBeats = 0;
    if (++m_idleBeats < kIdleBeatsBeforeResume)
        return;
    m_idleBeats = 0;
    if (m_resumes >= kMaxResumes || !coolBlocker().isEmpty())
        return stopCooling(QStringLiteral("board"));
    ++m_resumes;
    sendPwm(SetFanPwm, m_fanPwm);
    sendPwm(SetPumpPwm, m_pumpPwm);
    sendCooling();
    m_log.record(QStringLiteral("cooling"), QStringLiteral("the board had stopped the TEC: turned on again"));
}

void Backend::beginCooling(const QString &detail) {
    using namespace CryoProtocol;
    m_idleBeats = m_steadyBeats = m_resumes = 0;
    if (m_fanPwm >= 0 && m_fanPwm < kFanMinCooling) {
        m_fanPwm = kFanMinCooling;
        sendPwm(SetFanPwm, m_fanPwm);
    }
    if (m_pumpPwm >= 0 && m_pumpPwm < kPumpMinCooling) {
        m_pumpPwm = kPumpMinCooling;
        sendPwm(SetPumpPwm, m_pumpPwm);
    }
    sendCooling();
    m_cooling = true;
    m_coolRemaining = m_coolTimed ? m_coolLimit : 0;
    m_coolStopReason.clear();
    m_coolTick.start();
    m_log.record(QStringLiteral("cooling"), detail + QStringLiteral(", target %1 °C, dew point %2 °C").arg(coolTarget(), 0, 'f', 1).arg(m_dewPoint, 0, 'f', 1));
    emit coolingChanged();
}

void Backend::startCooling(double target, bool timed) {
    if (forward(QStringLiteral("startCooling"), {target, timed}))
        return;
    if (m_cooling || !coolBlocker().isEmpty())
        return;
    m_coolMode = QStringLiteral("test");
    m_coolTarget = target;
    m_coolTimed = timed;
    beginCooling(timed ? QStringLiteral("test (timed)") : QStringLiteral("test"));
}

void Backend::setCoolMode(const QString &mode) {
    if (forward(QStringLiteral("setCoolMode"), {mode}))
        return;
    if (mode == QLatin1String("off"))
        return stopCooling();
    if (mode != QLatin1String("quiet") && mode != QLatin1String("power") && mode != QLatin1String("insulated")
        && mode != QLatin1String("custom"))
        return;
    if (mode == QLatin1String("insulated") && !m_socketInsulated)
        return;
    if (m_cooling) {
        // Switching between modes keeps the TEC on and only moves the target.
        m_coolMode = mode;
        m_coolTimed = false;
        m_coolRemaining = 0;
        sendTarget();
        m_log.record(QStringLiteral("cooling"), mode + QStringLiteral(", target %1 °C").arg(coolTarget(), 0, 'f', 1));
        emit coolingChanged();
        return;
    }
    if (!coolBlocker().isEmpty())
        return;
    m_coolMode = mode;
    m_coolTimed = false;
    beginCooling(mode);
}

void Backend::setFanPwm(int percent) {
    if (forward(QStringLiteral("setFanPwm"), {percent}))
        return;
    const int duty = qBound(m_cooling ? kFanMinCooling : kFanMin, percent, 100);
    if (duty == m_fanPwm)
        return;
    m_fanPwm = duty;
    sendPwm(CryoProtocol::SetFanPwm, m_fanPwm);
    emit coolingChanged();
}

void Backend::setPumpPwm(int percent) {
    if (forward(QStringLiteral("setPumpPwm"), {percent}))
        return;
    const int duty = qBound(m_cooling ? kPumpMinCooling : kPumpMin, percent, 100);
    if (duty == m_pumpPwm)
        return;
    m_pumpPwm = duty;
    sendPwm(CryoProtocol::SetPumpPwm, m_pumpPwm);
    emit coolingChanged();
}

void Backend::sendPwm(quint8 op, int percent) {
    if (percent < 0 || !m_port.isOpen())
        return;
    QByteArray payload(4, 0);
    payload[0] = char(percent); // u32 LE; 0-100 fits the low byte
    m_port.request(op, payload);
}

void Backend::setCustomTarget(double celsius) {
    if (forward(QStringLiteral("setCustomTarget"), {celsius}))
        return;
    const double target = qBound(kCustomMin, qRound(celsius * 2) / 2.0, kCustomMax);
    if (target == m_customTarget)
        return;
    m_customTarget = target;
    QSettings().setValue(QStringLiteral("customTarget"), target);
    if (m_cooling && m_coolMode == QLatin1String("custom")) {
        sendTarget();
        m_log.record(QStringLiteral("cooling"), QStringLiteral("custom, target %1 °C").arg(target, 0, 'f', 1));
    }
    emit coolingChanged();
}

void Backend::setSocketInsulated(bool insulated) {
    if (forward(QStringLiteral("setSocketInsulated"), {insulated}))
        return;
    if (insulated == m_socketInsulated)
        return;
    m_socketInsulated = insulated;
    QSettings().setValue(QStringLiteral("socketInsulated"), insulated);
    // Taking the insulation back means the plates must not stay below the dew point.
    if (!insulated && m_cooling && m_coolMode == QLatin1String("insulated"))
        setCoolMode(QStringLiteral("power"));
    // Power's target depends on the insulation, so it moves at once either way.
    else if (m_cooling && m_coolMode == QLatin1String("power")) {
        sendTarget();
        m_log.record(QStringLiteral("cooling"), QStringLiteral("power, target %1 °C").arg(coolTarget(), 0, 'f', 1));
    }
    emit coolingChanged();
}

void Backend::stopCooling(const QString &reason) {
    if (forward(QStringLiteral("stopCooling"), {reason}))
        return;
    m_startupMode.clear();
    // Sent even when we think it's off: turning the TEC off must never be skipped.
    if (m_port.isOpen())
        m_port.request(CryoProtocol::TecDisable, QByteArray("\x01\x00\x00\x00", 4));
    if (!m_cooling)
        return;
    m_cooling = false;
    m_coolTick.stop();
    m_coolRemaining = 0;
    m_coolStopReason = reason;
    m_log.record(QStringLiteral("stopped"), reason);
    emit coolingChanged();
}

void Backend::start() {
    m_log.load();
#ifdef Q_OS_WIN
    // Windows has no /dev to watch: look for the COM port every two seconds while it is missing.
    if (m_devicePathOverride.isEmpty()) {
        auto *scan = new QTimer(this);
        connect(scan, &QTimer::timeout, this, [this] {
            if (!m_port.isOpen())
                connectToBoard();
        });
        scan->start(2000);
    }
#else
    const QString dir = m_devicePathOverride.isEmpty() ? QStringLiteral("/dev") : QFileInfo(m_devicePathOverride).absolutePath();
    if (!m_watcher.directories().contains(dir))
        m_watcher.addPath(dir);
#endif
    connectToBoard();
}

void Backend::connectToBoard() {
    if (m_remote || tryDaemon())
        return;
    if (QDateTime::currentMSecsSinceEpoch() < m_daemonGraceUntil) {
        setState(QStringLiteral("searching"));
        QTimer::singleShot(1000, this, &Backend::connectToBoard);
        return;
    }
    if (m_port.isOpen())
        return;
    const QString path = m_devicePathOverride.isEmpty() ? CryoPort::findDevice() : m_devicePathOverride;
    if (path.isEmpty()) {
        m_openAttempts = 0;
        setState(QStringLiteral("searching"));
        return;
    }
    if (!CryoPort::deviceExists(path)) {
        setState(QStringLiteral("searching"));
        return;
    }
    QString error;
    if (m_port.open(path, &error)) {
        m_openAttempts = 0;
        m_missedBeats = 0;
        m_goodBeats = 0;
        m_resetSent = false;
        m_devicePath = path;
        setState(QStringLiteral("connecting"));
        pollBoard();
        m_poll.start();
        return;
    }
    if (error == QString::fromLocal8Bit(std::strerror(EBUSY))) {
        // Another OpenKryo (normally the daemon) has the port: never compete with it.
        m_openAttempts = 0;
        setState(QStringLiteral("busy"));
        QTimer::singleShot(kBusyRetryMs, this, [this] {
            if (!m_port.isOpen())
                connectToBoard();
        });
        return;
    }
    if (++m_openAttempts < kOpenAttempts) {
        m_retry.start();
        return;
    }
    m_openAttempts = 0;
    setState(QStringLiteral("denied"), error);
}

void Backend::pollBoard() {
    using namespace CryoProtocol;
    m_port.request(Heartbeat);
    // A board that is still starting up resets itself when it is asked for readings (seen
    // 2026-12-03: heartbeats alone held it, the full set every beat did not), so it only
    // hears heartbeats until it has answered a few in a row.
    if (m_goodBeats < kWarmupBeats)
        return;
    for (const quint8 op : {quint8(BoardTemp), quint8(TecTemp), quint8(Humidity), quint8(DewPoint), quint8(FanRpm), quint8(PumpRpm), quint8(TecVoltage), quint8(TecCurrent)})
        m_port.request(op);
    // Asked again each beat until they arrive: one timed-out read must not leave them blank.
    if (m_hwVersion.isEmpty())
        m_port.request(HwVersion);
    if (m_fwVersion.isEmpty())
        m_port.request(FwVersion);
}

void Backend::onReplied(quint8 op, bool ok, const QByteArray &data, const QString &error) {
    using namespace CryoProtocol;
    if (!ok) {
        if (op == Heartbeat && ++m_missedBeats >= kMissedBeatsBeforeSilent && m_state != QLatin1String("silent")) {
            // What was on screen is no longer current; don't let it pass for a live reading.
            m_hasReadings = false;
            m_register = 0;
            setState(QStringLiteral("silent"), error);
            emit readingsChanged();
        }
        return;
    }
    switch (op) {
    case Heartbeat:
        m_missedBeats = 0;
        ++m_goodBeats;
        // A board that has not initialized doesn't see its 12 V, its TEC or its fan and pump
        // headers, and may hold an old overcurrent trip. A reset brings all of that up (seen
        // 2026-12-03); juvgrfunex's controller does the same on connect.
        if (!m_resetSent && !hasFlag(asUint(data), BoardInitCompleted)) {
            m_resetSent = true;
            m_port.request(ResetBoard);
            m_log.record(QStringLiteral("reset"), QStringLiteral("the board had not initialized"));
        }
        m_register = asUint(data);
        setState(QStringLiteral("online"));
        checkStillCooling();
        break;
    case BoardTemp:
        m_boardTemp = asFloat(data);
        if (!m_hasReadings) {
            // A board that came back runs its own fan and pump curves again.
            sendPwm(SetFanPwm, m_fanPwm);
            sendPwm(SetPumpPwm, m_pumpPwm);
        }
        m_hasReadings = true;
        break;
    case TecTemp:
        m_tecTemp = asFloat(data);
        break;
    case Humidity:
        m_humidity = asFloat(data);
        break;
    case DewPoint:
        m_dewPoint = asFloat(data);
        break;
    case FanRpm:
        m_fanRpm = int(asUint(data)) * 30; // the board counts in units of 30 rpm, as Intel's service reads it
        break;
    case PumpRpm:
        m_pumpRpm = int(asUint(data)) * 30;
        break;
    case TecVoltage:
        m_tecVoltage = asUint(data) / 21.1;
        break;
    case TecCurrent:
        m_tecCurrent = asUint(data) / 4.6545;
        break;
    case HwVersion:
        m_hwVersion = QString::number(asUint(data));
        break;
    case FwVersion:
        m_fwVersion = QString::fromLatin1(data.toHex('-').toUpper());
        break;
    default:
        return;
    }
    emit readingsChanged();
}

void Backend::onClosed() {
    m_poll.stop();
    // The board may come back with the TEC still on; the next connect turns it off.
    if (m_cooling)
        stopCooling(QStringLiteral("disconnected"));
    m_hasReadings = false;
    m_register = 0;
    m_hwVersion.clear();
    m_fwVersion.clear();
    setState(QStringLiteral("searching"));
    emit readingsChanged();
    // It may already be back (the board re-enumerates by itself), and the directory
    // watcher only reports changes from now on.
    m_retry.start();
}

void Backend::setState(const QString &state, const QString &error) {
    if (m_state == state && m_error == error)
        return;
    const QString from = m_state;
    m_state = state;
    m_error = error;
    if (from != state)
        recordTransition(from, state, error);
    emit stateChanged();
}

// One line of history per change that matters to someone watching the cooler. How long the
// board had been connected goes with the bad news, which is what shows a periodic reset.
void Backend::recordTransition(const QString &from, const QString &to, const QString &error) {
    const double connectedFor = m_connectedSince.isValid() ? m_connectedSince.msecsTo(QDateTime::currentDateTime()) / 1000.0 : -1;
    if (to == QLatin1String("online")) {
        if (!m_connectedSince.isValid())
            m_connectedSince = QDateTime::currentDateTime();
        m_log.record(from == QLatin1String("silent") ? QStringLiteral("recovered") : QStringLiteral("connected"), m_devicePath);
    } else if (to == QLatin1String("silent")) {
        m_log.record(QStringLiteral("silent"), m_devicePath, connectedFor);
    } else if (to == QLatin1String("searching") && from != QLatin1String("denied") && from != QLatin1String("busy")) {
        m_log.record(QStringLiteral("disconnected"), m_devicePath, connectedFor);
        m_connectedSince = QDateTime();
    } else if (to == QLatin1String("denied")) {
        m_log.record(QStringLiteral("denied"), error);
    }
}

double Backend::dewMargin() const {
    const bool tec = CryoProtocol::hasFlag(m_register, CryoProtocol::ThermistorInRange);
    return (tec ? m_tecTemp : m_boardTemp) - m_dewPoint;
}

QString Backend::dewReference() const {
    return CryoProtocol::hasFlag(m_register, CryoProtocol::ThermistorInRange) ? QStringLiteral("tec") : QStringLiteral("board");
}

QVariantList Backend::flags() const {
    QVariantList list;
    for (int i = 0; i < CryoProtocol::FlagCount; ++i) {
        const auto flag = CryoProtocol::Flag(i);
        list.append(QVariantMap{{"id", CryoProtocol::flagId(flag)},
                                {"active", CryoProtocol::hasFlag(m_register, flag)},
                                {"kind", QString::fromLatin1(kindOf(flag))}});
    }
    return list;
}

bool Backend::exportLog(const QUrl &to) const {
    QFile file(to.isLocalFile() ? to.toLocalFile() : to.toString());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        return false;
    QByteArray out = "time\tevent\tdetail\tseconds\n";
    const QVariantList list = m_log.entries();
    for (auto it = list.crbegin(); it != list.crend(); ++it) {
        const QVariantMap e = it->toMap();
        out += e.value("time").toDateTime().toString(Qt::ISODate).toUtf8() + '\t' + e.value("kind").toString().toUtf8() + '\t'
             + e.value("detail").toString().toUtf8() + '\t'
             + (e.value("seconds").toDouble() >= 0 ? QByteArray::number(e.value("seconds").toDouble(), 'f', 1) : QByteArray()) + '\n';
    }
    return file.write(out) == out.size();
}

void Backend::clearLog() {
    if (forward(QStringLiteral("clearLog")))
        return;
    m_log.clear(true);
    broadcast(QJsonObject{{"cleared", true}});
}

void Backend::resetBoard() {
    if (forward(QStringLiteral("resetBoard")))
        return;
    if (m_state != QStringLiteral("online"))
        return;
    if (m_cooling)
        stopCooling();
    m_port.request(CryoProtocol::ResetBoard);
    m_log.record(QStringLiteral("reset"), QStringLiteral("from OpenKryo"));
    // A board that is booting resets again if it gets a burst of readings: warm up again.
    m_goodBeats = 0;
}

// --- One owner for the port: the daemon serves, windows mirror -------------------------

QJsonObject Backend::snapshot() const {
    return QJsonObject{
        {"state", m_state}, {"devicePath", m_devicePath}, {"error", m_error},
        {"connectedSince", m_connectedSince.isValid() ? QJsonValue(m_connectedSince.toMSecsSinceEpoch()) : QJsonValue()},
        {"hasReadings", m_hasReadings}, {"register", double(m_register)},
        {"boardTemp", m_boardTemp}, {"tecTemp", m_tecTemp}, {"humidity", m_humidity}, {"dewPoint", m_dewPoint},
        {"fanRpm", m_fanRpm}, {"pumpRpm", m_pumpRpm}, {"hwVersion", m_hwVersion}, {"fwVersion", m_fwVersion},
        {"tecVoltage", m_tecVoltage}, {"tecCurrent", m_tecCurrent},
        {"cooling", m_cooling}, {"coolRemaining", m_coolRemaining}, {"coolTimed", m_coolTimed},
        {"coolTarget", m_coolTarget}, {"coolMode", m_coolMode}, {"socketInsulated", m_socketInsulated}, {"customTarget", m_customTarget},
        {"fanPwm", m_fanPwm}, {"pumpPwm", m_pumpPwm}, {"coolStopReason", m_coolStopReason}};
}

void Backend::applySnapshot(const QJsonObject &s) {
    m_state = s["state"].toString();
    m_devicePath = s["devicePath"].toString();
    m_error = s["error"].toString();
    m_connectedSince = s["connectedSince"].isNull() ? QDateTime() : QDateTime::fromMSecsSinceEpoch(qint64(s["connectedSince"].toDouble()));
    m_hasReadings = s["hasReadings"].toBool();
    m_register = quint32(s["register"].toDouble());
    m_boardTemp = s["boardTemp"].toDouble();
    m_tecTemp = s["tecTemp"].toDouble();
    m_humidity = s["humidity"].toDouble();
    m_dewPoint = s["dewPoint"].toDouble();
    m_fanRpm = s["fanRpm"].toInt();
    m_pumpRpm = s["pumpRpm"].toInt();
    m_hwVersion = s["hwVersion"].toString();
    m_fwVersion = s["fwVersion"].toString();
    m_tecVoltage = s["tecVoltage"].toDouble();
    m_tecCurrent = s["tecCurrent"].toDouble();
    m_cooling = s["cooling"].toBool();
    m_coolRemaining = s["coolRemaining"].toInt();
    m_coolTimed = s["coolTimed"].toBool();
    m_coolTarget = s["coolTarget"].toDouble();
    m_coolMode = s["coolMode"].toString();
    m_socketInsulated = s["socketInsulated"].toBool();
    m_customTarget = s["customTarget"].toDouble(m_customTarget);
    m_fanPwm = s["fanPwm"].toInt();
    m_pumpPwm = s["pumpPwm"].toInt();
    m_coolStopReason = s["coolStopReason"].toString();
    emit stateChanged();
    emit readingsChanged();
    emit coolingChanged();
}

void Backend::serve(const QString &name) {
    m_server = new QLocalServer(this);
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    QLocalServer::removeServer(name);
    if (!m_server->listen(name))
        qWarning() << "OpenKryo: cannot serve on" << name << m_server->errorString();
    connect(m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *client = m_server->nextPendingConnection()) {
            connect(client, &QLocalSocket::disconnected, client, &QObject::deleteLater);
            connect(client, &QLocalSocket::readyRead, client, [this, client] {
                while (client->canReadLine())
                    handleCall(QJsonDocument::fromJson(client->readLine()).object());
            });
            client->write(QJsonDocument(QJsonObject{{"snapshot", snapshot()}}).toJson(QJsonDocument::Compact) + '\n');
        }
    });
    for (auto signal : {&Backend::stateChanged, &Backend::readingsChanged, &Backend::coolingChanged})
        connect(this, signal, this, [this] { broadcast(QJsonObject{{"snapshot", snapshot()}}); });
    connect(&m_log, &EventLog::changed, this, [this] {
        const QVariantList entries = m_log.entries();
        if (entries.isEmpty())
            return;
        const QVariantMap e = entries.first().toMap();
        broadcast(QJsonObject{{"event", QJsonObject{
            {"time", e["time"].toDateTime().toMSecsSinceEpoch()}, {"kind", e["kind"].toString()},
            {"detail", e["detail"].toString()}, {"seconds", e["seconds"].toDouble()}}}});
    });
}

void Backend::broadcast(const QJsonObject &message) {
    if (!m_server)
        return;
    const QByteArray line = QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
    for (QLocalSocket *client : m_server->findChildren<QLocalSocket *>())
        if (client->state() == QLocalSocket::ConnectedState)
            client->write(line);
}

// Only the commands a window has; anything else is ignored.
void Backend::handleCall(const QJsonObject &call) {
    const QString method = call["call"].toString();
    const QJsonArray args = call["args"].toArray();
    if (method == QLatin1String("startCooling"))
        startCooling(args.at(0).toDouble(), args.at(1).toBool(true));
    else if (method == QLatin1String("stopCooling"))
        stopCooling(args.at(0).toString(QStringLiteral("user")));
    else if (method == QLatin1String("setCoolMode"))
        setCoolMode(args.at(0).toString());
    else if (method == QLatin1String("setFanPwm"))
        setFanPwm(args.at(0).toInt());
    else if (method == QLatin1String("setPumpPwm"))
        setPumpPwm(args.at(0).toInt());
    else if (method == QLatin1String("setCustomTarget"))
        setCustomTarget(args.at(0).toDouble());
    else if (method == QLatin1String("setSocketInsulated"))
        setSocketInsulated(args.at(0).toBool());
    else if (method == QLatin1String("clearLog"))
        clearLog();
    else if (method == QLatin1String("resetBoard"))
        resetBoard();
}

bool Backend::forward(const QString &method, const QVariantList &args) {
    if (!m_remote)
        return false;
    m_daemon->write(QJsonDocument(QJsonObject{{"call", method}, {"args", QJsonArray::fromVariantList(args)}}).toJson(QJsonDocument::Compact) + '\n');
    return true;
}

bool Backend::sendToDaemon(const QString &method, const QVariantList &args, const QString &name) {
    QLocalSocket socket;
    socket.connectToServer(name);
    if (!socket.waitForConnected(300))
        return false;
    socket.write(QJsonDocument(QJsonObject{{"call", method}, {"args", QJsonArray::fromVariantList(args)}}).toJson(QJsonDocument::Compact) + '\n');
    socket.waitForBytesWritten(300);
    socket.disconnectFromServer();
    return true;
}

bool Backend::tryDaemon() {
    if (!m_useDaemon)
        return false;
    if (!m_daemon) {
        m_daemon = new QLocalSocket(this);
        connect(m_daemon, &QLocalSocket::readyRead, this, [this] {
            m_daemonBuffer += m_daemon->readAll();
            int end;
            while ((end = m_daemonBuffer.indexOf('\n')) >= 0) {
                const QJsonObject message = QJsonDocument::fromJson(m_daemonBuffer.left(end)).object();
                m_daemonBuffer.remove(0, end + 1);
                if (message.contains("snapshot"))
                    applySnapshot(message["snapshot"].toObject());
                else if (message.contains("cleared"))
                    m_log.clear(false);
                else if (message.contains("event")) {
                    const QJsonObject e = message["event"].toObject();
                    m_log.record(e["kind"].toString(), e["detail"].toString(), e["seconds"].toDouble(-1),
                                 QDateTime::fromMSecsSinceEpoch(qint64(e["time"].toDouble())));
                }
            }
        });
        connect(m_daemon, &QLocalSocket::disconnected, this, &Backend::onDaemonLost);
    }
    m_daemon->connectToServer(m_daemonName);
    if (!m_daemon->waitForConnected(300)) {
        m_daemon->abort();
        return false;
    }
    m_remote = true;
    m_daemonBuffer.clear();
    m_poll.stop();
    m_retry.stop();
    m_port.close();
    return true;
}

// The daemon went away (restarted, or stopped): give it a moment to come back before this
// window opens the port itself, so the two never fight over it.
void Backend::onDaemonLost() {
    if (!m_remote)
        return;
    m_remote = false;
    m_cooling = false; // the daemon turned the TEC off on its way out
    m_hasReadings = false;
    m_daemonGraceUntil = QDateTime::currentMSecsSinceEpoch() + 10000;
    m_state = QStringLiteral("searching");
    emit stateChanged();
    emit readingsChanged();
    emit coolingChanged();
    QTimer::singleShot(500, this, &Backend::connectToBoard);
}
