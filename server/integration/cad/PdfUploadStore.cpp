#include "powercommscada/integration/cad/PdfUploadStore.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QMap>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QSet>
namespace powercommscada::integration::cad {
namespace {
constexpr qsizetype chunkLimit=1024*1024,fileLimit=128*1024*1024,totalLimit=256*1024*1024;
bool id(const QJsonValue &v){return v.isString()&&QRegularExpression("\\A[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}\\z").match(v.toString()).hasMatch();}
bool integer(const QJsonValue &v,qsizetype max){return v.isDouble()&&v.toDouble()>=0&&v.toDouble()<=max&&v.toDouble()==double(v.toInteger(-1));}
}
struct PdfUploadStore::Impl {
 struct Upload {QString owner,fileId,sha256;qsizetype total=0,offset=0;qint64 touched=0;QTemporaryDir directory;QCryptographicHash hash{QCryptographicHash::Sha256};};
 Format format=Format::Pdf;
 QMutex mutex;QMap<QString,std::shared_ptr<Upload>> uploads;
 void prune(){const auto now=QDateTime::currentMSecsSinceEpoch();for(auto i=uploads.begin();i!=uploads.end();)if(now-i.value()->touched>300000)i=uploads.erase(i);else ++i;}
};
PdfUploadStore::PdfUploadStore(Format format):m_impl(std::make_unique<Impl>()){m_impl->format=format;} PdfUploadStore::~PdfUploadStore()=default;
PdfUploadReply PdfUploadStore::append(const QString &owner,const QJsonObject &body){
 QMutexLocker lock(&m_impl->mutex);m_impl->prune();auto fail=[](QString code,int status=422){return PdfUploadReply{{},std::move(code),status};};
 const QSet<QString> keys{"schemaVersion","projectId","uploadId","fileId","sha256","totalBytes","offset","contentBase64"};
 if(owner.isEmpty()||body.size()!=keys.size())return fail("PDF_UPLOAD_INVALID");for(auto i=body.begin();i!=body.end();++i)if(!keys.contains(i.key()))return fail("PDF_UPLOAD_INVALID");
 const auto uploadId=body.value("uploadId").toString(),sha=body.value("sha256").toString();
 if(body.value("schemaVersion")!="1"||!id(body.value("projectId"))||!id(body.value("uploadId"))||!id(body.value("fileId"))
  ||!QRegularExpression("\\A[a-f0-9]{64}\\z").match(sha).hasMatch()||!integer(body.value("totalBytes"),fileLimit)||body.value("totalBytes").toInteger()<16
  ||!integer(body.value("offset"),fileLimit)||!body.value("contentBase64").isString()||body.value("contentBase64").toString().size()>chunkLimit*4/3+8)return fail("PDF_UPLOAD_INVALID");
 const auto encoded=body.value("contentBase64").toString().toLatin1(),bytes=QByteArray::fromBase64(encoded,QByteArray::AbortOnBase64DecodingErrors);
 const qsizetype offset=body.value("offset").toInteger(),total=body.value("totalBytes").toInteger();
 if(bytes.isEmpty()||bytes.size()>chunkLimit||bytes.toBase64()!=encoded||offset>total-bytes.size()||(offset+bytes.size()<total&&bytes.size()!=chunkLimit))return fail("PDF_UPLOAD_INVALID");
 auto item=m_impl->uploads.value(uploadId);
 if(!item){
  if(m_impl->format==Format::Glb&&(total>100*1024*1024||!bytes.startsWith("glTF")))return fail("GLB_UPLOAD_INVALID");
  if(offset!=0||(m_impl->format==Format::Pdf&&!bytes.startsWith("%PDF-")))return fail("PDF_UPLOAD_REQUIRED",409);
  qsizetype reserved=0;for(const auto &u:m_impl->uploads)reserved+=u->total;if(m_impl->uploads.size()>=32||reserved>totalLimit-total)return fail("PDF_UPLOAD_CAPACITY",429);
  item=std::make_shared<Impl::Upload>();if(!item->directory.isValid())return fail("PDF_UPLOAD_UNAVAILABLE",503);
  item->owner=owner;item->fileId=body.value("fileId").toString();item->sha256=sha;item->total=total;
  m_impl->uploads.insert(uploadId,item);
 }
 if(item->owner!=owner)return fail("PDF_UPLOAD_ACCESS_DENIED",403);
 if(item->fileId!=body.value("fileId")||item->sha256!=sha||item->total!=total)return fail("PDF_UPLOAD_CONFLICT",409);
 QFile file(item->directory.filePath("source.bin"));
 if(offset<item->offset){
  if(offset+bytes.size()>item->offset||!file.open(QIODevice::ReadOnly)||!file.seek(offset)||file.read(bytes.size())!=bytes)return fail("PDF_UPLOAD_CONFLICT",409);
 }else{
  if(offset!=item->offset)return fail("PDF_UPLOAD_OFFSET",409);
  if(!file.open(QIODevice::WriteOnly|QIODevice::Append)||file.write(bytes)!=bytes.size())return fail("PDF_UPLOAD_UNAVAILABLE",503);
  item->hash.addData(bytes);item->offset+=bytes.size();
 }
 item->touched=QDateTime::currentMSecsSinceEpoch();
 if(item->offset==item->total&&item->hash.result().toHex()!=sha.toLatin1()){m_impl->uploads.remove(uploadId);return fail("PDF_UPLOAD_HASH_MISMATCH");}
 return {{{"schemaVersion","1"},{"projectId",body.value("projectId")},{"uploadId",uploadId},{"fileId",item->fileId},{"sha256",sha},{"nextOffset",item->offset},{"complete",item->offset==item->total},{"activeRevisionChanged",false}}, {},200};
}
PdfUploadBytes PdfUploadStore::resolve(const QString &owner,const QString &uploadId,const QString &fileId,const QString &sha){
 QMutexLocker lock(&m_impl->mutex);m_impl->prune();const auto item=m_impl->uploads.value(uploadId);
 if(!item||item->offset!=item->total)return {{},"PDF_UPLOAD_REQUIRED",409};
 if(item->owner!=owner)return {{},"PDF_UPLOAD_ACCESS_DENIED",403};
 if(item->fileId!=fileId||item->sha256!=sha)return {{},"PDF_UPLOAD_CONFLICT",409};
 QFile file(item->directory.filePath("source.bin"));if(!file.open(QIODevice::ReadOnly))return {{},"PDF_UPLOAD_UNAVAILABLE",503};
 const auto bytes=file.read(fileLimit+1);if(bytes.size()!=item->total||QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()!=sha.toLatin1())return {{},"PDF_UPLOAD_HASH_MISMATCH",422};
 item->touched=QDateTime::currentMSecsSinceEpoch();return {bytes,{},200};
}
void PdfUploadStore::discard(const QString &owner,const QString &id){QMutexLocker lock(&m_impl->mutex);const auto value=m_impl->uploads.value(id);if(value&&value->owner==owner)m_impl->uploads.remove(id);}
void PdfUploadStore::clear(){QMutexLocker lock(&m_impl->mutex);m_impl->uploads.clear();}
}
