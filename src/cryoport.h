#pragma once

#include <QByteArray>
#include <QObject>
#include <QQueue>
#include <QString>
#include <QTimer>

class QSocketNotifier;
class QSerialPort;

// The serial line to a Cryo Controller. One request is on the wire at a time;
// the others wait their turn, so callers can fire several without thinking.
// Opening the port raises DTR and RTS, which the board's firmware expects from
// a host (Intel's service does the same).
class CryoPort : public QObject {
    Q_OBJECT

public:
    explicit CryoPort(QObject *parent = nullptr);
    ~CryoPort() override;

    // The /dev node (Linux) or COM port name (Windows) of the Gen II board (USB 2fe3:0100),
    // or empty when it isn't plugged in. The arguments are only used on Linux.
    static QString findDevice(const QString &sysClassTty = QStringLiteral("/sys/class/tty"),
                              const QString &devDir = QStringLiteral("/dev"));

    bool open(const QString &path, QString *error = nullptr);
    void close();
    bool isOpen() const;
    // Whether the device node or COM port still exists.
    static bool deviceExists(const QString &path);

    void setReplyTimeout(int milliseconds) { m_timeout = milliseconds; }
    void request(quint8 op, const QByteArray &payload = QByteArray());
    // Writes a request at once, outside the queue, and doesn't wait for its reply: for the
    // last thing sent before the app quits, when there is no event loop left to wait in.
    void sendNow(quint8 op, const QByteArray &payload = QByteArray());

signals:
    // `error` is empty when `ok`; otherwise it says why the answer was refused.
    void replied(quint8 op, bool ok, const QByteArray &data, const QString &error);
    // The device went away (unplugged, or it reset itself); the port is closed.
    void closed();

private:
    struct Pending {
        quint8 op;
        QByteArray payload;
    };

    void pump();
    void onReadable();
    void finish();
    void drop();

#ifdef Q_OS_WIN
    QSerialPort *m_serial = nullptr;
#else
    int m_fd = -1;
    QSocketNotifier *m_notifier = nullptr;
#endif
    QQueue<Pending> m_queue;
    bool m_inFlight = false;
    quint8 m_op = 0;
    QByteArray m_rx;
    QTimer m_timer;
    int m_timeout = 300;
};
