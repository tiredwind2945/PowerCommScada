#include "LocalForwardConfigBackup.h"

#include <QJsonDocument>
#include <QCryptographicHash>
#include <QJsonParseError>
#include <QtEndian>
#include <zlib.h>
#include <limits>

namespace PowerCommForwarder {
namespace {
using Result = LocalForwardConfigBackup::Result;
using Snapshot = LocalForwardConfigStore::Snapshot;
struct Entry { QByteArray name, data; quint32 crc = 0, offset = 0; };

void u16(QByteArray &out, quint16 n) { char b[2]; qToLittleEndian(n, b); out.append(b, 2); }
void u32(QByteArray &out, quint32 n) { char b[4]; qToLittleEndian(n, b); out.append(b, 4); }
quint16 r16(QByteArrayView in, qsizetype n) { return qFromLittleEndian<quint16>(in.data() + n); }
quint32 r32(QByteArrayView in, qsizetype n) { return qFromLittleEndian<quint32>(in.data() + n); }
bool fits(QByteArrayView in, qsizetype pos, qsizetype count) {
    return pos >= 0 && count >= 0 && pos <= in.size() && count <= in.size() - pos;
}
QByteArray localHeader(const Entry &e) {
    QByteArray b; u32(b,0x04034b50); u16(b,20); u16(b,0x800); u16(b,0); u16(b,0); u16(b,33);
    u32(b,e.crc); u32(b,e.data.size()); u32(b,e.data.size()); u16(b,e.name.size()); u16(b,0); b += e.name; return b;
}
QByteArray centralHeader(const Entry &e) {
    QByteArray b; u32(b,0x02014b50); u16(b,20); u16(b,20); u16(b,0x800); u16(b,0); u16(b,0); u16(b,33);
    u32(b,e.crc); u32(b,e.data.size()); u32(b,e.data.size()); u16(b,e.name.size()); u16(b,0);
    u16(b,0); u16(b,0); u16(b,0); u32(b,0); u32(b,e.offset); b += e.name; return b;
}
QByteArray directoryTrailer(quint32 offset, quint32 size) {
    QByteArray output;
    u32(output,0x06054b50); u16(output,0); u16(output,0); u16(output,2); u16(output,2);
    u32(output,size); u32(output,offset); u16(output,0);
    return output;
}
quint32 checksum(QByteArrayView bytes) {
    return quint32(crc32(0, reinterpret_cast<const Bytef *>(bytes.data()), uInt(bytes.size())));
}
Result fail(const QString &reason) { Result result; result.error = reason; return result; }
QByteArray json(const QJsonObject &value) { return QJsonDocument(value).toJson(QJsonDocument::Compact); }
}

LocalForwardConfigBackup::Result LocalForwardConfigBackup::write(const Snapshot &snapshot) {
    const auto validated = LocalForwardConfigStore::validate(snapshot.configuration);
    if (!validated.ok() || validated.snapshot.sha256 != snapshot.sha256)
        return fail("configuration snapshot invalid");
    const QByteArray configuration = json(validated.snapshot.configuration);
    const QByteArray manifest = json({{"format", "powercommscada.forward-local"}, {"version", 1},
        {"configurationBytes", double(configuration.size())}, {"sha256", QString::fromLatin1(snapshot.sha256)}});
    QList<Entry> entries{{"manifest.json", manifest}, {"configuration.json", configuration}};
    QByteArray output;output.reserve(configuration.size()+manifest.size()+512);
    for (auto &entry : entries) {
        entry.crc = checksum(entry.data); entry.offset = quint32(output.size());
        const auto header = localHeader(entry);
        if (output.size() + header.size() + entry.data.size() > MaximumArchiveBytes)
            return fail("archive exceeds size limit");
        output += header; output += entry.data;
    }
    const quint32 centralOffset = quint32(output.size());
    for (const auto &entry : entries) output += centralHeader(entry);
    const quint32 centralSize = quint32(output.size()) - centralOffset;
    output+=directoryTrailer(centralOffset,centralSize);
    if (output.size() > MaximumArchiveBytes) return fail("archive exceeds size limit");
    return {output, validated.snapshot.configuration, snapshot.sha256, {}};
}

LocalForwardConfigBackup::Result LocalForwardConfigBackup::read(QByteArrayView archive) {
    if (archive.size() > MaximumArchiveBytes || archive.size() < 22) return fail("archive size invalid");
    const QList<QByteArray> expectedNames{"manifest.json", "configuration.json"};
    QList<Entry> entries; qsizetype pos = 0;
    for (const auto &expectedName : expectedNames) {
        if (!fits(archive,pos,30) || r32(archive,pos) != 0x04034b50) return fail("invalid archive entry");
        const quint32 compressed = r32(archive,pos+18), expanded = r32(archive,pos+22);
        const quint16 nameLength = r16(archive,pos+26), extraLength = r16(archive,pos+28);
        if (r16(archive,pos+4) != 20 || r16(archive,pos+6) != 0x800 || r16(archive,pos+8) != 0
            || compressed != expanded || extraLength != 0 || nameLength != expectedName.size()
            || !fits(archive,pos+30,qsizetype(nameLength)+compressed)) return fail("invalid archive entry");
        if (QByteArrayView(archive.data()+pos+30,nameLength) != QByteArrayView(expectedName)) return fail("unexpected archive entry");
        const qsizetype dataPos = pos+30+nameLength;
        const QByteArrayView data(archive.data()+dataPos,expanded);
        const auto crc=checksum(data);
        if (crc!=r32(archive,pos+14)) return fail("archive checksum mismatch");
        Entry entry{expectedName,QByteArray::fromRawData(data.data(),data.size()),crc,quint32(pos)};
        if (QByteArrayView(localHeader(entry))!=archive.sliced(pos,30+nameLength)) return fail("archive structure invalid");
        entries.append(entry);pos=dataPos+expanded;
    }
    const auto centralOffset=quint32(pos);
    for (const auto &entry:entries) {
        const auto header=centralHeader(entry);
        if (!fits(archive,pos,header.size())||QByteArrayView(header)!=archive.sliced(pos,header.size())) return fail("archive structure invalid");
        pos+=header.size();
    }
    if (archive.sliced(pos)!=QByteArrayView(directoryTrailer(centralOffset,quint32(pos)-centralOffset))) return fail("archive structure invalid");
    QJsonParseError parse;
    const auto manifestDoc = QJsonDocument::fromJson(entries[0].data, &parse);
    if (parse.error != QJsonParseError::NoError || !manifestDoc.isObject()) return fail("invalid manifest");
    const auto manifest = manifestDoc.object();
    if (manifest.size() != 4 || manifest.value("format") != "powercommscada.forward-local"
        || manifest.value("version") != 1 || !manifest.value("configurationBytes").isDouble()
        || manifest.value("configurationBytes").toDouble() != entries[1].data.size()
        || !manifest.value("sha256").isString()) return fail("unsupported manifest");
    const auto document = QJsonDocument::fromJson(entries[1].data, &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject()) return fail("invalid configuration");
    const auto validated = LocalForwardConfigStore::validate(document.object());
    if (!validated.ok() || validated.snapshot.sha256 != manifest.value("sha256").toString().toLatin1())
        return fail("configuration integrity check failed");
    // Compare raw JSON against the canonical digest without rebuilding the ZIP.
    if (QCryptographicHash::hash(entries[1].data,QCryptographicHash::Sha256).toHex()!=validated.snapshot.sha256
        || json(manifest)!=entries[0].data) return fail("archive structure invalid");
    return {{}, validated.snapshot.configuration, validated.snapshot.sha256, {}};
}
}
