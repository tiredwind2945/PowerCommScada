#include "powercommscada/report/Report.h"
#include <QJsonDocument>
#include <QXmlStreamWriter>
#include <QtEndian>
#include <zlib.h>
namespace powercommscada::report {
namespace {
void u16(QByteArray &b,quint16 n){char x[2];qToLittleEndian(n,x);b.append(x,2);}void u32(QByteArray &b,quint32 n){char x[4];qToLittleEndian(n,x);b.append(x,4);}
QString col(int i){QString r;do{r.prepend(QChar('A'+i%26));i=i/26-1;}while(i>=0);return r;}
QString text(QJsonValue v){return v.isObject()&&v.toObject().contains("kind")?valueText(v):v.isObject()?QString::fromUtf8(QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact)):v.isArray()?QString::fromUtf8(QJsonDocument(v.toArray()).toJson(QJsonDocument::Compact)):valueText(v);}
QByteArray sheet(const QStringList &headers,const QJsonArray &rows,const QStringList &keys){
 QByteArray b;QXmlStreamWriter w(&b);w.writeStartDocument();w.writeStartElement("worksheet");w.writeDefaultNamespace("http://schemas.openxmlformats.org/spreadsheetml/2006/main");w.writeStartElement("sheetViews");w.writeStartElement("sheetView");w.writeAttribute("workbookViewId","0");w.writeEmptyElement("pane");w.writeAttribute("ySplit","1");w.writeAttribute("topLeftCell","A2");w.writeAttribute("state","frozen");w.writeEndElement();w.writeEndElement();w.writeStartElement("sheetData");
 auto row=[&](int n,const QStringList &cells){w.writeStartElement("row");w.writeAttribute("r",QString::number(n));for(int i=0;i<cells.size();++i){w.writeStartElement("c");w.writeAttribute("r",col(i)+QString::number(n));w.writeAttribute("t","inlineStr");w.writeStartElement("is");w.writeTextElement("t",cells[i]);w.writeEndElement();w.writeEndElement();}w.writeEndElement();};row(1,headers);
 int n=2;for(auto v:rows){QStringList cells;for(const auto &k:keys)cells.append(text(v.toObject()[k]));for(const auto &cell:cells)if(cell.size()>32767)return {};row(n++,cells);if(b.size()>128*1024*1024)return {};}
 w.writeEndElement();w.writeEmptyElement("pageSetup");w.writeAttribute("orientation","landscape");w.writeAttribute("paperSize","9");w.writeEndElement();w.writeEndDocument();return w.hasError()?QByteArray{}:b;
}
}
QByteArray workbook(const QJsonObject &task,const QJsonArray &rows,QString *error){
 auto fail=[&](){if(error)*error=QStringLiteral("Excel超过32MiB预算或内容无效");return QByteArray{};};if(rows.size()>MaximumRows)return fail();
 QVector<QPair<QByteArray,QByteArray>> files;
 files.append(QPair<QByteArray,QByteArray>{"[Content_Types].xml",R"(<?xml version="1.0" encoding="UTF-8"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="xml" ContentType="application/xml"/><Override PartName="/xl/workbook.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"/><Override PartName="/xl/worksheets/sheet1.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/><Override PartName="/xl/worksheets/sheet2.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/><Override PartName="/xl/worksheets/sheet3.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/></Types>)"});
 files.append(QPair<QByteArray,QByteArray>{"_rels/.rels",R"(<?xml version="1.0"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="xl/workbook.xml"/></Relationships>)"});
 files.append(QPair<QByteArray,QByteArray>{"xl/workbook.xml",QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?><workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><sheets><sheet name=\"说明\" sheetId=\"1\" r:id=\"rId1\"/><sheet name=\"结果\" sheetId=\"2\" r:id=\"rId2\"/><sheet name=\"质量与取值证据\" sheetId=\"3\" r:id=\"rId3\"/></sheets></workbook>").toUtf8()});
 files.append(QPair<QByteArray,QByteArray>{"xl/_rels/workbook.xml.rels",R"(<?xml version="1.0"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet" Target="worksheets/sheet1.xml"/><Relationship Id="rId2" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet" Target="worksheets/sheet2.xml"/><Relationship Id="rId3" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet" Target="worksheets/sheet3.xml"/></Relationships>)"});
 const auto kind=task["kind"].toString();
 const bool eventReport=kind=="alarms"||kind=="soe";
 const bool retentionCoverage=task["algorithmVersion"]==QStringLiteral("central-report-v3");
 QJsonArray metadata;
 for(auto it=task.begin();it!=task.end();++it){
  if(eventReport&&it.key()=="toleranceMinutes")continue;
  metadata.append(QJsonObject{{"key",it.key()},{"value",it.value()}});
 }
 metadata.append(QJsonObject{{"key","状态说明"},{"value",QStringLiteral("valid=有效；missing=缺数；expired=前值超时；badQuality=质量不合格；historyDisabled=未启用历史；")
    + (retentionCoverage?QStringLiteral("retainedGap=历史已清理；partialRetainedGap=部分历史已清理；"):QStringLiteral("retainedGap=已清理缺口；"))
    + QStringLiteral("nonNumeric=非数值量；recoveryGap=恢复证据缺口；replay=恢复补发；runtime=既有运行记录；activated/recovered/acknowledged=发生/恢复/确认")}});
 const auto generated=QDateTime::fromString(task["generatedAt"].toString(),Qt::ISODateWithMs);if(generated.isValid())metadata.append(QJsonObject{{"key","生成时刻（北京时间）"},{"value",localTime(generated.toSecsSinceEpoch())}});
 if(eventReport){
  metadata.append(QJsonObject{{"key","事件说明"},{"value",QStringLiteral("北京时间按原接收时间筛选事件，保留原始源时标、质量和来源。")}});
 }else{
  metadata.append(QJsonObject{{"key","取值说明"},{"value",QStringLiteral("按北京时间的接收或计算时间，每小时取前值。最近坏值不跳过。文本单元格保留精确值。")}});
  if(kind=="statistics")metadata.append(QJsonObject{{"key","统计说明"},{"value",QStringLiteral("有效格数不代表采集完整率。均值最多保留18位小数。")}});
 }
 files.append(QPair<QByteArray,QByteArray>{"xl/worksheets/sheet1.xml",sheet({"项目","内容"},metadata,{"key","value"})});
 QStringList resultHeaders{"点位ID","名称","单位","时刻","日期","分段","值","状态","有效格数","预期格数","均值","最小值","最小值时间","最大值","最大值时间","记录来源","源时标","质量","节点来源","原修订"};
 QStringList resultKeys{"pointId","name","unit","time","date","segment","value","status","validSlots","expectedSlots","mean","minimum","minimumTime","maximum","maximumTime","origin","sourceTime","quality","source","configRevision"};
 if(retentionCoverage){
  resultHeaders.append(QStringLiteral("历史保留起点"));resultKeys.append(QStringLiteral("retainedFrom"));
  if(kind=="statistics"){resultHeaders.append(QStringLiteral("清理影响格数"));resultKeys.append(QStringLiteral("retainedSlots"));}
 }
 files.append(QPair<QByteArray,QByteArray>{"xl/worksheets/sheet2.xml",sheet(resultHeaders,rows,resultKeys)});
 QJsonArray evidenceRows;for(auto v:rows){auto row=v.toObject();auto evidence=row["evidence"].toObject();auto hours=evidence.take("hours").toArray();row["evidence"]=evidence;evidenceRows.append(row);for(auto hour:hours)evidenceRows.append(hour);if(evidenceRows.size()>200000)return fail();}
 files.append(QPair<QByteArray,QByteArray>{"xl/worksheets/sheet3.xml",sheet({"点位ID","名称","时刻","实际取值时间","状态","原始证据"},evidenceRows,{"pointId","name","time","sampleTime","status","evidence"})});
 QByteArray output,central;for(auto f:files){if(f.second.isEmpty())return fail();const auto rawSize=f.second.size();z_stream stream{};if(deflateInit2(&stream,Z_DEFAULT_COMPRESSION,Z_DEFLATED,-MAX_WBITS,8,Z_DEFAULT_STRATEGY)!=Z_OK)return fail();QByteArray compressed;compressed.resize(deflateBound(&stream,rawSize));stream.next_in=reinterpret_cast<Bytef *>(f.second.data());stream.avail_in=rawSize;stream.next_out=reinterpret_cast<Bytef *>(compressed.data());stream.avail_out=compressed.size();const auto compressedStatus=deflate(&stream,Z_FINISH);compressed.resize(stream.total_out);deflateEnd(&stream);if(compressedStatus!=Z_STREAM_END||output.size()+compressed.size()>MaximumFileBytes)return fail();auto crc=crc32(0,reinterpret_cast<const Bytef *>(f.second.constData()),f.second.size());auto offset=output.size();u32(output,0x04034b50);u16(output,20);u16(output,0x800);u16(output,8);u16(output,0);u16(output,33);u32(output,crc);u32(output,compressed.size());u32(output,rawSize);u16(output,f.first.size());u16(output,0);output+=f.first;output+=compressed;
 u32(central,0x02014b50);u16(central,20);u16(central,20);u16(central,0x800);u16(central,8);u16(central,0);u16(central,33);u32(central,crc);u32(central,compressed.size());u32(central,rawSize);u16(central,f.first.size());u16(central,0);u16(central,0);u16(central,0);u16(central,0);u32(central,0);u32(central,offset);central+=f.first;}
 auto offset=output.size();output+=central;u32(output,0x06054b50);u16(output,0);u16(output,0);u16(output,files.size());u16(output,files.size());u32(output,central.size());u32(output,offset);u16(output,0);if(output.size()>MaximumFileBytes)return fail();return output;
}
}
