#pragma once
#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <functional>
namespace powercommscada::integration::cad {
struct PdfReadResult { QJsonObject document; QString code; int status=200; };
struct PdfReaderSettings { QString pythonEnvironmentPath,workerPath,bubblewrapPath; int timeoutMs=180000; };
using PdfReader=std::function<PdfReadResult(QByteArrayView,const std::function<bool()> &)>;
PdfReader createPdfReader(PdfReaderSettings);
}
