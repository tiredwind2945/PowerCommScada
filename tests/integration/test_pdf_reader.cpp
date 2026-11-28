#include "powercommscada/integration/cad/PdfReader.h"
#include "powercommscada/integration/cad/PdfUploadStore.h"
#include <QCryptographicHash>
#include <QTest>
#include <QFile>
#include <QTemporaryDir>
#include <QJsonArray>
#include <QSemaphore>
#include <QThreadPool>
#include <QtConcurrent>
#ifdef Q_OS_LINUX
#include <fcntl.h>
#include <unistd.h>
#endif
using namespace powercommscada::integration::cad;
namespace {
const QByteArray minimalPdf="%PDF-1.4\n1 0 obj<</Type/Catalog/Pages 2 0 R>>endobj\n2 0 obj<</Type/Pages/Kids[3 0 R]/Count 1>>endobj\n3 0 obj<</Type/Page/Parent 2 0 R/MediaBox[0 0 300 200]>>endobj\ntrailer<</Root 1 0 R>>\n%%EOF\n";
QString worker(const QTemporaryDir &dir,const QByteArray &body){const auto path=dir.filePath("worker.py");QFile f(path);if(!f.open(QIODevice::WriteOnly|QIODevice::Truncate))return {};f.write(body);f.close();return path;}
}
class PdfReaderTest:public QObject {
 Q_OBJECT
private slots:
 void realLayeredPdfInIsolationWhenProvided(){
  const auto path=qEnvironmentVariable("POWERCOMMSCADA_TEST_REAL_PDF");if(path.isEmpty())QSKIP("Optional real CAD-exported PDF");
  QFile file(path);QVERIFY(file.open(QIODevice::ReadOnly));auto reader=createPdfReader({qEnvironmentVariable("POWERCOMMSCADA_TEST_PDF_ENV"),QStringLiteral(POWERCOMM_SOURCE_DIR "/server/integration/cad/pdf_structure_worker.py"),qEnvironmentVariable("POWERCOMMSCADA_TEST_BWRAP"),180000});
  const auto result=reader(file.readAll(),[]{return true;});QCOMPARE(result.status,200);const auto pages=result.document["pages"].toArray();QVERIFY(!pages.isEmpty());
  const auto page=pages[0].toObject();QCOMPARE(page["textMethod"].toString(),QString("recognized"));QVERIFY(!page["sourceOutlinePlan"].toObject().isEmpty());
  bool found=false;for(const auto &word:page["words"].toArray())found|=word.toObject()["text"].toString()=="TT09";QVERIFY(found);
 }
 void folderUploadCapacity(){
  PdfUploadStore store;const auto sha=QString::fromLatin1(QCryptographicHash::hash(minimalPdf,QCryptographicHash::Sha256).toHex());
  for(int i=0;i<33;++i){QJsonObject chunk{{"schemaVersion","1"},{"projectId","p1"},{"uploadId",QString("upload-%1").arg(i)},{"fileId",QString("file-%1").arg(i)},{"sha256",sha},{"totalBytes",minimalPdf.size()},{"offset",0},{"contentBase64",QString::fromLatin1(minimalPdf.toBase64())}};
   QCOMPARE(store.append("owner",chunk).status,i<32?200:429);}
 }
 void chunksAreBoundToOwnerOrderedReplayableAndHashed(){
  PdfUploadStore store;QByteArray data="%PDF-1.7\n";data.append(QByteArray(1024*1024,'x'));data.append("\n%%EOF\n");
  const auto sha=QString::fromLatin1(QCryptographicHash::hash(data,QCryptographicHash::Sha256).toHex());
  QJsonObject chunk{{"schemaVersion","1"},{"projectId","p1"},{"uploadId","upload-1"},{"fileId","file-1"},{"sha256",sha},{"totalBytes",data.size()},{"offset",0},{"contentBase64",QString::fromLatin1(data.first(1024*1024).toBase64())}};
  auto first=store.append("owner-1",chunk);QCOMPARE(first.status,200);QVERIFY(!first.body["complete"].toBool());QCOMPARE(store.append("other-owner",chunk).status,403);
  QCOMPARE(store.resolve("owner-1","upload-1","file-1",sha).status,409);QCOMPARE(store.append("owner-1",chunk).body,first.body);
  auto changed=chunk;changed["contentBase64"]=QString::fromLatin1(QByteArray(1024*1024,'a').toBase64());QCOMPARE(store.append("owner-1",changed).status,409);
  chunk["offset"]=1024*1024;chunk["contentBase64"]=QString::fromLatin1(data.sliced(1024*1024).toBase64());auto last=store.append("owner-1",chunk);QCOMPARE(last.status,200);QVERIFY(last.body["complete"].toBool());
  QCOMPARE(store.resolve("other-owner","upload-1","file-1",sha).status,403);QCOMPARE(store.resolve("owner-1","upload-1","file-1",sha).bytes,data);
  store.discard("other-owner","upload-1");QCOMPARE(store.resolve("owner-1","upload-1","file-1",sha).status,200);store.discard("owner-1","upload-1");QCOMPARE(store.resolve("owner-1","upload-1","file-1",sha).status,409);
 }
 void malformedInputAndUnavailableHost(){auto reader=createPdfReader({});QCOMPARE(reader("not PDF",[]{return true;}).code,QString("PDF_INPUT_INVALID"));QCOMPARE(reader(minimalPdf,[]{return true;}).status,503);}
 void inheritedServerDescriptorsDoNotExhaustWorkerBudget(){
#ifndef Q_OS_LINUX
  QSKIP("Linux PDF isolation host required");
#else
  const auto runtime=qEnvironmentVariable("POWERCOMMSCADA_TEST_PDF_ENV"),bwrap=qEnvironmentVariable("POWERCOMMSCADA_TEST_BWRAP");
  if(runtime.isEmpty()||bwrap.isEmpty())QSKIP("Explicit PDF environment required");
  // Long-running servers can hold more descriptors than the worker's limit.
  // Use inheritable descriptors, as database drivers may do, and keep them open
  // in the parent throughout startup. Raising the worker budget is not a fix.
  struct Descriptors {QList<int> values;~Descriptors(){for(int fd:values)::close(fd);}} descriptors;
  for(int i=0;i<80;++i){const int fd=::open("/dev/null",O_RDONLY);QVERIFY(fd>=0);descriptors.values.append(fd);}
  const int high=descriptors.values.last();QVERIFY(high>=64);
  QTemporaryDir dir;
  const auto path=worker(dir,"import json,os,sys\ntry: os.fstat("+QByteArray::number(high)+")\nexcept OSError: pass\nelse: raise RuntimeError('inherited server descriptor')\njson.dump({'schemaVersion':1,'pageCount':1,'pages':[]},open(sys.argv[2],'w'))\n");
  auto reader=createPdfReader({runtime,path,bwrap,5000});const auto result=reader(minimalPdf,[]{return true;});
  QCOMPARE(result.code,QString());QCOMPARE(result.status,200);QCOMPARE(result.document["pageCount"].toInt(),1);
  for(int fd:descriptors.values)QVERIFY(::fcntl(fd,F_GETFD)>=0);
#endif
 }
 void boundedIsolationCancellationAndActualReader(){
#ifndef Q_OS_LINUX
  QSKIP("Linux PDF isolation host required");
#else
  const auto runtime=qEnvironmentVariable("POWERCOMMSCADA_TEST_PDF_ENV"),bwrap=qEnvironmentVariable("POWERCOMMSCADA_TEST_BWRAP");if(runtime.isEmpty()||bwrap.isEmpty())QSKIP("Explicit PDF environment required");
  QTemporaryDir dir,privateDir;QFile privateFile(privateDir.filePath("canary"));QVERIFY(privateFile.open(QIODevice::WriteOnly));privateFile.write("private marker");privateFile.close();
  auto path=worker(dir,"import json,os,sys,pathlib\nassert not pathlib.Path('"+privateFile.fileName().toUtf8()+"').exists()\nassert 'POWERCOMM_TEST_PRIVATE' not in os.environ\njson.dump({'schemaVersion':1,'pageCount':1,'pages':[]},open(sys.argv[2],'w'))\n");
  qputenv("POWERCOMM_TEST_PRIVATE","secret-canary");auto reader=createPdfReader({runtime,path,bwrap,1000});auto result=reader(minimalPdf,[]{return true;});QCOMPARE(result.status,200);QCOMPARE(result.document["pageCount"].toInt(),1);qunsetenv("POWERCOMM_TEST_PRIVATE");
  const auto otherPdf=minimalPdf+"% another original\n";
  QCOMPARE(reader(otherPdf,[]{return true;}).status,200);
  worker(dir,"raise RuntimeError('must use bounded same-original cache')\n");
  QCOMPARE(reader(minimalPdf,[]{return true;}).status,200);
  QCOMPARE(reader(otherPdf,[]{return true;}).status,200);
  QCOMPARE(reader(minimalPdf,[]{return false;}).status,403);
  worker(dir,"import time\ntime.sleep(30)\n");reader=createPdfReader({runtime,path,bwrap,250});QCOMPARE(reader(minimalPdf,[]{return true;}).status,504);
  int checks=0;reader=createPdfReader({runtime,path,bwrap,1500});QCOMPARE(reader(minimalPdf,[&]{return ++checks<3;}).status,403);
  QSemaphore running;
  QThreadPool pool;
  pool.setMaxThreadCount(MaximumConcurrentPdfParses);
  QList<QFuture<PdfReadResult>> active;
  for(int i=0;i<MaximumConcurrentPdfParses;++i)active.append(QtConcurrent::run(&pool,[reader,&running]{
   int checks=0;
   return reader(minimalPdf,[&]{if(++checks==2)running.release();return true;});
  }));
  QVERIFY(running.tryAcquire(MaximumConcurrentPdfParses,2000));
  QCOMPARE(reader(minimalPdf,[]{return true;}).status,429);
  for(auto &result:active){result.waitForFinished();QCOMPARE(result.result().status,504);}
  worker(dir,"import os,sys\nos.symlink('/etc/ld.so.cache',sys.argv[2])\n");QCOMPARE(reader(minimalPdf,[]{return true;}).status,422);
  const auto actual=QStringLiteral(POWERCOMM_SOURCE_DIR "/server/integration/cad/pdf_structure_worker.py");reader=createPdfReader({runtime,actual,bwrap,5000});result=reader(minimalPdf,[]{return true;});QCOMPARE(result.status,200);QCOMPARE(result.document["pageCount"].toInt(),1);QVERIFY(result.document["pages"].toArray().isEmpty());
#endif
 }
};
QTEST_GUILESS_MAIN(PdfReaderTest)
#include "test_pdf_reader.moc"
