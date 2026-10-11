#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QStringList>

namespace PowerCommForwarder {

class StoragePolicy final {
public:
    struct Result {
        int status = 200;
        QString code;
        QString message;
        QJsonObject data;
        bool ok() const { return code.isEmpty(); }
    };
    static QJsonObject defaults();
    static bool validate(const QJsonObject &policy, QString *error);
};

} // namespace PowerCommForwarder
