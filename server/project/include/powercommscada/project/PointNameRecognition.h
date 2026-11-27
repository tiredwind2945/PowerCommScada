#pragma once
#include <QJsonObject>
#include <QString>

namespace powercommscada::project {
// Product naming only. Never derives protocol addresses, source types or controls.
QString pointNameRuleVersion();
bool pointUnitReviewVersionCompatible(const QString &version);
QString normalizePointName(QString text);
QJsonObject recognizePointName(const QString &name, const QString &sheet = {},
                               const QString &contextName = {});
QJsonObject pointNameStructure(const QJsonObject &recognition, const QString &contextName = {});
}
