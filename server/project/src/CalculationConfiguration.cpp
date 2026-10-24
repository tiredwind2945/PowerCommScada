#include "powercommscada/project/CalculationConfiguration.h"
#include <QCryptographicHash>
#include <QRegularExpression>
#include <QJsonDocument>
#include <limits>

namespace powercommscada::project {
namespace {
bool id(QStringView value) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return pattern.matchView(value).hasMatch();
}
}
bool isCalculationIdentifier(QStringView value) { return id(value); }
QJsonObject calculationConfigurationToJson(const CalculationConfiguration &config) {
    return QJsonDocument::fromJson(encodeCalculationConfiguration(config)).object();
}
bool validateCalculationConfigurationRecord(const CalculationConfigurationRecord &record, QString *error) {
    CalculationConfiguration config;
    const bool valid = record.rowVersion > 0 && record.rowVersion < std::numeric_limits<quint64>::max()
        && decodeCalculationConfiguration(record.configurationJson, &config)
        && config.projectId == record.projectId && config.revisionId == record.revisionId
        && record.sha256 == QCryptographicHash::hash(record.configurationJson, QCryptographicHash::Sha256);
    if (error) *error = valid ? QString{} : QStringLiteral("计算配置记录无效");
    return valid;
}
bool validateCalculationOperationRecord(const CalculationOperationRecord &record, QString *error) {
    const bool valid = id(record.projectId) && id(record.revisionId) && id(record.operationId) && id(record.actorUserId)
        && record.requestSha256.size() == 32 && record.contentSha256.size() == 32
        && record.configurationRowVersion > 0 && record.configurationRowVersion < std::numeric_limits<quint64>::max()
        && record.revisionRowVersion > 0 && record.revisionRowVersion < std::numeric_limits<quint64>::max()
        && record.createdAtUtc.isValid() && record.createdAtUtc.timeSpec() == Qt::UTC;
    if (error) *error = valid ? QString{} : QStringLiteral("计算操作回执无效");
    return valid;
}
}
