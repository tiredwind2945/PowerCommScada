#include <powercomm/app/mapping/mappingengine.h>
#include <QCoreApplication>
#include <QRandomGenerator>
#include <QSet>
#include <cstdio>
using namespace PowerComm::App;
static QSet<QString> original(const ProjectModel &p,const QString &group,QSet<QString> result){
    bool changed=true;while(changed){changed=false;for(const auto &m:p.mappings)
        if(m.enabled&&m.groupId.value==group&&result.contains(m.sourcePointId.value)&&!result.contains(m.targetPointId.value)){
            result.insert(m.targetPointId.value);changed=true;
        }}return result;
}
int main(int argc,char **argv){
 QCoreApplication app(argc,argv);QRandomGenerator random(92377);
 for(int round=0;round<400;++round){ProjectModel p;const int n=1+int(random.bounded(120u));const int edges=int(random.bounded(700u));
  for(int i=0;i<edges;++i){MappingRule m;m.id.value=QString::number(i);m.groupId.value=QString::number(random.bounded(5u));m.sourcePointId.value=QString::number(random.bounded(quint32(n)));m.targetPointId.value=QString::number(random.bounded(quint32(n)));m.enabled=random.bounded(4u)!=0;p.mappings.append(m);}
  MappingEngine engine;if(!engine.configure(p))return 2;
  for(int group=0;group<6;++group){QSet<QString> start;for(int i=0;i<n;++i)if(random.bounded(11u)==0)start.insert(QString::number(i));
   const auto expected=original(p,QString::number(group),start);const auto actual=engine.reachablePointIds({QString::number(group)},start);
   if(actual!=expected){std::fprintf(stderr,"mismatch round=%d group=%d\n",round,group);return 1;}}
 }
 std::puts("2400 deterministic random graph comparisons passed (chains, cycles, disabled edges, duplicate edges and groups)");return 0;
}
