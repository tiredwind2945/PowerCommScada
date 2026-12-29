#include "powercommscada/project/PointFilePreview.h"
#include "powercommscada/project/EngineeringAutomaticPointTable.h"
#include "powercomm/pointtable/XlsPointTable.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QRegularExpression>

namespace powercommscada::project {
QJsonObject engineeringPointFilePreview(const QJsonObject &file, const QString &channelId,
                                        const QJsonObject &query, QString *error)
{
    using namespace powercomm::pointtable;
    using Import = PointTableImport;
    const auto fail = [error](const QString &message) {
        if (error) *error = message;
        return QJsonObject{};
    };
    const auto offset = query["offset"].toInt(-1);
    auto sheet = query["sheetName"].toString();
    const auto search = query["search"].toString().trimmed();
    if (query.size()!=3 || !query["sheetName"].isString() || sheet.size()>128 ||
        !query["search"].isString() || query["search"].toString().size()>128 || offset<0 || offset>11000)
        return fail(QStringLiteral("请核对预览工作表、搜索词和起始位置"));
    const auto format = file["format"].toString();
    const auto encoded = file["contentBase64"].toString().toLatin1();
    const auto id = file["fileId"].toString();
    static const QRegularExpression identifier(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}$"));
    if (!identifier.match(id).hasMatch() || !identifier.match(channelId).hasMatch() ||
        !QStringList{"xlsx","xls","csv","tsv","txt"}.contains(format) ||
        encoded.isEmpty() || encoded.size()>4*((Import::MaximumBytes+2)/3))
        return fail(QStringLiteral("点表原件、格式或大小无效"));
    const auto raw = QByteArray::fromBase64(encoded,QByteArray::AbortOnBase64DecodingErrors);
    if (raw.isEmpty() || raw.size()>Import::MaximumBytes || raw.toBase64()!=encoded ||
        QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex()!=file["sha256"].toString().toLatin1())
        return fail(QStringLiteral("点表内容与摘要不一致，请重新选择原件"));

    XlsxPointTable::Session xlsx(raw);
    QStringList sheets;
    int header = file["headerRow"].toInt(1);
    if (header<1 || header>1000) return fail(QStringLiteral("表头行超出范围"));
    if (format=="xlsx" || format=="xls") {
        const auto book = format=="xlsx" ? xlsx.inspect() : XlsPointTable::inspect(raw);
        if (!book.valid) return fail(book.message);
        for (const auto &entry : book.sheets) sheets.append(entry.toObject()["name"].toString());
        if (sheet.isEmpty()) sheet = sheets.value(0);
        if (!sheets.contains(sheet)) return fail(QStringLiteral("找不到预览工作表"));
        const auto selected=file["sheetName"].toString();
        if (selected.isEmpty() ? file["autoRecognize"].toBool(true) : selected!=sheet) {
            const auto detected = engineeringAutomaticHeader(raw,format,sheet,&xlsx);
            header = detected.row>0 ? detected.row : 1;
        }
    } else if (!sheet.isEmpty()) return fail(QStringLiteral("文本点表没有工作表"));

    QJsonArray rows;
    QStringList headers;
    int total=0, matched=0;
    qsizetype remaining = 768*1024;
    bool full=false;
    const auto consume = [&](const Import::Record &record) {
        if (record.row<header) return true;
        if (record.row==header) { headers=record.cells; return true; }
        bool nonempty=!record.errors.isEmpty(), hit=search.isEmpty();
        for (const auto &cell : record.cells) {
            nonempty = nonempty || !cell.isEmpty();
            hit = hit || cell.contains(search,Qt::CaseInsensitive);
        }
        if (!nonempty) return true;
        // Formatting-only trailing cells must not create phantom preview columns.
        auto width=record.cells.size();
        while (width>headers.size() && record.cells[width-1].isEmpty()) --width;
        while (headers.size()<width) headers.append(QString{});
        ++total;
        if (!hit || matched++<offset || full) return true;
        const QJsonObject row{{"row",record.row},{"cells",QJsonArray::fromStringList(record.cells.mid(0,width))},
                              {"unreadable",!record.errors.isEmpty()}};
        remaining -= QJsonDocument(row).toJson(QJsonDocument::Compact).size()+1;
        if (remaining<0 && !rows.isEmpty()) full=true;
        else { rows.append(row); full=rows.size()>=50; }
        return true;
    };
    Import::ReadError read;
    if (format=="xlsx") read=xlsx.readRecords(sheet,header,consume,true,true);
    else if (format=="xls") read=XlsPointTable::readRecords(raw,sheet,header,consume,{},11000,true);
    else if (format=="txt") read=Import::readTextRecords(raw,header,consume,{},11000);
    else read=Import::readRecords(raw,format=="tsv"?QChar('\t'):QChar(','),consume,{},11000);
    if (!read.code.isEmpty()) return fail(read.message);
    if (total>Import::MaximumRows) return fail(QStringLiteral("工作表数据超过 10000 行"));
    const int next=offset+int(rows.size());
    return {{"schemaVersion","1"},{"channelId",channelId},{"fileId",id},{"sha256",file["sha256"]},
            {"sheets",QJsonArray::fromStringList(sheets)},{"sheetName",sheet},{"headerRow",header},
            {"headers",QJsonArray::fromStringList(headers)},{"total",total},{"matched",matched},
            {"offset",offset},{"nextOffset",next<matched?QJsonValue(next):QJsonValue(QJsonValue::Null)},{"rows",rows}};
}
}
