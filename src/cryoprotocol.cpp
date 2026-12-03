#include "cryoprotocol.h"

#include <QtEndian>
#include <cstring>

namespace CryoProtocol {

quint16 crc16(const QByteArray &data) {
    quint16 crc = 0;
    for (const char c : data) {
        crc ^= static_cast<quint16>(static_cast<quint8>(c)) << 8;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc & 0x8000) ? static_cast<quint16>((crc << 1) ^ 0x1021) : static_cast<quint16>(crc << 1);
    }
    return crc;
}

QByteArray buildRequest(quint8 op, const QByteArray &payload) {
    QByteArray frame;
    frame.append(static_cast<char>(StartByte));
    frame.append(static_cast<char>(op));
    frame.append(payload.left(4).leftJustified(4, '\0'));
    char crc[2];
    qToLittleEndian<quint16>(crc16(frame), crc);
    frame.append(crc, 2);
    return frame;
}

Reply parseReply(quint8 op, const QByteArray &frame) {
    Reply reply;
    if (frame.size() != FrameSize) {
        reply.error = QStringLiteral("reply is %1 bytes, expected 8").arg(frame.size());
        return reply;
    }
    if (static_cast<quint8>(frame[0]) != StartByte) {
        reply.error = QStringLiteral("reply does not start with 0xAA");
        return reply;
    }
    if (static_cast<quint8>(frame[1]) != op + ReplyOpOffset) {
        reply.error = QStringLiteral("reply answers another op code");
        return reply;
    }
    const quint16 sent = qFromLittleEndian<quint16>(frame.constData() + 6);
    if (sent != crc16(frame.left(6))) {
        reply.error = QStringLiteral("reply fails its CRC");
        return reply;
    }
    reply.ok = true;
    reply.data = frame.mid(2, 4);
    return reply;
}

float asFloat(const QByteArray &data) {
    if (data.size() < 4)
        return 0.0f;
    const quint32 bits = qFromLittleEndian<quint32>(data.constData());
    float value;
    static_assert(sizeof(value) == sizeof(bits), "float is 32 bits");
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

quint32 asUint(const QByteArray &data) {
    return data.size() < 4 ? 0 : qFromLittleEndian<quint32>(data.constData());
}

bool hasFlag(quint32 registerValue, Flag flag) {
    return flag >= 0 && flag < FlagCount && ((registerValue >> flag) & 1u);
}

QString flagId(Flag flag) {
    static const char *const ids[FlagCount] = {
        "BoardInitCompleted", "PowerSupplyDetected", "ThermistorInRange", "HumiditySensorInRange",
        "LastRxOk", "LastRxBadCrc", "LastRxIncomplete", "FailsafeActive", "PidConstantsLoaded",
        "PidValuesRejected", "SetPointOutOfRange", "DefaultSetPointLoaded", "PidRunning",
        "OvercurrentTriggered", "BoardTempInRange", "TecConnectionOk", "LowPowerEnabled",
        "TempModeNtc", "FanControlOk", "PumpControlOk", "PsuConnectorsOk",
    };
    return flag >= 0 && flag < FlagCount ? QString::fromLatin1(ids[flag]) : QString();
}

} // namespace CryoProtocol

QByteArray CryoProtocol::floatPayload(float value) {
    quint32 bits;
    static_assert(sizeof bits == sizeof value);
    std::memcpy(&bits, &value, sizeof bits);
    QByteArray out(4, 0);
    for (int i = 0; i < 4; ++i)
        out[i] = char((bits >> (8 * i)) & 0xFF);
    return out;
}
