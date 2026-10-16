#include "powercommscada/integration/cad/OdaDwgConverter.h"
#include <QDeadlineTimer>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QStringDecoder>
#include <memory>
#ifdef Q_OS_LINUX
#include <sys/resource.h>
#include <signal.h>
#include <unistd.h>
#endif

namespace powercommscada::integration::cad {
bool supportedDwgHeader(QByteArrayView bytes) {
    if(bytes.size()<128||bytes.size()>MaximumDwgBytes)return false;
    const auto header=bytes.first(6);
    return header==QByteArrayView("AC1015")||header==QByteArrayView("AC1018")
        ||header==QByteArrayView("AC1021")||header==QByteArrayView("AC1024")
        ||header==QByteArrayView("AC1027")||header==QByteArrayView("AC1032");
}
DwgConverter createOdaDwgConverter(OdaDwgSettings settings) {
    auto gate=std::make_shared<QSemaphore>(1);
    return [settings=std::move(settings),gate](QByteArrayView input,const std::function<bool()> &authorize)->DwgConversionResult {
        auto fail=[](QString code,int status=422){return DwgConversionResult{{},std::move(code),status};};
        if(!supportedDwgHeader(input))return fail("CAD_INPUT_INVALID");
#ifndef Q_OS_LINUX
        return fail("CAD_CONVERTER_UNAVAILABLE",503);
#endif
        const QFileInfo converter(settings.converterPath),xvfb(settings.xvfbRunPath);
        const QFileInfo sandbox(settings.bubblewrapPath);
        if(!converter.isAbsolute()||!converter.isFile()||!converter.isExecutable()
            ||!sandbox.isAbsolute()||!sandbox.isFile()||!sandbox.isExecutable()
            ||(!settings.xvfbRunPath.isEmpty()&&(!xvfb.isAbsolute()||!xvfb.isExecutable()||!xvfb.isFile())))
            return fail("CAD_CONVERTER_UNAVAILABLE",503);
        if(!authorize||!authorize())return fail("ENGINEERING_ACCESS_DENIED",403);
        if(!gate->tryAcquire())return fail("CAD_CONVERTER_BUSY",429);
        struct Release{std::shared_ptr<QSemaphore> gate;~Release(){gate->release();}}release{gate};
        QTemporaryDir temporary(QDir::tempPath()+"/powercomm-dwg-XXXXXX");
        if(!temporary.isValid())return fail("CAD_CONVERTER_UNAVAILABLE",503);
        QDir directory(temporary.path());if(!directory.mkdir("input")||!directory.mkdir("output"))return fail("CAD_CONVERTER_UNAVAILABLE",503);
        QFile source(directory.filePath("input/drawing.dwg"));
        if(!source.open(QIODevice::WriteOnly|QIODevice::NewOnly)||source.write(input.data(),input.size())!=input.size())return fail("CAD_CONVERTER_UNAVAILABLE",503);
        source.close();
        QStringList arguments{"/work/input","/work/output","ACAD2018","DXF","0","0","drawing.dwg"};
        QString program=settings.converterPath;
        // Private test/custom standalone executable: expose just that file.
        const bool standalone=!program.startsWith("/usr/");
        if(standalone)program="/converter";
        if(!settings.xvfbRunPath.isEmpty()){arguments.prepend(program);arguments.prepend("-a");program=settings.xvfbRunPath;}
        QStringList isolated{"--unshare-all","--die-with-parent","--ro-bind","/usr","/usr",
            "--ro-bind-try","/bin","/bin","--ro-bind-try","/lib","/lib","--ro-bind-try","/lib64","/lib64",
            "--ro-bind-try","/etc/fonts","/etc/fonts","--ro-bind-try","/etc/ld.so.cache","/etc/ld.so.cache",
            "--proc","/proc","--dev","/dev","--tmpfs","/tmp","--dir","/work","--bind",temporary.path(),"/work","--chdir","/work","--",program};
        if(standalone){const int boundary=isolated.indexOf("--");isolated.insert(boundary,"--ro-bind");isolated.insert(boundary+1,settings.converterPath);isolated.insert(boundary+2,"/converter");}
        isolated.append(arguments);arguments=isolated;program=settings.bubblewrapPath;
        QProcess process;process.setWorkingDirectory(temporary.path());
        // Environment contains no inherited credentials, service secrets or display socket.
        QProcessEnvironment clean;clean.insert("PATH","/usr/bin:/bin");clean.insert("LANG","C.UTF-8");clean.insert("XDG_CACHE_HOME","/work/cache");process.setProcessEnvironment(clean);
        process.setStandardOutputFile(QProcess::nullDevice());process.setStandardErrorFile(QProcess::nullDevice());
#ifdef Q_OS_LINUX
        process.setUnixProcessParameters(QProcess::UnixProcessFlag::CreateNewSession|QProcess::UnixProcessFlag::ResetSignalHandlers);
        process.setChildProcessModifier([]{
            const rlimit memory{2ULL*1024*1024*1024,2ULL*1024*1024*1024},cpu{10,10},fileSize{MaximumConvertedDxfBytes,MaximumConvertedDxfBytes},noFiles{128,128},cores{0,0};
            if(setrlimit(RLIMIT_AS,&memory)||setrlimit(RLIMIT_CPU,&cpu)||setrlimit(RLIMIT_FSIZE,&fileSize)||setrlimit(RLIMIT_NOFILE,&noFiles)||setrlimit(RLIMIT_CORE,&cores))_exit(126);
        });
#endif
        QDeadlineTimer deadline(qBound(100,settings.timeoutMs,10000));
        process.start(program,arguments);
        if(!process.waitForStarted(qMin(1000,settings.timeoutMs)))return fail("CAD_CONVERTER_UNAVAILABLE",503);
        const auto processId=process.processId();
        auto terminate=[&]{
#ifdef Q_OS_LINUX
            // xvfb-run and its ODA/Xvfb children belong to this private session.
            if(processId>0)::kill(-pid_t(processId),SIGKILL);
#endif
            process.kill();process.waitForFinished(1000);
        };
        while(!process.waitForFinished(100)){
            if(!authorize()){terminate();return fail("ENGINEERING_ACCESS_DENIED",403);}
            if(deadline.hasExpired()){terminate();return fail("CAD_CONVERSION_TIMEOUT",504);}
            QDirIterator files(temporary.path(),QDir::Files|QDir::Hidden|QDir::NoDotAndDotDot,QDirIterator::Subdirectories);
            qsizetype count=0;quint64 size=0;
            while(files.hasNext()){
                files.next();size+=quint64(qMax<qint64>(0,files.fileInfo().size()));
                if(++count>128||size>16*1024*1024){terminate();return fail("CAD_OUTPUT_LIMIT");}
            }
        }
#ifdef Q_OS_LINUX
        // Clean up any remaining helper even if the wrapper exited early.
        if(processId>0)::kill(-pid_t(processId),SIGKILL);
#endif
        if(!authorize())return fail("ENGINEERING_ACCESS_DENIED",403);
        if(process.exitStatus()!=QProcess::NormalExit||process.exitCode()!=0)return fail("CAD_CONVERSION_FAILED");
        const QDir output(directory.filePath("output"));const auto files=output.entryInfoList(QDir::Files|QDir::NoDotAndDotDot);
        if(files.size()!=1||files.first().fileName().compare("drawing.dxf",Qt::CaseInsensitive)!=0||files.first().isSymLink())return fail("CAD_CONVERSION_FAILED");
        if(files.first().size()<=0||files.first().size()>MaximumConvertedDxfBytes)return fail("CAD_OUTPUT_LIMIT");
        QFile result(files.first().absoluteFilePath());if(!result.open(QIODevice::ReadOnly))return fail("CAD_CONVERSION_FAILED");
        const auto bytes=result.read(MaximumConvertedDxfBytes+1);QStringDecoder decoder(QStringDecoder::Utf8);decoder.decode(bytes);
        if(bytes.size()>MaximumConvertedDxfBytes)return fail("CAD_OUTPUT_LIMIT");
        if(bytes.contains('\0')||!bytes.contains("SECTION")||!bytes.contains("EOF")||decoder.hasError())return fail("CAD_CONVERSION_FAILED");
        return {bytes,{},200};
    };
}
}
