#pragma once
#include <powercomm/forwardwire/RecoveryObservation.h>

namespace PowerCommForwarder::Scada {

// One connection, one active stream. This only schedules the next SQLite read.
// It never holds a receipt, a page or a database transaction while waiting.
class ObservationReplayPacer {
    static constexpr qint64 Group = PowerComm::ForwardWire::Recovery::MaximumGroupRecords;
    static constexpr qint64 Quantum = 2 * PowerComm::ForwardWire::Recovery::MaximumBatchRecords;
    static constexpr int InitialInterval = 250;
    static constexpr int MinimumInterval = 220;
    static constexpr int Step = 15;
    static constexpr int SamplePeriod = 4000;
public:
    bool active() const { return m_active; }
    int intervalMilliseconds() const { return m_active ? m_interval : 0; }
    bool needsSample(qint64 now, qint64 age) const {
        return m_active || (age >= 200 && now >= m_retryAfter);
    }
    void observe(qint64 now, qint64 age, qint64 unsent, qint64 unconfirmed, bool headroom) {
        // Hysteresis keeps normal online traffic and short bursts unpaced.
        if (!headroom || unsent <= 4 * Group) {
            m_active = false;
            return;
        }
        if (!m_active) {
            if (unsent < 32 * Group || !needsSample(now, age)) return;
            m_active = true;
            m_interval = InitialInterval;
            m_window = now;
            m_rows = 0;
            m_slowDrain = false;
            beginSample(now, unconfirmed);
            return;
        }
        ++m_receipts;
        if (age >= InitialInterval) ++m_slowReceipts;
        if (age >= 2 * InitialInterval) {
            m_stall = true;
            m_interval = InitialInterval;
        }
        if (now - m_sample < SamplePeriod) return;

        // Track the verified cumulative ACK relative to the moving durable
        // producer tail. Frames sent but not yet committed are still debt.
        const auto progress = m_initial - unconfirmed;
        const bool pressured = m_stall || 4 * m_slowReceipts >= m_receipts;
        if (progress < Group) {
            // A single blocked COMMIT is not a reason to dump the full
            // transport window on an already busy server. A second poor
            // sample (or a fast server with rising input) takes precedence.
            if (!pressured || m_slowDrain) {
                m_active = false;
                m_retryAfter = now + 15000;
                return;
            }
        } else if (!pressured && m_receipts >= 8) {
            m_interval = qMax(MinimumInterval, m_interval - Step);
        }
        if (pressured) m_interval = InitialInterval;
        m_slowDrain = progress < Group;
        beginSample(now, unconfirmed);
    }
    void readStarted(qint64 now) {
        // Include the first SQLite read in the window instead of adding its
        // latency to every interval. Do not bank time across stalls.
        if (m_active && (!m_rows || now - m_window >= m_interval)) {
            m_window = now;
            m_rows = 0;
        }
    }
    void sent(qint64 now, qsizetype rows) {
        if (!m_active) return;
        if (now - m_window >= m_interval) {
            // No accumulated credit after slow receipts or a busy event loop.
            m_window = now;
            m_rows = 0;
        }
        m_rows += rows;
    }
    int waitMilliseconds(qint64 now) const {
        if (!m_active || m_rows < Quantum) return 0;
        return int(qMax(qint64(0), m_window + m_interval - now));
    }
private:
    void beginSample(qint64 now, qint64 unconfirmed) {
        m_initial = unconfirmed;
        m_sample = now;
        m_receipts = m_slowReceipts = 0;
        m_stall = false;
    }
    bool m_active = false;
    bool m_stall = false, m_slowDrain = false;
    int m_interval = InitialInterval, m_receipts = 0, m_slowReceipts = 0;
    qint64 m_retryAfter = 0, m_window = 0, m_rows = 0;
    qint64 m_sample = 0, m_initial = 0;
};
}
