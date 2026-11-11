#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/project/Project.h"
#include "powercommscada/project/LogicalPoint.h"
#include <QList>
#include <QSet>
#include <functional>
#include <memory>

namespace powercommscada::project {

enum class RuntimeCatalogPurpose { Realtime, History };
struct RuntimeCatalogSource {
    QString nodeId;
    QString channelId;
    QString bindingId;
    bool enabled = false;
};
struct RuntimeCatalogChannel {
    QString channelKey;
    QString nodeId;
    QString channelId;
    QString name;
    bool archived = false;
};
struct RuntimeCatalogPoint {
    QString pointId;
    QString name;
    QString unit;
    std::optional<SinglePointStateSemantics> stateSemantics;
    QString valueKind = QStringLiteral("unknown");
    QString metadataRevisionId;
    bool metadataUnavailable = true;
    QString sourceStatus = QStringLiteral("archived");
    QList<RuntimeCatalogSource> sources;
    QSet<QString> historySources;
    QString historyRecording = QStringLiteral("unknown");
    // Internal filter keys include former published sources for history browsing.
    QSet<QString> channelKeys;
    QStringList calculationDependencies; // internal current/historical authorization closure
    bool calculated = false;
};
struct RuntimeCatalogSnapshot {
    Project project;
    QList<RuntimeCatalogChannel> channels;
    QList<RuntimeCatalogPoint> points;
    QString nextAfterPointId;
    bool completeChannelSet = false;
};

inline QString runtimeCatalogChannelKey(QStringView nodeId, QStringView channelId);

/// A task owns this facade and every connection it uses. SQL stays in adapters.
class IRuntimeCatalogRepository {
public:
    virtual ~IRuntimeCatalogRepository() = default;
    virtual persistence::DbResult<QList<Project>> projects(QStringView afterProjectId,
                                                          int limit) = 0;
    virtual persistence::DbResult<RuntimeCatalogSnapshot> snapshot(
        QStringView projectId, RuntimeCatalogPurpose purpose) = 0;
    // nullopt: this revision uses the legacy catalog. A partition page retains
    // at most 500 logical points and never decodes complete runtime artifacts.
    virtual persistence::DbResult<std::optional<RuntimeCatalogSnapshot>> partitionPage(
        QStringView, QStringView, QStringView = {}, QStringView = {})
    { return persistence::DbResult<std::optional<RuntimeCatalogSnapshot>>::success(std::nullopt); }
    // Ordered by immutable import provenance. The cursor is the last point ID,
    // whose position is resolved within the same published revision.
    virtual persistence::DbResult<RuntimeCatalogSnapshot> sourcePage(QStringView, QStringView, QStringView = {}, QStringView = {}, QStringView = {}, QStringView = {})
    { return persistence::DbResult<RuntimeCatalogSnapshot>::failure({persistence::DbErrorCode::Unavailable,QStringLiteral("来源顺序暂不可用"),QStringLiteral("SOURCE_ORDER_UNAVAILABLE"),false}); }
    // Index projection may omit display metadata but must preserve IDs, filter
    // fields and authorization dependencies. Backends may use full pages.
    virtual persistence::DbResult<RuntimeCatalogSnapshot> sourceIndexPage(QStringView project, QStringView after, QStringView text = {}, QStringView kind = {}, QStringView channel = {}, QStringView destination = {})
    { return sourcePage(project, after, text, kind, channel, destination); }
    virtual persistence::DbResult<void> verifyBaseline(const Project &project) = 0;
};
} // namespace powercommscada::project

#include <QJsonArray>
#include <QJsonDocument>
namespace powercommscada::project {
inline QString runtimeCatalogChannelKey(QStringView nodeId, QStringView channelId)
{
    return QString::fromLatin1(QJsonDocument(QJsonArray{nodeId.toString(), channelId.toString()})
        .toJson(QJsonDocument::Compact).toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}
}
