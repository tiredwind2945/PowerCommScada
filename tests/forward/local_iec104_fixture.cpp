#include <powercomm/iec104/iec104server.h>
#include <QCoreApplication>
#include <QSocketNotifier>
#include <unistd.h>

int main(int argc,char **argv) {
    QCoreApplication app(argc,argv); if (app.arguments().size()!=2) return 2;
    bool ok=false; const auto port=app.arguments()[1].toUInt(&ok); if (!ok || !port || port>65535) return 2;
    PowerComm::Iec104::Iec104Server device; device.setPointValue(1,1,false,0); device.start("127.0.0.1",int(port));
    QSocketNotifier input(STDIN_FILENO,QSocketNotifier::Read); QByteArray pending;
    QObject::connect(&input,&QSocketNotifier::activated,&app,[&] {
        char bytes[256]; const auto count=::read(STDIN_FILENO,bytes,sizeof(bytes));
        if (count<=0) {app.quit(); return;} pending.append(bytes,count);
        while (pending.contains('\n')) {
            const auto end=pending.indexOf('\n'); const auto line=pending.left(end); pending.remove(0,end+1);
            if (line=="0" || line=="1") device.setPointValue(1,1,line=="1",0,0,true);
            else app.quit();
        }
    });
    return app.exec();
}
