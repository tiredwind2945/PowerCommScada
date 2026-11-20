#include "powercommscada/project/PlainInstanceRecords.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/project/LogicalPointPackageCodec.h"
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>
using namespace powercommscada::project;
class PlainInstanceRecordsTest:public QObject {
    Q_OBJECT
    static QByteArray projectBytes() {
        Project p;p.projectId="p1";p.name="备份工程";
        p.createdAtUtc=p.updatedAtUtc=QDateTime::fromString("2026-11-19T00:00:00.000Z",Qt::ISODateWithMs);
        return ProjectPackageCodec::encode(p);
    }
    static QJsonObject load(const QString &path) {QFile f(path);if(!f.open(QIODevice::ReadOnly))return {};return QJsonDocument::fromJson(f.readAll()).object();}
    static bool save(const QString &path,const QJsonObject &o) {QFile f(path);return f.open(QIODevice::WriteOnly)&&f.write(QJsonDocument(o).toJson(QJsonDocument::Compact))>0;}
private slots:
    void roundTripOriginalBytesAndEmptyParticipants() {
        QTemporaryDir root;QString error;const auto path=root.filePath("records");
        auto writer=PlainInstanceRecordsWriter::open(path,63,&error);QVERIFY2(writer,qPrintable(error));
        const auto bytes=projectBytes();QVERIFY2(writer->append(u"project.metadata",bytes,&error),qPrintable(error));
        QVERIFY2(writer->finish({{"sourceInstanceId","source"}},&error),qPrintable(error));writer.reset();
        QJsonObject catalog;QVERIFY2(verifyPlainInstanceRecords(path,63,&catalog,&error),qPrintable(error));
        QVERIFY(catalog.value("participants").toArray().size()>60);
        QFile file(path+"/project.metadata.000000.ndjson");QVERIFY(file.open(QIODevice::ReadOnly));QCOMPARE(file.readAll(),bytes+'\n');
        QVERIFY(!verifyPlainInstanceRecords(path,62,&catalog,&error));QVERIFY(catalog.isEmpty());
    }
    void failedWriterRemovesOnlyOwnDirectory() {
        QTemporaryDir root;QString error;const auto path=root.filePath("records");
        {auto writer=PlainInstanceRecordsWriter::open(path,63,&error);QVERIFY(writer);
         QVERIFY(!writer->append(u"project.metadata","{}",&error));QVERIFY(!writer->finish({},&error));}
        QVERIFY(!QFileInfo::exists(path));QVERIFY(QFileInfo::exists(root.path()));
        QDir().mkdir(path);QVERIFY(!PlainInstanceRecordsWriter::open(path,63,&error));QVERIFY(QFileInfo::exists(path));
    }
    void missingParticipantAndUnknownFilesRejected() {
        QTemporaryDir root;QString error;const auto path=root.filePath("records");
        auto writer=PlainInstanceRecordsWriter::open(path,63,&error);QVERIFY(writer);QVERIFY(writer->finish({},&error));writer.reset();
        const auto original=load(path+"/catalog.json");auto changed=original;auto list=changed.value("participants").toArray();list.removeLast();changed["participants"]=list;
        QVERIFY(save(path+"/catalog.json",changed));QJsonObject out;
        QVERIFY(!verifyPlainInstanceRecords(path,63,&out,&error));QCOMPARE(error,QString("INSTANCE_RECORDS_PARTICIPANT_MISSING"));
        QVERIFY(save(path+"/catalog.json",original));QFile unknown(path+"/unexpected");QVERIFY(unknown.open(QIODevice::WriteOnly));unknown.close();
        QVERIFY(!verifyPlainInstanceRecords(path,63,&out,&error));QCOMPARE(error,QString("INSTANCE_RECORDS_UNDECLARED_FILE"));
    }
    void corruptionTraversalAndSymlinksRejected() {
        QTemporaryDir root;QString error;const auto path=root.filePath("records");
        auto writer=PlainInstanceRecordsWriter::open(path,63,&error);QVERIFY(writer);QVERIFY(writer->append(u"project.metadata",projectBytes(),&error));QVERIFY(writer->finish({},&error));writer.reset();
        auto original=load(path+"/catalog.json");auto changed=original;auto items=changed.value("participants").toArray();
        for(int i=0;i<items.size();++i) {auto item=items[i].toObject();if(item["id"]=="project.metadata"){item["segments"]=QJsonArray{"../escape"};items[i]=item;}}
        changed["participants"]=items;QVERIFY(save(path+"/catalog.json",changed));QJsonObject out;
        QVERIFY(!verifyPlainInstanceRecords(path,63,&out,&error));QCOMPARE(error,QString("INSTANCE_RECORDS_SEGMENT_INVALID"));
        QVERIFY(save(path+"/catalog.json",original));const auto data=path+"/project.metadata.000000.ndjson";QFile f(data);QVERIFY(f.open(QIODevice::Append));f.write("{}\n");f.close();
        QVERIFY(!verifyPlainInstanceRecords(path,63,&out,&error));
        QVERIFY(QFile::remove(data));QVERIFY(QFile::link(path+"/catalog.json",data));
        QVERIFY(!verifyPlainInstanceRecords(path,63,&out,&error));
    }
    void unknownParticipantAndBroadPermissionsRejected() {
        QTemporaryDir root;QString error;const auto path=root.filePath("records");
        auto writer=PlainInstanceRecordsWriter::open(path,63,&error);QVERIFY(writer);QVERIFY(!writer->append(u"unknown",projectBytes(),&error));writer.reset();
        QFile::setPermissions(root.path(),QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner|QFile::ReadOther);
        QVERIFY(!PlainInstanceRecordsWriter::open(path,63,&error));
    }
    void validIndividualRecordWithMissingRevisionIsRejected() {
        QTemporaryDir root;QString error;const auto path=root.filePath("records");
        auto writer=PlainInstanceRecordsWriter::open(path,63,&error);QVERIFY(writer);
        LogicalPoint point;point.projectId="p1";point.revisionId="missing";point.pointId="point-1";point.name="orphan";
        point.createdAtUtc=point.updatedAtUtc=QDateTime::fromString("2026-11-19T00:00:00.000Z",Qt::ISODateWithMs);
        QVERIFY(writer->append(u"project.logicalPoints",LogicalPointPackageCodec::encode(point),&error));
        QVERIFY(!writer->finish({},&error));
        QVERIFY(!error.isEmpty());writer.reset();QVERIFY(!QFileInfo::exists(path));
    }
};
QTEST_GUILESS_MAIN(PlainInstanceRecordsTest)
#include "test_plain_instance_records.moc"
