#include "powercommscada/project/ForwardConfigurationZip.h"
#include <QBuffer>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QtEndian>
#include <zlib.h>
#include <filesystem>

namespace powercommscada::project {
namespace {
constexpr quint64 MaxArchive = 512ULL * 1024 * 1024;
constexpr quint64 MaxManifest = 16384;
constexpr qsizetype Chunk = 65536;
QString archiveFormat(const ForwardConfigurationCaptureControl &control) {
    return control.auxiliary ? QStringLiteral("powercommscada.auxiliary.project")
                             : QStringLiteral("powercommscada.forward.configuration");
}
struct Entry { QByteArray name; quint32 crc=0, compressed=0, expanded=0, offset=0; };
bool fail(QString *error, const char *code) { if(error)*error=QString::fromLatin1(code); return false; }
void u16(QByteArray &b, quint16 n) { char t[2]; qToLittleEndian(n,t); b.append(t,2); }
void u32(QByteArray &b, quint32 n) { char t[4]; qToLittleEndian(n,t); b.append(t,4); }
quint16 r16(const QByteArray &b, int n) { return qFromLittleEndian<quint16>(b.constData()+n); }
quint32 r32(const QByteArray &b, int n) { return qFromLittleEndian<quint32>(b.constData()+n); }
QByteArray localHeader(const Entry &e) {
    QByteArray b; u32(b,0x04034b50); u16(b,20); u16(b,0x800); u16(b,8); u16(b,0); u16(b,33);
    u32(b,e.crc); u32(b,e.compressed); u32(b,e.expanded); u16(b,e.name.size()); u16(b,0); b+=e.name; return b;
}
QByteArray centralHeader(const Entry &e) {
    QByteArray b; u32(b,0x02014b50); u16(b,20); u16(b,20); u16(b,0x800); u16(b,8); u16(b,0); u16(b,33);
    u32(b,e.crc); u32(b,e.compressed); u32(b,e.expanded); u16(b,e.name.size());
    u16(b,0); u16(b,0); u16(b,0); u16(b,0); u32(b,0); u32(b,e.offset); b+=e.name; return b;
}
bool writeAll(QIODevice &out, QByteArrayView bytes, QString *error) {
    if(out.write(bytes.data(),bytes.size())!=bytes.size())return fail(error,"FORWARD_ZIP_WRITE_FAILED");
    return true;
}
bool deflateEntry(QIODevice &source, QIODevice &out, Entry *entry,
                  const ForwardConfigurationCaptureControl &control, QString *error) {
    if(!entry||!source.seek(0)||out.pos()<0||quint64(out.pos())>MaxArchive)return fail(error,"FORWARD_ZIP_SOURCE_INVALID");
    entry->offset=quint32(out.pos()); const auto header=localHeader(*entry);
    if(!writeAll(out,header,error))return false;
    z_stream stream{}; if(deflateInit2(&stream,Z_DEFAULT_COMPRESSION,Z_DEFLATED,-MAX_WBITS,8,Z_DEFAULT_STRATEGY)!=Z_OK)
        return fail(error,"FORWARD_ZIP_DEFLATE_FAILED");
    struct End { z_stream *s; ~End(){deflateEnd(s);} } end{&stream};
    QByteArray compressed(Chunk,Qt::Uninitialized); quint64 expanded=0, size=0;
    auto crc=crc32(0,Z_NULL,0); int status=Z_OK;
    while(status!=Z_STREAM_END) {
        if(!control.check(error))return false;
        auto input=source.read(Chunk);
        if(input.isEmpty()&&!source.atEnd())return fail(error,"FORWARD_ZIP_READ_FAILED");
        expanded+=quint64(input.size()); if(expanded>MaxArchive)return fail(error,"FORWARD_ZIP_SIZE_LIMIT");
        crc=crc32(crc,reinterpret_cast<const Bytef *>(input.constData()),uInt(input.size()));
        stream.next_in=reinterpret_cast<Bytef *>(input.data());stream.avail_in=uInt(input.size());
        const int flush=source.atEnd()?Z_FINISH:Z_NO_FLUSH;
        do {
            stream.next_out=reinterpret_cast<Bytef *>(compressed.data());stream.avail_out=uInt(compressed.size());
            status=deflate(&stream,flush); if(status!=Z_OK&&status!=Z_STREAM_END)return fail(error,"FORWARD_ZIP_DEFLATE_FAILED");
            const auto amount=compressed.size()-stream.avail_out;size+=quint64(amount);
            if(size>MaxArchive||quint64(out.pos())+quint64(amount)>MaxArchive)return fail(error,"FORWARD_ZIP_SIZE_LIMIT");
            if(!writeAll(out,QByteArrayView(compressed.constData(),amount),error))return false;
        } while(status!=Z_STREAM_END&&(stream.avail_in||(!stream.avail_out)||flush==Z_FINISH));
    }
    entry->crc=quint32(crc);entry->compressed=quint32(size);entry->expanded=quint32(expanded);
    const auto finalPos=out.pos();if(!out.seek(entry->offset)||!writeAll(out,localHeader(*entry),error)||!out.seek(finalPos))
        return fail(error,"FORWARD_ZIP_WRITE_FAILED");
    return true;
}
bool readAt(QIODevice &source, quint64 offset, qsizetype size, QByteArray *out) {
    if(!out||offset>quint64(source.size())||quint64(size)>quint64(source.size())-offset||!source.seek(qint64(offset)))return false;
    *out=source.read(size);return out->size()==size;
}
bool inflateEntry(QIODevice &source, QIODevice &out, const Entry &entry, quint64 dataOffset,
                  const ForwardConfigurationCaptureControl &control, QString *error) {
    if(!source.seek(qint64(dataOffset)))return fail(error,"FORWARD_ZIP_READ_FAILED");
    z_stream stream{};if(inflateInit2(&stream,-MAX_WBITS)!=Z_OK)return fail(error,"FORWARD_ZIP_INFLATE_FAILED");
    struct End { z_stream *s; ~End(){inflateEnd(s);} } end{&stream};
    QByteArray output(Chunk,Qt::Uninitialized);quint64 remaining=entry.compressed,expanded=0;
    auto crc=crc32(0,Z_NULL,0);int status=Z_OK;
    while(status!=Z_STREAM_END) {
        if(!control.check(error))return false;
        if(!remaining)return fail(error,"FORWARD_ZIP_TRUNCATED");
        auto input=source.read(qMin<quint64>(remaining,Chunk));if(input.isEmpty())return fail(error,"FORWARD_ZIP_TRUNCATED");
        remaining-=quint64(input.size());stream.next_in=reinterpret_cast<Bytef *>(input.data());stream.avail_in=uInt(input.size());
        do {
            stream.next_out=reinterpret_cast<Bytef *>(output.data());stream.avail_out=uInt(output.size());
            status=inflate(&stream,Z_NO_FLUSH);if(status!=Z_OK&&status!=Z_STREAM_END)return fail(error,"FORWARD_ZIP_INFLATE_FAILED");
            const auto amount=output.size()-stream.avail_out;expanded+=quint64(amount);
            if(expanded>entry.expanded||expanded>MaxArchive)return fail(error,"FORWARD_ZIP_SIZE_LIMIT");
            crc=crc32(crc,reinterpret_cast<const Bytef *>(output.constData()),uInt(amount));
            if(!writeAll(out,QByteArrayView(output.constData(),amount),error))return false;
            if(status==Z_STREAM_END&&(stream.avail_in||remaining))return fail(error,"FORWARD_ZIP_TRAILING_DATA");
        } while(status!=Z_STREAM_END&&(stream.avail_in||!stream.avail_out));
    }
    if(expanded!=entry.expanded||quint32(crc)!=entry.crc)return fail(error,"FORWARD_ZIP_CRC_INVALID");
    return true;
}
}

bool writeForwardConfigurationZip(QStringView path,const ForwardBackupInventory &inventory,
    const ForwardConfigurationCaptureMetadata &metadata,const ForwardConfigurationCaptureControl &control,QString *error) {
    if(error)error->clear();if(!control.check(error))return false;
    const QFileInfo target(path.toString());
    if(!target.isAbsolute()||target.exists()||target.isSymLink()||!target.dir().exists())return fail(error,"FORWARD_ZIP_DESTINATION_INVALID");
    QTemporaryDir directory(target.dir().filePath(".forward-zip-XXXXXX"));
    if(!directory.isValid()||!QFile::setPermissions(directory.path(),QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner))return fail(error,"FORWARD_ZIP_STAGING_FAILED");
    const auto inputPath=directory.filePath("configuration.ndjson");
    if(!writeForwardConfigurationCapture(inputPath,inventory,metadata,control,error))return false;
    QFile input(inputPath);if(!input.open(QIODevice::ReadOnly))return fail(error,"FORWARD_ZIP_READ_FAILED");
    const auto manifest=QJsonDocument(QJsonObject{{"format",archiveFormat(control)},{"version",1},
        {"projectId",inventory.project.projectId},{"revisionId",inventory.revision.revisionId},
        {"snapshotTimeUtc",metadata.snapshotTimeUtc.toUTC().toString(Qt::ISODateWithMs)},
        {"channelCount",int(inventory.channels.size())},{"pointCount",int(inventory.points.size())}}).toJson(QJsonDocument::Compact);
    QBuffer manifestInput;manifestInput.setData(manifest);manifestInput.open(QIODevice::ReadOnly);
    QTemporaryFile output(target.dir().filePath(".forward-zip-output-XXXXXX"));
    if(!output.open()||!output.setPermissions(QFile::ReadOwner|QFile::WriteOwner))return fail(error,"FORWARD_ZIP_STAGING_FAILED");
    Entry first;first.name="manifest.json";Entry second;second.name="configuration.ndjson";
    if(!deflateEntry(manifestInput,output,&first,control,error)||!deflateEntry(input,output,&second,control,error))return false;
    const auto centralOffset=output.pos();const auto central=centralHeader(first)+centralHeader(second);
    if(quint64(centralOffset)+quint64(central.size())+22>MaxArchive||!writeAll(output,central,error))return fail(error,"FORWARD_ZIP_SIZE_LIMIT");
    QByteArray end;u32(end,0x06054b50);u16(end,0);u16(end,0);u16(end,2);u16(end,2);u32(end,central.size());u32(end,centralOffset);u16(end,0);
    if(!writeAll(output,end,error)||!output.flush())return fail(error,"FORWARD_ZIP_WRITE_FAILED");
    ForwardBackupInventory verified;
    if(!readForwardConfigurationZip(output,control,&verified,error)||!control.check(error))return false;
    std::error_code code;std::filesystem::create_hard_link(std::filesystem::u8path(output.fileName().toUtf8().constData()),
        std::filesystem::u8path(target.absoluteFilePath().toUtf8().constData()),code);
    return !code||fail(error,"FORWARD_ZIP_COMMIT_FAILED");
}

bool readForwardConfigurationZip(QIODevice &source,const ForwardConfigurationCaptureControl &control,
    ForwardBackupInventory *out,QString *error,QDateTime *snapshotTimeUtc) {
    if(snapshotTimeUtc)*snapshotTimeUtc={};
    if(error)error->clear();if(!out)return fail(error,"FORWARD_ZIP_OUTPUT_REQUIRED");*out={};
    if(!control.check(error))return false;
    if(!source.isOpen()||!source.isReadable()||source.isSequential()||source.size()<22||quint64(source.size())>MaxArchive)
        return fail(error,"FORWARD_ZIP_SOURCE_INVALID");
    QByteArray tail;if(!readAt(source,quint64(source.size())-22,22,&tail)||r32(tail,0)!=0x06054b50||r16(tail,4)||r16(tail,6)
        ||r16(tail,8)!=2||r16(tail,10)!=2||r16(tail,20))return fail(error,"FORWARD_ZIP_DIRECTORY_INVALID");
    const quint64 centralOffset=r32(tail,16),centralSize=r32(tail,12);
    if(centralOffset+centralSize!=quint64(source.size())-22||centralSize>1024)return fail(error,"FORWARD_ZIP_DIRECTORY_INVALID");
    QVector<Entry> entries;quint64 cursor=centralOffset;
    for(const QByteArray &expected:{QByteArray("manifest.json"),QByteArray("configuration.ndjson")}) {
        QByteArray fixed;if(!readAt(source,cursor,46,&fixed)||r32(fixed,0)!=0x02014b50||r16(fixed,8)!=0x800||r16(fixed,10)!=8
            ||r16(fixed,28)!=expected.size()||r16(fixed,30)||r16(fixed,32)||r16(fixed,34)||r32(fixed,38))
            return fail(error,"FORWARD_ZIP_DIRECTORY_INVALID");
        QByteArray name;if(!readAt(source,cursor+46,expected.size(),&name)||name!=expected)return fail(error,"FORWARD_ZIP_ENTRY_INVALID");
        Entry entry{name,r32(fixed,16),r32(fixed,20),r32(fixed,24),r32(fixed,42)};
        if(entry.expanded>MaxArchive||(expected=="manifest.json"&&entry.expanded>MaxManifest))return fail(error,"FORWARD_ZIP_SIZE_LIMIT");
        entries.append(entry);cursor+=46+expected.size();
    }
    if(cursor!=centralOffset+centralSize)return fail(error,"FORWARD_ZIP_DIRECTORY_INVALID");
    QTemporaryDir directory(QDir::temp().filePath("forward-zip-XXXXXX"));
    if(!directory.isValid()||!QFile::setPermissions(directory.path(),QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner))return fail(error,"FORWARD_ZIP_STAGING_FAILED");
    QTemporaryFile decoded(directory.filePath("decoded-XXXXXX"));if(!decoded.open()||!decoded.setPermissions(QFile::ReadOwner|QFile::WriteOwner))return fail(error,"FORWARD_ZIP_STAGING_FAILED");
    QByteArray manifest;QBuffer manifestOutput(&manifest);manifestOutput.open(QIODevice::WriteOnly);
    quint64 next=0;
    for(int i=0;i<entries.size();++i) {
        const auto &entry=entries[i];QByteArray fixed,name;
        if(entry.offset!=next||!readAt(source,entry.offset,30,&fixed)||r32(fixed,0)!=0x04034b50
            ||r16(fixed,6)!=0x800||r16(fixed,8)!=8||r32(fixed,14)!=entry.crc||r32(fixed,18)!=entry.compressed
            ||r32(fixed,22)!=entry.expanded||r16(fixed,26)!=entry.name.size()||r16(fixed,28)
            ||!readAt(source,quint64(entry.offset)+30,entry.name.size(),&name)||name!=entry.name)
            return fail(error,"FORWARD_ZIP_ENTRY_INVALID");
        const quint64 data=quint64(entry.offset)+30+entry.name.size();next=data+entry.compressed;
        if(next>centralOffset||!inflateEntry(source,i==0?static_cast<QIODevice &>(manifestOutput):static_cast<QIODevice &>(decoded),entry,data,control,error))return false;
    }
    if(next!=centralOffset||!decoded.flush())return fail(error,"FORWARD_ZIP_ENTRY_INVALID");
    const auto object=QJsonDocument::fromJson(manifest).object();
    if(object.size()!=7||object.value("format")!=archiveFormat(control)||object.value("version")!=1
        ||!object.value("channelCount").isDouble()||!object.value("pointCount").isDouble()
        ||!QDateTime::fromString(object.value("snapshotTimeUtc").toString(),Qt::ISODateWithMs).isValid())
        return fail(error,"FORWARD_ZIP_MANIFEST_INVALID");
    ForwardBackupInventory candidate;
    if(!readForwardConfigurationCapture(decoded,control,&candidate,error))return false;
    if(object.value("projectId").toString()!=candidate.project.projectId||object.value("revisionId").toString()!=candidate.revision.revisionId
        ||object.value("channelCount").toDouble()!=candidate.channels.size()||object.value("pointCount").toDouble()!=candidate.points.size())
        return fail(error,"FORWARD_ZIP_MANIFEST_INVALID");
    if(!control.check(error))return false;
    if(snapshotTimeUtc)*snapshotTimeUtc=QDateTime::fromString(object.value("snapshotTimeUtc").toString(),Qt::ISODateWithMs).toUTC();
    *out=std::move(candidate);return true;
}
} // namespace powercommscada::project
