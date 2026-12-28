#pragma once
#include <QJsonObject>
#include <QByteArray>
#include <QString>
#include <memory>
namespace powercommscada::integration::cad {
struct PdfUploadReply { QJsonObject body; QString code; int status=200; };
struct PdfUploadBytes { QByteArray bytes; QString code; int status=200; };
// Ephemeral, bounded staging only. Formal originals belong to the engineering
// repository after save; neither IDs nor document text are filesystem paths.
class PdfUploadStore {
public:
 enum class Format { Pdf, Scl, Glb };
 explicit PdfUploadStore(Format format=Format::Pdf);~PdfUploadStore();
 PdfUploadReply append(const QString &owner,const QJsonObject &);
 PdfUploadBytes resolve(const QString &owner,const QString &uploadId,const QString &fileId,const QString &sha256);
 void discard(const QString &owner,const QString &uploadId);
 void clear();
private:struct Impl;std::unique_ptr<Impl> m_impl;
};
}
