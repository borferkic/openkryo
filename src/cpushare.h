#pragma once

// How the Windows sensor service (sensor/openkryo-sensor.cpp) hands the processor's
// temperature to the app: one 64-bit value in shared memory, written and read whole.
// The high 48 bits are GetTickCount64() at the reading, the low 16 tenths of a degree.
#include <cstdint>

namespace CpuShare {
constexpr wchar_t kName[] = L"Global\\OpenKryoCpuTemperature";
constexpr int64_t kStaleMs = 10000;

inline int64_t pack(uint64_t tick, double celsius) {
    return int64_t((tick << 16) | uint16_t(int16_t(celsius * 10 + (celsius < 0 ? -0.5 : 0.5))));
}

// False when nothing was written yet or the service has stopped refreshing it.
inline bool unpack(int64_t value, uint64_t now, double &celsius) {
    const uint64_t tick = uint64_t(value) >> 16;
    if (value == 0 || now < tick || int64_t(now - tick) > kStaleMs)
        return false;
    celsius = int16_t(uint16_t(value & 0xffff)) / 10.0;
    return true;
}
}
