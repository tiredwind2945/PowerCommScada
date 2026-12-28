#pragma once
#include "powercommscada/identity/audit/AuditContext.h"
#include "powercommscada/equipment/RuntimeStatisticsConfig.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QDateTime>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonValue>
#include <QString>
#include <QStringView>
#include <QStringList>
#include <QVector>
#include <optional>

namespace powercommscada::equipment {

inline constexpr qsizetype MaximumEquipmentDirectoryBytes = 2 * 1024 * 1024;
inline constexpr qsizetype MaximumEquipmentDirectoryNodes = 2000;
inline constexpr qsizetype MaximumEquipmentDirectoryRelations = 10000;
inline constexpr qsizetype MaximumEquipmentAttributes = 128;
inline constexpr qsizetype MaximumEquipmentSlots = 128;
inline constexpr qsizetype MaximumPrimaryNodes = 512;
inline constexpr qsizetype MaximumPrimaryDevices = 512;
inline constexpr qsizetype MaximumWiringSchemes = 64;
inline constexpr qsizetype MaximumWiringBays = 256;
inline constexpr int MaximumEquipmentAreaDepth = 8;

enum class AreaType { General, VoltageLevel, Bay, Building, Floor, Room };
enum class AttributeType { Boolean, Int64, Decimal, Text, Enumeration, Date, DateTime };
enum class PointSemantic { SinglePoint, DoublePoint, Analog, Counter, Enumeration, Text };
enum class ConfigurationStatus { Pending, Ready };

struct Station
{
    QString stationId;
    QString name;
    QString code;
    QString description;
};

struct Area
{
    QString areaId;
    QString stationId;
    QString parentAreaId;
    AreaType type = AreaType::General;
    QString name;
    QString code;
    QString description;
    int sortOrder = 0;
};

struct EnumOption { QString key; QString label; };

struct AttributeDefinition
{
    QString attributeId;
    QString name;
    AttributeType type = AttributeType::Text;
    QString unit;
    bool required = false;
    std::optional<int> precision;
    std::optional<QString> minimum;
    std::optional<QString> maximum;
    std::optional<int> maxLength;
    QVector<EnumOption> enumOptions;
};

/// Only bool uses a JSON boolean. Other types use exact, validated strings.
/// Absence is represented by no entry, distinct from zero or an empty string.
struct AttributeValue { QString attributeId; QJsonValue value; };

struct PointSlot
{
    QString slotId;
    QString name;
    QVector<PointSemantic> allowedPointTypes;
    QString unit;
    bool required = false;
};

struct PointBinding {
    QString bindingId;
    QString slotId;
    QString pointId;
    QString reportedName;
};

struct AuxiliarySignal
{
    QString role;
    QString slotId;
    std::optional<bool> activeValue;
};

struct AuxiliaryMonitoring
{
    QString profileId;
    QString controllerEquipmentId;
    QString circuit;
    QString zoneAreaId;
    QString externalSystemId;
    QString externalObjectId;
    QStringList relatedEquipmentIds;
    QVector<AuxiliarySignal> signalBindings;
};

/// A manually selected instance in a built-in auxiliary scene. The device
/// owns the association, which grants no access to points or other devices.
struct AuxiliarySpatial
{
    QString stationId;
    QString sceneId;
    QString sceneVersion;
    QString modelSha256;
    QString instanceId;
};

struct CardTemplateRole
{
    QString roleId;
    QString slotId;
    std::optional<bool> activeValue;
};

/// Pinned built-in definition; local slot identities survive renames/upgrades.
struct CardTemplateInstance
{
    QString templateId;
    int version = 1;
    QVector<CardTemplateRole> roles;
};

struct Equipment
{
    QString equipmentId;
    QString stationId;
    QString areaId;
    QString name;
    QString category;
    QString code;
    QString description;
    ConfigurationStatus configurationStatus = ConfigurationStatus::Pending;
    QVector<AttributeDefinition> attributeDefinitions;
    QVector<AttributeValue> attributeValues;
    QVector<PointSlot> pointSlots;
    QVector<PointBinding> pointBindings;
    std::optional<AuxiliaryMonitoring> auxiliaryMonitoring;
    std::optional<CardTemplateInstance> cardTemplate;
    std::optional<QJsonObject> projectTemplate;
    std::optional<RuntimeStatisticsConfig> runtimeStatistics;
    std::optional<AuxiliarySpatial> auxiliarySpatial;
};

/// Electrical node IDs are directory-local and distinct from acquisition node IDs.
struct PrimaryNode
{
    QString nodeId;
    QString stationId;
    QString name;
    QString kind;
    int voltageV = 0;
};

/// The stable ID is local to its equipment. An empty nodeId denotes an open end.
struct PrimaryTerminal
{
    QString terminalId;
    int number = 0;
    QString name;
    QString nodeId;
};

struct PrimaryDevice
{
    QString equipmentId;
    QString kind;
    QVector<PrimaryTerminal> terminals;
};

/// A scheme keeps the last generated wiring so a manual reconnection can be
/// distinguished from a change requested by a new bay version.
struct SchemeTerminal { QString terminalId; QString nodeId; };
struct SchemeSlot { QString role; QString slotId; };
struct SchemeNode { QString role; QString nodeId; };

struct SchemeDevice
{
    QString role;
    QString equipmentId;
    QVector<SchemeTerminal> terminals;
    std::optional<QVector<SchemeSlot>> slotRoles;
};

struct WiringBay
{
    QString bayId;
    QString kind;
    int version = 0;
    QString name;
    int section = 0;
    int spares = 0;
    QVector<SchemeNode> nodes;
    QVector<SchemeDevice> devices;
};

struct WiringScheme
{
    QString instanceId;
    QString stationId;
    QString templateId;
    int version = 0;
    QString name;
    QVector<WiringBay> bays;
};

struct PrimaryWiring
{
    QVector<PrimaryNode> nodes;
    QVector<PrimaryDevice> devices;
    std::optional<QVector<WiringScheme>> schemes;
};

/// Only primary pins participate. Instrument transformer secondary pins are excluded.
inline int primaryTerminalCount(QStringView kind)
{
    if (kind == u"earthingSwitch" || kind == u"ground" || kind == u"motor"
        || kind == u"generator" || kind == u"voltageTransformer") return 1;
    if (kind == u"threeWindingTransformer") return 3;
    if (kind == u"breaker" || kind == u"disconnector" || kind == u"loadSwitch"
        || kind == u"fuse" || kind == u"transformer" || kind == u"currentTransformer"
        || kind == u"capacitor" || kind == u"reactor" || kind == u"surgeArrester"
        || kind == u"feederLine") return 2;
    return 0;
}

struct EquipmentDirectory
{
    QString projectId;
    QVector<Station> stations;
    QVector<Area> areas;
    QVector<Equipment> equipment;
    /// Missing retains legacy category-derived presentation; empty hides module pages.
    std::optional<QStringList> auxiliaryModules;
    std::optional<QJsonObject> projectTemplates;
    std::optional<PrimaryWiring> primaryWiring;
};

/// The JSON document excludes revisionId; the enclosing record owns revision/CAS.
/// rowVersion=0 represents an old revision with no persisted directory.
struct EquipmentDirectoryRecord
{
    QString projectId;
    QString revisionId;
    quint64 rowVersion = 0;
    QByteArray directoryJson;
    QByteArray sha256;
    /// Server-derived transient context; not part of editable directory JSON.
    identity::audit::AuditContext auditContext;
    /// Explicit fixed-template suggestions applied in the same directory transaction. Never serialized as library content.
    QJsonArray templateApplications;
    /// Server-observed template library digest, rechecked under the repository lock.
    QByteArray templateLibraryBaseSha256;
};

struct EquipmentSaveResult
{
    QString projectId;
    QString revisionId;
    QString operationId;
    quint64 directoryRowVersion = 0;
    quint64 revisionRowVersion = 0;
    QByteArray contentSha256;
    bool replayed = false;
};

/// A durable receipt/audit entry. It never restores execution or authorization.
struct EquipmentOperationRecord
{
    QString projectId;
    QString revisionId;
    QString operationId;
    QString actorUserId;
    QByteArray requestSha256;
    QByteArray contentSha256;
    quint64 directoryRowVersion = 0;
    quint64 revisionRowVersion = 0;
    QDateTime createdAtUtc;
};

struct EquipmentPointReference
{
    QString equipmentId;
    QString slotId;
    QString pointId;
    QVector<PointSemantic> allowedPointTypes;
    QString unit;
};

bool isEquipmentIdentifier(QStringView value);
QString areaTypeName(AreaType value);
QString attributeTypeName(AttributeType value);
QString pointSemanticName(PointSemantic value);
QString configurationStatusName(ConfigurationStatus value);
bool parsePointSemantic(QStringView text, PointSemantic *value);
QJsonObject equipmentDirectoryToJson(const EquipmentDirectory &directory);
QByteArray encodeEquipmentDirectory(const EquipmentDirectory &directory);
bool decodeEquipmentDirectory(QByteArrayView payload, EquipmentDirectory *directory,
                              QString *error = nullptr);
bool validateEquipmentDirectory(const EquipmentDirectory &directory,
                                QString *error = nullptr);
QJsonObject auxiliaryMonitoringToJson(const AuxiliaryMonitoring &value);
bool decodeAuxiliaryMonitoring(const QJsonObject &object, AuxiliaryMonitoring *value,
                              QString *error = nullptr);
bool validateAuxiliaryMonitoring(const EquipmentDirectory &directory, QString *error = nullptr);
QJsonObject cardTemplateToJson(const CardTemplateInstance &value);
bool decodeCardTemplate(const QJsonObject &object, CardTemplateInstance *value,
                        QString *error = nullptr);
bool validateCardTemplate(const Equipment &value, QString *error = nullptr);
QString projectTemplateDefinitionDigest(const QJsonObject &definition);
bool validateProjectTemplateTransition(const EquipmentDirectory &before, const EquipmentDirectory &after, QString *error = nullptr);
bool validateProjectTemplates(const EquipmentDirectory &directory, QString *error = nullptr);
bool validateEquipmentDirectoryRecord(const EquipmentDirectoryRecord &record,
                                      QString *error = nullptr);
bool validateEquipmentOperationRecord(const EquipmentOperationRecord &record,
                                      QString *error = nullptr);
/// Returned only after directory validation; no point scope or ownership is inferred.
QVector<EquipmentPointReference> equipmentPointReferences(const EquipmentDirectory &directory);

}  // namespace powercommscada::equipment
