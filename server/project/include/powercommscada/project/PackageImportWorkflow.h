#pragma once

#include "powercommscada/project/PackageManifest.h"

#include <QSet>

namespace powercommscada::project {

enum class PackageImportState
{
    Uploaded,
    Validated,
    Staged,
    Committing,
    DataImportedPendingActivation,
    Rejected,
    Cancelled,
};

class PackageImportWorkflow
{
public:
    PackageImportWorkflow(QString importJobId, QString packageId);

    QString importJobId() const { return m_importJobId; }
    QString packageId() const { return m_packageId; }
    PackageImportState state() const { return m_state; }
    QByteArray stagedContentSha256() const { return m_stagedContentSha256; }

    bool acceptValidation(const PackageValidationReport &report,
                          const QSet<QString> &confirmedOptionalParticipants,
                          QString *error = nullptr);
    bool markStaged(QByteArrayView stagedContentSha256, QString *error = nullptr);
    bool beginCommit(QString *error = nullptr);
    bool finishCommit(QString *error = nullptr);
    bool cancel(QString *error = nullptr);

private:
    static bool fail(QString message, QString *error);

    QString m_importJobId;
    QString m_packageId;
    PackageImportState m_state = PackageImportState::Uploaded;
    QByteArray m_stagedContentSha256;
};

}  // namespace powercommscada::project
