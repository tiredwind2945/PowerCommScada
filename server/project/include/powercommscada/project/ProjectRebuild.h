#pragma once

#include <QJsonObject>
#include <QString>
#include <optional>

namespace powercommscada::project {

struct ProjectRebuildRequest {
    QString projectId;
    QString operationId;
    QString activeRevisionId;
    quint64 projectRowVersion = 0;

    static bool isIdentifier(const QString &value);
    static std::optional<ProjectRebuildRequest> parse(const QJsonObject &object);
    QJsonObject toJson() const;
};

struct ProjectRebuildActor {
    QString userId;
    QString sessionId;
    quint64 authzVersion = 0;
};

inline bool ProjectRebuildRequest::isIdentifier(const QString &value)
{
    if (value.isEmpty() || value.size() > 64) return false;
    const auto asciiAlphanumeric = [](QChar ch) {
        const auto value = ch.unicode();
        return (value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z')
            || (value >= '0' && value <= '9');
    };
    if (!asciiAlphanumeric(value.front())) return false;
    for (const auto ch : value) {
        if (!asciiAlphanumeric(ch) && ch != u'.' && ch != u'_' && ch != u':' && ch != u'-')
            return false;
    }
    return true;
}

inline std::optional<ProjectRebuildRequest> ProjectRebuildRequest::parse(const QJsonObject &object)
{
    if (object.size() != 6 || object.value("schemaVersion") != QStringLiteral("1")
        || object.value("confirmation") != QStringLiteral("重建工程"))
        return std::nullopt;
    const auto expectedRevision = object.value("expectedActiveRevisionId");
    const auto version = object.value("expectedProjectRowVersion").toString();
    bool validVersion = false;
    const auto rowVersion = version.toULongLong(&validVersion);
    ProjectRebuildRequest result{object.value("projectId").toString(),
        object.value("operationId").toString(), expectedRevision.toString(), rowVersion};
    if (!isIdentifier(result.projectId) || !isIdentifier(result.operationId)
        || (!expectedRevision.isNull() && !isIdentifier(result.activeRevisionId))
        || !validVersion || !rowVersion || version != QString::number(rowVersion))
        return std::nullopt;
    return result;
}

inline QJsonObject ProjectRebuildRequest::toJson() const
{
    return {{"schemaVersion","1"}, {"confirmation",QStringLiteral("重建工程")},
        {"projectId",projectId}, {"operationId",operationId},
        {"expectedProjectRowVersion",QString::number(projectRowVersion)},
        {"expectedActiveRevisionId",activeRevisionId.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(activeRevisionId)}};
}

} // namespace powercommscada::project
