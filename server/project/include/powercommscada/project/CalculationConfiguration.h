#pragma once
#include "powercommscada/rules/Calculation.h"
#include "powercommscada/identity/audit/AuditContext.h"
#include <QDateTime>

namespace powercommscada::project {
struct PublishedDerivedArtifact {
    QString projectId,revisionId,nodeId,publicationId,actorUserId;
    QByteArray modelJson;
};

using CalculationConfiguration = rules::CalculationConfiguration;
inline constexpr qsizetype MaximumCalculationConfigurationBytes = rules::Calculations::MaximumConfigurationBytes;
struct CalculationConfigurationRecord {
    QString projectId, revisionId;
    quint64 rowVersion = 0;
    QByteArray configurationJson, sha256;
    identity::audit::AuditContext auditContext;
};
struct CalculationSaveResult {
    QString projectId, revisionId, operationId;
    quint64 configurationRowVersion = 0, revisionRowVersion = 0;
    QByteArray contentSha256;
    bool replayed = false;
};
struct CalculationOperationRecord {
    QString projectId, revisionId, operationId, actorUserId;
    QByteArray requestSha256, contentSha256;
    quint64 configurationRowVersion = 0, revisionRowVersion = 0;
    QDateTime createdAtUtc;
};
inline bool decodeCalculationConfiguration(QByteArrayView bytes, CalculationConfiguration *out, QString *error = nullptr) {
    return rules::Calculations::decode(bytes, out, error);
}
inline QByteArray encodeCalculationConfiguration(const CalculationConfiguration &config) {
    return rules::Calculations::encode(config);
}
bool validateCalculationConfigurationRecord(const CalculationConfigurationRecord &, QString *error = nullptr);
bool validateCalculationOperationRecord(const CalculationOperationRecord &, QString *error = nullptr);
bool isCalculationIdentifier(QStringView);
QJsonObject calculationConfigurationToJson(const CalculationConfiguration &);
} // namespace powercommscada::project
