#pragma once
#include <QJsonObject>
namespace PowerCommForwarder::Scada {
bool validSimulationControlCommand(const QJsonObject &command);
}
