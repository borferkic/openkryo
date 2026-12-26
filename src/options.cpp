#include "options.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>

Options::Options(QObject *parent) : QObject(parent) {
    m_tray = QSettings().value("tray", false).toBool();
    m_notices = QSettings().value("notices", true).toBool();
    m_closeToTray = QSettings().value("closeToTray", true).toBool();
    m_minimizeToTray = QSettings().value("minimizeToTray", false).toBool();
    m_startupMode = savedStartupMode();
}

QString Options::savedStartupMode() {
    static const QStringList modes = {"off", "quiet", "power", "insulated", "custom"};
    const QString mode = QSettings().value("startupMode", "off").toString();
    return modes.contains(mode) ? mode : QStringLiteral("off");
}

void Options::setStartupMode(const QString &mode) {
    if (mode == m_startupMode)
        return;
    m_startupMode = mode;
    QSettings().setValue("startupMode", mode);
    emit startupModeChanged();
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

#ifdef Q_OS_WIN
// Windows: a value under HKCU\...\Run starts OpenKryo in the tray at login.
static const char *kRunKey = "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run";

bool Options::autostart() const { return QSettings(kRunKey, QSettings::NativeFormat).contains("OpenKryo"); }

static QString runCommand() {
    return "\"" + QDir::toNativeSeparators(QCoreApplication::applicationFilePath()) + "\" --background";
}

void Options::refreshAutostart() {
    if (autostart())
        QSettings(kRunKey, QSettings::NativeFormat).setValue("OpenKryo", runCommand());
}

void Options::setAutostart(bool on) {
    if (on == autostart())
        return;
    QSettings run(kRunKey, QSettings::NativeFormat);
    if (on)
        run.setValue("OpenKryo", runCommand());
    else
        run.remove("OpenKryo");
    emit autostartChanged();
}
#else
void Options::refreshAutostart() {}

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
#endif

void Options::setTray(bool on) {
    if (on == m_tray)
        return;
    m_tray = on;
    QSettings().setValue("tray", on);
    emit trayChanged();
}

// Windows and Linux are released apart, each with its own tags.
#ifdef Q_OS_WIN
static const QString kTagPrefix = QStringLiteral("windows-v");
#else
static const QString kTagPrefix = QStringLiteral("v");
#endif

QVersionNumber Options::newestRelease(const QByteArray &releases, const QString &prefix) {
    QVersionNumber newest;
    for (const QJsonValue &release : QJsonDocument::fromJson(releases).array()) {
        const QString tag = release["tag_name"].toString();
        if (!tag.startsWith(prefix) || release["draft"].toBool() || release["prerelease"].toBool())
            continue;
        const QVersionNumber version = QVersionNumber::fromString(tag.mid(prefix.size()));
        if (version > newest)
            newest = version;
    }
    return newest;
}

void Options::checkUpdates() {
    if (m_updateStatus == "checking")
        return;
    m_updateStatus = "checking";
    emit updateChanged();
    QNetworkRequest request(QUrl("https://api.github.com/repos/borferkic/openkryo/releases?per_page=100"));
    request.setHeader(QNetworkRequest::UserAgentHeader, "openkryo"); // GitHub refuses requests without one
    request.setTransferTimeout(15000);
    QNetworkReply *reply = m_network.get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            m_updateStatus = "failed";
            emit updateChanged();
            return;
        }
        const QVersionNumber current = QVersionNumber::fromString(QCoreApplication::applicationVersion());
        const QVersionNumber newest = newestRelease(reply->readAll(), kTagPrefix);
        m_latestVersion = newest > current ? newest.toString() : QString();
        m_updateStatus = newest > current ? "available" : "latest";
        emit updateChanged();
    });
}

void Options::installUpdate() {
    if (m_updateStatus != "available" || m_latestVersion.isEmpty())
        return;
#ifdef Q_OS_WIN
    // The browser downloads the installer; it asks to quit OpenKryo before it replaces it.
    QDesktopServices::openUrl(QUrl(QStringLiteral("https://github.com/borferkic/openkryo/releases/download/windows-v%1/"
                                                  "openkryo-%1-windows-x64-setup.exe").arg(m_latestVersion)));
    return;
#endif
    m_updateStatus = "installing";
    m_updateLog.clear();
    emit updateChanged();
    const QString tag = "v" + m_latestVersion;
    const QString build = QStringLiteral(
        "set -e\n"
        "src=\"$HOME/.cache/openkryo/src\"\n"
        "rm -rf \"$src\"\n"
        "git clone --quiet --depth 1 --branch \"$1\" https://github.com/borferkic/openkryo \"$src\"\n"
        "cmake -S \"$src\" -B \"$src/build\" -DCMAKE_BUILD_TYPE=Release\n"
        "cmake --build \"$src/build\" -j\"$(nproc)\"\n"
        "cmake --install \"$src/build\" --prefix \"$HOME/.local\"\n");
    auto *process = new QProcess(this);
    process->setProcessChannelMode(QProcess::MergedChannels);
    connect(process, &QProcess::finished, this, [this, process](int code, QProcess::ExitStatus status) {
        const QStringList lines = QString::fromUtf8(process->readAll()).split('\n', Qt::SkipEmptyParts);
        process->deleteLater();
        if (status != QProcess::NormalExit || code != 0) {
            m_updateLog = lines.mid(qMax(0, lines.size() - 4)).join('\n');
            m_updateStatus = "installFailed";
            emit updateChanged();
            return;
        }
        // Runs on after this window quits: the daemon restarts on the new binary with the port
        // held in between, then the window comes back.
        const QString restart = QStringLiteral(
            "sleep 1\n"
            "systemctl --user daemon-reload\n"
            "if systemctl --user -q is-active openkryo-daemon; then\n"
            "  systemctl --user stop openkryo-daemon\n"
            "  \"$HOME/.local/bin/openkryo\" hold 15\n"
            "  systemctl --user start openkryo-daemon\n"
            "  sleep 3\n"
            "fi\n"
            "exec \"$HOME/.local/bin/openkryo\"\n");
        QProcess::startDetached("sh", {"-c", restart});
        QCoreApplication::quit();
    });
    process->start("sh", {"-c", build, "sh", tag});
}
