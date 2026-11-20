#pragma once

#include "ExactDecimal.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <QtEndian>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>

namespace PowerComm::ControlWire {
// Product-independent, bounded engineering-to-IEC104 conversion. Both hosts
// recompute this descriptor; neither trusts a client-supplied encoded value.
inline QJsonObject typedControlValue(const QJsonObject &encoding,const QJsonObject &operation,QStringView parameter){
    using Decimal=ExactDecimal;
    const auto number=[](QStringView text)->std::optional<Decimal>{return text.size()<=64?Decimal::parse(text):std::nullopt;};
    if(!encoding["typeId"].isDouble()||encoding["typeId"].toDouble()!=encoding["typeId"].toInt(-1)
        ||!encoding["valueSource"].isString()||!encoding["value"].isString()||!encoding["scale"].isString()||!encoding["offset"].isString()
        ||!operation["choices"].isArray()||operation["choices"].toArray().size()>32||parameter.size()>64)return {};
    const int type=encoding["typeId"].toInt(-1);const auto sourceKind=encoding["valueSource"].toString();
    const auto scale=number(encoding["scale"].toString()),offset=number(encoding["offset"].toString());
    if(type<45||type>50||!scale||scale->isZero()||!offset||!QStringList{"fixed","parameter","choice"}.contains(sourceKind)
        ||(sourceKind!="fixed"&&!encoding["value"].toString().isEmpty()))return {};
    QString source=sourceKind=="fixed"?encoding["value"].toString():parameter.toString();
    if(sourceKind=="choice"){
        bool found=false;
        for(const auto &item:operation["choices"].toArray()){
            if(!item.isObject())return {};const auto choice=item.toObject();
            if(!choice["code"].isString()||!choice["wireValue"].isString())return {};
            if(choice["code"].toString()==parameter){if(found)return {};found=true;source=choice["wireValue"].toString();}
        }
        if(!found)return {};
    }
    const auto engineering=parameter.isEmpty()?source:parameter.toString();
    if(source=="true")source="1";else if(source=="false")source="0";
    const auto value=number(source),product=value?value->multiply(*scale):std::nullopt;
    const auto mapped=product?product->add(*offset):std::nullopt;if(!mapped)return {};
    const QString low=type==45?"0":type<=47?"1":type==48?"-1":type==49?"-32768":"-3.4028234663852886e38";
    const QString high=type<=45?"1":type<=47?"2":type==48?"1":type==49?"32767":"3.4028234663852886e38";
    if(mapped->compare(*Decimal::parse(low))<0||mapped->compare(*Decimal::parse(high))>0
        ||((type<=47||type==49)&&!mapped->isInteger()))return {};
    bool ok=false;const double d=mapped->string().toDouble(&ok);if(!ok||!std::isfinite(d))return {};
    QByteArray bytes;QString protocol;
    if(type<=47){protocol=QString::number(int(d));bytes=QByteArray(1,char(int(d)));}
    else if(type==48){const auto scaled=mapped->multiply(*Decimal::parse(u"32768"));const auto rounded=scaled?scaled->roundedInteger():std::nullopt;
        if(!rounded)return {};const auto raw=qint16(std::clamp<qint64>(*rounded,-32768,32767));bytes.resize(2);qToLittleEndian<qint16>(raw,bytes.data());protocol=QString::number(double(raw)/32768.0,'g',17);}
    else if(type==49){const auto raw=qint16(d);bytes.resize(2);qToLittleEndian<qint16>(raw,bytes.data());protocol=QString::number(raw);}
    else {float f=0;const auto text=mapped->string().toLatin1();const auto parsed=std::from_chars(text.constData(),text.constData()+text.size(),f);
        if(parsed.ec!=std::errc{}||parsed.ptr!=text.constData()+text.size()||!std::isfinite(f)||(!mapped->isZero()&&f==0))return {};
        quint32 bits=0;std::memcpy(&bits,&f,sizeof(bits));bytes.resize(4);qToLittleEndian<quint32>(bits,bytes.data());protocol=QString::number(f,'g',std::numeric_limits<float>::max_digits10);}
    if(engineering.isEmpty())return {};
    return {{"typeId",type},{"engineeringValue",engineering},{"protocolValue",protocol},{"encodedHex",QString::fromLatin1(bytes.toHex())}};
}
}
