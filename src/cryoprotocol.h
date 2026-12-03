#pragma once

#include <QByteArray>
#include <QString>
#include <QtGlobal>

// The Cryo Controller's serial protocol, as read from Intel's service
// (IntelCryoCooling.Controller.dll) and checked against a real Gen II board.
// Both directions are 8 bytes: 0xAA, op (+127 in a reply), four data bytes,
// then a CRC16/XMODEM of the first six, little-endian.
namespace CryoProtocol {

enum Op : quint8 {
    Heartbeat = 0, // replies with the status register
    TecTemp = 1,
    Humidity = 2,
    DewPoint = 3,
    SetPointOffset = 4,
    HwVersion = 9,
    FwVersion = 10,
    BoardTemp = 31,
    TecVoltage = 35,
    TecCurrent = 36,
    FanRpm = 43,
    PumpRpm = 44,
    // Writes, as juvgrfunex/cryo-cooler-controller (MIT) uses them.
    SetSetPointOffset = 0x14, // f32, degrees relative to the dew point
    SetP = 0x15,
    SetI = 0x16,
    SetD = 0x17,
    TecDisable = 0x18,        // byte 0: 0 turns the TEC on, 1 turns it off
    ResetBoard = 0x1E,
    SetPumpPwm = 38,          // u32, percent (Intel runs the pump at 80)
    SetFanPwm = 39,           // u32, percent (Intel: 40 calm, 70 under load)
};

QByteArray floatPayload(float value);

// Bit positions in the status register the heartbeat returns.
enum Flag : int {
    BoardInitCompleted = 0,
    PowerSupplyDetected,
    ThermistorInRange,
    HumiditySensorInRange,
    LastRxOk,
    LastRxBadCrc,
    LastRxIncomplete,
    FailsafeActive,
    PidConstantsLoaded,
    PidValuesRejected,
    SetPointOutOfRange,
    DefaultSetPointLoaded,
    PidRunning,
    OvercurrentTriggered,
    BoardTempInRange,
    TecConnectionOk,
    LowPowerEnabled,
    TempModeNtc,
    FanControlOk,
    PumpControlOk,
    PsuConnectorsOk,
    FlagCount,
};

constexpr int FrameSize = 8;
constexpr quint8 StartByte = 0xAA;
constexpr int ReplyOpOffset = 127;

quint16 crc16(const QByteArray &data);
QByteArray buildRequest(quint8 op, const QByteArray &payload = QByteArray());

struct Reply {
    bool ok = false;
    QString error; // why the frame was refused, for the log; empty when ok
    QByteArray data; // the four data bytes
};
Reply parseReply(quint8 op, const QByteArray &frame);

float asFloat(const QByteArray &data);
quint32 asUint(const QByteArray &data);

bool hasFlag(quint32 registerValue, Flag flag);
// A stable English identifier such as "TecConnectionOk", for logs and JSON.
QString flagId(Flag flag);

} // namespace CryoProtocol
