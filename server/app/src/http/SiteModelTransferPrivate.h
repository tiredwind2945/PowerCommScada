#pragma once

#include "powercommscada/integration/cad/PdfUploadStore.h"
#include "powercommscada/project/AuxiliarySite.h"
#include <QJsonArray>
#include <QSet>

namespace powercommscada::app::site_transfer {

constexpr qsizetype fileLimit=100*1024*1024, totalLimit=128*1024*1024;

// The persisted document is self-contained. Only the HTTP projection has
// byte counts and temporary upload references.
inline qsizetype sizeOf(const QJsonObject &asset)
{
    const auto value=asset.value("glbBase64");
    const auto text=value.toStringView();
    if(text.size()<4)return 0;
    return text.size()/4*3-(text.back()==u'=')-(text.last(2).front()==u'=');
}

inline QJsonObject find(const QJsonObject &model,const QString &digest)
{
    const auto lookup=[&](const QJsonObject &scene){
        if(scene.value("sha256")==digest)return scene;
        const auto far=scene.value("far").toObject();
        return far.value("sha256")==digest?far:QJsonObject{};
    };
    if(auto match=lookup(model);!match.isEmpty())return match;
    for(const auto &item:model.value("zones").toArray()){
        if(auto match=lookup(item.toObject());!match.isEmpty())return match;
    }
    return {};
}

template<typename Transform>
bool transform(QJsonObject &model,Transform apply)
{
    const auto scene=[&](QJsonObject &object){
        if(!apply(object))return false;
        if(object.contains("far")){
            auto far=object.value("far").toObject();
            if(!apply(far))return false;
            object["far"]=far;
        }
        return true;
    };
    if(!scene(model))return false;
    if(model.contains("zones")){
        if(!model.value("zones").isArray())return false;
        auto zones=model.value("zones").toArray();
        if(zones.size()>12)return false;
        for(qsizetype i=0;i<zones.size();++i){
            auto zone=zones.at(i).toObject();
            if(!scene(zone))return false;
            zones[i]=zone;
        }
        model["zones"]=zones;
    }
    return true;
}

inline QJsonObject manifest(QJsonObject model)
{
    transform(model,[](QJsonObject &asset){
        asset["bytes"]=sizeOf(asset);
        asset.remove("glbBase64");
        return true;
    });
    return model;
}

inline bool materialize(QJsonObject &model,const QJsonObject &previous,
                        integration::cad::PdfUploadStore &uploads,const QString &owner,
                        QSet<QString> &used)
{
    qsizetype remaining=totalLimit;
    return transform(model,[&](QJsonObject &asset){
        const auto sha=asset.value("sha256").toString();
        const auto count=asset.take("bytes").toInteger(-1);
        if(asset.contains("glbBase64")||sha.size()!=64||count<16||count>fileLimit||count>remaining)return false;
        remaining-=count;
        if(!asset.contains("uploadId")){
            const auto old=find(previous,sha);
            if(sizeOf(old)!=count)return false;
            asset["glbBase64"]=old.value("glbBase64");
        }else{
            const auto id=asset.take("uploadId").toString();
            if(id.isEmpty())return false;
            const auto file=uploads.resolve(owner,id,sha,sha);
            if(file.status!=200||file.bytes.size()!=count)return false;
            asset["glbBase64"]=QString::fromLatin1(file.bytes.toBase64());
            used.insert(id);
        }
        return true;
    });
}

inline bool legacy(const QJsonObject &model)
{
    return !model.contains("far")&&!model.contains("zones")&&sizeOf(model)<=12*1024*1024;
}

} // namespace powercommscada::app::site_transfer
