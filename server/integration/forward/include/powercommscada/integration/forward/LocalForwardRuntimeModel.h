#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>

namespace powercommscada::integration::forward_ {
struct LocalForwardRuntimeModelResult {
    QByteArray model;
    QString error;
    bool ok() const { return error.isEmpty() && !model.isEmpty(); }
};
// Pure configuration projection; never connects to devices or writes storage.
QJsonObject previewLocalMms(const QJsonObject &request, QString *error);

LocalForwardRuntimeModelResult buildLocalForwardRuntimeModel(const QJsonObject &configuration);
}
