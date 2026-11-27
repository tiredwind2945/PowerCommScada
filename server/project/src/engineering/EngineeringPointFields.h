#pragma once
#include "powercommscada/project/LogicalPoint.h"
#include <QJsonObject>
#include <QStringList>
#include <functional>
#include <optional>
namespace powercommscada::project::engineering_fields {
using Issue=std::function<void(QString code,QString message,QString field)>;
QString explicitNameUnit(const QString &,LogicalPointType);
bool headerMatches(QStringView field,const QString &header);
bool isDeviceChannelPointTable(const QStringList &headers);
bool isMonitoringPointTable(const QStringList &headers);
int monitoringReportedNameColumn(const QStringList &headers);
bool isProtocolAddressHeader(const QString &header);
bool decimal(const QString &,quint32 maximum,quint32 *out);
QJsonObject resolveColumns(const QStringList &,QJsonObject mapping,const Issue &);
std::optional<LogicalPointType> pointType(const QString &,quint32 typeId,bool typeIdValid,const Issue &);
}
