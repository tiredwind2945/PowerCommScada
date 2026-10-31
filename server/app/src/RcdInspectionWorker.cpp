#include "powercommscada/app/RcdInspectionWorker.h"
#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#if defined(Q_OS_LINUX)
#include <sys/resource.h>
#include <unistd.h>
#endif
namespace powercommscada::app {
namespace { constexpr qint64 InputLimit=1024*1024, OutputLimit=8*1024*1024; }
int rcdInspectorMain() {
    QFile in; if(!in.open(stdin,QIODevice::ReadOnly))return 2;
    QByteArray bytes;
    while(bytes.size()<=InputLimit){const auto chunk=in.read(qMin<qint64>(65536,InputLimit+1-bytes.size()));if(chunk.isEmpty())break;bytes+=chunk;}
    if(bytes.isEmpty()||bytes.size()>InputLimit)return 2;
    const auto result=project::inspectRcd(bytes);
    const QJsonObject output{{"ok",bool(result)},{"value",result.value},{"error",result.error}};
    const auto encoded=QJsonDocument(output).toJson(QJsonDocument::Compact);
    if(encoded.size()>OutputLimit)return 2;
    QFile out;if(!out.open(stdout,QIODevice::WriteOnly)||out.write(encoded)!=encoded.size()||!out.flush())return 2;
    return 0;
}
project::RcdInspectionResult runRcdInspector(const QByteArray &input) {
#if defined(Q_OS_LINUX)
    auto fail=[](){return project::RcdInspectionResult{{},QStringLiteral("RCD 检查服务不可用或超时"),true};};
    if(input.isEmpty()||input.size()>InputLimit)return fail();
    QTemporaryDir work;if(!work.isValid())return fail();
    const auto output=work.filePath(QStringLiteral("result.json"));
    QProcess child;QProcessEnvironment env;env.insert("LANG","C.UTF-8");env.insert("HOME",work.path());env.insert("TMPDIR",work.path());
    child.setProcessEnvironment(env);child.setWorkingDirectory(work.path());
    child.setStandardOutputFile(output);child.setStandardErrorFile(QProcess::nullDevice());
    child.setUnixProcessParameters(QProcess::UnixProcessFlag::CreateNewSession|QProcess::UnixProcessFlag::ResetSignalHandlers);
    child.setChildProcessModifier([](){
        const rlimit memory{512ull*1024*1024,512ull*1024*1024},cpu{5,5},file{8ull*1024*1024,8ull*1024*1024};
        if(setrlimit(RLIMIT_AS,&memory)||setrlimit(RLIMIT_CPU,&cpu)||setrlimit(RLIMIT_FSIZE,&file))_exit(125);
    });
    child.start(QCoreApplication::applicationFilePath(),{QStringLiteral("--internal-rcd-inspector")});
    if(!child.waitForStarted(2000))return fail();
    if(child.write(input)!=input.size()){child.kill();child.waitForFinished(1000);return fail();}
    child.closeWriteChannel();
    if(!child.waitForFinished(10000)){child.kill();child.waitForFinished(1000);return fail();}
    if(child.exitStatus()!=QProcess::NormalExit||child.exitCode()!=0)return fail();
    QFile response(output);if(!response.open(QIODevice::ReadOnly)||response.size()>OutputLimit)return fail();
    QJsonParseError parse;const auto doc=QJsonDocument::fromJson(response.readAll(),&parse);
    if(parse.error!=QJsonParseError::NoError||!doc.isObject())return fail();
    const auto obj=doc.object();if(!obj.value("ok").isBool()||!obj.value("value").isObject()||!obj.value("error").isString())return fail();
    if(!obj.value("ok").toBool())return {{},obj.value("error").toString()};
    return {obj.value("value").toObject(),{}};
#else
    Q_UNUSED(input);
    return {{},QStringLiteral("当前平台的 RCD 安全检查服务尚不可用"),true};
#endif
}
}
