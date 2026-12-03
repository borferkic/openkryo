#pragma once

#include <QObject>
#include <QTimer>

// The PC's own temperatures, from Linux hwmon: the CPU package (coretemp) and the
// motherboard (its Super I/O chip, or the ACPI thermal zone when no driver is loaded).
class HostTemps : public QObject {
    Q_OBJECT
    Q_PROPERTY(double cpuTemp READ cpuTemp NOTIFY changed)
    Q_PROPERTY(double boardTemp READ boardTemp NOTIFY changed)
    // "superio", "acpi" or "" when nothing reports the board.
    Q_PROPERTY(QString boardSource READ boardSource NOTIFY changed)
public:
    explicit HostTemps(const QString &root = QStringLiteral("/sys/class/hwmon"), QObject *parent = nullptr);

    double cpuTemp() const { return m_cpu; }
    double boardTemp() const { return m_board; }
    QString boardSource() const { return m_boardSource; }
    void refresh();

signals:
    void changed();

private:
    QString m_root;
    QTimer m_timer;
    double m_cpu = qQNaN();
    double m_board = qQNaN();
    QString m_boardSource;
};
