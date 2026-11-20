#pragma once
#include "powercommscada/realtime/PointValue.h"
#include <QJsonObject>
#include <QString>
#include <QVector>
#include <optional>

namespace powercommscada::control {
inline constexpr qsizetype MaximumDeviceOperationTargets=10000;
inline constexpr qsizetype MaximumDeviceOperationEquipment=1000;
inline constexpr qsizetype MaximumDeviceOperationScenes=100;
inline constexpr qsizetype MaximumDeviceOperationSteps=16;
inline constexpr qsizetype MaximumDeviceOperationBytes=64*1024*1024;
struct ControlChoice { QString code,label,wireValue; };
struct ControlOperation {
    QString name,unit,step;
    QVector<ControlChoice> choices;
    int maximumAgeMillis=0;
};
struct ControlPredicate {
    QString kind,value,minimum,maximum;
};
struct ControlEncoding {
    int typeId=45;
    QString valueSource="fixed",value="0",scale="1",offset="0";
};
struct ControlWireValue {
    int typeId=0;
    QString engineeringValue,protocolValue;
    QByteArray encodedValue;
};
bool validateControlOperation(const ControlOperation &,QString *error=nullptr);
bool validateControlPredicate(const ControlPredicate &,bool parameterRelative=false,QString *error=nullptr);
bool controlPredicateMatches(const ControlPredicate &,const realtime::TypedValue &,QStringView parameter={});
bool controlObservationSupportsPredicate(const ControlPredicate &,const realtime::TypedValue &);
// Canonical bounded evidence for a typed observation; unlike display JSON,
// integers and floating point bits cannot be silently rounded or retyped.
QJsonObject controlObservationValueToJson(const realtime::TypedValue &);
bool decodeControlObservationValue(const QJsonObject &,realtime::TypedValue *);
bool validateControlEncoding(const ControlEncoding &,QString *error=nullptr);
std::optional<ControlWireValue> encodeControlWireValue(const ControlEncoding &,const ControlOperation &,
    QStringView parameter,QString *error=nullptr);
// A wire descriptor is checked against the published configuration and the
// original parameter before it can be accepted as execution evidence.
QJsonObject controlWireValueToJson(const ControlWireValue &);
bool controlWireValueMatches(const QJsonObject &,const ControlEncoding &,const ControlOperation &,QStringView parameter);
bool controlOperationStepMatches(const ControlOperation &,QStringView value,QStringView minimum);
QJsonObject controlOperationToJson(const ControlOperation &);
QJsonObject controlPredicateToJson(const ControlPredicate &);
bool decodeControlOperation(const QJsonObject &,ControlOperation *);
bool decodeControlPredicate(const QJsonObject &,ControlPredicate *);
struct ControlTarget;
bool validateDeviceOperationTarget(const ControlTarget &,QString *error=nullptr);
bool decodeDeviceOperationTarget(const QJsonObject &,ControlTarget *);
QJsonObject deviceOperationTargetToJson(const ControlTarget &);
}
