#include "../../server/persistence/adapters/mysql/src/package/PackageRecoveryConfigurationInstallationPrivate.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlDatabase>
#include <QtTest>
using namespace powercommscada;
using namespace powercommscada::persistence::mysql::package_recovery;
using namespace powercommscada::project;

class TestPackageRecoveryBaselineInstallGuard : public QObject {
    Q_OBJECT
private slots:
    void screenEmbeddingCycleFailsBeforeScreenInstallation() {
        QSqlDatabase unused;
        PackageRecoveryProjectRecords records;
        for (const auto &id : QStringList{"a", "b"}) {
            QJsonObject panel{{"id", "child"}, {"kind", "rectangle"}, {"x", 20}, {"y", 30},
                {"width", 300}, {"height", 150}, {"rotation", 0}, {"layer", 1}, {"templateVersion", 1},
                {"stroke", "#334455"}, {"fill", "none"}, {"strokeWidth", 1}, {"text", ""},
                {"panel", QJsonObject{{"type", "embed"}}}, {"linkScreenId", id == "a" ? "b" : "a"}};
            QJsonObject drawing{{"schemaVersion", 1}, {"projectId", "project"}, {"screenId", id},
                {"name", "监视"}, {"width", 800}, {"height", 480}, {"background", "#ededed"},
                {"gridSize", 10}, {"elements", QJsonArray{panel}}, {"resources", QJsonArray{}}};
            records.screens.append(PackageRecoveryScreenRecord{{"project", "revision", id, 1,
                QJsonDocument(drawing).toJson(QJsonDocument::Compact)}, {}});
        }
        ProjectInstallationRehearsal report;
        const auto result = prepareConfigurationInstallation(unused, records, {}, {}, report, [] {});
        QVERIFY(!result);
        QCOMPARE(result.error().diagnosticCode, QStringLiteral("RECOVERY_SCREEN_EMBED_INVALID"));
        QCOMPARE(report.verifiedRows, quint64(0));
    }
    void baselineDecisionFailsBeforeSql() {
        QSqlDatabase unused;
        PackageRecoveryProjectRecords records;
        PackageRecoveryPlan plan; plan.source.schemaVersion=53;
        PackageRecoveryDecision decision;
        decision.participantId="project.engineeringPointBaselines";
        decision.classification=PackageRecoveryDecisionClass::NewEntity;
        decision.action=PackageRecoveryDecisionAction::StagePendingActivation;
        plan.decisions.append(decision);
        ProjectInstallationRehearsal report;
        int checks=0;
        const auto result=prepareConfigurationInstallation(unused,records,plan,{},report,[&]{++checks;});
        QVERIFY(!result);
        QCOMPARE(result.error().diagnosticCode,QStringLiteral("RECOVERY_ENGINEERING_BASELINE_INSTALL_UNSUPPORTED"));
        QCOMPARE(checks,1);
        QCOMPARE(report.verifiedRows,quint64(0));
        QCOMPARE(report.insertedEngineering,quint64(0));
        // Even an apparent keep must not skip verifying the actual baseline.
        plan.decisions[0].classification=PackageRecoveryDecisionClass::IdenticalEntity;
        plan.decisions[0].action=PackageRecoveryDecisionAction::KeepExisting;
        const auto keep=prepareConfigurationInstallation(unused,records,plan,{},report,[]{});
        QVERIFY(!keep); QCOMPARE(keep.error().diagnosticCode,QStringLiteral("RECOVERY_ENGINEERING_BASELINE_INSTALL_UNSUPPORTED"));
    }
    void legacyEmptyConfigurationStillPrepares() {
        QSqlDatabase unused;PackageRecoveryProjectRecords records;ProjectInstallationRehearsal report;
        for (quint32 version=30;version<=36;++version) {
            PackageRecoveryPlan plan;plan.source.schemaVersion=version;int checks=0;
            const auto result=prepareConfigurationInstallation(unused,records,plan,{},report,[&]{++checks;});
            QVERIFY(result);QVERIFY(result.value().rows.isEmpty());QCOMPARE(checks,1);
        }
    }
};
QTEST_APPLESS_MAIN(TestPackageRecoveryBaselineInstallGuard)
#include "test_package_recovery_baseline_install_guard.moc"
