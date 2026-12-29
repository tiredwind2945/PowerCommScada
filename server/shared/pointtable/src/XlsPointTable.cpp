#include "powercomm/pointtable/XlsPointTable.h"
#include <QMap>
#include <QSet>
#include <QtEndian>
#include <cmath>
#include <cstring>
#include <limits>
namespace powercomm::pointtable {
namespace {
using Import=PointTableImport;
struct Failure { QString code,message; int row=0,column=-1; bool cancelled=false; };
[[noreturn]] void stop(){throw Failure{"CANCELLED",QStringLiteral("已取消"),0,-1,true};}
[[noreturn]] void fail(QString message){throw Failure{"XLS_INVALID",message};}
quint16 u16(const QByteArray &b,qsizetype p){if(p<0||p+2>b.size())fail("XLS 数据截断");return qFromLittleEndian<quint16>(reinterpret_cast<const uchar*>(b.constData()+p));}
quint32 u32(const QByteArray &b,qsizetype p){if(p<0||p+4>b.size())fail("XLS 数据截断");return qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(b.constData()+p));}
constexpr quint32 End=0xfffffffeU, Free=0xffffffffU;
struct Sheet {QString name; quint32 offset;};
struct Book {
 QByteArray data; QVector<Sheet> sheets; QStringList strings; QVector<quint16> formats;
 Import::Cancel cancel;
 void check(){if(cancel&&cancel())stop();}
 explicit Book(const QByteArray &source,Import::Cancel token = {}):cancel(std::move(token)) {
  check();
  if(source.size()<512||source.size()>Import::MaximumBytes||source.left(8)!=QByteArray::fromHex("d0cf11e0a1b11ae1"))fail("XLS 文件头或大小无效");
  if(u16(source,28)!=0xfffe||u16(source,26)!=3||u16(source,30)!=9||u16(source,32)!=6||source.size()%512)fail("仅支持 512 字节扇区的 Excel 97–2003 工作簿");
  const quint32 count=(source.size()/512)-1, fatCount=u32(source,44);
  if(!fatCount||fatCount>109||u32(source,72)!=0||u32(source,68)!=End)fail("XLS FAT 超出支持范围");
  QVector<quint32> fat;QSet<quint32> fatSectors;
  for(quint32 i=0;i<fatCount;i++) {quint32 sector=u32(source,76+i*4);if(sector>=count||fatSectors.contains(sector))fail("XLS FAT 扇区无效");fatSectors.insert(sector);for(int j=0;j<128;j++)fat.append(u32(source,(sector+1)*512+j*4));}
  auto chain=[&](quint32 first,qsizetype max)->QByteArray {
   QByteArray out;QSet<quint32> seen;quint32 s=first;
   while(s!=End){check();if(s>=count||s>=quint32(fat.size())||seen.contains(s)||fatSectors.contains(s)||out.size()+512>max)fail("XLS 扇区链无效或超限");seen.insert(s);out.append(source.constData()+(s+1)*512,512);s=fat[s];}return out;
  };
  const auto dir=chain(u32(source,48),Import::MaximumBytes);quint32 first=End,size=0;int found=0;
  for(qsizetype i=0;i+128<=dir.size();i+=128){const auto len=u16(dir,i+64);if(dir[i+66]!=2)continue;if(len<2||len>64||len%2)fail("XLS 目录名称无效");QString name;for(int j=0;j<len-2;j+=2)name.append(QChar(u16(dir,i+j)));if(name!="Workbook"&&name!="Book")continue;if(u32(dir,i+124))fail("XLS 工作簿过大");size=u32(dir,i+120);first=u32(dir,i+116);++found;}
  if(found!=1||size<4096||size>Import::MaximumBytes)fail("XLS 工作簿流缺失、重复或不受支持");
  data=chain(first,Import::MaximumBytes);if(data.size()<size)fail("XLS 工作簿流截断");data.truncate(size);parseGlobals();
 }
 struct SegmentCursor {
  QVector<QByteArray> segments; int segment=0;qsizetype pos=0;
  quint8 byte(){while(segment<segments.size()&&pos>=segments[segment].size()){++segment;pos=0;}if(segment>=segments.size())fail("XLS 共享字符串截断");return quint8(segments[segment][pos++]);}
  quint16 word(){quint16 a=byte();return a|(quint16(byte())<<8);}
  quint32 dword(){quint32 a=word();return a|(quint32(word())<<16);}
  void skip(quint64 n){if(n>16*1024*1024)fail("XLS 字符串附加数据超限");while(n--)byte();}
  QString str(){const auto count=word();quint8 flags=byte();if(flags&~0x0d)fail("XLS 字符串标志不受支持");quint16 rich=flags&8?word():0;quint32 ext=flags&4?dword():0;if(count>Import::MaximumFieldUnits)fail("XLS 字段超过 2048 字符");QString text;bool wide=flags&1;
   for(int i=0;i<count;i++) {if(segment>=segments.size())fail("XLS 共享字符串截断");if(pos==segments[segment].size()){++segment;pos=0;if(segment>=segments.size())fail("XLS 共享字符串截断");const auto encoding=byte();if(encoding>1)fail("XLS 字符串续段无效");wide=encoding;}
    const auto lo=byte();if(wide){if(pos>=segments[segment].size())fail("XLS 宽字符跨越续段");text.append(QChar(lo|(quint16(byte())<<8)));}else text.append(QChar(lo));}
   skip(quint64(rich)*4+ext);return text;
  }
 };
 void parseGlobals(){
  if(data.size()<8||u16(data,0)!=0x0809||u16(data,4)!=0x0600||u16(data,6)!=5)fail("仅支持 BIFF8 工作簿");
  qsizetype p=0;bool eof=false,sst=false;QSet<QString> names;
  while(p+4<=data.size()){check();const auto type=u16(data,p),n=u16(data,p+2);qsizetype start=p+4,next=start+n;if(next>data.size())fail("XLS 记录截断");
   if(type==0x2f)fail("不支持加密 XLS");
   if(type==0xe0){if(n<4||formats.size()>=4096)fail("XLS 样式无效或超限");formats.append(u16(data,start+2));}
   if(type==0x85){if(n<8)fail("XLS 工作表描述无效");const int count=quint8(data[start+6]);const auto flags=quint8(data[start+7]);if(!count||count>128||flags>1||8+count*(flags?2:1)>n||quint8(data[start+5])!=0)fail("XLS 工作表名称或类型不受支持");QString name;for(int j=0;j<count;j++)name.append(QChar(flags?u16(data,start+8+j*2):quint8(data[start+8+j])));if(names.contains(name)||sheets.size()>=32)fail("XLS 工作表名称重复或数量超限");names.insert(name);sheets.append({name,u32(data,start)});}
   if(type==0xfc){if(sst||n<8)fail("XLS 共享字符串表无效");sst=true;SegmentCursor c;c.segments.append(data.mid(start,n));qsizetype q=next;while(q+4<=data.size()&&u16(data,q)==0x3c){auto l=u16(data,q+2);if(q+4+l>data.size())fail("XLS 字符串续段截断");c.segments.append(data.mid(q+4,l));q+=4+l;}c.dword();const auto unique=c.dword();if(unique>100000)fail("XLS 共享字符串数量超限");for(quint32 i=0;i<unique;i++){check();strings.append(c.str());}next=q;}
   if(type==0x0a){eof=true;break;}p=next;
  }
  if(!eof||sheets.isEmpty())fail("XLS 工作簿结构无效");
  for(const auto &s:sheets)if(s.offset+8>quint32(data.size())||u16(data,s.offset)!=0x0809||u16(data,s.offset+4)!=0x0600||u16(data,s.offset+6)!=0x0010)fail("XLS 工作表偏移无效");
 }
};
QString number(double n){if(!std::isfinite(n))fail("XLS 数字无效");return QString::number(n,'g',15);}
// BIFF8 LABEL contains a cell reference followed by an inline Unicode string.
QString inlineLabel(const QByteArray &data, qsizetype start, int length) {
    if (length < 9) fail(QStringLiteral("XLS 文本记录截断"));
    const int characters = u16(data, start + 6);
    const auto flags = quint8(data[start + 8]);
    if (flags > 1 || characters > Import::MaximumFieldUnits)
        fail(QStringLiteral("XLS 文本记录编码或长度不受支持"));
    const int width = flags ? 2 : 1;
    if (length != 9 + characters * width) fail(QStringLiteral("XLS 文本记录长度无效"));
    QString text;
    text.reserve(characters);
    for (int i = 0; i < characters; ++i) {
        const auto position = start + 9 + i * width;
        text.append(QChar(flags ? u16(data, position) : quint8(data[position])));
    }
    return text;
}
double rk(quint32 v){double d;if(v&2)d=double(qint32(v)>>2);else {quint64 raw=quint64(v&0xfffffffcU)<<32;std::memcpy(&d,&raw,8);}return (v&1)?d/100:d;}
QJsonObject problem(int column,QString code,QString message){return {{"column",column},{"code",code},{"message",message}};}
Import::ReadError read(Book &b,const QString &name,int header,const std::function<bool(const Import::Record&)> &consume,const Import::Callbacks &callbacks,int maximumRecords,bool preserveExtraColumns=false){
 if(maximumRecords<1||maximumRecords>11000)fail("XLS 扫描预算无效");
 if(header<1||header>1000||name.isEmpty()||name.size()>128)fail("请选择工作表及 1～1000 的表头行");auto it=std::find_if(b.sheets.cbegin(),b.sheets.cend(),[&](const Sheet&s){return s.name==name;});if(it==b.sheets.cend())fail("所选 XLS 工作表不存在");
 QMap<int,Import::Record> rows;QSet<quint64> cells;qsizetype p=it->offset;bool eof=false;int cellCount=0;qsizetype textUnits=0;
 auto cell=[&](int row,int col,QString value,QString issue={}){if(row<0||row>=65536||col<0||col>=Import::MaximumColumns)fail("XLS 单元格超出行列预算");if(++cellCount>200000)fail("XLS 单元格超出预算");const quint64 key=(quint64(row)<<16)|col;if(cells.contains(key))fail("XLS 单元格坐标重复");cells.insert(key);if(row+1<header)return;textUnits+=value.size();if(textUnits>4*1024*1024)fail("XLS 展开文本超出预算");if(!rows.contains(row+1)&&rows.size()>=maximumRecords)fail("XLS 工作表超出行数预算");auto &r=rows[row+1];r.row=row+1;while(r.cells.size()<=col)r.cells.append(QString{});r.cells[col]=value;if(!issue.isEmpty())r.errors.append(problem(col,"XLS_CELL_UNSUPPORTED",issue));};
 auto numericIssue=[&](int xf)->QString {if(xf<0||xf>=b.formats.size())fail("XLS 数字样式索引无效");auto f=b.formats[xf];return ((f>=14&&f<=22)||(f>=45&&f<=47)||f>=164)?QStringLiteral("日期或自定义格式数字须先转换为明确文本"):QString{};};
 while(p+4<=b.data.size()){if(callbacks.cancelled&&callbacks.cancelled())return {"CANCELLED","已取消",0,-1,true};const int type=u16(b.data,p),n=u16(b.data,p+2);const qsizetype s=p+4,e=s+n;if(e>b.data.size())fail("XLS 工作表记录截断");if(type==0x0a){eof=true;break;}
  if(type==0xfd||type==0x203||type==0x27e||type==0x205||type==0x06||type==0x201){if(n<6)fail("XLS 单元格记录截断");int row=u16(b.data,s),col=u16(b.data,s+2);if(type==0x201){p=e;continue;}if(type==0xfd){if(n!=10||u32(b.data,s+6)>=quint32(b.strings.size()))fail("XLS 字符串索引无效");cell(row,col,b.strings[u32(b.data,s+6)]);}else if(type==0x203){if(n!=14)fail("XLS 数字记录无效");quint64 raw=qFromLittleEndian<quint64>(reinterpret_cast<const uchar*>(b.data.constData()+s+6));double d;std::memcpy(&d,&raw,8);cell(row,col,number(d),numericIssue(u16(b.data,s+4)));}else if(type==0x27e){if(n!=10)fail("XLS RK 数字记录无效");cell(row,col,number(rk(u32(b.data,s+6))),numericIssue(u16(b.data,s+4)));}else if(type==0x205){if(n!=8)fail("XLS 布尔记录无效");cell(row,col,QString::number(quint8(b.data[s+6])),quint8(b.data[s+7])?QStringLiteral("错误单元格不可导入"):QString{});}else cell(row,col,{},QStringLiteral("公式单元格不可导入"));}
  else if(type==0xbd){if(n<12||(n-6)%6)fail("XLS 多数字记录无效");const int row=u16(b.data,s),first=u16(b.data,s+2),last=u16(b.data,e-2);if(last<first||last-first+1!=(n-6)/6)fail("XLS 多数字列范围无效");for(int j=first;j<=last;j++)cell(row,j,number(rk(u32(b.data,s+4+(j-first)*6+2))),numericIssue(u16(b.data,s+4+(j-first)*6)));}
  else if(type==0x204){const auto text=inlineLabel(b.data,s,n);cell(u16(b.data,s),u16(b.data,s+2),text);}
  else if(type==0x00d6)fail("XLS 含不受支持的富文本单元格记录");
  p=e;
 }
 if(!eof)fail("XLS 工作表缺少结束标记");if(rows.size()>maximumRecords)fail("XLS 工作表超出行数预算");Import::Record heading=rows.value(header,{header,{},{}});while(!heading.cells.isEmpty()&&heading.cells.last().isEmpty())heading.cells.removeLast();const int width=heading.cells.size();if(!heading.errors.isEmpty())return {"XLS_HEADER_INVALID",QStringLiteral("表头含不受支持的公式或数字格式"),header,-1,false};if(!consume(heading))return {};
 for(auto r=rows.upperBound(header);r!=rows.end();++r){auto record=r.value();if(!preserveExtraColumns&&record.cells.size()>width){bool extra=false;for(int i=width;i<record.cells.size();i++)extra|=!record.cells[i].trimmed().isEmpty();if(extra)record.errors.append(problem(width,"ROW_COLUMN_COUNT","数据行在表头列宽以外包含值"));record.cells=record.cells.mid(0,width);}while(record.cells.size()<width)record.cells.append(QString{});if(!consume(record))break;}return {};
}
}
XlsPointTable::Inspection XlsPointTable::inspect(const QByteArray &bytes,const QString &name,int header,const Import::Cancel &cancel,int maximumRecords){Inspection result;result.headerRow=header;try{Book b(bytes,cancel);for(const auto&s:b.sheets)result.sheets.append(QJsonObject{{"name",s.name}});if(!name.isEmpty()){result.selectedSheet=name;Import::Callbacks cb{{},cancel,{}};bool first=true;auto err=read(b,name,header,[&](const Import::Record&r){if(first){for(int i=0;i<r.cells.size();i++)result.headers.append(QJsonObject{{"index",i},{"name",r.cells[i]}});first=false;}else if(result.sampleRows.size()<5)result.sampleRows.append(QJsonObject{{"row",r.row},{"cells",QJsonArray::fromStringList(r.cells)}});return result.sampleRows.size()<5;},cb,maximumRecords);if(!err.code.isEmpty()){result.code=err.code;result.message=err.message;result.cancelled=err.cancelled;return result;}}result.valid=true;}catch(const Failure &e){result.code=e.code;result.message=e.message;result.cancelled=e.cancelled;}return result;}
Import::ReadError XlsPointTable::readRecords(const QByteArray &bytes,const QString &name,int header,const std::function<bool(const Import::Record&)> &consume,const Import::Callbacks &cb,int maximumRecords,bool preserveExtraColumns){try{Book b(bytes,cb.cancelled);return read(b,name,header,consume,cb,maximumRecords,preserveExtraColumns);}catch(const Failure&e){return {e.code,e.message,e.row,e.column,e.cancelled};}}
}
