#include "powercommscada/project/RcdInspection.h"
#include <powercomm/data/parser/rcdparser.h>
#include <QJsonArray>
#include <QSet>
#include <QRegularExpression>
#include <QTemporaryFile>
#include <algorithm>
#include <cmath>

static_assert(PowerComm::Data::RCD_PARSER_ABI_VERSION == 4, "RCD parser ABI mismatch");

namespace powercommscada::project {
namespace {
constexpr qsizetype MaxBytes=1024*1024, MaxLine=8192, MaxLines=14000;
RcdInspectionResult error(QString value) { return {{},std::move(value)}; }
bool same(const QByteArray &line, const char *utf8, const char *gbhex) {
    return line==QByteArray(utf8)||line==QByteArray::fromHex(gbhex);
}
bool asciiId(const QByteArray &s) {
    return !s.isEmpty()&&s.size()<=256&&std::all_of(s.begin(),s.end(),[](char c){return (unsigned char)c>=0x21&&(unsigned char)c<=0x7e&&c!='\''&&c!='"';});
}
}
RcdInspectionResult inspectRcd(const QByteArray &input) {
    if(input.isEmpty()||input.size()>MaxBytes||input.contains('\0')||!input.left(65536).contains("<!Entity=RCD"))return error(QStringLiteral("RCD 文件为空、超过 1 MiB 或文件标识无效"));
    const auto lines=input.split('\n');if(lines.size()>MaxLines)return error(QStringLiteral("RCD 文件超过 14000 行"));
    enum class Merge {None, Generate, Participate};Merge section=Merge::None;
    QSet<QByteArray> composite;bool uncertainComposite=false;QByteArray sanitized;sanitized.reserve(input.size());
    int idColumn=-1,aliasColumn=-1,referenceColumn=-1,mergeColumns=0; bool mergeHeader=false;
    bool seenGenerate=false, seenParticipate=false;
    int active=0,seen=0; bool fourHeader=false; QVector<int> counts(4);
    const QList<QPair<QByteArray,QByteArray>> sectionNames={
        {QByteArray("遥信转发信息"),QByteArray::fromHex("d2a3d0c5d7aab7a2d0c5cfa2")},
        {QByteArray("遥测转发信息"),QByteArray::fromHex("d2a3b2e2d7aab7a2d0c5cfa2")},
        {QByteArray("遥控转发信息"),QByteArray::fromHex("d2a3bfd8d7aab7a2d0c5cfa2")},
        {QByteArray("遥调转发信息"),QByteArray::fromHex("d2a3b5f7d7aab7a2d0c5cfa2")}};
    const QList<QList<QByteArray>> expected={
        {"sn","yxno","reference","des","alias","type","negative","timetag","private"},
        {"sn","ycno","reference","des","alias","type","timetag","factor","offset","threshold","private"},
        {"sn","ykno","reference","des","type","overtime","controlmode","associatedlockpoint","associatedlocksate","private"},
        {"sn","ytno","reference","des","type","factor","offset","overtime","controlmode","associatedpoint","private"}};
    auto fields=[](QByteArray line){return line.split('\t');};
    for(auto line:lines) {
        if(line.size()>MaxLine)return error(QStringLiteral("RCD 行长度超过限制"));
        auto t=line.trimmed();
        const bool genOpen=same(t,"<合并计算生成量>","3cbacfb2a2bcc6cbe3c9fab3c9c1bf3e");
        const bool genClose=same(t,"</合并计算生成量>","3c2fbacfb2a2bcc6cbe3c9fab3c9c1bf3e");
        const bool partOpen=same(t,"<合并计算参与量信息>","3cbacfb2a2bcc6cbe3b2ced3ebc1bfd0c5cfa23e");
        const bool partClose=same(t,"</合并计算参与量信息>","3c2fbacfb2a2bcc6cbe3b2ced3ebc1bfd0c5cfa23e");
        if(genOpen||partOpen){
            if(section!=Merge::None||active)return error(QStringLiteral("RCD 合成区块嵌套无效"));
            if((genOpen&&seenGenerate)||(partOpen&&seenParticipate))uncertainComposite=true;
            if(genOpen)seenGenerate=true;else seenParticipate=true;
            section=genOpen?Merge::Generate:Merge::Participate;idColumn=aliasColumn=referenceColumn=-1;mergeColumns=0;mergeHeader=false;continue;
        }
        if(genClose||partClose){
            if(section!=(genClose?Merge::Generate:Merge::Participate))return error(QStringLiteral("RCD 合成区块闭合无效"));
            if(!mergeHeader)uncertainComposite=true;
            section=Merge::None;continue;
        }
        if(section!=Merge::None) {
            // Framework checks section-name substrings before classifying a
            // line as a comment, header or row. An embedded marker can change
            // which rows become generated outputs, so do not guess.
            const QList<QByteArray> markerNames={QByteArray("合并计算生成量"),QByteArray("合并计算参与量信息"),QByteArray::fromHex("bacfb2a2bcc6cbe3c9fab3c9c1bf"),QByteArray::fromHex("bacfb2a2bcc6cbe3b2ced3ebc1bfd0c5cfa2")};
            for(const auto &marker:markerNames)if(t.contains(marker))uncertainComposite=true;
            for(const auto &name:sectionNames)if(t.contains(name.first)||t.contains(name.second))uncertainComposite=true;
            if(t.isEmpty()||t.startsWith("//"))continue;
            if(t.startsWith('@')) {
                if(mergeHeader){uncertainComposite=true;continue;}
                const auto names=QString::fromLatin1(t.mid(1)).split(QRegularExpression("\\s+"),Qt::SkipEmptyParts);
                QSet<QString> unique;
                for(int i=0;i<names.size();++i){
                    const auto name=names[i].toLower();
                    if(unique.contains(name))uncertainComposite=true;
                    unique.insert(name);
                    if(name=="data_id")idColumn=i;
                    if(name=="alias")aliasColumn=i;
                    if(name=="reference")referenceColumn=i;
                }
                mergeHeader=true;mergeColumns=names.size();
                if(section==Merge::Generate) {
                    if(unique!=QSet<QString>{"sn","merge_des","data_id","alias","expression","type","private"}||idColumn<0||aliasColumn<0||idColumn==aliasColumn)uncertainComposite=true;
                } else if(unique!=QSet<QString>{"sn","reference","des","alias"}||referenceColumn<0||aliasColumn<0)uncertainComposite=true;
                continue;
            }
            if(t.startsWith('#')) {
                // The framework treats tabs as columns. Never collapse empty
                // columns or guess identities when a row cannot be projected.
                auto data=t.mid(1);if(data.startsWith('\t'))data.remove(0,1);else if(data.startsWith(' '))data.remove(0,1);
                const auto cols=fields(data);
                if(!mergeHeader||cols.size()!=mergeColumns){uncertainComposite=true;continue;}
                if(section==Merge::Generate) {
                    if(idColumn<0||aliasColumn<0||idColumn==aliasColumn){uncertainComposite=true;continue;}
                    bool hasIdentity=false;
                    for(int i:{idColumn,aliasColumn}) {
                        const auto id=cols[i].trimmed();
                        if(id.isEmpty()||id.toUpper()=="NULL")continue;
                        if(!asciiId(id)){uncertainComposite=true;continue;}
                        hasIdentity=true;composite.insert(id.toUpper());
                    }
                    if(!hasIdentity)uncertainComposite=true;
                }
                // Participant references and aliases affect formula expansion,
                // not which YX/YC references identify generated outputs. The
                // formula is deliberately not evaluated in this inspection.
                continue;
            }
            // Unknown content must not disappear without invalidating the
            // ability to identify all computed output references.
            uncertainComposite=true;
            continue;
        }
        bool sectionTag=false;
        for(int i=0;i<sectionNames.size();++i){const auto &n=sectionNames[i];
            const bool mentions=t.contains(n.first)||t.contains(n.second);if(!mentions)continue;
            if(t=="<"+n.first+">"||t=="<"+n.second+">") {if(active||(seen&(1<<i)))return error(QStringLiteral("RCD 四遥区块重复或嵌套"));active=i+1;seen|=1<<i;fourHeader=false;sectionTag=true;break;}
            if(t=="</"+n.first+">"||t=="</"+n.second+">") {if(active!=i+1||!fourHeader)return error(QStringLiteral("RCD 四遥区块闭合或表头无效"));active=0;sectionTag=true;break;}
            return error(QStringLiteral("RCD 四遥区块标记格式不受支持"));
        }
        if(active&&!sectionTag&&t.startsWith('@')) {
            if(fourHeader)return error(QStringLiteral("RCD 四遥区块存在重复表头"));
            const auto names=QString::fromLatin1(t.mid(1)).split(QRegularExpression("\\s+"),Qt::SkipEmptyParts);
            if(names.size()!=expected[active-1].size())return error(QStringLiteral("RCD 四遥表头列数不支持"));
            for(int i=0;i<names.size();++i){auto n=names[i].toLatin1().toLower().replace("_","");if(n=="associatedlockstate")n="associatedlocksate";if(n!=expected[active-1][i])return error(QStringLiteral("RCD 四遥表头顺序不支持"));}
            fourHeader=true;
        }
        if(active&&!sectionTag&&t.startsWith('#')) {if(!fourHeader)return error(QStringLiteral("RCD 四遥区块缺少表头"));++counts[active-1];}
        sanitized+=line;sanitized+='\n';
    }
    if(section!=Merge::None||active)return error(QStringLiteral("RCD 区块未闭合"));
    for(const auto &marker:{QByteArray("合并计算生成量"),QByteArray("合并计算参与量信息"),QByteArray::fromHex("bacfb2a2bcc6cbe3c9fab3c9c1bf"),QByteArray::fromHex("bacfb2a2bcc6cbe3b2ced3ebc1bfd0c5cfa2")})
        if(sanitized.contains(marker))return error(QStringLiteral("RCD 合成区块格式不受支持"));
    QTemporaryFile file;file.setAutoRemove(true);if(!file.open()||file.write(sanitized)!=sanitized.size()||!file.flush())return error(QStringLiteral("无法准备 RCD 检查文件"));
    PowerComm::Data::RcdParser parser;if(!parser.parse(file.fileName()))return error(QStringLiteral("RCD 四遥格式无法解析，请检查文件内容和编码"));
    const auto yx=parser.yxList();const auto yc=parser.ycList();const auto yk=parser.ykList();const auto yt=parser.ytList();
    if(yx.size()!=counts[0]||yc.size()!=counts[1]||yk.size()!=counts[2]||yt.size()!=counts[3])return error(QStringLiteral("RCD 四遥条目未能完整识别"));
    if(yx.size()+yc.size()+yk.size()+yt.size()>12000)return error(QStringLiteral("RCD 四遥条目超过限制"));
    QJsonArray rows;QSet<QString> addresses,duplicates;
    auto row=[&](QString kind,int number,QString reference,QString description,QString type,QJsonObject extra){
        const QString key=kind+":"+QString::number(number);if(addresses.contains(key))duplicates.insert(key);addresses.insert(key);
        const auto ref=reference.trimmed().toUpper().toLatin1();
        QJsonObject r{{"kind",kind},{"outputNumber",number},{"reference",reference},{"description",description},{"type",type},
                      {"composite",uncertainComposite||composite.contains(ref)}};
        for(auto it=extra.begin();it!=extra.end();++it)r.insert(it.key(),it.value());rows.append(r);
    };
    for(const auto &v:yx)row("yx",v.yxNo,v.reference,v.des,v.type,{{"sequence",v.sn},{"alias",v.alias},{"private",v.priv},{"polarity",v.negative},{"timeTag",v.timeTag}});
    for(const auto &v:yc){if(!std::isfinite(v.factor)||!std::isfinite(v.offset)||!std::isfinite(v.threshold))return error(QStringLiteral("RCD 遥测参数无效"));row("yc",v.ycNo,v.reference,v.des,v.type,{{"sequence",v.sn},{"alias",v.alias},{"private",v.priv},{"factor",v.factor},{"offset",v.offset},{"threshold",v.threshold},{"timeTag",v.timeTag}});}
    for(const auto &v:yk)row("yk",v.ykNo,v.reference,v.des,v.type,{{"sequence",v.sn},{"private",v.priv},{"controlMode",v.controlMode},{"timeout",v.overtime},{"lockPoint",v.associatedLockPoint},{"lockState",v.associatedLockState}});
    for(const auto &v:yt){if(!std::isfinite(v.factor)||!std::isfinite(v.offset))return error(QStringLiteral("RCD 遥调参数无效"));row("yt",v.ytNo,v.reference,v.des,v.type,{{"sequence",v.sn},{"private",v.priv},{"factor",v.factor},{"offset",v.offset},{"controlMode",v.controlMode},{"timeout",v.overtime},{"associatedPoint",v.associatedPoint}});}
    for(qsizetype i=0;i<rows.size();++i){auto r=rows[i].toObject();r.insert("duplicateOutput",duplicates.contains(r.value("kind").toString()+":"+QString::number(r.value("outputNumber").toInt())));rows[i]=r;}
    return {QJsonObject{{"rows",rows},{"ignoredCompositeSections",true},{"compositeClassificationUncertain",uncertainComposite}}, {}};
}
}
