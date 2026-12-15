#pragma once

#include "powercommscada/control/IControlRepository.h"
#include <memory>

namespace PowerCommForwarder::Infrastructure {

// Local-only SQLite journal. Construct, open and destroy on the owning control
// worker. The published snapshot is supplied by the configuration owner; this
// journal cannot publish or edit it. A new snapshot requires a fresh instance.
class LocalControlRepository final : public powercommscada::control::IControlRepository {
public:
    LocalControlRepository(QString path, powercommscada::control::ControlTargetSet published);
    ~LocalControlRepository() override;
    bool openAndRecover(const QDateTime &nowUtc);
    // Inspect an existing journal through a read-only SQLite connection. No
    // creation, schema changes, recovery transitions or ownership-lock writes.
    bool openForArchiveRead();
    // Exclusive, archive-only writer: never reconciles existing evidence.
    bool openForArchiveMerge();

    powercommscada::persistence::DbResult<std::optional<powercommscada::control::ControlTargetSet>>
    findTargets(QStringView project, QStringView revision) override;
    powercommscada::persistence::DbResult<std::optional<powercommscada::control::ControlTargetSet>>
    findPublishedTargets(QStringView project) override;
    powercommscada::persistence::DbResult<powercommscada::control::ControlTargetSet>
    saveDraft(const powercommscada::control::ControlTargetSet &, quint64, quint64, QStringView,
        QStringView, std::function<bool()>) override;

    using Command = powercommscada::control::ControlCommand;
    template<typename T> using Result = powercommscada::persistence::DbResult<T>;
    Result<std::optional<Command>> findCommand(QStringView project, QStringView id) override;
    Result<std::optional<Command>> findByIdempotency(QStringView project, QStringView actor, QStringView key) override;
    Result<QVector<Command>> listCommands(QStringView project, int limit = 50) override;
    Result<QVector<Command>> pendingFeedback(QStringView project = {}) override;
    Result<Command> createCommand(const Command &, int maximumPending, std::function<bool()> authorize) override;
    Result<Command> transitionCommand(const Command &, quint64 expectedVersion, std::function<bool()> authorize) override;
    struct RecoveryPreview {
        QByteArray sha256; // Full canonical archive bytes; bind reviewed restore to it.
        quint64 commands=0, unknownInterlocks=0;
    };
    Result<QByteArray> exportRecoveryArchive(QStringView actorId,std::function<bool()> authorize);
    Result<RecoveryPreview> previewRecoveryArchive(QByteArrayView archive,std::function<bool()> authorize);
    // Append-only merge on an idle journal. Existing newer evidence remains intact.
    // Transferred commands are always historical, including uncertain interlocks.
    Result<quint64> mergeRecoveryArchive(QByteArrayView archive,QByteArrayView expectedSha256,
        QStringView actorId,const QDateTime &nowUtc,std::function<bool()> authorize);
    Result<quint64> reconcileInterrupted(const QDateTime &nowUtc) override;

private:
    bool openWritable(bool archiveOnly,const QDateTime &nowUtc);
    struct Impl;
    std::unique_ptr<Impl> d;
};
}
