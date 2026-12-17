#pragma once
#include <QStringList>
#include <QByteArray>
#include <QVector>
namespace powercommscada::identity::audit {
struct AuditCategoryRule { QString id,label;QStringList actionPrefixes,actions; };
const QVector<AuditCategoryRule> &auditCategoryRules();
const QStringList &auditWarningActions();
bool validAuditCategory(QStringView category);
bool validAuditLevel(QStringView level);
inline bool validOnlineAuditLevelFilter(QStringView level) {
    return level==u"abnormal" || validAuditLevel(level);
}
QStringList auditCategories(QStringView action);
QString auditLevel(QStringView action,QStringView outcome);
QByteArray auditClassificationDigest();
}
