#include "powercommscada/integration/cad/PdfReader.h"
#include <QCache>
#include <QDeadlineTimer>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSemaphore>
#include <QTemporaryDir>
#include <atomic>
#include <future>
#include <memory>
#include <vector>
#ifdef Q_OS_LINUX
#include <sys/resource.h>
#include <signal.h>
#include <unistd.h>
#endif
namespace powercommscada::integration::cad {
PdfReader createPdfReader(PdfReaderSettings settings) {
 auto gate=std::make_shared<QSemaphore>(MaximumConcurrentPdfParses);
 struct CachedDocument { QByteArray json; QDeadlineTimer expires; };
 struct Cache {
  QMutex mutex;
  QCache<QByteArray,CachedDocument> documents{64*1024*1024};
 };
 auto cache=std::make_shared<Cache>();
 return [settings=std::move(settings),gate,cache](QByteArrayView input,const std::function<bool()> &authorize)->PdfReadResult {
  auto fail=[](QString code,int status=422){return PdfReadResult{{},std::move(code),status};};
  constexpr qsizetype maxInput=128*1024*1024,maxOutput=8*1024*1024;
  if(input.size()<16||input.size()>maxInput||!input.startsWith("%PDF-")||!input.last(qMin<qsizetype>(4096,input.size())).contains("%%EOF"))return fail("PDF_INPUT_INVALID");
#ifndef Q_OS_LINUX
  return fail("PDF_READER_UNAVAILABLE",503);
#else
  const QFileInfo runtime(settings.pythonEnvironmentPath),worker(settings.workerPath),sandbox(settings.bubblewrapPath);
  const auto interpreter=QFileInfo(runtime.filePath()+"/bin/python").canonicalFilePath();
  const auto pythonBase=QFileInfo(interpreter).dir().absoluteFilePath("..");
  if(!runtime.isAbsolute()||!runtime.isDir()||!QFileInfo(runtime.filePath()+"/bin/python").isExecutable()
   ||interpreter.isEmpty()||QDir::cleanPath(pythonBase)=="/"||!worker.isAbsolute()||!worker.isFile()||!sandbox.isAbsolute()||!sandbox.isExecutable())return fail("PDF_READER_UNAVAILABLE",503);
  if(!authorize||!authorize())return fail("ENGINEERING_ACCESS_DENIED",403);
  // Cache only validated derived JSON, keyed by the actual source bytes.
  const auto digest=QCryptographicHash::hash(input,QCryptographicHash::Sha256);
  QByteArray cached;
  {
   QMutexLocker lock(&cache->mutex);
   if(const auto *entry=cache->documents.object(digest)){
    if(entry->expires.hasExpired())cache->documents.remove(digest);
    else cached=entry->json;
   }
  }
  if(!cached.isEmpty()){
   if(!authorize())return fail("ENGINEERING_ACCESS_DENIED",403);
   return {QJsonDocument::fromJson(cached).object(),{},200};
  }
  if(!gate->tryAcquire())return fail("PDF_READER_BUSY",429);
  struct Release{std::shared_ptr<QSemaphore> gate;~Release(){gate->release();}}release{gate};
  QTemporaryDir temp(QDir::tempPath()+"/powercomm-pdf-XXXXXX");if(!temp.isValid())return fail("PDF_READER_UNAVAILABLE",503);
  QFile source(temp.filePath("source.pdf"));if(!source.open(QIODevice::WriteOnly|QIODevice::NewOnly)||source.write(input.data(),input.size())!=input.size())return fail("PDF_READER_UNAVAILABLE",503);source.close();
  QStringList args{"--unshare-all","--die-with-parent","--ro-bind","/usr","/usr","--ro-bind-try","/bin","/bin",
   "--ro-bind-try","/lib","/lib","--ro-bind-try","/lib64","/lib64","--ro-bind-try","/etc/ld.so.cache","/etc/ld.so.cache",
   "--ro-bind",runtime.filePath(),"/runtime","--ro-bind",worker.filePath(),"/worker.py","--proc","/proc","--dev","/dev",
   "--tmpfs","/tmp","--dir","/work","--bind",temp.path(),"/work","--chdir","/work","--","/runtime/bin/python","-I","/worker.py","/work/source.pdf","/work/result.json"};
  // A venv may point to an interpreter outside /usr. Expose only that Python
  // distribution at its canonical path, never its user's home directory.
  if(!interpreter.startsWith("/usr/")){const auto boundary=args.indexOf("--");args.insert(boundary,"--ro-bind");args.insert(boundary+1,QDir::cleanPath(pythonBase));args.insert(boundary+2,QDir::cleanPath(pythonBase));}
  QProcess process;QProcessEnvironment env;env.insert("PATH","/usr/bin:/bin");env.insert("LANG","C.UTF-8");env.insert("HOME","/work");
  // Numerical runtimes otherwise reserve a stack per host CPU before OCR starts,
  // exhausting the worker's address-space budget on large machines.
  for(const auto &key:{"OPENBLAS_NUM_THREADS","OMP_NUM_THREADS","MKL_NUM_THREADS"})env.insert(key,"1");
  process.setProcessEnvironment(env);
  process.setWorkingDirectory(temp.path());process.setStandardOutputFile(QProcess::nullDevice());process.setStandardErrorFile(QProcess::nullDevice());
  // Database/socket descriptors held by a long-running server must not enter
  // the sandbox or consume its deliberately small descriptor budget.
  process.setUnixProcessParameters(QProcess::UnixProcessFlag::CreateNewSession|QProcess::UnixProcessFlag::ResetSignalHandlers|QProcess::UnixProcessFlag::CloseFileDescriptors);
  process.setChildProcessModifier([]{const rlimit memory{3ULL*1024*1024*1024,3ULL*1024*1024*1024},cpu{180,180},fileSize{8ULL*1024*1024,8ULL*1024*1024},fds{64,64},core{0,0};
   if(setrlimit(RLIMIT_AS,&memory)||setrlimit(RLIMIT_CPU,&cpu)||setrlimit(RLIMIT_FSIZE,&fileSize)||setrlimit(RLIMIT_NOFILE,&fds)||setrlimit(RLIMIT_CORE,&core))_exit(126);});
  QDeadlineTimer deadline(qBound(100,settings.timeoutMs,180000));process.start(settings.bubblewrapPath,args);
  if(!process.waitForStarted(1000))return fail("PDF_READER_UNAVAILABLE",503);const auto pid=process.processId();
  auto terminate=[&]{if(pid>0)::kill(-pid_t(pid),SIGKILL);process.kill();process.waitForFinished(1000);};
  while(!process.waitForFinished(100)){
   if(!authorize()){terminate();return fail("ENGINEERING_ACCESS_DENIED",403);}
   if(deadline.hasExpired()){terminate();return fail("PDF_READER_TIMEOUT",504);}
   QDirIterator files(temp.path(),QDir::Files|QDir::Hidden|QDir::NoDotAndDotDot,QDirIterator::Subdirectories);qsizetype count=0;quint64 total=0;
   while(files.hasNext()){files.next();total+=quint64(qMax<qint64>(0,files.fileInfo().size()));if(files.fileInfo().isSymLink()||++count>8||total>quint64(input.size()+maxOutput+4096)){terminate();return fail("PDF_OUTPUT_LIMIT");}}
  }
  if(pid>0)::kill(-pid_t(pid),SIGKILL);
  if(!authorize())return fail("ENGINEERING_ACCESS_DENIED",403);
  if(process.exitStatus()!=QProcess::NormalExit||process.exitCode())return fail("PDF_PARSE_FAILED");
  const QFileInfo info(temp.filePath("result.json"));if(info.isSymLink()||!info.isFile()||info.size()<2||info.size()>maxOutput)return fail("PDF_OUTPUT_LIMIT");
  QFile output(info.filePath());if(!output.open(QIODevice::ReadOnly))return fail("PDF_PARSE_FAILED");
  auto json=output.read(maxOutput+1);QJsonParseError error;const auto document=QJsonDocument::fromJson(json,&error);
  const auto value=document.object();if(error.error!=QJsonParseError::NoError||!document.isObject()||value.value("schemaVersion")!=1||!value.value("pages").isArray()||value.value("pages").toArray().size()>8||!value.value("pageCount").isDouble()||value.value("pageCount").toInt()<1||value.value("pageCount").toInt()>64)return fail("PDF_OUTPUT_INVALID");
  // The lifetime covers a cold preview followed by its two-minute confirmation
  // window. Charge at least 1 MiB per entry to bound the number of cached PDFs.
  const auto charge=qMax<qsizetype>(1024*1024,json.size());
  {
   QMutexLocker lock(&cache->mutex);
   cache->documents.insert(digest,new CachedDocument{std::move(json),QDeadlineTimer(420000)},charge);
  }
  return {value,{},200};
#endif
 };
}

PdfBatchReadResult readPdfBatch(const PdfReader &read,qsizetype count,
                              const std::function<QByteArray(qsizetype)> &source,
                              const std::function<bool()> &authorize) {
 if(count==0)return {};
 if(count==1){
  auto result=read(source(0),authorize);
  if(result.status!=200)return {{},std::move(result.code),result.status};
  return {{std::move(result.document)},{},200};
 }
 std::vector<QJsonObject> ordered(count);
 std::atomic<qsizetype> next{0};
 std::atomic<bool> cancelled{false};
 QMutex stateMutex;
 QElapsedTimer checked;
 bool authorized=true;
 PdfReadResult failure;
 const auto recheck=[&]{
  QMutexLocker lock(&stateMutex);
  if(cancelled)return false;
  // Keep the authorization poll rate independent of the number of workers.
  if(authorized&&(!checked.isValid()||checked.elapsed()>=100)){
   authorized=authorize();
   checked.start();
  }
  return authorized;
 };
 const auto run=[&]{
  try{
   while(!cancelled){
    const auto index=next.fetch_add(1);
    if(index>=count)return;
    auto result=read(source(index),recheck);
    if(result.status!=200){
     QMutexLocker lock(&stateMutex);
     if(!cancelled.exchange(true))failure=std::move(result);
     return;
    }
    ordered[index]=std::move(result.document);
   }
  }catch(...){
   cancelled=true;
   throw;
  }
 };
 const auto workers=qMin<qsizetype>(count,MaximumConcurrentPdfParses);
 std::vector<std::future<void>> background;
 background.reserve(workers-1);
 try{
  for(qsizetype i=1;i<workers;++i)background.push_back(std::async(std::launch::async,run));
  run();
  for(auto &worker:background)worker.get();
 }catch(...){
  cancelled=true;
  throw;
 }
 if(failure.status!=200)return {{},std::move(failure.code),failure.status};
 PdfBatchReadResult result;
 result.documents.reserve(count);
 for(auto &document:ordered)result.documents.append(std::move(document));
 return result;
}
}
