#include "hosttemps.h"

#include <QDir>
#include <QFile>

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
    auto same = [](double a, double b) { return (qIsNaN(a) && qIsNaN(b)) || a == b; };
    if (same(cpu, m_cpu) && same(board, m_board) && source == m_boardSource)
        return;
    m_cpu = cpu;
    m_board = board;
    m_boardSource = source;
    emit changed();
}
