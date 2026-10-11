#include "managedconfigsnapshot.h"
#include <powercomm/app/powercommapp.h>
#include <powercomm/iec104/iec104server.h>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QTcpServer>
#include <QTextStream>
#include <QTimer>
using namespace PowerComm::App;
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    if(app.arguments().size()!=2) return 2;
    QTcpServer portProbe;
    if(!portProbe.listen(QHostAddress::LocalHost,0))return 3;
    const auto port=portProbe.serverPort();portProbe.close();
    ProjectModel model;
    ChannelDefinition channel;channel.id={"input"};channel.name="systemd test device";
    channel.protocol=ProtocolKind::Iec104;channel.role=ChannelRole::Client;
    Iec104ClientConfig config;config.remoteAddress="127.0.0.1";config.port=port;
    config.automaticGeneralInterrogation=false;channel.config=config;model.channels={channel};
    model.points={{{"point-1"},"point-1",{},PointKind::Status,ValueType::Boolean,{}}};
    model.bindings={{{"binding-1"},{"point-1"},{"input"},BindingMode::DataInput,Iec104Address{1,1},true}};
    const auto encoded=ProjectModelJsonCodec::encode(model);if(!encoded)return 4;
    PowerCommForwarder::Scada::PrepareConfig saved;
    saved.context.projectId="systemd-project";saved.context.nodeId="systemd-node";
    saved.context.publicationId="systemd-publication";saved.context.configRevision="systemd-revision";
    saved.projectModelJson=encoded.value();saved.context.modelSha256=QCryptographicHash::hash(encoded.value(),QCryptographicHash::Sha256).toHex();
    if(!PowerCommForwarder::Scada::ManagedConfigSnapshotStore(app.arguments()[1]).save(saved))return 5;
    PowerComm::Iec104::Iec104Server device;
    QObject::connect(&device,&PowerComm::Iec104::Iec104Server::stateChanged,&app,[&](bool running){
        if(running) QTextStream(stdout)<<"ready"<<Qt::endl;
    });
    QObject::connect(&device,&PowerComm::Iec104::Iec104Server::startFailed,&app,[&]{app.exit(6);});
    device.start("127.0.0.1",port,1);
    QTimer deadline;deadline.setSingleShot(true);QObject::connect(&deadline,&QTimer::timeout,&app,[&]{app.exit(7);});deadline.start(60000);
    return app.exec();
}
