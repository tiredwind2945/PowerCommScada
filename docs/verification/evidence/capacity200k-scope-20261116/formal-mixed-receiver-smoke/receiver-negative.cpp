#include "FormalMixed104Receiver.h"
#include <powercomm/iec104/iec104server.h>
#include <QCoreApplication>
#include <QTcpServer>
#include <QTimer>
#include <QDebug>
int main(int argc,char**argv) {
 QCoreApplication app(argc,argv);QTcpServer probe;if(!probe.listen(QHostAddress::LocalHost,0)){qWarning()<<probe.errorString();return 2;}auto port=probe.serverPort();probe.close();
 PowerComm::Iec104::Iec104Server server;
 for(int output=0;output<FormalMixed104Receiver::PointCount;output++){
  int channel=output/FormalMixed104Receiver::PointsPerChannel,offset=output%FormalMixed104Receiver::PointsPerChannel;
  int original=offset*FormalMixed104Receiver::Channels+channel;bool analog=offset>=FormalMixed104Receiver::SinglePerChannel;
  server.setPointValue(output+1,analog?2:1,(original%2==0) != (output==50000),float(10+original%100));
 }
 server.start("127.0.0.1",port,1);FormalMixed104Receiver client;bool begun=false;
 QTimer timer;QObject::connect(&timer,&QTimer::timeout,&app,[&]{if(!server.isRunning())return;if(!client.isConnected()&&!begun){client.connectTo(port);return;}if(client.isConnected()&&!begun){begun=client.beginGi();if(!begun){qWarning()<<client.diagnostic();app.exit(3);}return;}if(client.finished()){qInfo()<<client.diagnostic();app.exit(client.passed()?0:4);}});timer.start(100);
 QTimer::singleShot(120000,&app,[&]{qWarning()<<"TIMEOUT"<<client.diagnostic();app.exit(5);});return app.exec();
}
