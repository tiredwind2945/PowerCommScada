#include "powercommscada/identity/audit/AuditClassification.h"
#include "AuditClassificationData.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCryptographicHash>
namespace powercommscada::identity::audit {
namespace {
QStringList strings(const QJsonArray &array){QStringList result;for(const auto &v:array)result.push_back(v.toString());return result;}
const QJsonObject &catalog(){static const auto value=QJsonDocument::fromJson(PowerCommAuditClassification).object();return value;}
}
const QVector<AuditCategoryRule> &auditCategoryRules(){
    static const auto rules=[] {QVector<AuditCategoryRule> result;
        for(const auto &v:catalog()["categories"].toArray()){
            const auto j=v.toObject();result.push_back({j["id"].toString(),j["label"].toString(),strings(j["actionPrefixes"].toArray()),strings(j["actions"].toArray())});
        }return result;}();return rules;
}
const QStringList &auditWarningActions(){static const auto actions=strings(catalog()["warningActions"].toArray());return actions;}
QByteArray auditClassificationDigest(){
    static const auto digest=QCryptographicHash::hash(QJsonDocument(catalog()).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex();
    return digest;
}
bool validAuditCategory(QStringView category){for(const auto &rule:auditCategoryRules())if(rule.id==category)return true;return false;}
bool validAuditLevel(QStringView level){return level==u"info"||level==u"warning"||level==u"error";}
QStringList auditCategories(QStringView action){
    QStringList result;
    for(const auto &rule:auditCategoryRules()){
        bool match=rule.actions.contains(action.toString());
        for(const auto &prefix:rule.actionPrefixes)match|=action.startsWith(prefix);
        if(match)result.push_back(rule.id);
    }
    if(result.isEmpty())result.push_back(catalog()["fallbackCategory"].toString());return result;
}
QString auditLevel(QStringView action,QStringView outcome){
    if(outcome==u"conflict"||(outcome==u"failed"&&action!=u"task.queue.rejected"))return QStringLiteral("error");
    if(outcome==u"denied"||auditWarningActions().contains(action.toString()))return QStringLiteral("warning");
    return QStringLiteral("info");
}
}
