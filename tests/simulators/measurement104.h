#pragma once

// Explicit test instrumentation only; never linked into an installed service.
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>
#include <chrono>

namespace Measurement104 {
inline qint64 monotonicNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Bounded buffered journal. Exhaustion is an evidence failure, never sampling.
class Journal {
public:
    bool open(const QString &path, const QString &role, bool useCompression = false)
    {
        if (path.isEmpty()) return true;
        file.setFileName(path);
        basePath=path;
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return false;
        enabled = true;
        compressed = useCompression;
        if (compressed) {
            if (file.write("104JZ1\n",7)!=7) return good=false;
            written=7;
        }
        QFile boot(QStringLiteral("/proc/sys/kernel/random/boot_id"));
        if (!boot.open(QIODevice::ReadOnly)) return good = false;
        return append({{"kind", "header"}, {"schemaVersion", 1}, {"role", role},
            {"clock", "linux-steady-nanoseconds"},
            {"bootId", QString::fromLatin1(boot.readAll().trimmed())}}) && flush();
    }
    bool append(QJsonObject row)
    {
        if (!enabled) return good;
        if (!good) return false;
        row.insert("recordedNs", QString::number(monotonicNs()));
        const auto bytes = QJsonDocument(row).toJson(QJsonDocument::Compact) + '\n';
        if (bytes.size() > 16384)
            return good = false;
        buffer += bytes;
        return buffer.size() < 65536 || flush();
    }
    bool flush()
    {
        if (!enabled) return good;
        if (!good) return false;
        if (!buffer.isEmpty()) {
            const auto payload = compressed ? qCompress(buffer,1) : buffer;
            QByteArray frame;
            if (compressed) {
                frame.resize(4);
                qToBigEndian<quint32>(quint32(payload.size()),reinterpret_cast<uchar *>(frame.data()));
            }
            frame += payload;
            if (written+frame.size()>maximumBytes) {
                if(++part>=64 || !file.flush())return good=false;
                file.close();
                file.setFileName(basePath+QString(".part%1").arg(part,3,10,QChar('0')));
                if(!file.open(QIODevice::WriteOnly|QIODevice::NewOnly))return good=false;
                written=0;
                if(compressed){if(file.write("104JZ1\n",7)!=7)return good=false;written=7;}
            }
            if (file.write(frame)!=frame.size()) return good=false;
            written += frame.size();
            buffer.clear();
        }
        return good = file.flush();
    }
    bool healthy() const { return good; }
    bool active() const { return enabled; }
private:
    static constexpr qint64 maximumBytes = 512LL * 1024 * 1024;
    QFile file;
    QString basePath;
    int part=0;
    QByteArray buffer;
    qint64 written = 0;
    bool enabled = false;
    bool compressed = false;
    bool good = true;
};
}
