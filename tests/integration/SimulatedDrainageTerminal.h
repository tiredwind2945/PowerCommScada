#pragma once

#include <powercomm/iec104/iec104server.h>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QTimer>

// Loopback cabinet for the single-well acceptance scenario. Its physical inputs
// and motor remain available independently of the SCADA and Forward processes.
class SimulatedDrainageTerminal
{
public:
    explicit SimulatedDrainageTerminal(PowerComm::Iec104::Iec104Server &device)
        : m_device(device)
    {
        m_motor.setSingleShot(true);
        m_motor.setInterval(1200);
        QObject::connect(&m_motor, &QTimer::timeout, &m_motor, [this] {
            if (m_running == m_drive) return;
            m_running = m_drive;
            m_feedbacks.append(event(m_actions.size(), m_running, QStringLiteral("motorContact")));
            report(1002, m_running);
        });
    }

    bool seed()
    {
        for (const auto &input : m_inputs)
            if (!report(input.ioa, input.value)) return false;
        return report(1001, m_drive) && report(1002, m_running) && report(1007, pumpFault())
            && report(1015, waterSummary());
    }

    bool hasInput(const QString &name) const { return name == "pumpFault" || m_inputs.contains(name); }

    bool setInput(const QString &name, bool value)
    {
        if (!hasInput(name) || m_failed) return false;
        const bool wasRemoteAllowed = remoteAllowed();
        const bool wasFaulted = pumpFault();
        const bool wasWet = waterSummary();
        if (name == "pumpFault") {
            // The legacy injection contributes an independent cause to the common fault contact.
            m_otherPumpFault = value;
        } else {
            auto input = m_inputs.find(name);
            if (!report(input->ioa, value)) return false;
            if (input->value == value) return true;
            input->value = value;
        }
        if ((name == "pumpFault" || wasFaulted != pumpFault()) && !report(1007, pumpFault())) return false;
        if (wasWet != waterSummary() && !report(1015, waterSummary())) return false;
        if (wasRemoteAllowed != remoteAllowed()) {
            if (remoteAllowed()) m_device.setTypedCommandMapping(500, 45, 1001, 1, true);
            else m_device.removeTypedCommandMapping(500, 45);
        }
        if (blocked()) return setDrive(false, QStringLiteral("interlock"));
        if (name == "high" && isSet("automatic") && !isSet("remote"))
            return setDrive(value, QStringLiteral("highSwitch"));
        return true;
    }

    void remoteCommand(bool value)
    {
        // Invoked only on an accepted IEC 104 execute by the simulated device.
        if (remoteAllowed()) setDrive(value, QStringLiteral("remoteExecute"));
    }

    QJsonObject status() const
    {
        QJsonObject result{{"running", m_running}, {"drive", m_drive}, {"waterSummary", waterSummary()},
                           {"pumpFault", pumpFault()}, {"otherPumpFault", m_otherPumpFault},
                           {"actions", m_actions}, {"feedbacks", m_feedbacks}, {"failed", m_failed}};
        for (auto i = m_inputs.cbegin(); i != m_inputs.cend(); ++i)
            result.insert(i.key(), i->value);
        return result;
    }

private:
    struct Input { int ioa; bool value; };
    PowerComm::Iec104::Iec104Server &m_device;
    QMap<QString, Input> m_inputs{{"high", {1008, false}}, {"wet", {1013, false}},
        {"probeFault", {1014, false}}, {"automatic", {1016, true}}, {"remote", {1005, false}},
        {"maintenance", {1006, false}}, {"motorPowerFault", {1017, false}}, {"controlCircuitFault", {1018, false}}};
    QTimer m_motor;
    bool m_otherPumpFault = false;
    bool m_drive = false;
    bool m_running = false;
    bool m_failed = false;
    QJsonArray m_actions, m_feedbacks;

    bool isSet(const QString &name) const { return m_inputs.value(name).value; }
    bool waterSummary() const { return isSet("high") || isSet("wet"); }
    bool pumpFault() const { return m_otherPumpFault || isSet("motorPowerFault") || isSet("controlCircuitFault"); }
    bool blocked() const { return isSet("maintenance") || pumpFault(); }
    bool remoteAllowed() const { return isSet("remote") && !blocked(); }

    bool report(int ioa, bool value)
    {
        PowerComm::Iec104::DataUpdate update;
        update.ioa = ioa;
        update.typeId = 1;
        update.value = value;
        if (!m_device.requestPointUpdate(update)) m_failed = true;
        return !m_failed;
    }

    static QJsonObject event(qsizetype sequence, bool value, const QString &source)
    {
        return {{"sequence", int(sequence)}, {"running", value}, {"source", source},
                {"atUtc", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
    }

    bool setDrive(bool value, const QString &source)
    {
        if (m_drive == value) return true;
        // Stop the acceptance run on overflow instead of discarding evidence.
        if (m_actions.size() >= 64) { m_failed = true; return false; }
        if (!report(1001, value)) return false;
        m_drive = value;
        m_actions.append(event(m_actions.size() + 1, value, source));
        m_motor.start();
        return true;
    }
};
