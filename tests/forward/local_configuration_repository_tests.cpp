#include "infrastructure/repositories/LocalConfigurationRepository.h"
#include <QDir>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtTest>
#include <QUuid>

using PowerCommForwarder::ConfigAuthority;
using Repository = PowerCommForwarder::LocalConfigurationRepository;

namespace {
const QByteArray initial = R"({"schemaVersion":6,"points":[]})";
const QByteArray changed = R"({"schemaVersion":6,"points":[],"name":"draft"})";
class Injector {
public:
    explicit Injector(const QString &directory) : name(QUuid::createUuid().toString()) {
        db=QSqlDatabase::addDatabase("QSQLITE",name);
        db.setDatabaseName(QDir(directory).filePath("forwarder.db")); db.open();
    }
    ~Injector() { db.close(); db={}; QSqlDatabase::removeDatabase(name); }
    bool sql(const QString &text) { QSqlQuery q(db);return q.exec(text); }
private:
    QString name;
    QSqlDatabase db;
};
ConfigAuthority authority() { ConfigAuthority result;result.mode="local";result.generation=1;return result; }
}

class LocalConfigurationRepositoryTests final : public QObject {
    Q_OBJECT
private slots:
    void restartPreservesAppliedRevisionAndFailsInterruptedOperation() {
        QTemporaryDir directory; QVERIFY(directory.isValid()); QString error, applied, node;
        {
            Repository repository(directory.path()); QVERIFY2(repository.initialize(authority(),initial,&error),qPrintable(error));
            QCOMPARE(repository.metadata("draft"),QString("1")); QVERIFY(repository.metadata("active").isEmpty());
            node=repository.metadata("nodeId");QVERIFY(!node.isEmpty());
            const auto saved=repository.saveDraft(changed,"save");QVERIFY(saved.ok());applied=saved.revision;
            QVERIFY(repository.validateRevision(applied,"validate").ok());
            QVERIFY(repository.beginApply("completed",applied,"apply",false).ok());
            QVERIFY(repository.completeApply("completed",applied,"complete").ok());
            QCOMPARE(repository.metadata("active"),applied);
            const auto operation=repository.operation("completed");QVERIFY(operation.ok && operation.value);
            QCOMPARE(operation.value->state,QString("succeeded"));
            QVERIFY(repository.beginApply("interrupted","1","rollback",true).ok());
        }
        {
            Repository repository(directory.path());QVERIFY2(repository.initialize(authority(),initial,&error),qPrintable(error));
            QCOMPARE(repository.metadata("active"),applied);QCOMPARE(repository.project(applied),changed);
            QCOMPARE(repository.metadata("nodeId"),node);
            const auto operation=repository.operation("interrupted");QVERIFY(operation.ok && operation.value);
            QCOMPARE(operation.value->state,QString("failed"));QVERIFY(!operation.value->error.isEmpty());
        }
        {
            auto released=authority();released.generation=2;released.resetLocalConfig=true;
            Repository repository(directory.path());QVERIFY2(repository.initialize(released,initial,&error),qPrintable(error));
            QVERIFY(repository.metadata("active").isEmpty());QVERIFY(repository.metadata("previous").isEmpty());
            QVERIFY(repository.metadata("validated").isEmpty());QCOMPARE(repository.metadata("draft"),applied);
            QCOMPARE(repository.metadata("nodeId"),node);
        }
    }
    void auditFailureRollsBackDraftValidationAndActivation() {
        QTemporaryDir directory; Repository repository(directory.path());QString error;
        QVERIFY2(repository.initialize(authority(),initial,&error),qPrintable(error));
        Injector injector(directory.path());
        QVERIFY(injector.sql("CREATE TRIGGER fail_audit BEFORE INSERT ON audit WHEN NEW.action LIKE 'config.%' BEGIN SELECT RAISE(FAIL,'injected'); END"));
        const auto save=repository.saveDraft(changed,"save");QVERIFY(!save.ok());QVERIFY(save.auditFailed);
        QCOMPARE(repository.metadata("draft"),QString("1"));
        const auto revisions=repository.revisions(0,10);QVERIFY(revisions.ok && revisions.value);QCOMPARE(revisions.value->total,1);
        const auto validated=repository.validateRevision("1","validate");QVERIFY(!validated.ok());QVERIFY(validated.auditFailed);
        QVERIFY(repository.metadata("validated").isEmpty());
        const auto accepted=repository.beginApply("operation","1","apply",false);QVERIFY(!accepted.ok());QVERIFY(accepted.auditFailed);
        QVERIFY(!repository.operation("operation").value);
        QVERIFY(injector.sql("DROP TRIGGER fail_audit"));
        QVERIFY(repository.validateRevision("1","validate").ok());
        QVERIFY(repository.beginApply("operation","1","apply",false).ok());
        QVERIFY(injector.sql("CREATE TRIGGER fail_apply BEFORE INSERT ON audit WHEN NEW.action='config.applied' BEGIN SELECT RAISE(FAIL,'injected'); END"));
        const auto completed=repository.completeApply("operation","1","complete");QVERIFY(!completed.ok());QVERIFY(completed.auditFailed);
        QVERIFY(repository.metadata("active").isEmpty());
        QCOMPARE(repository.operation("operation").value->state,QString("running"));
        QCOMPARE(repository.revision("1").value->status,QString("validated"));
        QVERIFY(injector.sql("DROP TRIGGER fail_apply"));
        QVERIFY(repository.completeApply("operation","1","retry").ok());
        QCOMPARE(repository.metadata("active"),QString("1"));
        QCOMPARE(repository.operation("operation").value->state,QString("succeeded"));
    }
    void importProvenanceAndAuditCommitWithDraft() {
        QTemporaryDir directory;Repository repository(directory.path());QString error;
        QVERIFY2(repository.initialize(authority(),initial,&error),qPrintable(error));
        Injector injector(directory.path());
        const QJsonObject provenance{{"fileName","points.csv"},{"rowCount",3}};
        const auto imported=repository.saveImportedDraft(changed,"job-1",provenance,"import");QVERIFY(imported.ok());
        const auto history=repository.imports(0,10);QVERIFY(history.ok && history.value);QCOMPARE(history.value->total,1);
        QCOMPARE(history.value->items.first().provenance,provenance);QCOMPARE(history.value->items.first().revision,imported.revision);
        QVERIFY(injector.sql("CREATE TRIGGER fail_import BEFORE INSERT ON audit WHEN NEW.action='config.point-import' BEGIN SELECT RAISE(FAIL,'injected'); END"));
        const auto failed=repository.saveImportedDraft(initial,"job-2",provenance,"failure");QVERIFY(!failed.ok());
        QCOMPARE(repository.metadata("draft"),imported.revision);QCOMPARE(repository.imports(0,10).value->total,1);
        QCOMPARE(repository.revisions(0,10).value->total,2);
        QVERIFY(injector.sql("DROP TRIGGER fail_import"));
        QVERIFY(!repository.saveImportedDraft(initial,"job-1",provenance,"duplicate").ok());
        QCOMPARE(repository.metadata("draft"),imported.revision);QCOMPARE(repository.imports(0,10).value->total,1);
    }
};
QTEST_GUILESS_MAIN(LocalConfigurationRepositoryTests)
#include "local_configuration_repository_tests.moc"
