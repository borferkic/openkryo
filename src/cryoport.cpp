#include "cryoport.h"

#include "cryoprotocol.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSocketNotifier>

#include <cerrno>
#include <cstring>

#ifdef Q_OS_WIN
#include <QSerialPort>
#include <QSerialPortInfo>
#else
#include <fcntl.h>
#include <sys/ioctl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace {

[[maybe_unused]] QString readTrimmed(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromLatin1(file.readAll()).trimmed() : QString();
}

} // namespace

CryoPort::CryoPort(QObject *parent) : QObject(parent) {
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &CryoPort::finish);
}

#ifndef Q_OS_WIN
CryoPort::~CryoPort() {
    if (m_fd >= 0)
        ::close(m_fd);
}

bool CryoPort::isOpen() const { return m_fd >= 0; }

bool CryoPort::deviceExists(const QString &path) { return QFileInfo::exists(path); }

QString CryoPort::findDevice(const QString &sysClassTty, const QString &devDir) {
    const QStringList names = QDir(sysClassTty).entryList({QStringLiteral("ttyACM*")}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &name : names) {
        const QString usbDevice = sysClassTty + QLatin1Char('/') + name + QStringLiteral("/device/../");
        if (readTrimmed(usbDevice + QStringLiteral("idVendor")).compare(QLatin1String("2fe3"), Qt::CaseInsensitive) == 0
            && readTrimmed(usbDevice + QStringLiteral("idProduct")).compare(QLatin1String("0100"), Qt::CaseInsensitive) == 0)
            return devDir + QLatin1Char('/') + name;
    }
    return QString();
}

bool CryoPort::open(const QString &path, QString *error) {
    close();
    const int fd = ::open(QFile::encodeName(path).constData(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        if (error)
            *error = QString::fromLocal8Bit(std::strerror(errno));
        return false;
    }
    // Only one host may talk to the board: two at once interleave their requests and the
    // board resets itself in a loop (seen 2026-12-04). A second open() now fails with EBUSY.
    if (ioctl(fd, TIOCEXCL) != 0) {
        if (error)
            *error = QString::fromLocal8Bit(std::strerror(errno));
        ::close(fd);
        return false;
    }
    termios tio;
    if (tcgetattr(fd, &tio) == 0) {
        cfmakeraw(&tio);
        cfsetspeed(&tio, B115200);
        tio.c_cflag |= CLOCAL | CREAD;
        tio.c_cc[VMIN] = 0;
        tio.c_cc[VTIME] = 0;
        tcsetattr(fd, TCSANOW, &tio);
    }
    // A pty (the tests' stand-in) has no modem lines, so a failure here is not an error.
    int lines = TIOCM_DTR | TIOCM_RTS;
    ioctl(fd, TIOCMBIS, &lines);

    m_fd = fd;
    m_notifier = new QSocketNotifier(fd, QSocketNotifier::Read, this);
    connect(m_notifier, &QSocketNotifier::activated, this, &CryoPort::onReadable);
    pump();
    return true;
}

void CryoPort::close() {
    m_timer.stop();
    if (m_notifier) {
        // close() can run from inside the notifier's own signal, so it must not be deleted here.
        m_notifier->setEnabled(false);
        m_notifier->deleteLater();
        m_notifier = nullptr;
    }
    if (m_fd >= 0)
        ::close(m_fd);
    m_fd = -1;
    m_queue.clear();
    m_inFlight = false;
    m_rx.clear();
}

#endif // !Q_OS_WIN

void CryoPort::request(quint8 op, const QByteArray &payload) {
    m_queue.enqueue({op, payload});
    pump();
}

#ifndef Q_OS_WIN
void CryoPort::pump() {
    if (m_fd < 0 || m_inFlight || m_queue.isEmpty())
        return;
    const Pending next = m_queue.dequeue();
    const QByteArray frame = CryoProtocol::buildRequest(next.op, next.payload);
    tcflush(m_fd, TCIFLUSH); // an answer that arrived late must not pass for this one
    if (::write(m_fd, frame.constData(), frame.size()) != frame.size()) {
        drop();
        return;
    }
    m_inFlight = true;
    m_op = next.op;
    m_rx.clear();
    m_timer.start(m_timeout);
}

void CryoPort::onReadable() {
    char buffer[64];
    const ssize_t n = ::read(m_fd, buffer, sizeof(buffer));
    if (n > 0) {
        if (!m_inFlight)
            return; // nothing asked for it: a status frame the board sent by itself
        m_rx.append(buffer, int(n));
        // The board also sends status frames of its own accord. Skip to a start byte, and drop
        // whole frames that don't answer the request in flight, so one stray frame can't shift
        // every reply after it.
        while (m_inFlight && m_rx.size() >= CryoProtocol::FrameSize) {
            if (quint8(m_rx[0]) != CryoProtocol::StartByte) {
                m_rx.remove(0, 1);
                continue;
            }
            if (quint8(m_rx[1]) != quint8(m_op + CryoProtocol::ReplyOpOffset)) {
                m_rx.remove(0, CryoProtocol::FrameSize);
                continue;
            }
            finish();
        }
        return;
    }
    if (n < 0 && (errno == EAGAIN || errno == EINTR))
        return;
    if (n == 0) {
        // With VMIN=0 a read that finds nothing also returns 0, and the real board makes the
        // notifier fire without data now and then. Only a hangup means the device is gone.
        pollfd probe{m_fd, POLLIN, 0};
        if (::poll(&probe, 1, 0) >= 0 && !(probe.revents & (POLLHUP | POLLERR | POLLNVAL)))
            return;
    }
    drop(); // EIO, a hangup or another error: the device is gone
}
#endif // !Q_OS_WIN

void CryoPort::finish() {
    if (!m_inFlight)
        return;
    m_timer.stop();
    m_inFlight = false;
    const CryoProtocol::Reply reply = CryoProtocol::parseReply(m_op, m_rx.left(CryoProtocol::FrameSize));
    m_rx.remove(0, qMin(qsizetype(CryoProtocol::FrameSize), m_rx.size()));
    emit replied(m_op, reply.ok, reply.data, reply.error);
    pump();
}

void CryoPort::drop() {
    close();
    emit closed();
}

#ifndef Q_OS_WIN
void CryoPort::sendNow(quint8 op, const QByteArray &payload) {
    if (m_fd < 0)
        return;
    const QByteArray frame = CryoProtocol::buildRequest(op, payload);
    [[maybe_unused]] const ssize_t written = ::write(m_fd, frame.constData(), size_t(frame.size()));
    ::tcdrain(m_fd);
}
#endif // !Q_OS_WIN

#ifdef Q_OS_WIN
// Windows: the board is a USB CDC device that Windows names COMn. QSerialPort opens it
// exclusively (a second open fails with "access denied"), which keeps the one-host rule.

CryoPort::~CryoPort() { close(); }

bool CryoPort::isOpen() const { return m_serial && m_serial->isOpen(); }

QString CryoPort::findDevice(const QString &, const QString &) {
    for (const QSerialPortInfo &info : QSerialPortInfo::availablePorts()) {
        if (info.hasVendorIdentifier() && info.hasProductIdentifier()
            && info.vendorIdentifier() == 0x2fe3 && info.productIdentifier() == 0x0100)
            return info.portName();
    }
    return QString();
}

bool CryoPort::deviceExists(const QString &path) {
    for (const QSerialPortInfo &info : QSerialPortInfo::availablePorts())
        if (info.portName().compare(path, Qt::CaseInsensitive) == 0)
            return true;
    return false;
}

bool CryoPort::open(const QString &path, QString *error) {
    close();
    auto *serial = new QSerialPort(path, this);
    serial->setBaudRate(QSerialPort::Baud115200);
    serial->setDataBits(QSerialPort::Data8);
    serial->setParity(QSerialPort::NoParity);
    serial->setStopBits(QSerialPort::OneStop);
    serial->setFlowControl(QSerialPort::NoFlowControl);
    if (!serial->open(QIODevice::ReadWrite)) {
        if (error) {
            // Another program has the port: OpenKryo's daemon, or Intel's own Cryo service.
            // Backend treats EBUSY's text as "busy", as on Linux.
            *error = serial->error() == QSerialPort::PermissionError ? QString::fromLocal8Bit(std::strerror(EBUSY))
                                                                      : serial->errorString();
        }
        delete serial;
        return false;
    }
    serial->setDataTerminalReady(true);
    serial->setRequestToSend(true);
    m_serial = serial;
    connect(serial, &QSerialPort::readyRead, this, &CryoPort::onReadable);
    connect(serial, &QSerialPort::errorOccurred, this, [this](QSerialPort::SerialPortError e) {
        if (e == QSerialPort::ResourceError || e == QSerialPort::DeviceNotFoundError)
            QTimer::singleShot(0, this, &CryoPort::drop); // unplugged or reset
    });
    pump();
    return true;
}

void CryoPort::close() {
    m_timer.stop();
    if (m_serial) {
        // close() can run from inside the port's own signal, so it must not be deleted here.
        m_serial->disconnect(this);
        m_serial->close();
        m_serial->deleteLater();
        m_serial = nullptr;
    }
    m_queue.clear();
    m_inFlight = false;
    m_rx.clear();
}

void CryoPort::pump() {
    if (!isOpen() || m_inFlight || m_queue.isEmpty())
        return;
    const Pending next = m_queue.dequeue();
    const QByteArray frame = CryoProtocol::buildRequest(next.op, next.payload);
    m_serial->clear(QSerialPort::Input); // an answer that arrived late must not pass for this one
    if (m_serial->write(frame) != frame.size()) {
        drop();
        return;
    }
    m_inFlight = true;
    m_op = next.op;
    m_rx.clear();
    m_timer.start(m_timeout);
}

void CryoPort::onReadable() {
    if (!m_serial)
        return;
    const QByteArray data = m_serial->readAll();
    if (data.isEmpty() || !m_inFlight)
        return; // nothing asked for it: a status frame the board sent by itself
    m_rx.append(data);
    while (m_inFlight && m_rx.size() >= CryoProtocol::FrameSize) {
        if (quint8(m_rx[0]) != CryoProtocol::StartByte) {
            m_rx.remove(0, 1);
            continue;
        }
        if (quint8(m_rx[1]) != quint8(m_op + CryoProtocol::ReplyOpOffset)) {
            m_rx.remove(0, CryoProtocol::FrameSize);
            continue;
        }
        finish();
    }
}

void CryoPort::sendNow(quint8 op, const QByteArray &payload) {
    if (!isOpen())
        return;
    m_serial->write(CryoProtocol::buildRequest(op, payload));
    m_serial->waitForBytesWritten(200);
    m_serial->flush();
}
#endif // Q_OS_WIN
