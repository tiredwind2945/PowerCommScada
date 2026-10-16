#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QVector>

namespace powercommscada::equipment { struct EquipmentDirectory; }

namespace powercommscada::screens {

inline constexpr qsizetype MaximumScreenSceneBytes = 2 * 1024 * 1024;
inline constexpr qsizetype MaximumScreenResourceBytes = 512 * 1024;
inline constexpr qsizetype MaximumScreenElements = 2000;
inline constexpr qsizetype MaximumScreenComponentTemplates = 32;
inline constexpr qsizetype MaximumScreenComponentElements = 200;
inline constexpr qsizetype MaximumRevisionScreens = 100;
inline constexpr qsizetype MaximumScreenListBytes = 16 * 1024 * 1024;

/// The same versioned scene is used by draft editing and published monitoring.
/// Resource bytes are part of the record, never a browser supplied URL.
struct ScreenSceneRecord
{
    QString projectId;
    QString revisionId;
    QString screenId;
    quint64 rowVersion = 1;
    QByteArray sceneJson;
};

struct ScreenSaveResult
{
    ScreenSceneRecord screen;
    quint64 revisionRowVersion = 0;
};

struct ScreenPointReference
{
    QString pointId;
    QString nodeId;
};

bool isScreenIdentifier(QStringView value);
bool decodeScreenScene(QByteArrayView payload, QJsonObject *scene,
                       QString *error = nullptr);
bool validateScreenSceneRecord(const ScreenSceneRecord &record,
                               QString *error = nullptr);
bool validateCadBackground(const QJsonValue &background, QString *error = nullptr);
bool validateScreenEquipmentReferences(const QJsonObject &scene,
    const equipment::EquipmentDirectory &directory, QString *error = nullptr);
/// Input must have passed decodeScreenScene. Unique point/node pairs only.
QVector<ScreenPointReference> screenPointReferences(const QJsonObject &scene);

}  // namespace powercommscada::screens
