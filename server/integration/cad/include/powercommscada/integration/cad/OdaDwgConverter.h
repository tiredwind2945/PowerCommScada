#pragma once
#include <QByteArray>
#include <QString>
#include <functional>

namespace powercommscada::integration::cad {
constexpr qsizetype MaximumDwgBytes=2*1024*1024;
constexpr qsizetype MaximumConvertedDxfBytes=8*1024*1024;
bool supportedDwgHeader(QByteArrayView);
struct DwgConversionResult {
    QByteArray dxf;
    QString code;
    int status=200;
};
struct OdaDwgSettings {
    QString converterPath;
    QString xvfbRunPath;
    QString bubblewrapPath;
    int timeoutMs=10000;
};
using DwgConverter=std::function<DwgConversionResult(QByteArrayView,const std::function<bool()> &)>;
// Owns a single-conversion gate shared by all callers of this adapter.
DwgConverter createOdaDwgConverter(OdaDwgSettings);
}
