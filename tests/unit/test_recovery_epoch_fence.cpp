#include "powercommscada/project/RecoveryEpochFence.h"
#include <QFile>
#include <QDir>
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QtTest>
#include <cstdio>
#ifdef Q_OS_LINUX
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
using powercommscada::project::RecoveryEpochFence;
using Mode = RecoveryEpochFence::Mode;
class RecoveryEpochFenceTest : public QObject {
    Q_OBJECT
private slots:
    void failClosedAndLocking();
    void processesAndCrash();
    void replacedLockDetected();
    void replacedDirectoryDetected();
};
void RecoveryEpochFenceTest::failClosedAndLocking() {
#ifndef Q_OS_LINUX
    QSKIP("Linux fence implementation");
#else
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const auto root=dir.path(); QString error;
    QVERIFY(!RecoveryEpochFence::acquire(root,Mode::SharedWrite,&error));
    QVERIFY(RecoveryEpochFence::provision(root,&error));
    QVERIFY(!RecoveryEpochFence::provision(root,&error));
    auto first=RecoveryEpochFence::acquire(root,Mode::SharedWrite,&error); QVERIFY2(first,qPrintable(error));
    const auto old=first->epoch(); QCOMPARE(old.size(),32);
    QVERIFY(first->isCurrent(old,&error));
    QVERIFY(!first->isCurrent(QByteArray(32,'x'),&error));
    auto second=RecoveryEpochFence::acquire(root,Mode::SharedWrite,&error); QVERIFY(second); QCOMPARE(second->epoch(),old);
    QVERIFY(!first->rotate(&error));
    QVERIFY(!RecoveryEpochFence::acquire(root,Mode::ExclusiveRecovery,&error));
    first.reset(); second.reset();
    auto recovery=RecoveryEpochFence::acquire(root,Mode::ExclusiveRecovery,&error); QVERIFY(recovery);
    QVERIFY(!RecoveryEpochFence::acquire(root,Mode::SharedWrite,&error));
    const pid_t waitingWriter=::fork(); QVERIFY(waitingWriter>=0);
    if(waitingWriter==0) { auto writer=RecoveryEpochFence::acquire(root,Mode::SharedWrite); ::_exit(writer ? 1 : 0); }
    int writerStatus=0; QCOMPARE(::waitpid(waitingWriter,&writerStatus,0),waitingWriter);
    QVERIFY(WIFEXITED(writerStatus)); QCOMPARE(WEXITSTATUS(writerStatus),0);
    QVERIFY2(recovery->rotate(&error),qPrintable(error)); QVERIFY(recovery->epoch()!=old);
    QVERIFY(!recovery->isCurrent(old,&error));
    auto newer=recovery->epoch(); recovery.reset();
    auto reopened=RecoveryEpochFence::acquire(root,Mode::SharedWrite,&error); QVERIFY(reopened); QCOMPARE(reopened->epoch(),newer); reopened.reset();
    QCOMPARE(::chmod(QFile::encodeName(root).constData(),0755),0);
    QVERIFY(!RecoveryEpochFence::acquire(root,Mode::SharedWrite,&error));
    QCOMPARE(::chmod(QFile::encodeName(root).constData(),0700),0);
    const auto link=root+"-link";
    QCOMPARE(::symlink(QFile::encodeName(root).constData(),QFile::encodeName(link).constData()),0);
    QVERIFY(!RecoveryEpochFence::acquire(link,Mode::SharedWrite,&error));
    QVERIFY(QFile::remove(link));
    QFile epoch(root+"/epoch.bin"); QVERIFY(epoch.open(QIODevice::WriteOnly | QIODevice::Truncate)); QCOMPARE(epoch.write("bad"),3); epoch.close();
    QVERIFY(!RecoveryEpochFence::acquire(root,Mode::SharedWrite,&error));
    QVERIFY(!RecoveryEpochFence::provision(root,&error));
    QVERIFY(QFile::remove(root+"/epoch.lock"));
    QVERIFY(!RecoveryEpochFence::provision(root,&error));
    QVERIFY(!QFile::exists(root+"/epoch.lock"));
    QVERIFY(!RecoveryEpochFence::acquire(root,Mode::SharedWrite,&error));
#endif
}
void RecoveryEpochFenceTest::replacedDirectoryDetected() {
#ifndef Q_OS_LINUX
    QSKIP("Linux fence implementation");
#else
    QTemporaryDir dir; QVERIFY(dir.isValid()); const auto root=dir.path(); QString error;
    QVERIFY(RecoveryEpochFence::provision(root,&error));
    auto lease=RecoveryEpochFence::acquire(root,Mode::SharedWrite,&error); QVERIFY(lease);
    const auto epoch=lease->epoch(); QVERIFY(lease->isCurrent(epoch));
    const auto displaced=root+"-displaced";
    QVERIFY(QDir().rename(root,displaced));
    QVERIFY(QDir().mkdir(root)); QCOMPARE(::chmod(QFile::encodeName(root).constData(),0700),0);
    QVERIFY(RecoveryEpochFence::provision(root,&error));
    auto replacement=RecoveryEpochFence::acquire(root,Mode::SharedWrite,&error); QVERIFY(replacement);
    QVERIFY(replacement->epoch()!=epoch);
    QVERIFY(!lease->isCurrent(epoch,&error));
    QVERIFY(replacement->isCurrent(replacement->epoch(),&error));
    replacement.reset();
    QVERIFY(QDir(root).removeRecursively());
    QVERIFY(QDir().rename(displaced,root));
    QVERIFY(!lease->isCurrent(epoch,&error));
    lease.reset();
#endif
}
void RecoveryEpochFenceTest::replacedLockDetected() {
#ifndef Q_OS_LINUX
    QSKIP("Linux fence implementation");
#else
    QTemporaryDir dir; QVERIFY(dir.isValid()); const auto root=dir.path(); QString error;
    QVERIFY(RecoveryEpochFence::provision(root,&error));
    auto lease=RecoveryEpochFence::acquire(root,Mode::SharedWrite,&error); QVERIFY(lease);
    const auto epoch=lease->epoch(); QVERIFY(lease->isCurrent(epoch));
    QVERIFY(QFile::rename(root+"/epoch.lock",root+"/displaced.lock"));
    QFile replacement(root+"/epoch.lock"); QVERIFY(replacement.open(QIODevice::WriteOnly)); replacement.close();
    QVERIFY(QFile::setPermissions(replacement.fileName(),QFileDevice::ReadOwner|QFileDevice::WriteOwner));
    QVERIFY(!lease->isCurrent(epoch,&error));
#endif
}
void RecoveryEpochFenceTest::processesAndCrash() {
#ifndef Q_OS_LINUX
    QSKIP("Linux fence implementation");
#else
    QTemporaryDir dir; QVERIFY(dir.isValid()); const auto root=dir.path(); QString error;
    QVERIFY(RecoveryEpochFence::provision(root,&error));
    auto held=RecoveryEpochFence::acquire(root,Mode::SharedWrite,&error); QVERIFY(held);
    const auto old=held->epoch();
    pid_t pid=::fork(); QVERIFY(pid>=0);
    if(pid==0) { auto recovery=RecoveryEpochFence::acquire(root,Mode::ExclusiveRecovery); ::_exit(recovery ? 1 : 0); }
    int status=0; QCOMPARE(::waitpid(pid,&status,0),pid); QVERIFY(WIFEXITED(status)); QCOMPARE(WEXITSTATUS(status),0);
    held.reset();
    pid=::fork(); QVERIFY(pid>=0);
    if(pid==0) { auto recovery=RecoveryEpochFence::acquire(root,Mode::ExclusiveRecovery); ::_exit(recovery ? 0 : 1); }
    QCOMPARE(::waitpid(pid,&status,0),pid); QVERIFY(WIFEXITED(status)); QCOMPARE(WEXITSTATUS(status),0);
    auto unchanged=RecoveryEpochFence::acquire(root,Mode::SharedWrite,&error); QVERIFY(unchanged); QCOMPARE(unchanged->epoch(),old); unchanged.reset();
    pid=::fork(); QVERIFY(pid>=0);
    if(pid==0) { auto recovery=RecoveryEpochFence::acquire(root,Mode::ExclusiveRecovery); if(!recovery||!recovery->rotate()) ::_exit(1); ::_exit(0); }
    QCOMPARE(::waitpid(pid,&status,0),pid); QVERIFY(WIFEXITED(status)); QCOMPARE(WEXITSTATUS(status),0);
    auto after=RecoveryEpochFence::acquire(root,Mode::SharedWrite,&error); QVERIFY2(after,qPrintable(error)); QVERIFY(after->epoch()!=old);
    after.reset();
    const auto marker=QFile::encodeName(root+"/epoch.rotation.pending");
    const int markerFd=::open(marker.constData(),O_WRONLY|O_CREAT|O_EXCL,0600); QVERIFY(markerFd>=0);
    QCOMPARE(::fsync(markerFd),0); QCOMPARE(::close(markerFd),0);
    pid=::fork(); QVERIFY(pid>=0);
    if(pid==0) { auto lease=RecoveryEpochFence::acquire(root,Mode::SharedWrite); ::_exit(lease ? 1 : 0); }
    QCOMPARE(::waitpid(pid,&status,0),pid); QVERIFY(WIFEXITED(status)); QCOMPARE(WEXITSTATUS(status),0);
#endif
}
int main(int argc, char **argv) {
    QCoreApplication app(argc,argv);
    const auto args=app.arguments();
    if(args.size()==3 && args[1]==u"--provision") return RecoveryEpochFence::provision(args[2]) ? 0 : 1;
    if(args.size()==3 && args[1]==u"--rotate") {
        auto lease=RecoveryEpochFence::acquire(args[2],Mode::ExclusiveRecovery);
        return lease && lease->rotate() ? 0 : 1;
    }
    if(args.size()==3 && args[1]==u"--epoch") {
        auto lease=RecoveryEpochFence::acquire(args[2],Mode::SharedWrite);
        if(!lease) return 1;
        const auto encoded=lease->epoch().toHex();
        return std::fwrite(encoded.constData(),1,size_t(encoded.size()),stdout)==size_t(encoded.size()) ? 0 : 1;
    }
    RecoveryEpochFenceTest test; return QTest::qExec(&test,argc,argv);
}
#include "test_recovery_epoch_fence.moc"
