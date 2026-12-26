#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>
#include <QSocketNotifier>
#ifdef Q_OS_WIN
// The fake board lives on a pseudo-terminal, which Windows doesn't have: those tests are skipped.
#define NEEDS_PTY() QSKIP("needs a POSIX pseudo-terminal")
#else
#include <fcntl.h>
#include <unistd.h>
#define NEEDS_PTY() do {} while (0)
#endif
#include <cstdlib>

#include "cpushare.h"
#include "backend.h"
#include "hosttemps.h"
#include "options.h"
#include "cryoport.h"
#include "eventlog.h"
#include "cryoprotocol.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

} // namespace

#ifndef Q_OS_WIN
// A board on the far end of a pseudo-terminal: answers the requests CryoPort
// sends the way the real controller does, so the port is tested without hardware.
class FakeBoard : public QObject {
public:
    FakeBoard() {
        m_master = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
        grantpt(m_master);
        unlockpt(m_master);
        m_path = QString::fromLocal8Bit(ptsname(m_master));
        m_notifier = new QSocketNotifier(m_master, QSocketNotifier::Read, this);
        connect(m_notifier, &QSocketNotifier::activated, this, &FakeBoard::onRequest);
    }
    ~FakeBoard() override { hangUp(); }

    QString path() const { return m_path; }
    void answer(quint8 op, const QByteArray &hexData) { m_answers.insert(op, QByteArray::fromHex(hexData)); }
    void setSilent(bool silent) { m_silent = silent; }
    void forget(quint8 op) { m_answers.remove(op); }
    void hangUp() {
        delete m_notifier; // before the fd goes, or Qt warns about a dead socket
        m_notifier = nullptr;
        if (m_master >= 0)
            ::close(m_master);
        m_master = -1;
    }
    int requestsSeen() const { return m_seen; }

private:
    void onRequest() {
        char buffer[64];
        const ssize_t n = ::read(m_master, buffer, sizeof(buffer));
        if (n <= 0)
            return;
        m_rx.append(buffer, int(n));
        while (m_rx.size() >= 8) {
            const quint8 op = quint8(m_rx[1]);
            m_requests.append(m_rx.left(8));
            m_rx.remove(0, 8);
            ++m_seen;
            if (m_silent || !m_answers.contains(op))
                continue;
            QByteArray frame = QByteArray::fromHex("AA");
            frame.append(char(op + 127));
            frame.append(m_answers.value(op));
            const quint16 crc = CryoProtocol::crc16(frame);
            frame.append(char(crc & 0xFF));
            frame.append(char(crc >> 8));
            [[maybe_unused]] const ssize_t written = ::write(m_master, frame.constData(), frame.size());
        }
    }

public:
    // A status frame the board sends without being asked, as the real one does.
    void sendUnasked() {
        QByteArray frame = QByteArray::fromHex("AA7F10000000");
        const quint16 crc = CryoProtocol::crc16(frame);
        frame.append(char(crc & 0xFF));
        frame.append(char(crc >> 8));
        [[maybe_unused]] const ssize_t written = ::write(m_master, frame.constData(), frame.size());
    }
    // Every request the board received, whole, oldest first.
    QList<QByteArray> m_requests;
    QList<QByteArray> requestsFor(quint8 op) const {
        QList<QByteArray> out;
        for (const QByteArray &r : m_requests)
            if (quint8(r[1]) == op)
                out.append(r);
        return out;
    }

private:
    int m_master = -1;
    QString m_path;
    QSocketNotifier *m_notifier = nullptr;
    QByteArray m_rx;
    QMap<quint8, QByteArray> m_answers;
    bool m_silent = false;
    int m_seen = 0;
};

#else
class FakeBoard : public QObject {
public:
    QString path() const { return QString(); }
    void answer(quint8, const QByteArray &) {}
    void setSilent(bool) {}
    void forget(quint8) {}
    void hangUp() {}
    int requestsSeen() const { return 0; }
    void sendUnasked() {}
    QList<QByteArray> m_requests;
    QList<QByteArray> requestsFor(quint8) const { return {}; }
};
#endif

class OpenKryoTests : public QObject {
    Q_OBJECT

private slots:
    // The connection log lives under the state directory; without this the tests read, and the
    // daemon tests would write, the real history of whoever runs them.
    void initTestCase() {
        QQuickStyle::setStyle("Material");
        static QTemporaryDir state;
        QVERIFY(state.isValid());
        qputenv("XDG_STATE_HOME", state.path().toUtf8());
        // Settings too (the custom target is remembered), so a run never touches the real ones.
        static QTemporaryDir config;
        QVERIFY(config.isValid());
        qputenv("XDG_CONFIG_HOME", config.path().toUtf8());
#ifdef Q_OS_WIN
        // Windows keeps settings in the registry and ignores XDG: point them at the temp dir too.
        QCoreApplication::setOrganizationName("openkryo-tests");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, config.path());
#endif
    }

    // A reply as the board sends it: signature, op + 127, four data bytes, CRC.
    static QByteArray replyFrame(quint8 op, const QByteArray &hexData) {
        QByteArray frame = QByteArray::fromHex("AA");
        frame.append(static_cast<char>(op + 127));
        frame.append(QByteArray::fromHex(hexData));
        const quint16 crc = CryoProtocol::crc16(frame);
        frame.append(static_cast<char>(crc & 0xFF));
        frame.append(static_cast<char>(crc >> 8));
        return frame;
    }

    void crcMatchesTheXmodemCheckValue() {
        // The published check value for CRC-16/XMODEM, the variant Intel's service uses.
        QCOMPARE(CryoProtocol::crc16("123456789"), quint16(0x31C3));
    }

    void requestsAreEightBytesWithALittleEndianCrc() {
        const QByteArray frame = CryoProtocol::buildRequest(CryoProtocol::Heartbeat);
        QCOMPARE(frame.size(), 8);
        QCOMPARE(frame.left(6), QByteArray::fromHex("AA0000000000"));
        const quint16 crc = CryoProtocol::crc16(frame.left(6));
        QCOMPARE(quint8(frame[6]), quint8(crc & 0xFF));
        QCOMPARE(quint8(frame[7]), quint8(crc >> 8));
    }

    void requestPayloadIsPaddedAndTrimmedToFourBytes() {
        QCOMPARE(CryoProtocol::buildRequest(20, QByteArray::fromHex("0102")).mid(2, 4), QByteArray::fromHex("01020000"));
        QCOMPARE(CryoProtocol::buildRequest(20, QByteArray::fromHex("0102030405")).mid(2, 4), QByteArray::fromHex("01020304"));
    }

    void repliesFromTheRealBoardDecode() {
        // Values read from a Gen II board on 2026-12-03.
        const auto status = CryoProtocol::parseReply(CryoProtocol::Heartbeat, replyFrame(CryoProtocol::Heartbeat, "18600000"));
        QVERIFY2(status.ok, qPrintable(status.error));
        const quint32 reg = CryoProtocol::asUint(status.data);
        QCOMPARE(reg, quint32(0x6018));
        QVERIFY(CryoProtocol::hasFlag(reg, CryoProtocol::HumiditySensorInRange));
        QVERIFY(CryoProtocol::hasFlag(reg, CryoProtocol::LastRxOk));
        QVERIFY(CryoProtocol::hasFlag(reg, CryoProtocol::OvercurrentTriggered));
        QVERIFY(CryoProtocol::hasFlag(reg, CryoProtocol::BoardTempInRange));
        QVERIFY(!CryoProtocol::hasFlag(reg, CryoProtocol::PowerSupplyDetected));
        QVERIFY(!CryoProtocol::hasFlag(reg, CryoProtocol::TecConnectionOk));

        const auto humidity = CryoProtocol::parseReply(CryoProtocol::Humidity, replyFrame(CryoProtocol::Humidity, "b04d8e42"));
        const auto dew = CryoProtocol::parseReply(CryoProtocol::DewPoint, replyFrame(CryoProtocol::DewPoint, "4c8ec241"));
        const auto board = CryoProtocol::parseReply(CryoProtocol::BoardTemp, replyFrame(CryoProtocol::BoardTemp, "68f1f041"));
        QVERIFY(humidity.ok && dew.ok && board.ok);
        QVERIFY(qAbs(CryoProtocol::asFloat(humidity.data) - 71.2f) < 0.1f);
        QVERIFY(qAbs(CryoProtocol::asFloat(dew.data) - 24.32f) < 0.01f);
        QVERIFY(qAbs(CryoProtocol::asFloat(board.data) - 30.12f) < 0.01f);
    }

    void malformedRepliesAreRefused() {
        const QByteArray good = replyFrame(CryoProtocol::Humidity, "b04d8e42");
        QVERIFY(CryoProtocol::parseReply(CryoProtocol::Humidity, good).ok);
        QVERIFY(!CryoProtocol::parseReply(CryoProtocol::Humidity, QByteArray()).ok);       // no answer
        QVERIFY(!CryoProtocol::parseReply(CryoProtocol::Humidity, good.left(7)).ok);       // cut short
        QVERIFY(!CryoProtocol::parseReply(CryoProtocol::DewPoint, good).ok);               // another op
        QByteArray badSignature = good;
        badSignature[0] = 0x55;
        QVERIFY(!CryoProtocol::parseReply(CryoProtocol::Humidity, badSignature).ok);
        QByteArray badCrc = good;
        badCrc[3] = char(badCrc[3] ^ 0x01);
        const auto refused = CryoProtocol::parseReply(CryoProtocol::Humidity, badCrc);
        QVERIFY(!refused.ok);
        QVERIFY(!refused.error.isEmpty());
    }


    void portAnswersARequest() {
        NEEDS_PTY();
        FakeBoard board;
        board.answer(CryoProtocol::Heartbeat, "18600000");
        CryoPort port;
        QVERIFY(port.open(board.path()));
        QSignalSpy replied(&port, &CryoPort::replied);
        port.request(CryoProtocol::Heartbeat);
        QVERIFY(replied.wait(2000));
        QCOMPARE(replied.at(0).at(0).value<quint8>(), quint8(CryoProtocol::Heartbeat));
        QVERIFY2(replied.at(0).at(1).toBool(), qPrintable(replied.at(0).at(3).toString()));
        QCOMPARE(CryoProtocol::asUint(replied.at(0).at(2).toByteArray()), quint32(0x6018));
    }

    void portQueuesRequestsAndKeepsTheirOrder() {
        NEEDS_PTY();
        FakeBoard board;
        board.answer(CryoProtocol::Humidity, "b04d8e42");
        board.answer(CryoProtocol::DewPoint, "4c8ec241");
        board.answer(CryoProtocol::BoardTemp, "68f1f041");
        CryoPort port;
        QVERIFY(port.open(board.path()));
        QSignalSpy replied(&port, &CryoPort::replied);
        port.request(CryoProtocol::Humidity);
        port.request(CryoProtocol::DewPoint);
        port.request(CryoProtocol::BoardTemp);
        QTRY_COMPARE_WITH_TIMEOUT(replied.count(), 3, 3000);
        QCOMPARE(replied.at(0).at(0).value<quint8>(), quint8(CryoProtocol::Humidity));
        QCOMPARE(replied.at(1).at(0).value<quint8>(), quint8(CryoProtocol::DewPoint));
        QCOMPARE(replied.at(2).at(0).value<quint8>(), quint8(CryoProtocol::BoardTemp));
        QVERIFY(replied.at(2).at(1).toBool());
        QVERIFY(qAbs(CryoProtocol::asFloat(replied.at(2).at(2).toByteArray()) - 30.12f) < 0.01f);
    }

    void portReportsABoardThatStaysSilent() {
        NEEDS_PTY();
        FakeBoard board;
        board.setSilent(true);
        CryoPort port;
        port.setReplyTimeout(50);
        QVERIFY(port.open(board.path()));
        QSignalSpy replied(&port, &CryoPort::replied);
        port.request(CryoProtocol::Heartbeat);
        QVERIFY(replied.wait(2000));
        QVERIFY(!replied.at(0).at(1).toBool());
        QVERIFY(!replied.at(0).at(3).toString().isEmpty());
        QVERIFY(port.isOpen()); // silence is not a disconnect
    }

    void portNoticesTheDeviceGoingAway() {
        NEEDS_PTY();
        auto board = std::make_unique<FakeBoard>();
        CryoPort port;
        QVERIFY(port.open(board->path()));
        QSignalSpy closed(&port, &CryoPort::closed);
        board->hangUp();
        QVERIFY(closed.wait(2000));
        QVERIFY(!port.isOpen());
    }

    void portRefusesAMissingDevice() {
        CryoPort port;
        QString error;
        QVERIFY(!port.open(QStringLiteral("/dev/does-not-exist"), &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!port.isOpen());
    }

    void findDeviceMatchesOnlyTheCryoBoard() {
        NEEDS_PTY();
        QTemporaryDir sys;
        QVERIFY(sys.isValid());
        auto makeTty = [&](const QString &name, const QString &vid, const QString &pid) {
            // Mirrors /sys/class/tty/<tty>/device -> the USB interface, whose parent holds the ids.
            const QString usb = sys.path() + "/usb-" + name;
            QDir().mkpath(usb + "/interface");
            QFile v(usb + "/idVendor"), p(usb + "/idProduct");
            QVERIFY(v.open(QIODevice::WriteOnly) && p.open(QIODevice::WriteOnly));
            v.write(vid.toLatin1() + "\n");
            p.write(pid.toLatin1() + "\n");
            QDir().mkpath(sys.path() + "/tty/" + name);
            QVERIFY(QFile::link(usb + "/interface", sys.path() + "/tty/" + name + "/device"));
        };
        makeTty("ttyACM0", "1234", "abcd"); // someone else's modem
        QCOMPARE(CryoPort::findDevice(sys.path() + "/tty", "/dev"), QString());
        makeTty("ttyACM1", "2FE3", "0100");
        QCOMPARE(CryoPort::findDevice(sys.path() + "/tty", "/dev"), QStringLiteral("/dev/ttyACM1"));
    }

    void everyFlagHasAnId() {
        QSet<QString> seen;
        for (int i = 0; i < CryoProtocol::FlagCount; ++i) {
            const QString id = CryoProtocol::flagId(CryoProtocol::Flag(i));
            QVERIFY2(!id.isEmpty(), qPrintable(QString::number(i)));
            QVERIFY2(!seen.contains(id), qPrintable(id));
            seen.insert(id);
        }
        QCOMPARE(CryoProtocol::flagId(CryoProtocol::PsuConnectorsOk), QStringLiteral("PsuConnectorsOk"));
    }

    // A board that answers everything the way the real one did on 2026-12-03.
    static void teach(FakeBoard &board, const QByteArray &heartbeat = "19600000", const QByteArray &tec = "00000000") {
        board.answer(CryoProtocol::Heartbeat, heartbeat);
        board.answer(CryoProtocol::BoardTemp, "68f1f041");
        board.answer(CryoProtocol::TecTemp, tec);
        board.answer(CryoProtocol::Humidity, "b04d8e42");
        board.answer(CryoProtocol::DewPoint, "4c8ec241");
        board.answer(CryoProtocol::FanRpm, "00000000");
        board.answer(CryoProtocol::PumpRpm, "00000000");
        board.answer(CryoProtocol::HwVersion, "02000000");
        board.answer(CryoProtocol::FwVersion, "28a10000");
    }

    static QVariantMap flagNamed(const Backend &backend, const QString &id) {
        for (const QVariant &flag : backend.flags())
            if (flag.toMap().value("id") == id)
                return flag.toMap();
        return {};
    }

    void backendReadsTheBoard() {
        NEEDS_PTY();
        FakeBoard board;
        teach(board);
        Backend backend;
        backend.setDevicePath(board.path());
        backend.setPollInterval(50);
        backend.start();
        QTRY_COMPARE_WITH_TIMEOUT(backend.state(), QStringLiteral("online"), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(backend.fwVersion(), QStringLiteral("28-A1-00-00"), 3000);
        QVERIFY(backend.hasReadings());
        QVERIFY(qAbs(backend.boardTemp() - 30.12) < 0.01);
        QVERIFY(qAbs(backend.humidity() - 71.2) < 0.1);
        QVERIFY(qAbs(backend.dewPoint() - 24.32) < 0.01);
        QCOMPARE(backend.hwVersion(), QStringLiteral("2"));
        QCOMPARE(backend.fanRpm(), 0);
        // Without a thermistor the margin is measured at the board.
        QCOMPARE(backend.dewReference(), QStringLiteral("board"));
        QVERIFY(qAbs(backend.dewMargin() - (30.12 - 24.32)) < 0.02);

        QCOMPARE(backend.flags().size(), int(CryoProtocol::FlagCount));
        const QVariantMap overcurrent = flagNamed(backend, "OvercurrentTriggered");
        QVERIFY(overcurrent.value("active").toBool());
        QCOMPARE(overcurrent.value("kind").toString(), QStringLiteral("bad"));
        const QVariantMap psu = flagNamed(backend, "PsuConnectorsOk");
        QVERIFY(!psu.value("active").toBool());
        QCOMPARE(psu.value("kind").toString(), QStringLiteral("good"));
    }

    void backendMeasuresDewMarginAtTheTecWhenItSeesAThermistor() {
        NEEDS_PTY();
        FakeBoard board;
        teach(board, "1c600000", "0000a0c0"); // thermistor in range, TEC at -5.0 C
        Backend backend;
        backend.setDevicePath(board.path());
        backend.setPollInterval(50);
        backend.start();
        QTRY_VERIFY_WITH_TIMEOUT(backend.hasReadings() && qAbs(backend.tecTemp() + 5.0) < 0.01, 3000);
        QCOMPARE(backend.dewReference(), QStringLiteral("tec"));
        QVERIFY(qAbs(backend.dewMargin() - (-5.0 - 24.32)) < 0.02);
        QVERIFY(backend.dewMargin() < 0); // below the dew point
    }

    void backendSaysWhenTheBoardStopsAnswering() {
        NEEDS_PTY();
        FakeBoard board;
        board.setSilent(true);
        Backend backend;
        backend.setDevicePath(board.path());
        backend.setPollInterval(30);
        backend.setReplyTimeout(20);
        backend.start();
        QTRY_COMPARE_WITH_TIMEOUT(backend.state(), QStringLiteral("silent"), 3000);
        QVERIFY(!backend.error().isEmpty());
        QVERIFY(!backend.hasReadings());
    }

    void backendDropsOldReadingsWhenTheBoardGoesQuiet() {
        NEEDS_PTY();
        FakeBoard board;
        teach(board);
        Backend backend;
        backend.setDevicePath(board.path());
        backend.setPollInterval(30);
        backend.setReplyTimeout(20);
        backend.start();
        QTRY_VERIFY_WITH_TIMEOUT(backend.state() == "online" && backend.hasReadings(), 3000);
        board.setSilent(true);
        QTRY_COMPARE_WITH_TIMEOUT(backend.state(), QStringLiteral("silent"), 3000);
        QVERIFY(!backend.hasReadings());
        // And it recovers by itself when the board answers again.
        board.setSilent(false);
        QTRY_COMPARE_WITH_TIMEOUT(backend.state(), QStringLiteral("online"), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(backend.hasReadings(), 3000);
    }

    void backendAsksForTheVersionsAgainUntilTheyArrive() {
        NEEDS_PTY();
        FakeBoard board;
        teach(board);
        board.forget(CryoProtocol::FwVersion); // the board ignores this one at first
        Backend backend;
        backend.setDevicePath(board.path());
        backend.setPollInterval(30);
        backend.setReplyTimeout(20);
        backend.start();
        QTRY_COMPARE_WITH_TIMEOUT(backend.hwVersion(), QStringLiteral("2"), 3000);
        QVERIFY(backend.fwVersion().isEmpty());
        board.answer(CryoProtocol::FwVersion, "28a10000");
        QTRY_COMPARE_WITH_TIMEOUT(backend.fwVersion(), QStringLiteral("28-A1-00-00"), 3000);
    }

    void backendNoticesTheBoardLeaving() {
        NEEDS_PTY();
        auto board = std::make_unique<FakeBoard>();
        teach(*board);
        Backend backend;
        backend.setDevicePath(board->path());
        backend.setPollInterval(50);
        backend.start();
        QTRY_COMPARE_WITH_TIMEOUT(backend.state(), QStringLiteral("online"), 3000);
        board->hangUp();
        QTRY_COMPARE_WITH_TIMEOUT(backend.state(), QStringLiteral("searching"), 3000);
        QVERIFY(!backend.hasReadings());
    }

    void backendKeepsLookingWhenThereIsNoBoard() {
        Backend backend;
        backend.setDevicePath(QStringLiteral("/dev/pts/openkryo-test-missing"));
        backend.start();
        QCOMPARE(backend.state(), QStringLiteral("searching"));
        QVERIFY(!backend.hasReadings());
    }

    void backendReportsAPortItMayNotOpen() {
#ifdef Q_OS_WIN
        QSKIP("Linux only (file modes, Hyprland)");
#endif
        QTemporaryDir dir;
        const QString path = dir.path() + "/ttyACM9";
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        QVERIFY(file.setPermissions(QFileDevice::Permissions())); // nobody may read or write it
        if (QFile::exists(path) && QFile(path).open(QIODevice::ReadWrite))
            QSKIP("running with enough privilege to open a 000 file");
        Backend backend;
        backend.setDevicePath(path);
        backend.setRetryInterval(1);
        backend.start();
        QTRY_COMPARE_WITH_TIMEOUT(backend.state(), QStringLiteral("denied"), 3000);
        QVERIFY(!backend.error().isEmpty());
    }

    void eventLogRoundTripsThroughItsFile() {
        QTemporaryDir dir;
        const QString path = dir.path() + "/state/events.log"; // the directory doesn't exist yet
        {
            EventLog log;
            log.setPath(path);
            log.setPersist(true);
            log.record("connected", "/dev/ttyACM0", -1, QDateTime::fromString("2026-12-03T13:40:11", Qt::ISODate));
            log.record("disconnected", "tab\there\nand a newline", 19.7, QDateTime::fromString("2026-12-03T13:40:31", Qt::ISODate));
        }
        EventLog again;
        again.setPath(path);
        again.load();
        const QVariantList entries = again.entries();
        QCOMPARE(entries.size(), 2);
        // Newest first.
        QCOMPARE(entries[0].toMap().value("kind").toString(), QStringLiteral("disconnected"));
        QVERIFY(qAbs(entries[0].toMap().value("seconds").toDouble() - 19.7) < 0.01);
        QCOMPARE(entries[0].toMap().value("detail").toString(), QStringLiteral("tab here and a newline"));
        QCOMPARE(entries[1].toMap().value("kind").toString(), QStringLiteral("connected"));
        QVERIFY(entries[1].toMap().value("seconds").toDouble() < 0);
        QCOMPARE(entries[1].toMap().value("time").toDateTime(), QDateTime::fromString("2026-12-03T13:40:11", Qt::ISODate));
    }

    void eventLogDoesNotWriteUnlessAskedTo() {
        QTemporaryDir dir;
        EventLog log;
        log.setPath(dir.path() + "/events.log");
        log.record("connected", "x");
        QVERIFY(!QFile::exists(dir.path() + "/events.log"));
        QCOMPARE(log.entries().size(), 1);
    }

    void eventLogSkipsLinesItCannotRead() {
        QTemporaryDir dir;
        QFile file(dir.path() + "/events.log");
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("garbage without tabs\n"
                   "not-a-date\tconnected\t-\tx\n"
                   "2026-12-03T13:40:11\tconnected\t-\t/dev/ttyACM0\n"
                   "2026-12-03T13:40:31\tdisconnected\tnope\t/dev/ttyACM0\n");
        file.close();
        EventLog log;
        log.setPath(file.fileName());
        log.load();
        QCOMPARE(log.entries().size(), 2);
        QVERIFY(log.entries()[0].toMap().value("seconds").toDouble() < 0); // unreadable seconds mean unknown
    }

    void eventLogKeepsOnlyTheRecentEnd() {
        QTemporaryDir dir;
        EventLog writer;
        writer.setPath(dir.path() + "/events.log");
        writer.setPersist(true);
        for (int i = 0; i < 10; ++i)
            writer.record("connected", QString::number(i), -1, QDateTime::fromString("2026-12-03T13:40:11", Qt::ISODate).addSecs(i));
        EventLog reader;
        reader.setPath(dir.path() + "/events.log");
        reader.load(3);
        QCOMPARE(reader.entries().size(), 3);
        QCOMPARE(reader.entries()[0].toMap().value("detail").toString(), QStringLiteral("9"));
    }

    void backendLogsTheConnectionHistory() {
        NEEDS_PTY();
        QTemporaryDir dir;
        auto board = std::make_unique<FakeBoard>();
        teach(*board);
        Backend backend;
        backend.setLogPath(dir.path() + "/events.log");
        backend.setPersistLog(true);
        backend.setDevicePath(board->path());
        backend.setPollInterval(50);
        backend.start();
        QTRY_COMPARE_WITH_TIMEOUT(backend.state(), QStringLiteral("online"), 3000);
        QVERIFY(backend.connectedSince().isValid());
        QCOMPARE(backend.events().size(), 1);
        QCOMPARE(backend.events()[0].toMap().value("kind").toString(), QStringLiteral("connected"));

        QTest::qWait(120); // long enough that the connection has a duration to report
        board->hangUp();
        QTRY_COMPARE_WITH_TIMEOUT(backend.events().size(), 2, 3000);
        const QVariantMap gone = backend.events()[0].toMap();
        QCOMPARE(gone.value("kind").toString(), QStringLiteral("disconnected"));
        QVERIFY(gone.value("seconds").toDouble() >= 0.1);
        QVERIFY(!backend.connectedSince().isValid());

        QFile file(dir.path() + "/events.log");
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll().count('\n'), 2);
    }

    void backendLogsSilenceAndRecovery() {
        NEEDS_PTY();
        FakeBoard board;
        teach(board);
        Backend backend;
        backend.setDevicePath(board.path());
        backend.setPollInterval(30);
        backend.setReplyTimeout(20);
        backend.start();
        QTRY_COMPARE_WITH_TIMEOUT(backend.state(), QStringLiteral("online"), 3000);
        board.setSilent(true);
        QTRY_COMPARE_WITH_TIMEOUT(backend.state(), QStringLiteral("silent"), 3000);
        board.setSilent(false);
        QTRY_COMPARE_WITH_TIMEOUT(backend.state(), QStringLiteral("online"), 3000);
        QStringList kinds;
        for (const QVariant &event : backend.events())
            kinds.prepend(event.toMap().value("kind").toString());
        QCOMPARE(kinds, (QStringList{"connected", "silent", "recovered"}));
    }

    void backendShowsTheHistoryTheDaemonKept() {
        QTemporaryDir dir;
        QFile file(dir.path() + "/events.log");
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("2026-12-03T13:40:11\tconnected\t-\t/dev/ttyACM0\n"
                   "2026-12-03T13:40:31\tdisconnected\t19.7\t/dev/ttyACM0\n");
        file.close();
        Backend backend;
        backend.setLogPath(file.fileName());
        backend.setDevicePath(QStringLiteral("/dev/pts/openkryo-test-missing"));
        backend.start();
        QCOMPARE(backend.events().size(), 2); // history only; nothing new happened
        QCOMPARE(backend.events()[0].toMap().value("kind").toString(), QStringLiteral("disconnected"));
    }

    void portSkipsFramesTheBoardSendsUnasked() {
        NEEDS_PTY();
        FakeBoard board;
        teach(board);
        CryoPort port;
        QVERIFY(port.open(board.path()));
        QSignalSpy replied(&port, &CryoPort::replied);
        board.sendUnasked(); // arrives while the request below is in flight
        port.request(CryoProtocol::BoardTemp);
        port.request(CryoProtocol::Humidity);
        QTRY_COMPARE_WITH_TIMEOUT(replied.size(), 2, 3000);
        QCOMPARE(replied[0][0].value<quint8>(), quint8(CryoProtocol::BoardTemp));
        QVERIFY(replied[0][1].toBool());
        QVERIFY(replied[1][1].toBool());
        QVERIFY(qAbs(CryoProtocol::asFloat(replied[1][2].toByteArray()) - 71.15) < 0.1);
    }

    void backendResetsABoardThatHasNotInitialized() {
        NEEDS_PTY();
        FakeBoard board;
        teach(board, "1c600000"); // BoardInitCompleted off
        board.answer(CryoProtocol::ResetBoard, "01000000");
        Backend backend;
        backend.setDevicePath(board.path());
        backend.setPollInterval(30);
        backend.start();
        QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(CryoProtocol::ResetBoard).size(), 1, 3000);
        QTest::qWait(200);
        QCOMPARE(board.requestsFor(CryoProtocol::ResetBoard).size(), 1); // only once
        board.forget(CryoProtocol::ResetBoard);

        FakeBoard ready;
        teach(ready, "1d600000"); // initialized
        Backend other;
        other.setDevicePath(ready.path());
        other.setPollInterval(30);
        other.start();
        QTRY_VERIFY_WITH_TIMEOUT(other.hasReadings(), 3000);
        QVERIFY(ready.requestsFor(CryoProtocol::ResetBoard).isEmpty());
    }

    void floatPayloadIsLittleEndianIeee() {
        QCOMPARE(CryoProtocol::floatPayload(100.0f).toHex(), QByteArray("0000c842"));
        QCOMPARE(CryoProtocol::floatPayload(-25.0f).toHex(), QByteArray("0000c8c1"));
    }

    static void teachPowered(FakeBoard &board) {
        teach(board, "1a600000"); // PowerSupplyDetected on
        board.answer(CryoProtocol::PumpRpm, "b80b0000"); // 3000 rpm
        board.answer(CryoProtocol::DewPoint, "0000c841"); // 25 °C
        for (quint8 op : {quint8(0x14), quint8(0x15), quint8(0x16), quint8(0x17), quint8(0x18)})
            board.answer(op, "00000000");
        board.answer(CryoProtocol::TecVoltage, "0a010000"); // 266 / 21.1 = 12.6 V
        board.answer(CryoProtocol::TecCurrent, "2e000000");
    }

    void coolingIsBlockedWithoutPowerOrPump() {
        NEEDS_PTY();
        FakeBoard board;
        teach(board); // no PowerSupplyDetected, pump at 0
        Backend backend;
        backend.setDevicePath(board.path());
        backend.setPollInterval(50);
        QCOMPARE(backend.coolBlocker(), QStringLiteral("offline"));
        backend.start();
        QTRY_VERIFY_WITH_TIMEOUT(backend.hasReadings(), 3000);
        QCOMPARE(backend.coolBlocker(), QStringLiteral("power"));
        board.answer(CryoProtocol::Heartbeat, "1a600000");
        QTRY_COMPARE_WITH_TIMEOUT(backend.coolBlocker(), QStringLiteral("pump"), 3000);
        backend.startCooling(0);
        QVERIFY(!backend.cooling());
        QVERIFY(board.requestsFor(0x18).isEmpty()); // nothing turned the TEC on
    }

    void coolingSendsTheTargetAsAnOffsetAndStops() {
        NEEDS_PTY();
        FakeBoard board;
        teachPowered(board);
        Backend backend;
        backend.setDevicePath(board.path());
        backend.setPollInterval(50);
        backend.start();
        QTRY_COMPARE_WITH_TIMEOUT(backend.coolBlocker(), QString(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(backend.tecVoltage() > 12.5, 3000);

        backend.startCooling(0);
        QVERIFY(backend.cooling());
        QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(0x18).size(), 1, 3000);
        // 0 °C with the dew point at 25 °C is an offset of -25.
        QCOMPARE(board.requestsFor(0x14).value(0).mid(2, 4).toHex(), QByteArray("0000c8c1"));
        QCOMPARE(board.requestsFor(0x15).value(0).mid(2, 4).toHex(), QByteArray("0000c842"));
        QCOMPARE(board.requestsFor(0x18).value(0).mid(2, 4).toHex(), QByteArray("00000000"));
        // The offset and PID go before the TEC is turned on.
        QVERIFY(board.m_requests.indexOf(board.requestsFor(0x14).value(0)) < board.m_requests.indexOf(board.requestsFor(0x18).value(0)));

        backend.stopCooling();
        QVERIFY(!backend.cooling());
        QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(0x18).size(), 2, 3000);
        QCOMPARE(board.requestsFor(0x18).value(1).mid(2, 4).toHex(), QByteArray("01000000"));
        QCOMPARE(backend.coolStopReason(), QStringLiteral("user"));
    }

    void theStartupModeWaitsForTheBoardAndIsSetOnce() {
        NEEDS_PTY();
        FakeBoard board;
        teach(board); // no 12 V yet: the mode must wait
        Backend backend;
        backend.setDevicePath(board.path());
        backend.setPollInterval(50);
        backend.setStartupMode("quiet");
        backend.start();
        QTRY_COMPARE_WITH_TIMEOUT(backend.coolBlocker(), QStringLiteral("power"), 3000);
        QVERIFY(!backend.cooling());
        teachPowered(board);
        QTRY_VERIFY_WITH_TIMEOUT(backend.cooling(), 3000);
        QCOMPARE(backend.coolMode(), QStringLiteral("quiet"));
        backend.stopCooling();
        QTest::qWait(300); // more readings arrive; it must not start again
        QVERIFY(!backend.cooling());
    }

    void stoppingBeforeTheBoardIsReadyDropsTheStartupMode() {
        NEEDS_PTY();
        FakeBoard board;
        teach(board);
        Backend backend;
        backend.setDevicePath(board.path());
        backend.setPollInterval(50);
        backend.setStartupMode("power");
        backend.start();
        QTRY_COMPARE_WITH_TIMEOUT(backend.coolBlocker(), QStringLiteral("power"), 3000);
        backend.stopCooling();
        teachPowered(board);
        QTRY_COMPARE_WITH_TIMEOUT(backend.coolBlocker(), QString(), 3000);
        QTest::qWait(300);
        QVERIFY(!backend.cooling());
    }

    void theStartupModeIsRemembered() {
        {
            Options options;
            QCOMPARE(options.startupMode(), QStringLiteral("off"));
            options.setStartupMode("custom");
        }
        QCOMPARE(Options::savedStartupMode(), QStringLiteral("custom"));
        QSettings().setValue("startupMode", "nonsense");
        QCOMPARE(Options::savedStartupMode(), QStringLiteral("off"));
        QSettings().remove("startupMode");
    }

    void aWindowMirrorsTheDaemonAndNeverOpensThePort() {
        NEEDS_PTY();
        FakeBoard board;
        teachPowered(board);
        const QString name = QStringLiteral("openkryo-test-%1").arg(QCoreApplication::applicationPid());
        auto *daemon = new Backend;
        daemon->setDevicePath(board.path());
        daemon->setPollInterval(50);
        daemon->serve(name);
        daemon->start();
        QTRY_COMPARE_WITH_TIMEOUT(daemon->coolBlocker(), QString(), 3000);

        Backend window;
        window.setDevicePath(board.path());
        window.setUseDaemon(true, name);
        window.start();
        QVERIFY(window.remote());
        QTRY_COMPARE_WITH_TIMEOUT(window.state(), QStringLiteral("online"), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(window.coolBlocker(), QString(), 3000);
        QCOMPARE(window.fwVersion(), daemon->fwVersion());

        // Commands from the window run in the daemon, and the window sees the result.
        window.startCooling(0);
        QTRY_VERIFY_WITH_TIMEOUT(daemon->cooling(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(window.cooling(), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(0x18).size(), 1, 3000);
        window.stopCooling();
        QTRY_VERIFY_WITH_TIMEOUT(!daemon->cooling(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(!window.cooling(), 3000);

        // The bar widget's menu reaches the daemon without a window.
        QVERIFY(Backend::sendToDaemon("setCoolMode", {"power"}, name));
        QTRY_COMPARE_WITH_TIMEOUT(daemon->coolMode(), QStringLiteral("power"), 3000);
        QVERIFY(Backend::sendToDaemon("setCoolMode", {"off"}, name));
        QTRY_VERIFY_WITH_TIMEOUT(!daemon->cooling(), 3000);

        // Losing the daemon does not make the window grab the port at once.
        delete daemon;
        QTRY_VERIFY_WITH_TIMEOUT(!window.remote(), 3000);
        QTest::qWait(1500);
        QCOMPARE(window.state(), QStringLiteral("searching"));
        QVERIFY(!Backend::sendToDaemon("setCoolMode", {"off"}, name));
    }

    void customModeHoldsTheChosenTemperatureAndRemembersIt() {
        NEEDS_PTY();
        FakeBoard board;
        teachPowered(board);
        {
            Backend backend;
            backend.setDevicePath(board.path());
            backend.setPollInterval(50);
            backend.start();
            QTRY_COMPARE_WITH_TIMEOUT(backend.coolBlocker(), QString(), 3000);

            backend.setCustomTarget(99); // clamped
            QCOMPARE(backend.customTarget(), Backend::kCustomMax);
            backend.setCustomTarget(15.3); // half degrees
            QCOMPARE(backend.customTarget(), 15.5);
            backend.setCoolMode("custom");
            QVERIFY(backend.cooling());
            QCOMPARE(backend.coolMode(), QStringLiteral("custom"));
            QCOMPARE(backend.coolTarget(), 15.5); // below the dew point is allowed
            QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(0x14).size(), 1, 3000);
            // 15.5 °C with the dew point at 25 °C is an offset of -9.5.
            QCOMPARE(board.requestsFor(0x14).value(0).mid(2, 4).toHex(), QByteArray("000018c1"));

            // Moving the target while it runs sends the new one at once.
            backend.setCustomTarget(22);
            QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(0x14).size(), 2, 3000);
            QCOMPARE(board.requestsFor(0x14).value(1).mid(2, 4).toHex(), QByteArray("000040c0"));
            backend.stopCooling();
        }
        Backend again;
        QCOMPARE(again.customTarget(), 22.0);
    }

    void theSocketInsulationIsRemembered() {
        {
            Backend backend;
            backend.setSocketInsulated(true);
        }
        {
            Backend again;
            QVERIFY(again.socketInsulated());
            QCOMPARE(again.targetFor("power"), Backend::kPowerInsulated);
            again.setSocketInsulated(false);
        }
        Backend last;
        QVERIFY(!last.socketInsulated());
    }

    void clearingTheLogEmptiesTheDaemonsFileAndTheWindow() {
        QTemporaryDir dir;
        const QString path = dir.filePath("events.log");
        const QString name = QStringLiteral("openkryo-clear-%1").arg(QCoreApplication::applicationPid());
        Backend daemon;
        daemon.setLogPath(path);
        daemon.setPersistLog(true);
        daemon.setDevicePath(dir.filePath("no-board"));
        daemon.serve(name);
        daemon.start();
        Backend window;
        window.setDevicePath(dir.filePath("no-board"));
        window.setUseDaemon(true, name);
        window.start();
        QVERIFY(window.remote());
        QTest::qWait(200); // the daemon accepts the window's connection in its event loop
        // Two events through the daemon's own log reach the window.
        daemon.findChild<EventLog *>()->record("note", "one");
        daemon.findChild<EventLog *>()->record("note", "two");
        QTRY_COMPARE_WITH_TIMEOUT(window.events().size(), 2, 3000);
        QVERIFY(QFileInfo(path).size() > 0);

        window.clearLog();
        QTRY_COMPARE_WITH_TIMEOUT(daemon.events().size(), 0, 3000);
        QTRY_COMPARE_WITH_TIMEOUT(window.events().size(), 0, 3000);
        QCOMPARE(QFileInfo(path).size(), qint64(0));
    }

    // A board that resets itself with the port still open forgets the TEC (seen on Windows, 2026-12-26).
    void coolingIsSentAgainWhenTheBoardDropsIt() {
        NEEDS_PTY();
        FakeBoard board;
        teachPowered(board);
        Backend backend;
        backend.setDevicePath(board.path());
        backend.setPollInterval(50);
        backend.start();
        QTRY_COMPARE_WITH_TIMEOUT(backend.coolBlocker(), QString(), 3000);
        backend.setCoolMode("quiet");
        QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(CryoProtocol::TecDisable).size(), 1, 2000);
        QTest::qWait(600);
        QCOMPARE(board.requestsFor(CryoProtocol::TecDisable).size(), 1); // a board that cools is left alone
        board.answer(CryoProtocol::Heartbeat, "9a600000"); // the same, with FailsafeActive
        QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(CryoProtocol::TecDisable).size(), 2, 3000);
        QVERIFY(backend.cooling());
        // It never lets the TEC run: give up and say so.
        QTRY_VERIFY_WITH_TIMEOUT(!backend.cooling(), 6000);
        QCOMPARE(backend.coolStopReason(), QString("board"));
    }

    void coolingStopsByItself() {
        NEEDS_PTY();
        FakeBoard board;
        teachPowered(board);
        Backend backend;
        backend.setDevicePath(board.path());
        backend.setPollInterval(50);
        backend.setCoolLimit(2);
        backend.start();
        QTRY_COMPARE_WITH_TIMEOUT(backend.coolBlocker(), QString(), 3000);
        backend.startCooling(0);
        QTRY_COMPARE_WITH_TIMEOUT(backend.coolStopReason(), QStringLiteral("time"), 4000);
        QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(0x18).size(), 2, 3000);

        // And when the pump stops, it stops too.
        backend.setCoolLimit(60);
        backend.startCooling(0);
        board.answer(CryoProtocol::PumpRpm, "00000000");
        QTRY_COMPARE_WITH_TIMEOUT(backend.coolStopReason(), QStringLiteral("pump"), 4000);
        QVERIFY(!backend.cooling());
    }

    void holdingHasNoTimeLimitAndFollowsTheDewPoint() {
        NEEDS_PTY();
        FakeBoard board;
        teachPowered(board);
        Backend backend;
        backend.setDevicePath(board.path());
        backend.setPollInterval(50);
        backend.setCoolLimit(1);
        backend.start();
        QTRY_COMPARE_WITH_TIMEOUT(backend.coolBlocker(), QString(), 3000);
        backend.startCooling(10, false);
        QCOMPARE(backend.coolTarget(), 10.0);
        QCOMPARE(backend.coolRemaining(), 0);
        // 10 °C with the dew point at 25 °C is an offset of -15.
        QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(0x14).size(), 1, 3000);
        QCOMPARE(board.requestsFor(0x14).value(0).mid(2, 4).toHex(), CryoProtocol::floatPayload(-15.0f).toHex());
        QTest::qWait(2200); // past the test's limit
        QVERIFY(backend.cooling());
        // The dew point moves to 20 °C: the offset follows, so the plates stay at 10 °C.
        board.answer(CryoProtocol::DewPoint, CryoProtocol::floatPayload(20.0f).toHex());
        QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(0x14).size(), 2, 4000);
        QCOMPARE(board.requestsFor(0x14).value(1).mid(2, 4).toHex(), CryoProtocol::floatPayload(-10.0f).toHex());
        backend.stopCooling();
        QVERIFY(!backend.cooling());
    }

    void dailyModesFollowTheDewPointAndGuardTheInsulatedOne() {
        NEEDS_PTY();
        FakeBoard board;
        teachPowered(board); // dew point 25 °C
        Backend backend;
        backend.setDevicePath(board.path());
        backend.setPollInterval(50);
        backend.start();
        QTRY_COMPARE_WITH_TIMEOUT(backend.coolBlocker(), QString(), 3000);

        // Quiet: 28 °C, but never within 2 °C of the dew point; at 25 °C that's 28 → offset +3.
        backend.setCoolMode("quiet");
        QVERIFY(backend.cooling());
        QCOMPARE(backend.coolMode(), QStringLiteral("quiet"));
        QCOMPARE(backend.coolTarget(), 28.0);
        QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(0x14).size(), 1, 3000);
        QCOMPARE(board.requestsFor(0x14).last().mid(2, 4).toHex(), CryoProtocol::floatPayload(3.0f).toHex());

        // Power: dew point + 1 → offset +1, the TEC stays on (one 0x18).
        backend.setCoolMode("power");
        QCOMPARE(backend.coolTarget(), 26.0);
        QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(0x14).size(), 2, 3000);
        QCOMPARE(board.requestsFor(0x14).last().mid(2, 4).toHex(), CryoProtocol::floatPayload(1.0f).toHex());
        QCOMPARE(board.requestsFor(0x18).size(), 1);

        // Insulated is refused until the socket is declared insulated.
        backend.setCoolMode("insulated");
        QCOMPARE(backend.coolMode(), QStringLiteral("power"));
        backend.setSocketInsulated(true);
        backend.setCoolMode("insulated");
        QCOMPARE(backend.coolTarget(), 15.0);
        QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(0x14).size(), 4, 3000); // ticking it moved power's target first
        QCOMPARE(board.requestsFor(0x14).last().mid(2, 4).toHex(), CryoProtocol::floatPayload(-10.0f).toHex());
        // With the insulation, power holds 23 °C instead of following the dew point.
        backend.setCoolMode("power");
        QCOMPARE(backend.coolTarget(), 23.0);
        QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(0x14).last().mid(2, 4).toHex(), CryoProtocol::floatPayload(-2.0f).toHex(), 3000);
        // Unticking the insulation pulls power back above the dew point at once.
        backend.setSocketInsulated(false);
        QCOMPARE(backend.coolMode(), QStringLiteral("power"));
        QCOMPARE(backend.coolTarget(), 26.0);
        QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(0x14).last().mid(2, 4).toHex(), CryoProtocol::floatPayload(1.0f).toHex(), 3000);
        // And out of the insulated mode too.
        backend.setSocketInsulated(true);
        backend.setCoolMode("insulated");
        backend.setSocketInsulated(false);
        QCOMPARE(backend.coolMode(), QStringLiteral("power"));
        QCOMPARE(backend.coolTarget(), 26.0);

        // A humid day: dew point 27 °C makes Quiet go to 29 °C rather than condense at 28.
        backend.setCoolMode("quiet");
        board.answer(CryoProtocol::DewPoint, CryoProtocol::floatPayload(27.0f).toHex());
        QTRY_COMPARE_WITH_TIMEOUT(backend.coolTarget(), 29.0, 3000);

        backend.setCoolMode("off");
        QVERIFY(!backend.cooling());
        QCOMPARE(backend.coolMode(), QStringLiteral("off"));
        QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(0x18).last().mid(2, 4).toHex(), QByteArray("01000000"), 3000);
    }

    void fanDutyIsClampedAndSentAsPercent() {
        NEEDS_PTY();
        FakeBoard board;
        teachPowered(board);
        board.answer(CryoProtocol::SetFanPwm, "00000000");
        Backend backend;
        backend.setDevicePath(board.path());
        backend.setPollInterval(50);
        backend.start();
        QTRY_COMPARE_WITH_TIMEOUT(backend.coolBlocker(), QString(), 3000);
        QCOMPARE(backend.fanPwm(), -1);
        QCOMPARE(backend.pumpRpm(), 3000 * 30); // raw counts are units of 30 rpm

        backend.setFanPwm(100);
        QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(CryoProtocol::SetFanPwm).size(), 1, 3000);
        QCOMPARE(board.requestsFor(CryoProtocol::SetFanPwm).last().mid(2, 4).toHex(), QByteArray("64000000"));

        backend.setFanPwm(10); // below the floor
        QCOMPARE(backend.fanPwm(), 30);
        // Turning the TEC on lifts the fans to Intel's lowest duty.
        backend.setCoolMode("quiet");
        QCOMPARE(backend.fanPwm(), 40);
        QTRY_VERIFY_WITH_TIMEOUT(board.requestsFor(CryoProtocol::SetFanPwm).last().mid(2, 4).toHex() == QByteArray("28000000"), 3000);
        backend.setFanPwm(30);
        QCOMPARE(backend.fanPwm(), 40);
        backend.setCoolMode("off");

        // The pump: 50-100 %, never under 80 % with the TEC on.
        board.answer(CryoProtocol::SetPumpPwm, "00000000");
        backend.setPumpPwm(20);
        QCOMPARE(backend.pumpPwm(), 50);
        QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(CryoProtocol::SetPumpPwm).size(), 1, 3000);
        QCOMPARE(board.requestsFor(CryoProtocol::SetPumpPwm).last().mid(2, 4).toHex(), QByteArray("32000000"));
        backend.setCoolMode("power");
        QCOMPARE(backend.pumpPwm(), 80);
        backend.setPumpPwm(60);
        QCOMPARE(backend.pumpPwm(), 80);
        backend.setPumpPwm(100);
        QTRY_VERIFY_WITH_TIMEOUT(board.requestsFor(CryoProtocol::SetPumpPwm).last().mid(2, 4).toHex() == QByteArray("64000000"), 3000);
        backend.setCoolMode("off");
    }

    void quittingWhileCoolingTurnsTheTecOff() {
        NEEDS_PTY();
        FakeBoard board;
        teachPowered(board);
        {
            Backend backend;
            backend.setDevicePath(board.path());
            backend.setPollInterval(50);
            backend.start();
            QTRY_COMPARE_WITH_TIMEOUT(backend.coolBlocker(), QString(), 3000);
            backend.startCooling(0);
            QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(0x18).size(), 1, 3000);
        }
        QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(0x18).size(), 2, 3000);
        QCOMPARE(board.requestsFor(0x18).last().mid(2, 4).toHex(), QByteArray("01000000"));
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
#ifdef Q_OS_WIN
        QSKIP("Linux only (file modes, Hyprland)");
#endif
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
#ifdef Q_OS_WIN
        QSKIP("Linux only (file modes, Hyprland)");
#endif
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void hostTempsReadsCpuAndBoard() {
        QTemporaryDir dir;
        auto put = [&](const QString &rel, const QByteArray &data) {
            QDir().mkpath(QFileInfo(dir.filePath(rel)).path());
            QFile f(dir.filePath(rel));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(data);
        };
        put("hwmon0/name", "acpitz\n");
        put("hwmon0/temp1_input", "27800\n");
        put("hwmon1/name", "coretemp\n");
        put("hwmon1/temp1_input", "40000\n");
        HostTemps host(dir.path());
        QCOMPARE(host.cpuTemp(), 40.0);
        QCOMPARE(host.boardTemp(), 27.8);
        QCOMPARE(host.boardSource(), QString("acpi"));
        // A Super I/O chip wins over ACPI, and its SYSTIN sensor over its others.
        put("hwmon2/name", "nct6687\n");
        put("hwmon2/temp1_input", "45000\n");
        put("hwmon2/temp1_label", "CPU\n");
        put("hwmon2/temp2_input", "33500\n");
        put("hwmon2/temp2_label", "SYSTIN\n");
        host.refresh();
        QCOMPARE(host.boardTemp(), 33.5);
        QCOMPARE(host.boardSource(), QString("superio"));
    }

    // Windows and Linux are released apart: each app only looks at its own tags.
    void theNewestReleaseIsTheOneForThisSystem() {
        const QByteArray releases = R"([{"tag_name":"windows-v1.10.0"},{"tag_name":"v1.9.0"},{"tag_name":"v1.4.2"},
            {"tag_name":"v2.0.0","draft":true},{"tag_name":"v3.0.0","prerelease":true}])";
        QCOMPARE(Options::newestRelease(releases, "v"), QVersionNumber(1, 9, 0));
        QCOMPARE(Options::newestRelease(releases, "windows-v"), QVersionNumber(1, 10, 0));
        QVERIFY(Options::newestRelease("not json", "v").isNull());
    }

    // The Windows sensor service hands the temperature over in one number.
    void theSensorServicesReadingGoesStale() {
        const qint64 value = CpuShare::pack(500000, 41.0);
        double celsius = 0;
        QVERIFY(CpuShare::unpack(value, 502000, celsius));
        QCOMPARE(celsius, 41.0);
        QVERIFY(!CpuShare::unpack(value, 500000 + CpuShare::kStaleMs + 1, celsius)); // the service is gone
        QVERIFY(!CpuShare::unpack(0, 500, celsius)); // nothing read yet
    }

    void theProcessorLoadIsAPercentage() {
        HostTemps host;
        QVERIFY(qIsNaN(host.cpuLoad())); // a load needs two samples
        QTest::qWait(300);
        host.refresh();
        QVERIFY(host.cpuLoad() >= 0 && host.cpuLoad() <= 100);
    }

    void restartSendsResetAndWarmsUpAgain() {
        NEEDS_PTY();
        FakeBoard board;
        teach(board);
        Backend backend;
        backend.setDevicePath(board.path());
        backend.setPollInterval(50);
        backend.start();
        QTRY_VERIFY_WITH_TIMEOUT(backend.hasReadings(), 3000);
        backend.resetBoard();
        QTRY_COMPARE_WITH_TIMEOUT(board.requestsFor(CryoProtocol::ResetBoard).size(), 1, 2000);
        QCOMPARE(backend.events().first().toMap().value("kind").toString(), QString("reset"));
    }

    // The chosen mode was saved, but the list opened on "Off" (seen on Windows, 2026-12-26).
    void theOptionsPageShowsTheSavedStartupMode() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        Backend backend;
        for (const QString &mode : {QString("off"), QString("quiet"), QString("power"), QString("insulated"), QString("custom")}) {
            QSettings().setValue("startupMode", mode);
            Options options;
            HostTemps host(dir.path());
            QQmlApplicationEngine engine;
            engine.rootContext()->setContextProperty("translator", &translator);
            engine.rootContext()->setContextProperty("theme", &theme);
            engine.rootContext()->setContextProperty("backend", &backend);
            engine.rootContext()->setContextProperty("options", &options);
            engine.rootContext()->setContextProperty("host", &host);
            engine.rootContext()->setContextProperty("startHidden", false);
            engine.load(QUrl("qrc:/Main.qml"));
            QVERIFY(!engine.rootObjects().isEmpty());
            auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
            QVERIFY(window);
            auto *list = window->findChild<QQuickItem *>("startupMode");
            QVERIFY(list);
            QCOMPARE(list->property("currentValue").toString(), mode);
        }
        QSettings().remove("startupMode");
    }

    void windowLoadsAndAnswersTheKeyboard() {
        NEEDS_PTY();
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend;

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        Options options;
        engine.rootContext()->setContextProperty("options", &options);
        HostTemps host(dir.path()); // no hwmon here: both readouts show a dash
        engine.rootContext()->setContextProperty("host", &host);
        engine.rootContext()->setContextProperty("startHidden", false);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        // Nothing is plugged in: the window says so instead of showing empty numbers.
        auto *state = item(window->contentItem(), "state");
        QVERIFY(state);
        QCOMPARE(state->property("text").toString(), QString("Disconnected"));
        QVERIFY(item(window->contentItem(), "message")->property("visible").toBool());
        auto valueOf = [&](const char *readout) {
            auto *card = item(window->contentItem(), readout);
            return card ? item(card, "value")->property("text").toString() : QString("<missing>");
        };
        QCOMPARE(valueOf("boardTemp"), QString("—"));

        // A board comes online: the readings, the dew margin and the status panel appear.
        FakeBoard board;
        teach(board);
        backend.setDevicePath(board.path());
        backend.setPollInterval(50);
        backend.start();
        QTRY_COMPARE_WITH_TIMEOUT(state->property("text").toString(), QString("Connected"), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(valueOf("boardTemp"), QString("30.1 °C"), 3000);
        QCOMPARE(valueOf("humidity"), QString("71.2 %"));
        QCOMPARE(valueOf("dewPoint"), QString("24.3 °C"));
        QCOMPARE(valueOf("tecTemp"), QString("—")); // no thermistor on this board
        QCOMPARE(valueOf("fan"), QString("0 rpm"));
        QVERIFY(!item(window->contentItem(), "message")->property("visible").toBool());
        QVERIFY(item(window->contentItem(), "dewMargin")->property("visible").toBool());
        QCOMPARE(item(window->contentItem(), "dewMarginValue")->property("text").toString(), QString("5.8 °C"));

        // The overview carries the cooling modes and the fans.
        QVERIFY(item(window->contentItem(), "mode_quiet")->property("visible").toBool());
        QVERIFY(item(window->contentItem(), "fanSlider"));
        // 2 opens Diagnostics: the status register and the versions are there.
        QTest::keyClick(window, Qt::Key_2);
        QTRY_VERIFY(item(window->contentItem(), "status")->property("visible").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(item(window->contentItem(), "versions")->property("text").toString(),
                                  QString("ML360 Sub-Zero Board · rev. 2 · Firmware 28-A1-00-00"), 3000);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(item(window->contentItem(), "dewMargin")->property("visible").toBool());

        // L opens the connection log: the connect that just happened is in it, and nothing has dropped.
        QTest::keyClick(window, Qt::Key_L);
        auto *summary = item(window->contentItem(), "logSummary");
        QVERIFY(summary);
        QTRY_COMPARE(summary->property("text").toString(), QString("0 disconnections"));
        QCOMPARE(item(window->contentItem(), "logList")->property("count").toInt(), 1);
        QVERIFY(!item(window->contentItem(), "logEmpty")->property("visible").toBool());
        QVERIFY(item(window->contentItem(), "since")->property("visible").toBool());
        // The export writes the log as tab-separated text.
        QTemporaryDir exportDir;
        const QString exported = exportDir.filePath("log.tsv");
        QVERIFY(backend.exportLog(QUrl::fromLocalFile(exported)));
        QFile exportedFile(exported);
        QVERIFY(exportedFile.open(QIODevice::ReadOnly));
        QVERIFY(exportedFile.readAll().contains("\tconnected\t"));
        QTest::keyClick(window, Qt::Key_Escape); // back to the status page

        // Pulling the board shows up as a disconnect, with how long it had been connected.
        board.hangUp();
        QTRY_COMPARE_WITH_TIMEOUT(state->property("text").toString(), QString("Disconnected"), 3000);
        QTest::keyClick(window, Qt::Key_L);
        QTRY_COMPARE(summary->property("text").toString(), QString("1 disconnection"));
        QCOMPARE(item(window->contentItem(), "logList")->property("count").toInt(), 2);
        QTest::keyClick(window, Qt::Key_Escape);

        auto *help = window->findChild<QObject *>("help");
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        // A Material popup animates out: `opened` drops at once, `visible` after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(OpenKryoTests)
#include "openkryo_tests.moc"
