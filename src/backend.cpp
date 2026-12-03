#include "backend.h"

#include "cryoprotocol.h"

#include <QFile>
#include <QFileInfo>


namespace {

constexpr int kMissedBeatsBeforeSilent = 3;
constexpr int kWarmupBeats = 3;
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
    if (m_cooling)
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
double Backend::coolTarget() const {
    if (m_coolMode == QLatin1String("quiet"))
        return qMax(28.0, m_dewPoint + 2.0);
    if (m_coolMode == QLatin1String("power"))
        return m_dewPoint + 1.0;
    if (m_coolMode == QLatin1String("insulated"))
        return 18.0;
    return m_coolTarget;
}

void Backend::sendTarget() {
    m_sentDewPoint = m_dewPoint;
    m_port.request(CryoProtocol::SetSetPointOffset, CryoProtocol::floatPayload(float(coolTarget() - m_dewPoint)));
}

void Backend::beginCooling(const QString &detail) {
    using namespace CryoProtocol;
    if (m_fanPwm >= 0 && m_fanPwm < kFanMinCooling) {
        m_fanPwm = kFanMinCooling;
        sendPwm(SetFanPwm, m_fanPwm);
    }
    if (m_pumpPwm >= 0 && m_pumpPwm < kPumpMinCooling) {
        m_pumpPwm = kPumpMinCooling;
        sendPwm(SetPumpPwm, m_pumpPwm);
    }
    sendTarget();
    m_port.request(SetP, floatPayload(100.0f));
    m_port.request(SetI, floatPayload(1.0f));
    m_port.request(SetD, floatPayload(1.0f));
    m_port.request(TecDisable, QByteArray("\x00\x00\x00\x00", 4));
    m_cooling = true;
    m_coolRemaining = m_coolTimed ? m_coolLimit : 0;
    m_coolStopReason.clear();
    m_coolTick.start();
    m_log.record(QStringLiteral("cooling"), detail + QStringLiteral(", target %1 °C, dew point %2 °C").arg(coolTarget(), 0, 'f', 1).arg(m_dewPoint, 0, 'f', 1));
    emit coolingChanged();
}

void Backend::startCooling(double target, bool timed) {
    if (m_cooling || !coolBlocker().isEmpty())
        return;
    m_coolMode = QStringLiteral("test");
    m_coolTarget = target;
    m_coolTimed = timed;
    beginCooling(timed ? QStringLiteral("test (timed)") : QStringLiteral("test"));
}

void Backend::setCoolMode(const QString &mode) {
    if (mode == QLatin1String("off"))
        return stopCooling();
    if (mode != QLatin1String("quiet") && mode != QLatin1String("power") && mode != QLatin1String("insulated"))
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
    const int duty = qBound(m_cooling ? kFanMinCooling : kFanMin, percent, 100);
    if (duty == m_fanPwm)
        return;
    m_fanPwm = duty;
    sendPwm(CryoProtocol::SetFanPwm, m_fanPwm);
    emit coolingChanged();
}

void Backend::setPumpPwm(int percent) {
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

void Backend::setSocketInsulated(bool insulated) {
    if (insulated == m_socketInsulated)
        return;
    m_socketInsulated = insulated;
    // Taking the insulation back means the plates must not stay below the dew point.
    if (!insulated && m_cooling && m_coolMode == QLatin1String("insulated"))
        setCoolMode(QStringLiteral("power"));
    emit coolingChanged();
}

void Backend::stopCooling(const QString &reason) {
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
    const QString dir = m_devicePathOverride.isEmpty() ? QStringLiteral("/dev") : QFileInfo(m_devicePathOverride).absolutePath();
    if (!m_watcher.directories().contains(dir))
        m_watcher.addPath(dir);
    connectToBoard();
}

void Backend::connectToBoard() {
    if (m_port.isOpen())
        return;
    const QString path = m_devicePathOverride.isEmpty() ? CryoPort::findDevice() : m_devicePathOverride;
    if (path.isEmpty()) {
        m_openAttempts = 0;
        setState(QStringLiteral("searching"));
        return;
    }
    if (!QFileInfo::exists(path)) {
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
    } else if (to == QLatin1String("searching") && from != QLatin1String("denied")) {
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

void Backend::resetBoard() {
    if (m_state != QStringLiteral("online"))
        return;
    if (m_cooling)
        stopCooling();
    m_port.request(CryoProtocol::ResetBoard);
    m_log.record(QStringLiteral("reset"), QStringLiteral("from OpenKryo"));
    // A board that is booting resets again if it gets a burst of readings: warm up again.
    m_goodBeats = 0;
}
