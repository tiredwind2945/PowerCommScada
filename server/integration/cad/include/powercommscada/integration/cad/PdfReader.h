#pragma once
#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <functional>
namespace powercommscada::integration::cad {
struct PdfReadResult { QJsonObject document; QString code; int status=200; };
struct PdfReaderSettings { QString pythonEnvironmentPath,workerPath,bubblewrapPath; int timeoutMs=180000; };
using PdfReader=std::function<PdfReadResult(QByteArrayView,const std::function<bool()> &)>;
PdfReader createPdfReader(PdfReaderSettings);

inline constexpr int MaximumConcurrentPdfParses=3;
struct PdfBatchReadResult { QList<QJsonObject> documents; QString code; int status=200; };
// Read sources on demand. The reader and source callback support concurrent calls;
// the authorization callback is called serially across the batch.
PdfBatchReadResult readPdfBatch(const PdfReader &,qsizetype count,
                              const std::function<QByteArray(qsizetype)> &source,
                              const std::function<bool()> &authorize);
}
