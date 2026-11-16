#include <QCoreApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QHash>
#include <QMap>
#include <QStringList>
#include <algorithm>
#include <cstdio>
struct Item { QString id,name; QList<QString> sources; };
struct Result { qint64 ms; QByteArray digest; };
static Result run(bool hashed,const QStringList &keys) {
 QElapsedTimer t;t.start();QCryptographicHash sum(QCryptographicHash::Sha256);
 if(hashed){QHash<QString,Item> map;for(const auto &k:keys){auto &x=map[k];x.id=k;x.name=k;x.sources.append("source");}for(const auto &k:keys)map[k].sources.append("artifact");auto ordered=map.keys();std::sort(ordered.begin(),ordered.end());for(const auto &k:ordered){const auto &x=map[k];sum.addData(x.id.toUtf8());sum.addData(x.name.toUtf8());for(const auto &s:x.sources)sum.addData(s.toUtf8());}}
 else{QMap<QString,Item> map;for(const auto &k:keys){auto &x=map[k];x.id=k;x.name=k;x.sources.append("source");}for(const auto &k:keys)map[k].sources.append("artifact");for(const auto &x:map){sum.addData(x.id.toUtf8());sum.addData(x.name.toUtf8());for(const auto &s:x.sources)sum.addData(s.toUtf8());}}
 return {t.elapsed(),sum.result().toHex()};
}
int main(int argc,char **argv){QCoreApplication app(argc,argv);QStringList keys;for(int i=0;i<168744;++i)keys.append(QString::number((i*104729LL)%168743));keys.removeDuplicates();std::printf("points=%lld\n",(long long)keys.size());for(int i=0;i<4;++i){Result a,b;if(i%2){b=run(true,keys);a=run(false,keys);}else{a=run(false,keys);b=run(true,keys);}std::printf("map_ms=%lld hash_sort_ms=%lld equal=%d\n",(long long)a.ms,(long long)b.ms,a.digest==b.digest);if(a.digest!=b.digest)return 1;}}
