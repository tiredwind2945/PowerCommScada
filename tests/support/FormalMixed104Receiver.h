#pragma once

// Test-only observer for the formal mixed acquisition fixtures.
// It observes the IEC 104 wire output; it never reads a product point store.
#include "FormalRestartTiming.h"
#include <powercomm/iec104/iec104client.h>
#include <QBitArray>
#include <QElapsedTimer>
#include <QString>

class FormalMixed104Receiver final {
public:
    static constexpr int Channels = 79;
    static constexpr int SinglePerChannel = 1246;
    static constexpr int AnalogPerChannel = 890;
    static constexpr int PointsPerChannel = SinglePerChannel + AnalogPerChannel;
    static constexpr int PointCount = Channels * PointsPerChannel;

    explicit FormalMixed104Receiver(int channels = Channels, int singlePerChannel = SinglePerChannel,
                                    int analogPerChannel = AnalogPerChannel)
        : m_channels(channels), m_singlePerChannel(singlePerChannel),
          m_pointsPerChannel(singlePerChannel + analogPerChannel),
          m_pointCount(channels * m_pointsPerChannel), m_seen(m_pointCount, false) {
        using Client = PowerComm::Iec104::Iec104Client;
        m_client.setAsduAddr(1);
        m_client.setAutoReconnect(false);
        if (!formal_restart_timing::path().isEmpty()) {
            QObject::connect(&m_client,&Client::frameReceived,&m_client,[this](const QByteArray &frame) {
                // Complete IEC104 APDU. C_IC_NA_1 ACT_CON on a loopback connection.
                if (frame.size()<16 || quint8(frame[0])!=0x68 || quint8(frame[2])&1
                    || quint8(frame[6])!=100 || (quint8(frame[8])&0x3f)!=7) return;
                formal_restart_timing::record("gi_act_con",{{"attempt",m_attempt},{"negative",bool(quint8(frame[8])&0x40)}});
            });
        }
        QObject::connect(&m_client, &Client::pointSampleReceived, &m_client,
            [this](const PowerComm::Iec104::PointSample &sample) { accept(sample); });
        QObject::connect(&m_client, &Client::generalInterrogationFinished, &m_client,
            [this](quint64 request, const PowerComm::Error &error) {
                if (!m_pending || request != m_request) return;
                m_pending = false;
                m_finished = true;
                m_negative = error.code == PowerComm::ErrorCode::ProtocolError
                    && error.message == QStringLiteral("总召被对端否定") && m_seenCount == 0;
                if (error) fail(QStringLiteral("general interrogation failed: ") + error.message);
                if (m_seenCount != m_pointCount)
                    fail(QStringLiteral("GI delivered %1 / %2 unique points").arg(m_seenCount).arg(m_pointCount));
                if (!formal_restart_timing::path().isEmpty()) formal_restart_timing::record("gi_finished",
                    {{"attempt",m_attempt},{"negative",m_negative},{"unique",m_seenCount},
                     {"samples",qint64(m_samples)},{"errors",qint64(m_failures)},{"passed",passed()}});
            });
        QObject::connect(&m_client, &Client::stateChanged, &m_client, [this](Client::ConnState state) {
            if (state == Client::Disconnected && m_pending) {
                m_pending = false;
                m_finished = true;
                fail(QStringLiteral("receiver disconnected during GI"));
            }
        });
    }

    FormalMixed104Receiver(const FormalMixed104Receiver &) = delete;
    FormalMixed104Receiver &operator=(const FormalMixed104Receiver &) = delete;

    void connectTo(quint16 port) { m_client.connectTo(QStringLiteral("127.0.0.1"), port); }
    void disconnect() { m_client.disconnect(); }
    bool isConnected() const { return m_client.isConnected(); }
    bool beginGi() {
        if (!isConnected() || m_pending) return false;
        m_seen.fill(false);m_seenCount=0;m_samples=0;m_failures=0;m_failure.clear();
        m_finished=false;m_pending=true;m_negative=false;m_elapsed.start();
        ++m_attempt;
        if (!formal_restart_timing::path().isEmpty()) formal_restart_timing::record("gi_sent",{{"attempt",m_attempt}});
        m_request=m_client.requestGeneralInterrogation();
        if (!m_request) {m_pending=false;m_finished=true;fail(QStringLiteral("GI request rejected"));return false;}
        return true;
    }
    bool finished() const { return m_finished; }
    bool negativeConfirmation() const { return m_finished && m_negative; }
    bool passed() const { return m_finished && m_failures == 0 && m_seenCount == m_pointCount; }
    int uniquePoints() const { return m_seenCount; }
    quint64 samples() const { return m_samples; }
    quint64 failures() const { return m_failures; }
    qint64 elapsedMs() const { return m_elapsed.isValid() ? m_elapsed.elapsed() : 0; }
    QString diagnostic() const {
        return QStringLiteral("%1; unique=%2/%3 samples=%4 errors=%5 elapsedMs=%6")
            .arg(m_failure.isEmpty()?QStringLiteral("none"):m_failure).arg(m_seenCount).arg(m_pointCount)
            .arg(m_samples).arg(m_failures).arg(elapsedMs());
    }

private:
    void fail(const QString &reason) { ++m_failures;if(m_failure.isEmpty())m_failure=reason; }
    void accept(const PowerComm::Iec104::PointSample &sample) {
        if (!m_pending || sample.causeOfTransmission != 20) return;
        ++m_samples;
        if (sample.ioa < 1 || sample.ioa > m_pointCount) {fail(QStringLiteral("out-of-range IOA %1").arg(sample.ioa));return;}
        const int output = int(sample.ioa) - 1;
        if (m_seen.testBit(output)) {fail(QStringLiteral("duplicate IOA %1").arg(sample.ioa));return;}
        m_seen.setBit(output);++m_seenCount;
        if (m_seenCount==1 || m_seenCount==m_pointCount)
            if (!formal_restart_timing::path().isEmpty()) formal_restart_timing::record("gi_received",
                {{"attempt",m_attempt},{"unique",m_seenCount}});
        const int channel=output/m_pointsPerChannel, offset=output%m_pointsPerChannel;
        const int original=offset*m_channels+channel;
        const bool analog=offset>=m_singlePerChannel;
        const bool header=sample.commonAddress==1 && !sample.negative && !sample.test
            && sample.qualityPresent && sample.quality==0
            && sample.timestamp.kind==PowerComm::Iec104::TimestampKind::None;
        const bool value=analog
            ? sample.typeId==13 && sample.value.toDouble()==double(10+original%100)
            : sample.typeId==1 && sample.value.toBool()==(original%2==0);
        if (!header || !value) fail(QStringLiteral("invalid GI sample at IOA %1, TI %2").arg(sample.ioa).arg(sample.typeId));
    }

    PowerComm::Iec104::Iec104Client m_client;
    const int m_channels, m_singlePerChannel, m_pointsPerChannel, m_pointCount;
    QBitArray m_seen; // One bit per expected point, independent of point names.
    QElapsedTimer m_elapsed;
    quint64 m_request=0, m_samples=0, m_failures=0;
    int m_seenCount=0, m_attempt=0;
    bool m_pending=false, m_finished=false, m_negative=false;
    QString m_failure;
};
