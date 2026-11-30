#pragma once

#include "powercommscada/equipment/EquipmentScope.h"
#include "powercommscada/project/PackageParticipantRegistry.h"
#include <QDateTime>
#include <QJsonDocument>

namespace powercommscada::project {
class AutomaticHistoryPackageCodec {
public:
    static PackageParticipantDescriptor descriptor()
    {
        return {"history.automaticCleanup","history",1,{"project.revisions","history.retention"},
            {PackageCoverage::FullBackup},66};
    }

    static bool valid(const QJsonObject &record)
    {
        if (record.size() != 11 || record.value("schemaVersion") != QJsonValue(1)
            || !record.value("enabled").isBool()) return false;
        for (const auto *key : {"projectId","revisionId","authorizedBy","cursorPointId","lastBatchId"}) {
            const auto value = record.value(key);
            const bool optional = qstrcmp(key,"cursorPointId")==0 || qstrcmp(key,"lastBatchId")==0;
            if (!value.isString() || (!(optional && value.toString().isEmpty())
                && !equipment::isEquipmentIdentifier(value.toString()))) return false;
        }
        for (const auto *key : {"lastSuccessAt","nextEligibleAt"}) {
            const auto value = record.value(key);
            if (value.isNull()) continue;
            const auto text = value.toString();
            if (!text.endsWith('Z') || !QDateTime::fromString(text,Qt::ISODateWithMs).isValid()) return false;
        }
        const auto days = record.value("retentionDays");
        const auto deleted = record.value("deletedRows").toString();
        bool countOk = false;
        const auto count = deleted.toULongLong(&countOk);
        return days.toDouble()==days.toInt() && days.toInt()>=1 && days.toInt()<=36500
            && countOk && QString::number(count)==deleted;
    }
};
}
