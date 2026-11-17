#include "powercommscada/app/LocalForwardWorker.h"
#include "application/LocalForwardConfigBackup.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QMutexLocker>
#include <QPromise>
#include <QTimer>
#include <memory>
#include <utility>
#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace powercommscada::app {
using Store = PowerCommForwarder::LocalForwardConfigStore;
using Backup = PowerCommForwarder::LocalForwardConfigBackup;
using Coordinator = LocalForwardWorker::Coordinator;
using Reply = LocalForwardWorker::Reply;

class LocalForwardWorker::Worker final : public QObject {
public:
    Worker(QString directory,QString socket) : m_directory(std::move(directory)),m_socket(std::move(socket)) {}
    bool initialize(QString *error) {
        const QFileInfo initial(m_directory);
        if (!initial.isAbsolute() || QDir::cleanPath(m_directory)!=m_directory || initial.isSymLink()) {
            *error="invalid local configuration directory"; return false;
        }
        if (!initial.exists()) {
            if (!QDir().mkpath(m_directory)
                || !QFile::setPermissions(m_directory,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner)) {
                *error="invalid local configuration directory"; return false;
            }
        }
        const QFileInfo info(m_directory);
        const auto others=QFileDevice::ReadGroup|QFileDevice::WriteGroup|QFileDevice::ExeGroup
            |QFileDevice::ReadOther|QFileDevice::WriteOther|QFileDevice::ExeOther;
        if (!info.isDir() || info.isSymLink() || info.canonicalFilePath()!=m_directory
            || (info.permissions() & others)
#ifdef Q_OS_UNIX
            || info.ownerId()!=uint(geteuid())
#endif
            ) {
            *error="local configuration directory is not private"; return false;
        }
        m_store=std::make_unique<Store>(m_directory);
        if (!m_store->open(error)) return false;
        const auto initialSnapshot=m_store->read();
        if (!initialSnapshot.ok()) { *error=initialSnapshot.error; return false; }
        m_snapshot=initialSnapshot.snapshot;
        m_coordinator=std::make_unique<Coordinator>(*m_store,m_socket);
        m_timer=std::make_unique<QTimer>(); m_timer->setInterval(2000);
        QObject::connect(m_timer.get(),&QTimer::timeout,this,[this] {
            if (m_needReconcile) {
                const auto result=m_coordinator->reconcile();
                remember(result);
                if (result.status != Coordinator::Status::Unknown) m_needReconcile=false;
            } else {
                const auto result=m_coordinator->inspectSnapshot(m_snapshot);
                if (result.status==Coordinator::Status::Unknown || result.code=="RUNTIME_MISMATCH") m_needReconcile=true;
            }
        });
        m_timer->start(); return true;
    }
    Reply read() {
        const auto value=m_store->read();
        return value.ok() ? Reply{Coordinator::Status::Ok,value.snapshot,{},"OK",{},false,{}}
                          : Reply{Coordinator::Status::StorageError,{}, {},value.error,{},false,{}};
    }
    Reply readDirectory() {
        auto snapshot=m_snapshot;
        const auto configuration=snapshot.configuration;
        snapshot.configuration=QJsonObject{{"schemaVersion",1},
            {"channels",configuration.value("channels")},
            {"destinations",configuration.value("destinations")}};
        return {Coordinator::Status::Ok,snapshot,{},"OK",{},false,{}};
    }
    void remember(const Coordinator::Result &r) { if (r.saved.sha256.size()==64) m_snapshot=r.saved; }
    Reply from(const Coordinator::Result &r) {
        remember(r); Reply result{r.status,r.saved,r.runtimeState,r.code,r.detail,r.configurationSaved,{}};
        result.soeRetained=r.soeRetained; result.soeDropped=r.soeDropped; result.pointDropped=r.pointDropped;
        result.soeEpoch=r.soeEpoch; result.soeFirst=r.soeFirst; result.soeNext=r.soeNext; result.soeRejected=r.soeRejected; return result;
    }
    // The worker is the sole writer; the status path must not repeatedly
    // deserialize a 50k-point configuration while the browser is open.
    Reply inspect() { return from(m_coordinator->inspectSnapshot(m_snapshot)); }
    Reply readPoints(const QStringList &ids) {
        const auto result=m_coordinator->readPoints(m_snapshot,ids);
        auto reply=from(result.status); reply.points=result.points; reply.streamEpoch=result.streamEpoch;
        reply.nextSequence=result.nextSequence; reply.droppedEvents=result.droppedEvents; return reply;
    }
    Reply readChanges(const QString &epoch,quint64 after) {
        const auto result=m_coordinator->readChanges(m_snapshot,epoch,after);
        auto reply=from(result.status); reply.points=result.points; reply.streamEpoch=result.streamEpoch;
        reply.nextSequence=result.nextSequence; reply.droppedEvents=result.droppedEvents; return reply;
    }
    Reply readSoe(const QString &epoch,quint64 after) {
        const auto result=m_coordinator->readSoe(m_snapshot,epoch,after);
        auto reply=from(result.status); reply.points=result.points; reply.streamEpoch=result.streamEpoch;
        reply.nextSequence=result.nextSequence; reply.droppedEvents=result.droppedEvents; return reply;
    }
    Reply readChannels(const QStringList &ids) {
        const auto result=m_coordinator->readChannels(m_snapshot,ids); auto reply=from(result.status);
        reply.points=result.points; return reply;
    }
    Reply reconcile() { const auto result=m_coordinator->reconcile(); m_needReconcile=result.status==Coordinator::Status::Unknown; return from(result); }
    Reply apply(const QJsonObject &value,qint64 generation) {
        const auto result=m_coordinator->saveAndApply(value,generation);
        m_needReconcile=result.status==Coordinator::Status::Unknown; return from(result);
    }
    Reply exportBackup() {
        auto result=read(); if (result.status!=Coordinator::Status::Ok) return result;
        const auto backup=Backup::write(result.snapshot);
        if (!backup.ok()) {result.status=Coordinator::Status::Invalid;result.code=backup.error;return result;}
        result.archive=backup.archive; return result;
    }
    Reply preview(const QByteArray &bytes) {
        const auto backup=Backup::read(bytes);
        if (!backup.ok()) return {Coordinator::Status::Invalid,{}, {},backup.error,{},false,{}};
        Reply result; result.status=Coordinator::Status::Ok; result.code="OK";
        result.snapshot.configuration=backup.configuration; result.snapshot.sha256=backup.sha256; return result;
    }
    Reply restore(const QByteArray &bytes,qint64 generation) {
        const auto backup=Backup::read(bytes);
        if (!backup.ok()) return {Coordinator::Status::Invalid,{}, {},backup.error,{},false,{}};
        return apply(backup.configuration,generation);
    }
    Reply parsePointTable(const integration::forward_::LocalForwardPointImportRequest &request) {
        const auto parsed=integration::forward_::importLocalForwardPoints(request);
        if (!parsed.ok()) return {Coordinator::Status::Invalid,{}, {},parsed.code,parsed.message,false,{}};
        Reply result; result.status=Coordinator::Status::Ok; result.code="OK";
        result.snapshot.configuration=parsed.configuration;
        return result;
    }
private:
    QString m_directory,m_socket;
    std::unique_ptr<Store> m_store;
    std::unique_ptr<Coordinator> m_coordinator;
    std::unique_ptr<QTimer> m_timer;
    Store::Snapshot m_snapshot;
    bool m_needReconcile=true;
};

LocalForwardWorker::LocalForwardWorker(QString directory,QString socket)
    : m_directory(std::move(directory)),m_socket(std::move(socket)) {}
LocalForwardWorker::~LocalForwardWorker() { stop(); }
bool LocalForwardWorker::start(QString *error) {
    QMutexLocker lock(&m_mutex);
    if (!error || m_worker || m_thread.isRunning()) return false;
    auto *worker=new Worker(m_directory,m_socket); worker->moveToThread(&m_thread); m_thread.start();
    bool ok=false; QMetaObject::invokeMethod(worker,[&] { ok=worker->initialize(error); },Qt::BlockingQueuedConnection);
    if (!ok) {
        QMetaObject::invokeMethod(worker,[worker] { delete worker; },Qt::BlockingQueuedConnection);
        m_thread.quit(); m_thread.wait(); return false;
    }
    m_worker=worker;
    return true;
}
void LocalForwardWorker::stop() {
    Q_ASSERT(QThread::currentThread()!=&m_thread);
    QMutexLocker lock(&m_mutex);
    if (!m_worker) return;
    auto *worker=m_worker; m_worker=nullptr; lock.unlock();
    QMetaObject::invokeMethod(worker,[worker] { delete worker; },Qt::BlockingQueuedConnection);
    m_thread.quit(); m_thread.wait();
}
QFuture<Reply> LocalForwardWorker::submit(std::function<Reply(Worker &)> action) {
    auto promise=std::make_shared<QPromise<Reply>>(); promise->start(); const auto future=promise->future();
    QMutexLocker lock(&m_mutex);
    if (!m_worker) {
        promise->addResult({Coordinator::Status::RuntimeError,{}, {},"WORKER_UNAVAILABLE",{},false,{}}); promise->finish(); return future;
    }
    if (m_pending.fetch_add(1)>=2) {
        --m_pending;
        promise->addResult({Coordinator::Status::RuntimeError,{}, {},"WORKER_BUSY",{},false,{}}); promise->finish(); return future;
    }
    auto *worker=m_worker;
    const bool queued=QMetaObject::invokeMethod(worker,[this,worker,action=std::move(action),promise] {
        try { promise->addResult(action(*worker)); }
        catch (...) { promise->addResult({Coordinator::Status::RuntimeError,{}, {},"WORKER_ERROR",{},false,{}}); }
        --m_pending; promise->finish();
    },Qt::QueuedConnection);
    if (!queued) { --m_pending; promise->addResult({Coordinator::Status::RuntimeError,{}, {},"WORKER_UNAVAILABLE",{},false,{}}); promise->finish(); }
    return future;
}
QFuture<Reply> LocalForwardWorker::read() { return submit([](Worker &w){return w.read();}); }
QFuture<Reply> LocalForwardWorker::readDirectory() { return submit([](Worker &w){return w.readDirectory();}); }
QFuture<Reply> LocalForwardWorker::inspect() { return submit([](Worker &w){return w.inspect();}); }
QFuture<Reply> LocalForwardWorker::reconcile() { return submit([](Worker &w){return w.reconcile();}); }
QFuture<Reply> LocalForwardWorker::saveAndApply(QJsonObject value,qint64 gen) { return submit([value=std::move(value),gen](Worker &w){return w.apply(value,gen);}); }
QFuture<Reply> LocalForwardWorker::exportBackup() { return submit([](Worker &w){return w.exportBackup();}); }
QFuture<Reply> LocalForwardWorker::previewBackup(QByteArray bytes) { return submit([bytes=std::move(bytes)](Worker &w){return w.preview(bytes);}); }
QFuture<Reply> LocalForwardWorker::restore(QByteArray bytes,qint64 gen) { return submit([bytes=std::move(bytes),gen](Worker &w){return w.restore(bytes,gen);}); }
QFuture<Reply> LocalForwardWorker::parsePointTable(integration::forward_::LocalForwardPointImportRequest request) {
    return submit([request=std::move(request)](Worker &w){return w.parsePointTable(request);});
}
QFuture<Reply> LocalForwardWorker::readPoints(QStringList ids) {
    return submit([ids=std::move(ids)](Worker &w){return w.readPoints(ids);});
}
QFuture<Reply> LocalForwardWorker::readChanges(QString epoch,quint64 after) {
    return submit([epoch=std::move(epoch),after](Worker &w){return w.readChanges(epoch,after);});
}
QFuture<Reply> LocalForwardWorker::readSoe(QString epoch,quint64 after) {
    return submit([epoch=std::move(epoch),after](Worker &w){return w.readSoe(epoch,after);});
}
QFuture<Reply> LocalForwardWorker::readChannels(QStringList ids) {
    return submit([ids=std::move(ids)](Worker &w){return w.readChannels(ids);});
}
}
