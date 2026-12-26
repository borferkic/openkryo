#include "hosttemps.h"

#include <QDir>
#include <QFile>

#ifdef Q_OS_WIN
#include <windows.h>

#include "cpushare.h"
#endif

namespace {
QString readLine(const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()).trimmed() : QString();
}
double readTemp(const QString &input) {
    bool ok = false;
    const double milli = readLine(input).toDouble(&ok);
    return ok ? milli / 1000.0 : qQNaN();
}
// Time all the cores have spent idle, and in total, since the PC started.
#ifdef Q_OS_WIN
qint64 ticks(const FILETIME &t) { return qint64((quint64(t.dwHighDateTime) << 32) | t.dwLowDateTime); }
bool readTicks(qint64 &idle, qint64 &total) {
    FILETIME idleTime, kernelTime, userTime;
    if (!GetSystemTimes(&idleTime, &kernelTime, &userTime))
        return false;
    idle = ticks(idleTime);
    total = ticks(kernelTime) + ticks(userTime); // kernel includes idle
    return true;
}
// What the sensor service last read; NaN while it isn't installed, running or able to read.
double readSensorService() {
    const HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, CpuShare::kName);
    if (!mapping)
        return qQNaN();
    double celsius = qQNaN();
    if (const void *view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, sizeof(LONG64))) {
        double value = 0;
        if (CpuShare::unpack(*static_cast<const volatile LONG64 *>(view), GetTickCount64(), value))
            celsius = value;
        UnmapViewOfFile(view);
    }
    CloseHandle(mapping);
    return celsius;
}
#else
bool readTicks(qint64 &idle, qint64 &total) {
    // cpu  user nice system idle iowait irq softirq steal guest guest_nice
    const QStringList fields = readLine("/proc/stat").section('\n', 0, 0).split(' ', Qt::SkipEmptyParts);
    if (fields.size() < 5 || fields[0] != "cpu")
        return false;
    idle = fields[4].toLongLong() + fields.value(5).toLongLong(); // waiting for a disk is idle too
    total = 0;
    for (int i = 1; i < qMin(fields.size(), 9); ++i) // user already includes guest
        total += fields[i].toLongLong();
    return true;
}
#endif
}

HostTemps::HostTemps(const QString &root, QObject *parent) : QObject(parent), m_root(root) {
    m_timer.setInterval(2000);
    connect(&m_timer, &QTimer::timeout, this, &HostTemps::refresh);
    m_timer.start();
    refresh();
}

void HostTemps::refresh() {
    double cpu = qQNaN(), superio = qQNaN(), acpi = qQNaN();
    const QDir root(m_root);
    for (const QString &entry : root.entryList({"hwmon*"}, QDir::Dirs | QDir::System)) {
        const QString dir = root.filePath(entry);
        const QString name = readLine(dir + "/name");
        if (name == "coretemp" || name == "k10temp") {
            // Package id 0 (Intel) or Tctl (AMD) is temp1.
            cpu = readTemp(dir + "/temp1_input");
        } else if (name.startsWith("nct") || name.startsWith("it87") || name.startsWith("it86")) {
            // The Super I/O: prefer a sensor named for the board, else its first one.
            double first = qQNaN();
            for (const QString &input : QDir(dir).entryList({"temp*_input"}, QDir::Files | QDir::System, QDir::Name)) {
                const double t = readTemp(dir + "/" + input);
                if (qIsNaN(t) || t <= 0 || t > 120)
                    continue;
                const QString label = readLine(dir + "/" + QString(input).replace("_input", "_label")).toLower();
                if (label.contains("systin") || label.contains("motherboard") || label.contains("mainboard") || label == "system") {
                    superio = t;
                    break;
                }
                if (qIsNaN(first))
                    first = t;
            }
            if (qIsNaN(superio))
                superio = first;
        } else if (name == "acpitz" && qIsNaN(acpi)) {
            acpi = readTemp(dir + "/temp1_input");
        }
    }
    const double board = qIsNaN(superio) ? acpi : superio;
    const QString source = !qIsNaN(superio) ? "superio" : !qIsNaN(acpi) ? "acpi" : "";
    double load = qQNaN();
    if (m_root == QLatin1String("/sys/class/hwmon")) { // the tests pass a folder of their own
        load = readLoad();
#ifdef Q_OS_WIN
        cpu = readSensorService();
#endif
    }
    auto same = [](double a, double b) { return (qIsNaN(a) && qIsNaN(b)) || a == b; };
    if (same(cpu, m_cpu) && same(board, m_board) && source == m_boardSource && same(load, m_load))
        return;
    m_cpu = cpu;
    m_board = board;
    m_boardSource = source;
    m_load = load;
    emit changed();
}

double HostTemps::readLoad() {
    qint64 idle = 0, total = 0;
    if (!readTicks(idle, total))
        return qQNaN();
    const qint64 idleDelta = idle - m_idle, totalDelta = total - m_total;
    const bool first = m_total == 0;
    m_idle = idle;
    m_total = total;
    if (first || totalDelta <= 0) // a load needs two samples
        return first ? qQNaN() : m_load;
    return qRound(qBound(0.0, 100.0 * (1.0 - double(idleDelta) / double(totalDelta)), 100.0));
}
