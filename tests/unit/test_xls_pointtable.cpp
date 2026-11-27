#include "powercomm/pointtable/XlsPointTable.h"
#include <QtTest>
#include <QFile>
#include <QtEndian>
using namespace powercomm::pointtable;
namespace {
QByteArray le16(quint16 v){QByteArray b(2,0);qToLittleEndian(v,reinterpret_cast<uchar*>(b.data()));return b;}
QByteArray le32(quint32 v){QByteArray b(4,0);qToLittleEndian(v,reinterpret_cast<uchar*>(b.data()));return b;}
void put16(QByteArray &b,int p,quint16 v){qToLittleEndian(v,reinterpret_cast<uchar*>(b.data()+p));}
void put32(QByteArray &b,int p,quint32 v){qToLittleEndian(v,reinterpret_cast<uchar*>(b.data()+p));}
QByteArray rec(quint16 t,const QByteArray &v={}){return le16(t)+le16(v.size())+v;}
QByteArray makeSheet(int variant=0){
 QByteArray bof=rec(0x809,le16(0x600)+le16(0x10));QByteArray data=bof;
 auto label=[](int row,int col,int id){return rec(0xfd,le16(row)+le16(col)+le16(0)+le32(id));};
 if(variant==8 || variant==9){
  data+=rec(0x204,le16(0)+le16(0)+le16(0)+le16(2)+QByteArray(1,1)+le16(0x70b9)+le16(0x540d));
  data+=rec(0x204,le16(1)+le16(0)+le16(0)+le16(variant==8?3:4)+QByteArray(1,0)+"ABC");
  return data+rec(0x0a);
 }
 data+=label(0,0,0);data+=label(1,0,1);if(variant==1)data+=label(1,0,1);
 if(variant==2)data+=rec(0x06,le16(2)+le16(0)+le16(0)+QByteArray(14,0));
 if(variant==3)data+=label(2,64,1);if(variant==5)for(int row=2;row<=10001;row++)data+=label(row,0,1);if(variant==6)data+=label(1,1,2);if(variant==7)data+=label(1,1,1);data+=rec(0x0a);return data;
}
QByteArray fixture(int variant=0){
 QByteArray bof=rec(0x809,le16(0x600)+le16(5));QByteArray xf=rec(0xe0,QByteArray(4,0));
 const bool whitespace=variant==6;QByteArray sst=le32(whitespace?3:2)+le32(whitespace?3:2)+le16(4)+QByteArray(1,0)+"Name"+le16(5)+QByteArray(1,0)+"AB";
 QByteArray continuation=QByteArray(1,0)+"CDE";if(whitespace)continuation+=le16(2)+QByteArray(1,0)+"  ";
 QByteArray strings=rec(0xfc,sst)+rec(0x3c,continuation);
 QByteArray bounds=rec(0x85,le32(0)+QByteArray(2,0)+QByteArray(1,5)+QByteArray(1,0)+"Sheet");
 QByteArray encryption=variant==4?rec(0x2f,QByteArray(4,0)):QByteArray{};
 int offset=bof.size()+xf.size()+bounds.size()+encryption.size()+strings.size()+4;put32(bounds,4,offset);
 QByteArray workbook=bof+xf+bounds+encryption+strings+rec(0x0a)+makeSheet(variant);int sectors=qMax(8,(workbook.size()+511)/512);workbook.resize(sectors*512);int fatSectors=(1+sectors+2+127)/128;
 QByteArray file(512*(2+sectors+fatSectors),0);QByteArray sig=QByteArray::fromHex("d0cf11e0a1b11ae1");file.replace(0,8,sig);put16(file,26,3);put16(file,28,0xfffe);put16(file,30,9);put16(file,32,6);put32(file,44,fatSectors);put32(file,48,0);put32(file,68,0xfffffffe);put32(file,72,0);for(int i=0;i<109;i++)put32(file,76+4*i,0xffffffff);for(int i=0;i<fatSectors;i++)put32(file,76+4*i,1+sectors+i);
 // Directory sector 0 points to regular workbook sectors 1..8.
 QByteArray name;for(char c:QByteArray("Workbook"))name+=le16(c);name+=le16(0);file.replace(512,name.size(),name);put16(file,512+64,name.size());file[512+66]=2;put32(file,512+116,1);put32(file,512+120,workbook.size());
 file.replace(1024,workbook.size(),workbook);int fat=512*(2+sectors);for(int i=0;i<128*fatSectors;i++)put32(file,fat+i*4,0xffffffff);put32(file,fat,0xfffffffe);for(int i=1;i<=sectors;i++)put32(file,fat+i*4,i==sectors?0xfffffffe:i+1);for(int i=0;i<fatSectors;i++)put32(file,fat+(1+sectors+i)*4,0xfffffffd);return file;
}
}
class XlsPointTableTest:public QObject {
 Q_OBJECT
private slots:
 void continuationAndRows(){auto b=fixture();auto i=XlsPointTable::inspect(b);QVERIFY2(i.valid,qPrintable(i.message));QCOMPARE(i.sheets.size(),1);QVector<PointTableImport::Record> rows;auto e=XlsPointTable::readRecords(b,"Sheet",1,[&](const auto &r){rows.append(r);return true;});QVERIFY2(e.code.isEmpty(),qPrintable(e.message));QCOMPARE(rows.size(),2);QCOMPARE(rows[0].cells[0],QString("Name"));QCOMPARE(rows[1].cells[0],QString("ABCDE"));auto v=XlsPointTable::inspect(b,"Sheet",2);QVERIFY(v.valid);QCOMPARE(v.headers[0].toObject()["name"].toString(),QString("ABCDE"));}
 void inlineLabelsReadBothUnicodeEncodings() {
  const auto table=XlsPointTable::inspect(fixture(8),"Sheet");
  QVERIFY2(table.valid,qPrintable(table.message));
  QCOMPARE(table.headers.first().toObject().value("name").toString(),QStringLiteral("点名"));
  QCOMPARE(table.sampleRows.first().toObject().value("cells").toArray().first().toString(),QStringLiteral("ABC"));
  const auto invalid=XlsPointTable::inspect(fixture(9),"Sheet");
  QVERIFY(!invalid.valid);
  QCOMPARE(invalid.code,QStringLiteral("XLS_INVALID"));
 }
 void optionalRecordScanBudgetIsEnforced(){const auto b=fixture();auto consume=[](const auto &){return true;};
  QVERIFY(!XlsPointTable::readRecords(b,"Sheet",1,consume,{},1).code.isEmpty());
  QVERIFY(XlsPointTable::readRecords(b,"Sheet",1,consume,{},2).code.isEmpty());
  QVERIFY(!XlsPointTable::inspect(b,"Sheet",1,{},1).valid);
  QVERIFY(XlsPointTable::inspect(b,"Sheet",1,{},2).valid);
  QVERIFY(!XlsPointTable::readRecords(b,"Sheet",1,consume,{},11001).code.isEmpty());
 }
 void rejectBroken(){auto b=fixture();b.chop(1);QVERIFY(!XlsPointTable::inspect(b).valid);b=fixture();put32(b,512*10+4,1);QVERIFY(!XlsPointTable::inspect(b).valid);b=fixture();put32(b,512*10+4,99);QVERIFY(!XlsPointTable::inspect(b).valid);QVERIFY(!XlsPointTable::inspect(fixture(4)).valid);QVERIFY(!XlsPointTable::inspect(QByteArray(2*1024*1024+1,'a')).valid);}
 void cellsAreChecked(){for(int v:{1,3,5}){auto e=XlsPointTable::readRecords(fixture(v),"Sheet",1,[](const auto&){return true;});QVERIFY2(!e.code.isEmpty(),qPrintable(QString::number(v)));}bool formula=false;auto e=XlsPointTable::readRecords(fixture(2),"Sheet",1,[&](const auto&r){if(r.row==3)formula=!r.errors.isEmpty();return true;});QVERIFY(e.code.isEmpty());QVERIFY(formula);}
 void outsideHeaderWhitespaceIsEmpty(){for(int variant:{6,7}){bool columnError=false;const auto e=XlsPointTable::readRecords(fixture(variant),"Sheet",1,[&](const auto&r){for(const auto &v:r.errors)if(v.toObject()["code"]=="ROW_COLUMN_COUNT")columnError=true;return true;});QVERIFY2(e.code.isEmpty(),qPrintable(e.message));QCOMPARE(columnError,variant==7);}}
 void cancellation(){auto i=XlsPointTable::inspect(fixture(),{},1,[]{return true;});QVERIFY(!i.valid);QVERIFY(i.cancelled);}
 void externalSample(){auto path=qEnvironmentVariable("POWERCOMM_POINTTABLE_SAMPLE_XLS");if(path.isEmpty())QSKIP("POWERCOMM_POINTTABLE_SAMPLE_XLS not provided");QFile f(path);QVERIFY(f.open(QIODevice::ReadOnly));auto b=f.readAll();auto i=XlsPointTable::inspect(b);QVERIFY2(i.valid,qPrintable(i.message));QCOMPARE(i.sheets.size(),4);QCOMPARE(i.sheets[2].toObject()["name"].toString(),QStringLiteral("单点遥信"));int count=0;QVector<PointTableImport::Record> rows;auto e=XlsPointTable::readRecords(b,QStringLiteral("单点遥信"),1,[&](const auto&r){++count;if(count<=4)rows.append(r);return true;});QVERIFY2(e.code.isEmpty(),qPrintable(e.message));QCOMPARE(count,2125);QCOMPARE(rows[0].cells[0],QStringLiteral("上传序号"));QCOMPARE(rows[0].cells[2],QStringLiteral("描述"));QCOMPARE(rows[1].cells[0],QStringLiteral("1"));QCOMPARE(rows[1].cells[1],QStringLiteral("0"));QCOMPARE(rows[1].cells[2],QStringLiteral("备用"));QCOMPARE(rows[2].cells[2],QStringLiteral("事故总信号"));QCOMPARE(rows[2].cells[3],QStringLiteral("110kV"));auto second=XlsPointTable::inspect(b,QStringLiteral("单点遥信"),2);QVERIFY2(second.valid,qPrintable(second.message));QCOMPARE(second.headers[2].toObject()["name"].toString(),QStringLiteral("备用"));}
};
QTEST_GUILESS_MAIN(XlsPointTableTest)
#include "test_xls_pointtable.moc"
