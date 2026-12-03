#include "options.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QVersionNumber>
#include <QSettings>
#include <QStandardPaths>

Options::Options(QObject *parent) : QObject(parent) {
    m_tray = QSettings().value("tray", false).toBool();
    m_notices = QSettings().value("notices", true).toBool();
    m_closeToTray = QSettings().value("closeToTray", true).toBool();
    m_minimizeToTray = QSettings().value("minimizeToTray", false).toBool();
}

void Options::setCloseToTray(bool on) {
    if (on == closeToTray())
        return;
    m_closeToTray = on;
    QSettings().setValue("closeToTray", on);
    if (on && !m_tray)
        setTray(true); // emits trayChanged
    else
        emit trayChanged();
}

void Options::setMinimizeToTray(bool on) {
    if (on == minimizeToTray())
        return;
    m_minimizeToTray = on;
    QSettings().setValue("minimizeToTray", on);
    if (on && !m_tray)
        setTray(true);
    else
        emit trayChanged();
}

void Options::setNotices(bool on) {
    if (on == m_notices)
        return;
    m_notices = on;
    QSettings().setValue("notices", on);
    emit noticesChanged();
}

QString Options::autostartPath() {
    return QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) + "/autostart/openkryo.desktop";
}

bool Options::autostart() const { return QFile::exists(autostartPath()); }

void Options::setAutostart(bool on) {
    if (on == autostart())
        return;
    const QString path = autostartPath();
    if (on) {
        QDir().mkpath(QFileInfo(path).path());
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return;
        // --background starts it in the tray when the tray icon is on.
        file.write("[Desktop Entry]\nType=Application\nName=OpenKryo\nExec=openkryo --background\n"
                   "Icon=openkryo\nTerminal=false\nX-GNOME-Autostart-enabled=true\n");
    } else {
        QFile::remove(path);
    }
    emit autostartChanged();
}

void Options::setTray(bool on) {
    if (on == m_tray)
        return;
    m_tray = on;
    QSettings().setValue("tray", on);
    emit trayChanged();
}

void Options::checkUpdates() {
    if (m_updateStatus == "checking")
        return;
    m_updateStatus = "checking";
    emit updateChanged();
    auto *process = new QProcess(this);
    connect(process, &QProcess::finished, this, [this, process](int code, QProcess::ExitStatus status) {
        process->deleteLater();
        if (status != QProcess::NormalExit || code != 0) {
            m_updateStatus = "failed";
            emit updateChanged();
            return;
        }
        const QVersionNumber current = QVersionNumber::fromString(QCoreApplication::applicationVersion());
        QVersionNumber newest = current;
        for (const QString &tag : QString::fromUtf8(process->readAllStandardOutput()).split('\n', Qt::SkipEmptyParts)) {
            const QVersionNumber v = QVersionNumber::fromString(tag.trimmed().remove(0, tag.trimmed().startsWith('v') ? 1 : 0));
            if (!v.isNull() && v > newest)
                newest = v;
        }
        m_latestVersion = newest > current ? newest.toString() : QString();
        m_updateStatus = newest > current ? "available" : "latest";
        emit updateChanged();
    });
    process->start("sh", {"-c", "GH_TOKEN=$(gh auth token -u borferkic) exec gh api repos/borferkic/openkryo/tags --jq '.[].name'"});
}
