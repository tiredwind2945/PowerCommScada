#pragma once
#include <QJsonObject>
#include <QString>
namespace PowerCommForwarder {
// Returns a preview only; the normal revision/validate/apply flow owns persistence.
QJsonObject iec104Configuration(const QJsonObject &input, QString *error);
}
