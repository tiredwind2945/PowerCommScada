#include "infrastructure/repositories/LocalForwardConfigStore.h"
#include <QCoreApplication>
#include <QJsonArray>
#include <cstdio>

int main(int argc,char **argv) {
    QCoreApplication app(argc,argv); if (app.arguments().size()!=2) return 2;
    PowerCommForwarder::LocalForwardConfigStore store(app.arguments()[1]); QString error;
    if (!store.open(&error)) return 3;
    QJsonArray points;
    for (int i=0;i<20000;++i) points.append(QJsonObject{{"id",QString("p%1").arg(i,5,10,QLatin1Char('0'))},
        {"channelId","c1"},{"name",QString(500,QLatin1Char('x'))},{"type","single_point"},{"address",i}});
    const QJsonObject config{{"schemaVersion",1},{"channels",QJsonArray{QJsonObject{{"id","c1"}}}},
        {"points",points},{"destinations",QJsonArray{}},{"mappings",QJsonArray{}}};
    std::fputs("ready\n",stdout); std::fflush(stdout);
    return store.replace(config,0).ok()?0:4;
}
