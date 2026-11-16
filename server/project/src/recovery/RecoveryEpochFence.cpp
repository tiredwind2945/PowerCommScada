#include "powercommscada/project/RecoveryEpochFence.h"
#include <QFile>
#include <QFileInfo>
#include <QtGlobal>
#ifdef Q_OS_LINUX
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace powercommscada::project {
namespace {
bool fail(QString *error, const char *code) { if (error) *error = QString::fromLatin1(code); return false; }
#ifdef Q_OS_LINUX
constexpr auto LockFile = "epoch.lock";
constexpr auto EpochFile = "epoch.bin";
constexpr auto PendingFile = "epoch.rotation.pending";
struct Fd {
    int value = -1;
    explicit Fd(int v = -1) : value(v) {}
    ~Fd() { if (value >= 0) ::close(value); }
    int release() { int v = value; value = -1; return v; }
};
bool privateDirectory(int fd, bool final) {
    struct stat s{};
    if (::fstat(fd, &s) || !S_ISDIR(s.st_mode) || (s.st_uid != ::geteuid() && s.st_uid != 0)) return false;
    if (final) return s.st_uid == ::geteuid() && (s.st_mode & 07777) == 0700;
    return !(s.st_mode & 0022) || (s.st_uid == 0 && (s.st_mode & S_ISVTX));
}
int openDirectory(const QString &path) {
    if (!path.startsWith(u'/') || QFileInfo(path).absoluteFilePath() != path || path.contains(u'\0')) return -1;
    const auto parts = path.split(u'/', Qt::SkipEmptyParts);
    if (parts.isEmpty()) return -1;
    Fd current(::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
    if (current.value < 0) return -1;
    for (const auto &part : parts) {
        if (part == u"." || part == u".." || !privateDirectory(current.value, false)) return -1;
        const auto name = QFile::encodeName(part);
        const int next = ::openat(current.value, name.constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (next < 0) return -1;
        ::close(current.value); current.value = next;
    }
    return privateDirectory(current.value, true) ? current.release() : -1;
}
bool sameDirectoryPath(const QString &path, int heldDirectory) {
    Fd current(openDirectory(path));
    struct stat held{}, resolved{};
    return current.value >= 0 && !::fstat(heldDirectory, &held) && !::fstat(current.value, &resolved)
        && held.st_dev == resolved.st_dev && held.st_ino == resolved.st_ino;
}
bool privateFile(int fd, off_t size) {
    struct stat s{};
    return !::fstat(fd, &s) && S_ISREG(s.st_mode) && s.st_uid == ::geteuid() && s.st_nlink == 1
        && (s.st_mode & 07777) == 0600 && s.st_size == size;
}
bool sameLockFile(int dir, int lock) {
    struct stat held{}, entry{};
    return !::fstat(lock, &held) && !::fstatat(dir, LockFile, &entry, AT_SYMLINK_NOFOLLOW)
        && privateFile(lock, 0) && S_ISREG(entry.st_mode) && held.st_dev == entry.st_dev
        && held.st_ino == entry.st_ino;
}
bool noPendingRotation(int dir) {
    struct stat ignored{};
    return ::fstatat(dir, PendingFile, &ignored, AT_SYMLINK_NOFOLLOW) != 0 && errno == ENOENT;
}
bool beginRotation(int dir) {
    Fd pending(::openat(dir, PendingFile, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600));
    // Publish an interruption fence before touching the old epoch. Even if
    // sync fails, preserve the marker and never start the actual rotation.
    return pending.value >= 0 && privateFile(pending.value, 0)
        && ::fsync(pending.value) == 0 && ::fsync(dir) == 0;
}
bool randomBytes(QByteArray *out) {
    out->resize(32); qsizetype offset = 0;
    while (offset < out->size()) {
        const auto n = ::getrandom(out->data() + offset, size_t(out->size() - offset), 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { out->clear(); return false; }
        offset += n;
    }
    return true;
}
bool readEpoch(int dir, QByteArray *out) {
    Fd file(::openat(dir, EpochFile, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
    if (file.value < 0 || !privateFile(file.value, 32)) return false;
    out->resize(32); qsizetype off = 0;
    while (off < 32) {
        const auto n = ::read(file.value, out->data() + off, size_t(32 - off));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { out->clear(); return false; }
        off += n;
    }
    return true;
}
bool storeEpoch(int dir, const QByteArray &epoch) {
    QByteArray suffix;
    if (epoch.size() != 32 || !randomBytes(&suffix)) return false;
    const auto name = QByteArray("epoch.tmp.") + suffix.toHex();
    Fd file(::openat(dir, name.constData(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600));
    if (file.value < 0) return false;
    bool ok = true; qsizetype off = 0;
    while (off < epoch.size()) {
        const auto n = ::write(file.value, epoch.constData() + off, size_t(epoch.size() - off));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { ok = false; break; }
        off += n;
    }
    ok = ok && privateFile(file.value, 32) && ::fsync(file.value) == 0;
    if (ok) ok = ::renameat(dir, name.constData(), dir, EpochFile) == 0;
    if (ok) ok = ::fsync(dir) == 0;
    // Remove only our random temporary, never the epoch on uncertain result.
    ::unlinkat(dir, name.constData(), 0);
    return ok;
}
#endif
}
struct RecoveryEpochFence::Impl {
#ifdef Q_OS_LINUX
    int directory = -1, lock = -1;
    ~Impl() { if (lock >= 0) ::close(lock); if (directory >= 0) ::close(directory); }
#endif
    Mode mode = Mode::SharedWrite;
    QByteArray value;
    QString directoryPath;
    mutable bool invalidated = false;
};
RecoveryEpochFence::RecoveryEpochFence(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
RecoveryEpochFence::~RecoveryEpochFence() = default;
bool RecoveryEpochFence::provision(const QString &directory, QString *error) {
#ifdef Q_OS_LINUX
    Fd dir(openDirectory(directory));
    if (dir.value < 0) return fail(error, "RECOVERY_EPOCH_DIRECTORY_INVALID");
    struct stat existing{};
    // Refuse before creating anything if any epoch survives. In particular,
    // a missing lock next to an existing epoch is damage, not a new install.
    if (::fstatat(dir.value, EpochFile, &existing, AT_SYMLINK_NOFOLLOW) == 0 || errno != ENOENT)
        return fail(error, "RECOVERY_EPOCH_PROVISION_REFUSED");
    if (!noPendingRotation(dir.value)) return fail(error, "RECOVERY_EPOCH_PROVISION_REFUSED");
    // O_EXCL is essential: an absent epoch in an existing installation must
    // not be interpreted as permission to create a new authority.
    Fd lock(::openat(dir.value, LockFile, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600));
    if (lock.value < 0 || !privateFile(lock.value, 0) || ::flock(lock.value, LOCK_EX | LOCK_NB))
        return fail(error, "RECOVERY_EPOCH_PROVISION_REFUSED");
    if (::fstatat(dir.value, EpochFile, &existing, AT_SYMLINK_NOFOLLOW) == 0 || errno != ENOENT) {
        ::unlinkat(dir.value, LockFile, 0);
        return fail(error, "RECOVERY_EPOCH_PROVISION_REFUSED");
    }
    // Durably fence an interrupted initialization before creating the epoch.
    // Removing the lock after a failed rename/fsync is insufficient: a crash
    // could restore that unsynced directory entry alongside the new epoch.
    QByteArray value;
    if (!sameDirectoryPath(directory, dir.value) || ::fsync(lock.value) || !beginRotation(dir.value)
        || !randomBytes(&value) || !storeEpoch(dir.value, value))
        return fail(error, "RECOVERY_EPOCH_PERSIST_FAILED");
    if (!sameDirectoryPath(directory, dir.value)) return fail(error, "RECOVERY_EPOCH_DIRECTORY_INVALID");
    if (::unlinkat(dir.value, PendingFile, 0)) return fail(error, "RECOVERY_EPOCH_PERSIST_FAILED");
    if (::fsync(dir.value)) {
        // The initialized epoch is already durable, but the marker removal
        // is uncertain. Restore the fence before returning failure. If the
        // storage cannot persist even this repair, its post-crash state is
        // unknowable and the installation requires trusted offline recovery.
        beginRotation(dir.value);
        return fail(error, "RECOVERY_EPOCH_PERSIST_FAILED");
    }
    return true;
#else
    Q_UNUSED(directory); return fail(error, "RECOVERY_EPOCH_PLATFORM_UNSUPPORTED");
#endif
}
std::unique_ptr<RecoveryEpochFence> RecoveryEpochFence::acquire(const QString &directory, Mode mode, QString *error) {
#ifdef Q_OS_LINUX
    if (mode != Mode::SharedWrite && mode != Mode::ExclusiveRecovery) {
        fail(error, "RECOVERY_EPOCH_MODE_INVALID"); return {};
    }
    auto p = std::make_unique<Impl>(); p->directory = openDirectory(directory); p->mode = mode;
    p->directoryPath = directory;
    if (p->directory < 0) { fail(error, "RECOVERY_EPOCH_DIRECTORY_INVALID"); return {}; }
    p->lock = ::openat(p->directory, LockFile, O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (p->lock < 0 || !privateFile(p->lock, 0)) { fail(error, "RECOVERY_EPOCH_LOCK_INVALID"); return {}; }
    const int operation = mode == Mode::SharedWrite ? LOCK_SH : LOCK_EX;
    if (::flock(p->lock, operation | LOCK_NB)) { fail(error, "RECOVERY_EPOCH_LOCK_BUSY"); return {}; }
    if (!sameDirectoryPath(p->directoryPath, p->directory) || !sameLockFile(p->directory, p->lock)
        || !noPendingRotation(p->directory)
        || !readEpoch(p->directory, &p->value)) {
        fail(error, "RECOVERY_EPOCH_STATE_INVALID"); return {};
    }
    return std::unique_ptr<RecoveryEpochFence>(new RecoveryEpochFence(std::move(p)));
#else
    Q_UNUSED(directory); Q_UNUSED(mode); fail(error, "RECOVERY_EPOCH_PLATFORM_UNSUPPORTED"); return {};
#endif
}
QByteArray RecoveryEpochFence::epoch() const { return m_impl->value; }
bool RecoveryEpochFence::isCurrent(QByteArrayView expected, QString *error) const {
#ifdef Q_OS_LINUX
    QByteArray value;
    if (m_impl->invalidated || expected.size() != 32 || !privateDirectory(m_impl->directory, true)
        || !sameDirectoryPath(m_impl->directoryPath, m_impl->directory)
        || !sameLockFile(m_impl->directory, m_impl->lock)
        || !noPendingRotation(m_impl->directory)
        || !readEpoch(m_impl->directory, &value) || value != m_impl->value
        || QByteArrayView(value) != expected) {
        m_impl->invalidated = true;
        return fail(error, "RECOVERY_EPOCH_STALE_OR_INVALID");
    }
    return true;
#else
    Q_UNUSED(expected); return fail(error, "RECOVERY_EPOCH_PLATFORM_UNSUPPORTED");
#endif
}
bool RecoveryEpochFence::rotate(QString *error) {
#ifdef Q_OS_LINUX
    if (m_impl->mode != Mode::ExclusiveRecovery) return fail(error, "RECOVERY_EPOCH_EXCLUSIVE_REQUIRED");
    if (!isCurrent(m_impl->value, error)) return false;
    QByteArray next;
    if (!randomBytes(&next) || next == m_impl->value) return fail(error, "RECOVERY_EPOCH_PERSIST_FAILED");
    if (!beginRotation(m_impl->directory) || !storeEpoch(m_impl->directory, next))
        return fail(error, "RECOVERY_EPOCH_PERSIST_FAILED");
    // At this point the epoch rename and containing directory are durable.
    // If clearing or syncing the marker fails, restoration still aborts.
    // A restart either sees the marker or the already-durable new epoch.
    if (::unlinkat(m_impl->directory, PendingFile, 0) || ::fsync(m_impl->directory))
        return fail(error, "RECOVERY_EPOCH_PERSIST_FAILED");
    m_impl->value = std::move(next); return isCurrent(m_impl->value, error);
#else
    return fail(error, "RECOVERY_EPOCH_PLATFORM_UNSUPPORTED");
#endif
}
}
