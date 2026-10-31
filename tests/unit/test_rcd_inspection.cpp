#include "powercommscada/project/RcdInspection.h"
#include <powercomm/data/parser/rcdparser.h>
#include <QtTest>
#include <QFile>
#include <QJsonArray>
using powercommscada::project::inspectRcd;
class RcdInspectionTest : public QObject {
 Q_OBJECT
private slots:
 void fourSectionsAndComposite() {
  QByteArray bytes=R"(<!Entity=RCD>
<合并计算生成量>
@ sn merge_des data_id alias expression type private
# 1 x DST1 NULL SI1 x y
</合并计算生成量>
<遥信转发信息>
@ sn yxNo reference des alias type negative timeTag private
# 1 100 SRC1 status NULL SP false true NULL
# 2 100 DST1 combined NULL SP false true NULL
</遥信转发信息>
<遥测转发信息>
@ sn ycNo reference des alias type timeTag factor offset threshold private
# 1 200 SRC2 measurement NULL AN false 1 0 0 NULL
</遥测转发信息>
<遥控转发信息>
@ sn ykNo reference des type overtime controlMode associatedLockPoint associatedLockSate private
# 1 300 SRC3 control SC 0 select LOCK 1 NULL
</遥控转发信息>
<遥调转发信息>
@ sn ytNo reference des type factor offset overtime controlMode associatedPoint private
# 1 400 SRC4 adjust AC 1 0 0 select SRC2 NULL
</遥调转发信息>
)";
  auto parts=bytes.split('\n');for(auto &line:parts)if(line.startsWith("@ ")||line.startsWith("# "))line.replace(' ', '\t');bytes=parts.join('\n');
  auto result=inspectRcd(bytes);QVERIFY2(bool(result),qPrintable(result.error));auto rows=result.value.value("rows").toArray();QCOMPARE(rows.size(),5);
  QCOMPARE(rows[0].toObject().value("kind").toString(),QString("yx"));QCOMPARE(rows[0].toObject().value("duplicateOutput").toBool(),true);
  QCOMPARE(rows[0].toObject().value("composite").toBool(),false);QCOMPARE(rows[1].toObject().value("composite").toBool(),true);QCOMPARE(rows[2].toObject().value("factor").toDouble(),1.0);
  QCOMPARE(rows[3].toObject().value("kind").toString(),QString("yk"));QCOMPARE(rows[4].toObject().value("kind").toString(),QString("yt"));
 }
 void gbkAndReorderedCompositeHeader() {
  QByteArray bytes="<!Entity=RCD>\n";
  bytes+=QByteArray::fromHex("3cbacfb2a2bcc6cbe3c9fab3c9c1bf3e")+"\n@\tsn\talias\tmerge_des\tdata_id\texpression\ttype\tprivate\n#\t1\tALIAS\tname\tDST1\tOP1\tYX\tNULL\n";
  bytes+=QByteArray::fromHex("3c2fbacfb2a2bcc6cbe3c9fab3c9c1bf3e")+"\n";
  bytes+=QByteArray::fromHex("3cd2a3d0c5d7aab7a2d0c5cfa23e")+"\n@\tsn\tyx_no\treference\tdes\talias\ttype\tnegative\ttimeTag\tprivate\n#\t1\t1\tALIAS\tstatus\tNULL\tSinglePoint\tPositive\tfalse\tNULL\n";
  bytes+=QByteArray::fromHex("3c2fd2a3d0c5d7aab7a2d0c5cfa23e")+"\n";
  auto result=inspectRcd(bytes);QVERIFY2(bool(result),qPrintable(result.error));QCOMPARE(result.value.value("rows").toArray().at(0).toObject().value("composite").toBool(),true);
 }
 void unclassifiableCompositeDataIsNeverImportedAsNormal() {
  const QByteArray begin="<!Entity=RCD>\n";
  const QByteArray end="<遥信转发信息>\n@\tsn\tyx_no\treference\tdes\talias\ttype\tnegative\ttimeTag\tprivate\n#\t1\t10\tDST1\tstatus\tNULL\tSinglePoint\tPositive\tfalse\tNULL\n</遥信转发信息>\n";
  const QByteArray header="@\tsn\tmerge_des\tdata_id\talias\texpression\ttype\tprivate\n";
  const QByteArray row="#\t1\tname\tDST1\tNULL\tOP1\tYX\tNULL\n";
  const QByteArray open="<合并计算生成量>\n",close="</合并计算生成量>\n";
  const QList<QByteArray> cases={
    open+close,
    open+row+close,
    open+row+header+close,
    open+header+row+"unknown record\n"+close,
    open+header+row+header+close,
    open+header+"#\t1\tname\tNULL\tNULL\tOP1\tYX\tNULL\n"+close,
    open+header+"#\t1\tname\t\t\tOP1\tYX\tNULL\n"+close,
    open+header+"#\t1\tname\t'DST1'\tNULL\tOP1\tYX\tNULL\n"+close,
    open+header+row+close+open+header+row+close,
    open+header+row+close+"<合并计算参与量信息>\nunknown record\n</合并计算参与量信息>\n",
    open+header+row+close+"<合并计算参与量信息>\n@\tsn\treference\tdes\talias\n// 合并计算生成量 hidden\n#\t1\tSRC\tstatus\tOP1\n</合并计算参与量信息>\n",
  };
  for(const auto &section:cases){
    const auto result=inspectRcd(begin+section+end);
    QVERIFY2(bool(result),qPrintable(result.error));
    QVERIFY2(result.value.value("compositeClassificationUncertain").toBool(),section.constData());
    QVERIFY(result.value.value("rows").toArray().at(0).toObject().value("composite").toBool());
  }
  QVERIFY(!inspectRcd(begin+open+header+row+end));
  QVERIFY(!inspectRcd(begin+open+header+row+"</合并计算参与量信息>\n"+end));
 }
 void missingParticipantDoesNotHideGeneratedOutputs() {
  const QByteArray rcd=R"(<!Entity=RCD>
<合并计算生成量>
@	sn	merge_des	data_id	alias	expression	type	private
#	1	name	DST1	ALIAS1	OP1	YX	NULL
</合并计算生成量>
<合并计算参与量信息>
@	sn	reference	des	alias
#	1	NULL	status	OP1
#	2	SRC	status	NULL
</合并计算参与量信息>
<遥信转发信息>
@	sn	yx_no	reference	des	alias	type	negative	timeTag	private
#	1	1	SRC	status	NULL	SinglePoint	Positive	false	NULL
#	2	2	DST1	generated	NULL	SinglePoint	Positive	false	NULL
#	3	3	ALIAS1	generated	NULL	SinglePoint	Positive	false	NULL
</遥信转发信息>
)";
  const auto result=inspectRcd(rcd);QVERIFY2(bool(result),qPrintable(result.error));
  QVERIFY(!result.value.value("compositeClassificationUncertain").toBool());
  const auto rows=result.value.value("rows").toArray();QCOMPARE(rows.size(),3);
  QCOMPARE(rows[0].toObject().value("composite").toBool(),false);
  QCOMPARE(rows[1].toObject().value("composite").toBool(),true);
  QCOMPARE(rows[2].toObject().value("composite").toBool(),true);
 }
 void badInputBounded() {
  QVERIFY(!inspectRcd(QByteArray(1024*1024+1,'a')));
  QVERIFY(!inspectRcd(QByteArray("<!Entity=RCD>\n<合并计算生成量>\n")));
  QVERIFY(!inspectRcd(QByteArray("<!Entity=RCD>\n")+QByteArray(8193,'a')));
 }
 void frameworkSamples() {
  const QString root=qEnvironmentVariable("POWERCOMM_FRAMEWORK_TEST_DATA");if(root.isEmpty())QSKIP("Set POWERCOMM_FRAMEWORK_TEST_DATA for external samples");
  const QStringList samples={"stations/卫通变/_卫通变_.rcd","stations/星中变/001.rcd","stations/荡田变/_荡田变_.rcd","stations/镇边堡站大同/YANGGAI8.30.22.09.rcd","unclassified/rcd/U0005_业绩.rcd"};
  for(const auto &name:samples){QFile file(root+"/"+name);QVERIFY2(file.open(QIODevice::ReadOnly),qPrintable(name));const auto result=inspectRcd(file.readAll());QVERIFY2(bool(result),qPrintable(name+": "+result.error));QVERIFY(!result.value.value("rows").toArray().isEmpty());QVERIFY2(!result.value.value("compositeClassificationUncertain").toBool(),qPrintable(name));
   PowerComm::Data::RcdParser parser;QVERIFY2(bool(parser.parse(root+"/"+name)),qPrintable(name));const auto generated=parser.mergedExpressions();
   for(const auto &entry:result.value.value("rows").toArray()) {const auto row=entry.toObject();if(row.value("kind")!="yx"&&row.value("kind")!="yc")continue;
    const bool frameworkComposite=generated.contains(row.value("reference").toString().trimmed().toUpper());QCOMPARE(row.value("composite").toBool(),frameworkComposite);
   }
  }
 }
};
QTEST_GUILESS_MAIN(RcdInspectionTest)
#include "test_rcd_inspection.moc"
