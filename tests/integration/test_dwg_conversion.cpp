#include "powercommscada/integration/cad/OdaDwgConverter.h"
#include <QTest>
#include <QFile>
#include <QTemporaryDir>
#include <QDir>
#include <QtConcurrent>
using namespace powercommscada::integration::cad;
namespace {
QByteArray input(){QByteArray bytes("AC1032");bytes.append(QByteArray(128,'\0'));return bytes;}
QString script(const QTemporaryDir &directory,const QByteArray &body){const auto path=directory.filePath("converter");QFile f(path);if(!f.open(QIODevice::WriteOnly))return {};f.write("#!/bin/sh\n"+body);f.close();f.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner);return path;}
}
class DwgConversionTest:public QObject {
    Q_OBJECT
private slots:
    void contentAndMissingHostAreRejected(){
        const auto converter=createOdaDwgConverter({});QCOMPARE(converter("not a DWG",[]{return true;}).code,QString("CAD_INPUT_INVALID"));
        QCOMPARE(converter(input(),[]{return true;}).status,503);
    }
    void sandboxTimeoutRevocationAndCapacity(){
#ifndef Q_OS_LINUX
        QSKIP("Linux isolation host required");
#else
        const auto bwrap=qEnvironmentVariable("POWERCOMMSCADA_TEST_BWRAP");if(bwrap.isEmpty())QSKIP("Explicit bubblewrap test host required");
        QTemporaryDir source,privateFiles;QFile secret(privateFiles.filePath("canary"));QVERIFY(secret.open(QIODevice::WriteOnly));secret.write("private service data");secret.close();
        auto executable=script(source,"test ! -e '"+secret.fileName().toUtf8()+"' || exit 9\nprintf '0\\nSECTION\\n2\\nENTITIES\\n0\\nENDSEC\\n0\\nEOF\\n' > \"$2/drawing.dxf\"\n");
        auto converter=createOdaDwgConverter({executable,{},bwrap,1000});auto result=converter(input(),[]{return true;});QCOMPARE(result.status,200);QVERIFY(result.dxf.contains("ENTITIES"));
        QCOMPARE(converter(input(),[]{return false;}).status,403);
        script(source,"sleep 30\n");converter=createOdaDwgConverter({executable,{},bwrap,250});QCOMPARE(converter(input(),[]{return true;}).code,QString("CAD_CONVERSION_TIMEOUT"));
        int checks=0;converter=createOdaDwgConverter({executable,{},bwrap,1000});QCOMPARE(converter(input(),[&]{return ++checks<3;}).status,403);
        auto first=QtConcurrent::run([converter]{return converter(input(),[]{return true;});});QTest::qSleep(100);
        QCOMPARE(converter(input(),[]{return true;}).status,429);first.waitForFinished();QCOMPARE(first.result().status,504);
        script(source,"printf 'not DXF' > \"$2/drawing.dxf\"\n");converter=createOdaDwgConverter({executable,{},bwrap});QCOMPARE(converter(input(),[]{return true;}).status,422);
        script(source,"ln -s /etc/ld.so.cache \"$2/drawing.dxf\"\n");QCOMPARE(converter(input(),[]{return true;}).status,422);
#endif
    }
    void actualDwgVersions_data(){QTest::addColumn<QString>("version");for(const auto &v:QStringList{"2000","2007","2018"})QTest::newRow(qPrintable(v))<<v;}
    void actualDwgVersions(){
        const auto program=qEnvironmentVariable("POWERCOMMSCADA_TEST_ODA_CONVERTER"),bwrap=qEnvironmentVariable("POWERCOMMSCADA_TEST_BWRAP");
        if(program.isEmpty()||bwrap.isEmpty())QSKIP("Explicit real ODA conversion environment required");
        QFETCH(QString,version);QFile f(QFINDTESTDATA("../fixtures/cad/simple-floor-"+version+".dwg"));QVERIFY(f.open(QIODevice::ReadOnly));const auto bytes=f.readAll();QVERIFY(supportedDwgHeader(bytes));
        auto converter=createOdaDwgConverter({program,qEnvironmentVariable("POWERCOMMSCADA_TEST_XVFB_RUN"),bwrap});
        const auto result=converter(bytes,[]{return true;});QCOMPARE(result.status,200);QVERIFY(result.dxf.contains("SECTION"));QVERIFY(result.dxf.contains("LINE"));QVERIFY(!result.dxf.contains('\0'));
        QFile malformed(QFINDTESTDATA("../fixtures/cad/simple-floor-2018.dwg"));QVERIFY(malformed.open(QIODevice::ReadOnly));auto damaged=malformed.read(128);QCOMPARE(converter(damaged,[]{return true;}).status,422);
    }
};
QTEST_GUILESS_MAIN(DwgConversionTest)
#include "test_dwg_conversion.moc"
