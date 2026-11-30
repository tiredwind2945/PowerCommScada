#include "powercommscada/project/PlainInstanceRecords.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/project/ProductionPackagePayloadValidator.h"
#include "powercommscada/project/PackageRecoverySourceCatalog.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <map>
#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace powercommscada::project {
namespace {
constexpr quint64 TotalLimit = 10ULL * 1024 * 1024 * 1024;
constexpr quint64 RecordLimit = 384ULL * 1024 * 1024;
constexpr quint64 SegmentLimit = 64ULL * 1024 * 1024;
constexpr quint64 CatalogLimit = 1024 * 1024;
bool fail(QString *error, const char *code) { if(error)*error=QString::fromLatin1(code); return false; }
bool safeDirectory(const QString &path) {
    QFileInfo current(path);
    if(!current.isAbsolute() || QDir::cleanPath(path)!=path) return false;
    for(;;) {
        if(current.isSymLink()) return false;
        const auto parent=current.dir().absolutePath();
        if(parent==current.absoluteFilePath()) break;
        current=QFileInfo(parent);
    }
    return true;
}
bool privateDirectory(const QString &path) {
    const QFileInfo info(path);
    return safeDirectory(path) && info.isDir()
        && !(info.permissions() & (QFile::ReadGroup|QFile::WriteGroup|QFile::ExeGroup|QFile::ReadOther|QFile::WriteOther|QFile::ExeOther));
}
bool durable(QFile &file) {
    if(!file.flush()) return false;
#ifdef Q_OS_UNIX
    return ::fsync(file.handle())==0;
#else
    return false;
#endif
}
bool number(const QJsonValue &value, quint64 *result) {
    if(!value.isString()) return false;
    bool ok=false;const auto text=value.toString();*result=text.toULongLong(&ok);
    return ok && QString::number(*result)==text;
}
QMap<QString, quint32> participants(quint32 version) {
    QMap<QString, quint32> result;
    for(const auto &p:productionPackageParticipantDescriptors())
        if(p.coverage.contains(PackageCoverage::FullBackup) && p.introducedSourceSchemaVersion<=version)
            result.insert(p.participantId,productionPackageParticipantSchemaVersion(p,version));
    return result;
}
bool regular(QFile &file, quint64 limit) {
    const QFileInfo info(file.fileName());
    if(!info.isFile()||info.isSymLink()||info.size()<0||quint64(info.size())>limit
        ||(info.permissions()&(QFile::ReadGroup|QFile::WriteGroup|QFile::ExeGroup|QFile::ReadOther|QFile::WriteOther|QFile::ExeOther)))return false;
    return file.open(QIODevice::ReadOnly);
}
}
class PlainInstanceRecordsWriter::Impl {
public:
    struct Participant {
        QCryptographicHash hash{QCryptographicHash::Sha256};
        quint64 count=0, bytes=0, segmentBytes=0;
        QJsonArray segments;
        std::unique_ptr<QFile> file;
    };
    QString directory;
    quint32 version=0;
    quint64 total=0,count=0;
    bool complete=false,failed=false;
    QMap<QString,quint32> registry;
    std::map<QString,std::unique_ptr<Participant>> records;
    ~Impl() { records.clear();if(!complete&&!directory.isEmpty())QDir(directory).removeRecursively(); }
};
PlainInstanceRecordsWriter::PlainInstanceRecordsWriter(std::unique_ptr<Impl> value):d(std::move(value)){}
PlainInstanceRecordsWriter::~PlainInstanceRecordsWriter()=default;
std::unique_ptr<PlainInstanceRecordsWriter> PlainInstanceRecordsWriter::open(
    const QString &directory,quint32 version,QString *error) {
    if(error)error->clear();
    if(!version||!safeDirectory(directory)||QFileInfo::exists(directory)||!privateDirectory(QFileInfo(directory).dir().absolutePath())) {
        fail(error,"INSTANCE_RECORDS_DIRECTORY_INVALID");return {};
    }
    auto value=std::make_unique<Impl>();
    if(!QDir().mkdir(directory)) {fail(error,"INSTANCE_RECORDS_DIRECTORY_FAILED");return {};}
    value->directory=directory;value->version=version;value->registry=participants(version);
    if(!QFile::setPermissions(directory,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner)) {
        fail(error,"INSTANCE_RECORDS_PERMISSIONS_FAILED");return {};
    }
    for(auto it=value->registry.begin();it!=value->registry.end();++it)value->records.emplace(it.key(),std::make_unique<Impl::Participant>());
    return std::unique_ptr<PlainInstanceRecordsWriter>(new PlainInstanceRecordsWriter(std::move(value)));
}
bool PlainInstanceRecordsWriter::append(QStringView id,QByteArrayView payload,QString *error) {
    if(d->complete||d->failed)return fail(error,"INSTANCE_RECORDS_WRITER_CLOSED");
    d->failed=true;
    const auto found=d->records.find(id.toString());
    if(found==d->records.end()||payload.isEmpty()||quint64(payload.size())>RecordLimit
        ||payload.contains('\n')||payload.contains('\r')||!validateProductionPackagePayload(id,payload))
        return fail(error,"INSTANCE_RECORDS_PAYLOAD_INVALID");
    const quint64 size=quint64(payload.size())+1;
    if(size>TotalLimit-d->total||d->count>=100000000)return fail(error,"INSTANCE_RECORDS_CAPACITY");
    auto &entry=*found->second;
    if(entry.file&&entry.segmentBytes+size>SegmentLimit) {
        if(!durable(*entry.file))return fail(error,"INSTANCE_RECORDS_SYNC_FAILED");
        entry.file.reset();entry.segmentBytes=0;
    }
    if(!entry.file) {
        if(entry.segments.size()>=10000)return fail(error,"INSTANCE_RECORDS_CAPACITY");
        const auto name=id.toString()+QStringLiteral(".%1.ndjson").arg(entry.segments.size(),6,10,QLatin1Char('0'));
        entry.file=std::make_unique<QFile>(QDir(d->directory).filePath(name));
        if(!entry.file->open(QIODevice::WriteOnly|QIODevice::NewOnly)
            ||!entry.file->setPermissions(QFile::ReadOwner|QFile::WriteOwner))return fail(error,"INSTANCE_RECORDS_WRITE_FAILED");
        entry.segments.append(name);
    }
    if(entry.file->write(payload.data(),payload.size())!=payload.size()||entry.file->write("\n",1)!=1)
        return fail(error,"INSTANCE_RECORDS_WRITE_FAILED");
    entry.hash.addData(payload);entry.hash.addData(QByteArrayView("\n",1));
    ++entry.count;entry.bytes+=size;entry.segmentBytes+=size;d->total+=size;++d->count;d->failed=false;return true;
}
bool PlainInstanceRecordsWriter::finish(const QJsonObject &snapshot,QString *error) {
    if(d->complete||d->failed)return fail(error,"INSTANCE_RECORDS_WRITER_CLOSED");
    d->failed=true;QJsonArray entries;
    for(const auto &[id,value]:d->records) {
        auto &e=*value;
        if(e.file) {if(!durable(*e.file))return fail(error,"INSTANCE_RECORDS_SYNC_FAILED");e.file.reset();}
        entries.append(QJsonObject{{"id",id},{"schemaVersion",int(d->registry.value(id))},{"recordCount",QString::number(e.count)},
            {"bytes",QString::number(e.bytes)},{"sha256",QString::fromLatin1(e.hash.result().toHex())},{"segments",e.segments}});
    }
    const auto data=QJsonDocument(QJsonObject{{"format","powercommscada.instance-records"},{"version",1},
        {"sourceSchemaVersion",int(d->version)},{"participants",entries},{"snapshot",snapshot}}).toJson(QJsonDocument::Compact);
    if(quint64(data.size())>CatalogLimit)return fail(error,"INSTANCE_RECORDS_CATALOG_LIMIT");
    QFile file(QDir(d->directory).filePath("catalog.json"));
    if(!file.open(QIODevice::WriteOnly|QIODevice::NewOnly)||!file.setPermissions(QFile::ReadOwner|QFile::WriteOwner)
        ||file.write(data)!=data.size()||!durable(file))return fail(error,"INSTANCE_RECORDS_WRITE_FAILED");
    file.close();QJsonObject checked;
    if(!verifyPlainInstanceRecords(d->directory,d->version,&checked,error))return false;
    d->complete=true;return true;
}
bool verifyPlainInstanceRecords(const QString &directory,quint32 version,QJsonObject *out,QString *error) {
    if(out)*out={};if(error)error->clear();
    if(!out||!privateDirectory(directory))return fail(error,"INSTANCE_RECORDS_DIRECTORY_INVALID");
    QFile source(QDir(directory).filePath("catalog.json"));
    if(!regular(source,CatalogLimit))return fail(error,"INSTANCE_RECORDS_CATALOG_INVALID");
    QJsonParseError parse;const auto document=QJsonDocument::fromJson(source.readAll(),&parse);
    const auto catalog=document.object();
    const auto sourceVersion=catalog.value("sourceSchemaVersion");
    // Schema 66 adds only an empty-on-upgrade operational table.
    if (version==66 && sourceVersion==QJsonValue(65)) version=65;
    if(parse.error!=QJsonParseError::NoError||catalog.size()!=5||catalog.value("format")!="powercommscada.instance-records"
        ||catalog.value("version")!=1||catalog.value("sourceSchemaVersion")!=int(version)
        ||!catalog.value("snapshot").isObject()||!catalog.value("participants").isArray())return fail(error,"INSTANCE_RECORDS_CATALOG_INVALID");
    PackageParticipantRegistry registry;
    if(!registerProductionPackageParticipants(&registry,error))return false;
    // A 50,000-point instance exceeds the old 64 MiB planning allowance even
    // without history. This new offline format uses the projector's existing
    // bounded 256 MiB ceiling; legacy encrypted planning limits stay unchanged.
    PackageRecoveryCatalogLimits graphLimits;
    graphLimits.maximumMetadataBytes=256ULL*1024*1024;
    PackageRecoveryCatalogProjector projector(registry,graphLimits);
    auto required=participants(version);QSet<QString> files{"catalog.json"};quint64 total=0,totalCount=0;
    for(const auto &value:catalog.value("participants").toArray()) {
        if(!value.isObject())return fail(error,"INSTANCE_RECORDS_CATALOG_INVALID");
        const auto item=value.toObject();const auto id=item.value("id").toString();quint64 bytes=0,count=0;
        if(item.size()!=6||!required.contains(id)||item.value("schemaVersion")!=int(required.take(id))
            ||!number(item.value("bytes"),&bytes)||!number(item.value("recordCount"),&count)
            ||bytes>TotalLimit-total||count>100000000-totalCount||!item.value("segments").isArray())return fail(error,"INSTANCE_RECORDS_CATALOG_INVALID");
        total+=bytes;totalCount+=count;QCryptographicHash hash(QCryptographicHash::Sha256);quint64 actualBytes=0,actualCount=0;
        const auto segments=item.value("segments").toArray();
        if(segments.size()>10000||files.size()+segments.size()>10000)return fail(error,"INSTANCE_RECORDS_CAPACITY");
        for(int index=0;index<segments.size();++index) {
            const auto name=id+QStringLiteral(".%1.ndjson").arg(index,6,10,QLatin1Char('0'));
            if(segments[index]!=name||files.contains(name))return fail(error,"INSTANCE_RECORDS_SEGMENT_INVALID");
            files.insert(name);QFile file(QDir(directory).filePath(name));
            if(!regular(file,RecordLimit+SegmentLimit+1)||!file.size())return fail(error,"INSTANCE_RECORDS_SEGMENT_INVALID");
            while(!file.atEnd()) {
                const auto line=file.readLine(qint64(RecordLimit)+2);
                if(line.isEmpty()||!line.endsWith('\n')||quint64(line.size())>RecordLimit+1||quint64(line.size())>bytes-actualBytes
                    ||actualCount>=count)
                    return fail(error,"INSTANCE_RECORDS_PAYLOAD_INVALID");
                if(!projector.appendValidatedRecord(id,QByteArrayView(line).first(line.size()-1),error))return false;
                hash.addData(line);actualBytes+=line.size();++actualCount;
            }
            if(file.error()!=QFile::NoError)return fail(error,"INSTANCE_RECORDS_READ_FAILED");
        }
        if(actualBytes!=bytes||actualCount!=count||QString::fromLatin1(hash.result().toHex())!=item.value("sha256").toString())
            return fail(error,"INSTANCE_RECORDS_DIGEST_MISMATCH");
    }
    if(!required.isEmpty())return fail(error,"INSTANCE_RECORDS_PARTICIPANT_MISSING");
    const auto names=QDir(directory).entryList(QDir::AllEntries|QDir::Hidden|QDir::System|QDir::NoDotAndDotDot);
    if(QSet<QString>(names.begin(),names.end())!=files)return fail(error,"INSTANCE_RECORDS_UNDECLARED_FILE");
    PackageRecoveryCatalog projected;
    if(!projector.finish(version,true,&projected,error))return false;
    *out=catalog;return true;
}
}
