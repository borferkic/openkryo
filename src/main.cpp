// openkryo — a monitor for the Intel Cryo Cooling controller.

#include <QApplication>
#include <QIcon>
#include <QKeySequence>
#include <QLocalServer>
#include <QLocalSocket>
#include <QDebug>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QThread>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>
#include <QUrl>

#include <csignal>
#ifdef Q_OS_WIN
#include <QSerialPort>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#include "backend.h"
#include "cryoport.h"
#include "hosttemps.h"
#include "options.h"
#include "theme.h"
#include "translator.h"
#include "tray.h"

// `openkryo hold SECONDS`: opens the board's port and keeps it open without a word, so a
// board between hosts (the daemon restarting) doesn't fall into its reset loop. Needs no Qt app.
static int holdPort(int seconds) {
    const qint64 end = QDateTime::currentSecsSinceEpoch() + seconds;
#ifdef Q_OS_WIN
    while (QDateTime::currentSecsSinceEpoch() < end) {
        const QString path = CryoPort::findDevice();
        QSerialPort port(path);
        if (path.isEmpty() || !port.open(QIODevice::ReadWrite)) {
            QThread::msleep(50);
            continue;
        }
        while (QDateTime::currentSecsSinceEpoch() < end && CryoPort::deviceExists(path))
            QThread::msleep(200);
    }
#else
    while (QDateTime::currentSecsSinceEpoch() < end) {
        const QString path = CryoPort::findDevice();
        const int fd = path.isEmpty() ? -1 : ::open(QFile::encodeName(path).constData(), O_RDWR | O_NOCTTY);
        if (fd < 0) {
            QThread::msleep(50);
            continue;
        }
        while (QDateTime::currentSecsSinceEpoch() < end && QFileInfo::exists(path))
            QThread::msleep(200);
        ::close(fd);
    }
#endif
    return 0;
}

int main(int argc, char *argv[]) {
    if (argc > 2 && qstrcmp(argv[1], "hold") == 0)
        return holdPort(QByteArray(argv[2]).toInt());
    // `openkryo daemon` has no window: it only keeps the board's port open and beating.
    // QGuiApplication aborts without a display, so decide this before it is built.
    const bool daemon = argc > 1 && qstrcmp(argv[1], "daemon") == 0;
    if (daemon)
        qputenv("QT_QPA_PLATFORM", "offscreen");

    // QApplication, not QGuiApplication: the tray icon needs it.
    QApplication app(argc, argv);
    app.setApplicationName("openkryo");
    app.setOrganizationName("openkryo");
    app.setApplicationVersion("1.5.1");

    // Matches the window to openkryo.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName("openkryo");
    app.setWindowIcon(QIcon::fromTheme("openkryo", QIcon(":/openkryo.svg")));

    if (daemon) {
        Backend backend;
        // The state is the whole story: found, answering, gone. It goes to the journal.
        QObject::connect(&backend, &Backend::stateChanged, &app, [&backend] {
            qInfo().noquote() << "state:" << backend.state() << backend.devicePath() << backend.error();
        });
        backend.setPersistLog(true);
        // The mode chosen in Options for when the system starts.
        backend.setStartupMode(Options::savedStartupMode());
        // The port's one owner: windows and the bar widget's menu talk to the board through it.
        backend.serve();
        // The bar widget reads this; refreshed on every change and every few seconds so a stale
        // file means the daemon is gone.
        HostTemps host;
        QByteArray lastStatus;
        qint64 lastStatusAt = 0;
        const auto writeStatus = [&] { Tray::writeStatusFile(&backend, &host, lastStatus, lastStatusAt); };
        for (auto signal : {&Backend::stateChanged, &Backend::readingsChanged, &Backend::coolingChanged})
            QObject::connect(&backend, signal, &app, writeStatus);
        QTimer statusTimer;
        statusTimer.setInterval(5000);
        QObject::connect(&statusTimer, &QTimer::timeout, &app, writeStatus);
        statusTimer.start();
        // systemd stops the unit with SIGTERM: quit cleanly so the TEC is turned off on the way out.
        std::signal(SIGTERM, [](int) { QMetaObject::invokeMethod(qApp, "quit", Qt::QueuedConnection); });
        backend.start();
        const int code = app.exec();
        QFile::remove(Tray::statusPath());
        return code;
    }

    // One window at a time: two would fight over the board's port. A second start
    // asks the running one to show itself, then leaves.
    const bool looking = qEnvironmentVariableIsSet("OMARCHY_LOOK_SCREENSHOT");
    QLocalServer single;
    if (!looking) {
        QLocalSocket probe;
        probe.connectToServer("openkryo");
        if (probe.waitForConnected(300)) {
            // `openkryo --mode quiet` (the bar widget's menu) sets the mode in the running window.
            const int at = app.arguments().indexOf("--mode");
            const int section = app.arguments().indexOf("--section");
            QByteArray message = "show\n";
            if (at > 0 && at + 1 < app.arguments().size())
                message = "mode " + app.arguments()[at + 1].toUtf8() + "\n";
            else if (section > 0 && section + 1 < app.arguments().size())
                message = "section " + app.arguments()[section + 1].toUtf8() + "\n";
            probe.write(message);
            probe.waitForBytesWritten(300);
            return 0;
        }
        // No window yet: the bar widget's mode menu goes straight to the daemon, if one runs.
        const int mode = app.arguments().indexOf("--mode");
        if (mode > 0 && mode + 1 < app.arguments().size()
            && Backend::sendToDaemon("setCoolMode", {app.arguments()[mode + 1]}))
            return 0;
        QLocalServer::removeServer("openkryo");
        single.listen("openkryo");
    }

    QQuickStyle::setStyle("Material");

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    Backend backend;
    backend.setUseDaemon(!looking);
    Options options;
    HostTemps host;
    Tray tray(&backend, &host, &options);
    // With the tray on, closing the window only hides it, so cooling keeps going.
    app.setQuitOnLastWindowClosed(!options.closeToTray());
    QObject::connect(&options, &Options::trayChanged, &app, [&app, &options] { app.setQuitOnLastWindowClosed(!options.closeToTray()); });
    const bool background = app.arguments().contains("--background") && options.tray();
#ifdef Q_OS_WIN
    // Windows has no daemon: the instance started at login does its work. It sets the mode
    // chosen for when the system starts, and keeps the log on disk.
    if (!looking) {
        options.refreshAutostart();
        backend.setPersistLog(true);
        if (app.arguments().contains("--background"))
            backend.setStartupMode(Options::savedStartupMode());
    }
#endif

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.rootContext()->setContextProperty("options", &options);
    engine.rootContext()->setContextProperty("host", &host);
    engine.rootContext()->setContextProperty("tray", &tray);
    engine.rootContext()->setContextProperty("startHidden", background);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;
    QObject::connect(&single, &QLocalServer::newConnection, &app, [&single, &tray, &backend] {
        while (QLocalSocket *client = single.nextPendingConnection()) {
            QObject::connect(client, &QLocalSocket::disconnected, client, &QObject::deleteLater);
            QObject::connect(client, &QLocalSocket::readyRead, client, [client, &backend, &tray] {
                while (client->canReadLine()) {
                    const QString line = QString::fromUtf8(client->readLine()).trimmed();
                    static const QStringList modes = {"off", "quiet", "power", "insulated", "custom"};
                    if (line.startsWith("mode ") && modes.contains(line.mid(5)))
                        backend.setCoolMode(line.mid(5));
                    else if (line.startsWith("section "))
                        emit tray.showRequested(line.mid(8).toInt());
                    else if (line == "show")
                        emit tray.showRequested(-1);
                }
            });
        }
    });
    backend.start();

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // press the keys in OMARCHY_LOOK_KEYS through the window's Shortcuts,
    // save it once it has settled, and quit.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); !shot.isEmpty()) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()); window && size.size() == 2)
            window->resize(size[0].toInt(), size[1].toInt());
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                        && shortcut->property("enabled").toBool()
                        && QKeySequence(shortcut->property("sequence").toString()) == key) {
                        QMetaObject::invokeMethod(shortcut, "activated");
                        break;
                    }
                }
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS") ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS") : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [&engine, shot] {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
                window->grabWindow().save(shot);
            QCoreApplication::quit();
        });
    }

    return app.exec();
}
