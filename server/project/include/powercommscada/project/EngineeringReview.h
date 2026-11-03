#pragma once
#include "powercommscada/project/EngineeringStaging.h"
#include "powercommscada/equipment/EquipmentScope.h"
#include <QHash>
#include <QSet>
namespace powercommscada::project {
struct EngineeringReviewContext {
    QString projectId;
    equipment::EquipmentDirectory directory;
    QHash<QString,equipment::PointAssignment> assignments;
    QHash<QString,Channel> channels;
    QHash<QString,QSet<QString>> references;
    QJsonObject generated;
};
bool validateEngineeringDecision(const QJsonObject &);
bool validateEngineeringReviewPlan(const QJsonObject &);
bool validateEngineeringCommit(const QJsonObject &,const EngineeringStagingTask &);
bool validateEngineeringVerification(const QJsonObject &,const EngineeringStagingTask &);
bool validateEngineeringPreparation(const QJsonObject &,const EngineeringStagingTask &);
bool validateEngineeringPreparedRow(const QJsonObject &prepared,const QJsonObject &row);
QJsonObject prepareEngineeringRow(const QJsonObject &row,const std::optional<LogicalPoint> &current,quint64 planVersion);
QByteArray engineeringReviewSeed(const EngineeringReviewContext &);
QString engineeringReviewChoice(const QJsonObject &row);
class EngineeringReviewBuilder {
public:
    explicit EngineeringReviewBuilder(EngineeringReviewContext);
    bool append(const QJsonObject &row);
    QJsonObject finish(quint64 taskVersion,const QDateTime &now);
    QString resolvedOwner() const { return m_lastOwner; }
    QJsonObject structureEvidence() const;
private:
    void issue(QString code,QString point,QString message);
    EngineeringReviewContext m_context;
    QHash<QString,equipment::Equipment> m_devices;
    QHash<QString,equipment::Station> m_stations;
    QHash<QString,QStringList> m_stationCodes;
    QHash<QByteArray,QStringList> m_deviceCodes;
    QHash<QString,QJsonObject> m_newDevices,m_newStations;
    QHash<QByteArray,QString> m_inputs,m_bindings,m_endpoints;
    QSet<QString> m_points;
    QJsonObject m_counts;
    QJsonArray m_issues;
    QByteArray m_digest;
    int m_blockers=0,m_pointCount=0;
    QJsonObject m_newChannels;
    QString m_lastOwner;
    bool m_finishedReady=false;
    bool m_failed=false;
};
// Sequential verifier: holds only bounded global indexes, not the prepared rows.
// A receipt is evidence for this snapshot, never permission to commit or publish.
class EngineeringPreparedVerificationBuilder {
public:
    EngineeringPreparedVerificationBuilder(EngineeringStagingTask,EngineeringReviewContext);
    bool append(const QJsonObject &,const std::optional<LogicalPoint> &);
    QJsonObject finish(quint64 resultTaskVersion,const QDateTime &now);
    QString resolvedOwner() const { return m_review.resolvedOwner(); }
    QJsonObject structureEvidence() const { return m_review.structureEvidence(); }
private:
    EngineeringStagingTask m_task;
    EngineeringReviewBuilder m_review;
    QByteArray m_preparedHash,m_assignmentsHash;
    int m_after=0,m_points=0;
    bool m_failed=false;
};
}
