#include "tray.h"

#include "backend.h"
#include "hosttemps.h"
#include "options.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QDateTime>
#include <QSignalBlocker>
#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QProcess>
#include <QSvgRenderer>
#include <QSystemTrayIcon>

namespace {
// One of the window's line icons, in a color: the theme may not have a matching one.
QIcon lineIcon(const QString &name, const QColor &color) {
    QFile file(QStringLiteral(":/icons/%1.svg").arg(name));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QByteArray svg = file.readAll().replace("#ffffff", color.name().toUtf8());
    QPixmap pixmap(48, 48);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    QSvgRenderer(svg).render(&painter);
    return QIcon(pixmap);
}

QString degrees(double value) {
    return QLocale().toString(value, 'f', 0) + QStringLiteral("°");
}
}

Tray::Tray(Backend *backend, HostTemps *host, Options *options, QObject *parent)
    : QObject(parent), m_backend(backend), m_host(host), m_options(options) {
    connect(options, &Options::trayChanged, this, [this] { setVisible(m_options->tray()); });
    for (auto signal : {&Backend::stateChanged, &Backend::readingsChanged, &Backend::coolingChanged})
        connect(backend, signal, this, &Tray::refresh);
    connect(host, &HostTemps::changed, this, &Tray::refresh);
    setVisible(options->tray());
    refresh();
}

Tray::~Tray() {
    delete m_menu;
    if (m_wroteStatus)
        QFile::remove(statusPath()); // the bar widget reads a missing file as "OpenKryo isn't running"
}

QString Tray::statusPath() {
#ifdef Q_OS_WIN
    return QStandardPaths::writableLocation(QStandardPaths::TempLocation) + "/openkryo/status.json";
#else
    return QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + "/openkryo/status.json";
#endif
}

// What the bar widget shows, rewritten atomically whenever it changes and every few seconds,
// so a stale "updated" means OpenKryo is gone.
void Tray::writeStatus() {
    if (m_backend->remote())
        return; // the daemon writes it
    m_wroteStatus = true;
    writeStatusFile(m_backend, m_host, m_lastStatus, m_lastStatusAt);
}

void Tray::writeStatusFile(const Backend *backend, const HostTemps *host, QByteArray &last, qint64 &lastAt) {
#ifdef Q_OS_WIN
    // Only the Omarchy bar widget reads this file. On Linux it lives in memory; here it was on
    // disk, and on a busy one each write held up the heartbeat long enough for the board to
    // reset itself every few seconds (seen 2026-12-26).
    Q_UNUSED(backend) Q_UNUSED(host) Q_UNUSED(last) Q_UNUSED(lastAt)
    return;
#endif
    const Backend *m_backend = backend;
    const HostTemps *m_host = host;
    QByteArray &m_lastStatus = last;
    qint64 &m_lastStatusAt = lastAt;
    const bool online = m_backend->state() == QStringLiteral("online");
    QJsonObject status{
        {"state", m_backend->state()},
        {"mode", online ? m_backend->coolMode() : QStringLiteral("off")},
        {"cooling", m_backend->cooling()},
        {"updated", QDateTime::currentSecsSinceEpoch()},
        // What the bar widget's mode menu may offer.
        {"canCool", online && (m_backend->cooling() || m_backend->coolBlocker().isEmpty())},
        {"socketInsulated", m_backend->socketInsulated()},
        {"customTarget", m_backend->customTarget()}};
    if (online && m_backend->hasReadings()) {
        status["tec"] = m_backend->tecTemp();
        status["dewPoint"] = m_backend->dewPoint();
        status["dewMargin"] = m_backend->dewMargin();
    }
    if (!qIsNaN(m_host->cpuTemp()))
        status["cpu"] = m_host->cpuTemp();
    const QByteArray data = QJsonDocument(status).toJson(QJsonDocument::Compact);
    QJsonObject compare = status;
    compare.remove("updated");
    const QByteArray key = QJsonDocument(compare).toJson(QJsonDocument::Compact);
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    if (key == m_lastStatus && now - m_lastStatusAt < 5)
        return;
    m_lastStatus = key;
    m_lastStatusAt = now;
    QDir().mkpath(QFileInfo(statusPath()).path());
    QSaveFile file(statusPath());
    if (file.open(QIODevice::WriteOnly)) {
        file.write(data);
        file.commit();
    }
}

void Tray::setVisible(bool on) {
    if (!on) {
        delete m_icon;
        m_icon = nullptr;
        return;
    }
    if (m_icon)
        return;
    m_menu = m_menu ? m_menu : new QMenu;
    m_icon = new QSystemTrayIcon(this);
    m_icon->setContextMenu(m_menu);
    connect(m_icon, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick)
            emit showRequested(-1);
    });
    m_iconKey.clear();
    refresh();
    m_icon->show();
}

void Tray::refresh() {
    writeStatus();
    const bool online = m_backend->state() == QStringLiteral("online");
    const bool cooling = m_backend->cooling();
    const double margin = m_backend->dewMargin();

    // Notices go out once per condition, and again only after it has cleared.
    if (m_options->notices()) {
        notice("offline", m_backend->state() == QStringLiteral("searching") && m_noticed.contains("seen"),
               tr("Cryo board disconnected"), tr("OpenKryo lost the board. Cooling is off until it is back."));
        if (online && !m_noticed.contains("seen"))
            m_noticed << "seen";
        notice("dew", cooling && m_backend->hasReadings() && margin < 0, tr("Below the dew point"),
               tr("The cold plate is colder than the dew point: it can condense."));
        notice("cpu", !qIsNaN(m_host->cpuTemp()) && m_host->cpuTemp() >= 90, tr("CPU above 90 °C"),
               tr("The processor is at %1 °C.").arg(QLocale().toString(m_host->cpuTemp(), 'f', 0)));
    }

    if (!m_icon)
        return;

    // The icon stays the app's own: the bar widget shows the mode and the temperature.
    if (m_iconKey.isEmpty()) {
        m_iconKey = QStringLiteral("app");
        m_icon->setIcon(QApplication::windowIcon());
    }

    // The menu, rebuilt each time: it is small, and it always matches the board.
    const QString mode = m_backend->coolMode();
    QString modeName = tr("Off");
    if (mode == "quiet")
        modeName = tr("Quiet");
    else if (mode == "power")
        modeName = tr("Power");
    else if (mode == "insulated")
        modeName = tr("Kryo");
    else if (mode == "custom")
        modeName = tr("Custom");
    else if (mode == "test")
        modeName = tr("Bench tests");
    const QString header = QStringLiteral("OpenKryo");
    QString detail;
    if (online && m_backend->hasReadings())
        detail = tr("TEC %1 · Dew %2").arg(degrees(m_backend->tecTemp()), degrees(m_backend->dewPoint()));
    if (!qIsNaN(m_host->cpuTemp()))
        detail += (detail.isEmpty() ? QString() : QStringLiteral(" · ")) + tr("CPU %1").arg(degrees(m_host->cpuTemp()));
    m_icon->setToolTip(header + QStringLiteral(" · ") + (online ? modeName : tr("Disconnected")) + (detail.isEmpty() ? QString() : '\n' + detail));

    // The menu is built once and only updated here: rebuilding it every second closes
    // whatever submenu is open in the bar.
    if (!m_header)
        buildMenu();
    m_header->setText(detail.isEmpty() ? header : detail);
    m_modeMenu->setTitle(tr("Mode: %1").arg(online ? modeName : tr("Disconnected")));
    m_modeMenu->setEnabled(online);
    const bool canCool = online && (cooling || m_backend->coolBlocker().isEmpty());
    const double dew = m_backend->dewPoint();
    const QStringList texts = {
        tr("Off"),
        tr("Quiet · %1").arg(degrees(qMax(28.0, dew + 2))),
        tr("Power · %1").arg(degrees(m_backend->targetFor("power"))),
        m_backend->socketInsulated() ? tr("Kryo · %1").arg(degrees(Backend::kInsulated))
                                     : tr("Kryo · %1 (socket not insulated)").arg(degrees(Backend::kInsulated)),
        tr("Custom · %1").arg(degrees(m_backend->customTarget()))};
    for (int i = 0; i < m_modeActions.size(); ++i) {
        QAction *action = m_modeActions[i];
        const QString id = action->data().toString();
        action->setText(texts[i]);
        action->setChecked(mode == id);
        action->setEnabled(id == "off" ? online : canCool && (id != "insulated" || m_backend->socketInsulated()));
    }
    const QSignalBlocker fanBlock(m_fanMax), pumpBlock(m_pumpMax);
    m_fanMax->setChecked(m_backend->fanPwm() == 100);
    m_fanMax->setEnabled(online);
    m_pumpMax->setChecked(m_backend->pumpPwm() == 100);
    m_pumpMax->setEnabled(online);
    m_off->setEnabled(cooling);
    m_restart->setEnabled(online);
}

void Tray::buildMenu() {
    m_header = m_menu->addAction(QString());
    m_header->setEnabled(false);
    m_menu->addSeparator();
    m_modeMenu = m_menu->addMenu(QString());
    auto *modes = new QActionGroup(m_modeMenu);
    for (const QString &id : {QStringLiteral("off"), QStringLiteral("quiet"), QStringLiteral("power"), QStringLiteral("insulated"), QStringLiteral("custom")}) {
        QAction *action = m_modeMenu->addAction(id);
        action->setData(id);
        action->setCheckable(true);
        modes->addAction(action);
        connect(action, &QAction::triggered, this, [this, id] { m_backend->setCoolMode(id); });
        m_modeActions << action;
    }
    m_fanMax = m_menu->addAction(tr("Fans at maximum"));
    m_fanMax->setCheckable(true);
    connect(m_fanMax, &QAction::toggled, this, [this](bool on) {
        if (on) {
            m_fanBefore = m_backend->fanPwm();
            m_backend->setFanPwm(100);
        } else {
            m_backend->setFanPwm(m_fanBefore > 0 && m_fanBefore < 100 ? m_fanBefore : 70);
        }
    });
    m_pumpMax = m_menu->addAction(tr("Pump at maximum"));
    m_pumpMax->setCheckable(true);
    connect(m_pumpMax, &QAction::toggled, this, [this](bool on) {
        if (on) {
            m_pumpBefore = m_backend->pumpPwm();
            m_backend->setPumpPwm(100);
        } else {
            m_backend->setPumpPwm(m_pumpBefore > 0 && m_pumpBefore < 100 ? m_pumpBefore : 80);
        }
    });
    m_menu->addSeparator();
    m_off = m_menu->addAction(lineIcon("off", QColor("#e5675b")), tr("Turn the TEC off now"));
    connect(m_off, &QAction::triggered, this, [this] { m_backend->stopCooling(); });
    // Restarting asks first, in the window.
    m_restart = m_menu->addAction(tr("Restart the Cryo board…"));
    connect(m_restart, &QAction::triggered, this, [this] { emit showRequested(100); });
    m_menu->addSeparator();
    connect(m_menu->addAction(tr("Show OpenKryo")), &QAction::triggered, this, [this] { emit showRequested(-1); });
    connect(m_menu->addAction(tr("Options…")), &QAction::triggered, this, [this] { emit showRequested(4); });
    // Quitting turns the TEC off, so the window asks first.
    connect(m_menu->addAction(lineIcon("off", QColor("#8a7fb0")), tr("Quit OpenKryo…")), &QAction::triggered, this,
            [this] { emit showRequested(101); });
}

void Tray::notice(const QString &key, bool condition, const QString &title, const QString &body) {
    if (!condition) {
        m_noticed.removeAll(key);
        return;
    }
    if (m_noticed.contains(key))
        return;
    m_noticed << key;
#ifdef Q_OS_WIN
    if (m_icon)
        m_icon->showMessage(title, body, QSystemTrayIcon::Warning);
#else
    QProcess::startDetached(QStringLiteral("notify-send"), {"-a", "OpenKryo", "-i", "openkryo", title, body});
#endif
}
