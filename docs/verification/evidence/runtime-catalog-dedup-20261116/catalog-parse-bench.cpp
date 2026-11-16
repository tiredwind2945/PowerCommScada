#include <QByteArray>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <cstdio>
int main() {
    QByteArray data("{\"schemaVersion\":6,\"points\":[");
    for (int i=0;i<168744;++i) {
        if(i) data+=',';
        data += "{\"id\":\"point-"+QByteArray::number(i)+"\",\"name\":\"measurement\",\"unit\":\"kV\",\"valueType\":1}";
    }
    data += "]}";
    const auto digest=QCryptographicHash::hash(data,QCryptographicHash::Sha256).toHex();
    auto run=[&](bool parse) {
        QElapsedTimer timer;timer.start();
        bool ok=!data.isEmpty() && data.size()<=256*1024*1024 && digest.size()==64
            && QCryptographicHash::hash(data,QCryptographicHash::Sha256).toHex()==digest;
        if(parse) {const auto json=QJsonDocument::fromJson(data);ok=ok&&json.isObject()&&json.object().value("schemaVersion").toInt()==6;}
        if(!ok) std::abort();
        return timer.nsecsElapsed()/1000000.0;
    };
    run(true);run(false);
    std::printf("synthetic_points=168744 bytes=%lld\n",(long long)data.size());
    for(int i=0;i<5;++i){double a,b;if(i%2){b=run(false);a=run(true);}else{a=run(true);b=run(false);}std::printf("old_ms=%.3f new_ms=%.3f\n",a,b);}
}
