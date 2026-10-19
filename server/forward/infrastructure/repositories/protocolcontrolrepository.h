#pragma once
#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <memory>
#include <optional>
namespace PowerCommForwarder::Infrastructure {
enum class ProtocolControlState { SelectIntent, Selected, ExecuteIntent, ProtocolCompleted, Rejected, ResultUnknown };
struct ProtocolControlIntent {
    QString projectId, commandId, targetKey;
    QDateTime deadline;
    QJsonObject command;
};
struct ProtocolControlRecord {
    ProtocolControlIntent intent;
    ProtocolControlState state = ProtocolControlState::SelectIntent;
    quint64 version = 0, selectionRequestId = 0;
    QString reason;
};
enum class ProtocolJournalOutcome { Applied, Existing, Conflict, Invalid, Unavailable };
struct ProtocolJournalResult {
    ProtocolJournalOutcome outcome = ProtocolJournalOutcome::Unavailable;
    std::optional<ProtocolControlRecord> record;
    bool dispatchAllowed = false;
};
// Owned by one worker thread, including destruction. Never calls a protocol or authorizer.
class ProtocolControlRepository final {
public:
    explicit ProtocolControlRepository(QString path);
    ~ProtocolControlRepository();
    ProtocolControlRepository(const ProtocolControlRepository &) = delete;
    ProtocolControlRepository &operator=(const ProtocolControlRepository &) = delete;
    bool initializeAndRecover();
    ProtocolJournalResult beginSelect(const ProtocolControlIntent &intent);
    ProtocolJournalResult selected(QStringView project, QStringView command, quint64 version, quint64 requestId);
    ProtocolJournalResult beginExecute(QStringView project, QStringView command, quint64 version);
    ProtocolJournalResult finish(QStringView project, QStringView command, quint64 version,
                                ProtocolControlState state, QString reason);
    ProtocolJournalResult find(QStringView project, QStringView command);
    bool expire(const QDateTime &now);
    bool backup(const QString &destination);
private:
    struct Impl;
    std::unique_ptr<Impl> d;
    ProtocolJournalResult change(QStringView project, QStringView command, quint64 version,
        ProtocolControlState state, QString reason, quint64 requestId = 0);
};
}
