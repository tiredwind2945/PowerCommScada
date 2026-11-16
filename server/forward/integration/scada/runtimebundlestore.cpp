#include "runtimebundlestore.h"
#include <powercomm/forwardmodel/RuntimeBundleModel.h>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <limits>

namespace PowerCommForwarder::Scada {
using namespace PowerComm::ForwardWire;
namespace {
bool fail(QString *error, const char *code) { if (error) *error = QString::fromLatin1(code); return false; }
bool id(QStringView value)
{
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.matchView(value).hasMatch();
}
QByteArray digest(const QByteArray &bytes) { return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex(); }
QString taskPath(const QString &root, QStringView task)
{
    return QDir(root).filePath(QString::fromLatin1(digest(task.toString().toUtf8())));
}
bool rootDirectory(const QString &root)
{
    const QFileInfo info(root);
    return !root.isEmpty() && info.isAbsolute() && info.isDir() && !info.isSymLink();
}
std::optional<QByteArray> readFile(const QString &path, qsizetype limit)
{
    const QFileInfo info(path);
    if (!info.isFile() || info.isSymLink() || info.size() < 1 || info.size() > limit) return std::nullopt;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return std::nullopt;
    auto bytes = file.read(limit + 1);
    if (bytes.size() != info.size() || bytes.size() > limit) return std::nullopt;
    return bytes;
}
bool writeFile(const QString &path, const QByteArray &bytes)
{
    if (QFileInfo(path).isSymLink()) return false;
    QSaveFile file(path); file.setDirectWriteFallback(false);
    return file.open(QIODevice::WriteOnly)
        && file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)
        && file.write(bytes) == bytes.size() && file.commit();
}
// The budget includes committed, complete staged and orphan task data. Never
// delete an old task implicitly: exhaustion fails closed until it is managed.
bool diskBudget(const QString &root, qint64 additional, bool newTask)
{
    if (additional < 0 || additional > RuntimeBundleStoreBudget::MaximumDiskBytes) return false;
    const auto tasks = QDir(root).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    if (tasks.size() + (newTask ? 1 : 0) > RuntimeBundleStoreBudget::MaximumTasks) return false;
    qint64 used = 0;
    QDirIterator it(root, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const auto info = it.fileInfo();
        if (info.isSymLink()) return false;
        if (info.isFile()) {
            if (info.size() < 0 || info.size() > RuntimeBundleStoreBudget::MaximumDiskBytes - used) return false;
            used += info.size();
        }
    }
    return additional <= RuntimeBundleStoreBudget::MaximumDiskBytes - used;
}
std::optional<RuntimeBundle> readBundle(const QString &root, QStringView task, QString *error,
    std::optional<PowerComm::ForwardModel::DecodedRuntimeBundle> *decoded = nullptr)
{
    if (!rootDirectory(root) || !id(task)) { fail(error, "RUNTIME_BUNDLE_STORE_CONTEXT"); return std::nullopt; }
    const auto path = taskPath(root, task);
    if (!QFileInfo(path).isDir() || QFileInfo(path).isSymLink()) {
        fail(error, "RUNTIME_BUNDLE_STORE_MISSING"); return std::nullopt;
    }
    const auto bytes = readFile(QDir(path).filePath("manifest.json"), RuntimeBundleLimits::ManifestBytes);
    const auto manifest = bytes ? decodeRuntimeBundleManifest(*bytes, error) : std::nullopt;
    if (!manifest) { fail(error, "RUNTIME_BUNDLE_STORE_MANIFEST"); return std::nullopt; }
    RuntimeBundle result{*manifest, {}};
    for (qsizetype i = 0; i < manifest->blocks.size(); ++i) {
        const auto block = readFile(QDir(path).filePath(QString("block-%1.json").arg(i)), RuntimeBundleLimits::BlockBytes);
        if (!block || block->size() != manifest->blocks[i].byteCount || digest(*block) != manifest->blocks[i].sha256) {
            fail(error, "RUNTIME_BUNDLE_STORE_BLOCK"); return std::nullopt;
        }
        result.blocks.append(*block);
    }
    auto model = PowerComm::ForwardModel::decodeRuntimeBundleModel(result, error);
    if (!model) return std::nullopt;
    if (decoded) *decoded = std::move(model);
    return result;
}
QByteArray encodeReceipt(const RuntimeBundleReceipt &receipt)
{
    QJsonObject object{{"formatVersion", 1}, {"publicationId", receipt.publicationId},
        {"manifestSha256", QString::fromLatin1(receipt.manifestSha256)}, {"generation", QString::number(receipt.generation)}};
    object.insert("receiptSha256", QString::fromLatin1(digest(QJsonDocument(object).toJson(QJsonDocument::Compact))));
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}
std::optional<RuntimeBundleReceipt> readReceipt(const QString &root)
{
    const auto bytes = readFile(QDir(root).filePath("committed.json"), 4096);
    if (!bytes) return std::nullopt;
    auto object = QJsonDocument::fromJson(*bytes).object();
    bool ok = false;
    RuntimeBundleReceipt receipt{object["publicationId"].toString(), object["manifestSha256"].toString().toLatin1(),
        object["generation"].toString().toULongLong(&ok)};
    if (!ok || !receipt.generation || !id(receipt.publicationId)
        || receipt.manifestSha256.size() != 64 || encodeReceipt(receipt) != *bytes) return std::nullopt;
    return receipt;
}
}
bool RuntimeBundleStore::stage(QStringView task, const RuntimeBundle &bundle, QString *error,
    std::optional<PowerComm::ForwardModel::DecodedRuntimeBundle> *decoded) const
{
    if (decoded) decoded->reset();
    auto model = PowerComm::ForwardModel::decodeRuntimeBundleModel(bundle, error);
    if (!rootDirectory(m_directory) || !id(task) || !model)
        return fail(error, "RUNTIME_BUNDLE_STAGE_INVALID");
    auto completed = [&](bool okay) {
        if (okay && decoded) *decoded = std::move(model);
        return okay;
    };
    QLockFile lock(QDir(m_directory).filePath("bundle.lock"));
    if (!lock.tryLock(0)) return fail(error, "RUNTIME_BUNDLE_STORE_BUSY");
    const auto path = taskPath(m_directory, task);
    if (QFileInfo(path).isSymLink()) return fail(error, "RUNTIME_BUNDLE_STORE_PATH");
    const auto manifest = encodeRuntimeBundleManifest(bundle.manifest);
    const auto manifestPath = QDir(path).filePath("manifest.json");
    const auto receivingPath=QDir(path).filePath("receiving.json");
    if(QFileInfo::exists(receivingPath)&&readFile(receivingPath,RuntimeBundleLimits::ManifestBytes)!=std::optional{manifest})
        return fail(error,"RUNTIME_BUNDLE_STAGE_TASK_CONFLICT");
    if (QFileInfo::exists(manifestPath)) {
        // The incoming bundle has already passed full model validation. If
        // the persisted manifest identifies that same bundle, compare each
        // stored block with its validated bytes without holding a second full
        // bundle and decoded model in memory. Read all blocks again so disk
        // corruption or a changed file can never be hidden by the retry.
        const auto existingBytes=readFile(manifestPath,RuntimeBundleLimits::ManifestBytes);
        const auto existingManifest=existingBytes?decodeRuntimeBundleManifest(*existingBytes):std::nullopt;
        if(existingManifest && encodeRuntimeBundleManifest(*existingManifest)==manifest) {
            for(qsizetype i=0;i<bundle.blocks.size();++i) {
                const auto stored=readFile(QDir(path).filePath(QString("block-%1.json").arg(i)),RuntimeBundleLimits::BlockBytes);
                if(!stored || *stored!=bundle.blocks[i])return fail(error,"RUNTIME_BUNDLE_STORE_BLOCK");
            }
            return completed(true);
        }
        const auto existing = readBundle(m_directory, task, error);
        // Reconcile the same task, never overwrite a different or corrupt record.
        return completed(existing && encodeRuntimeBundleManifest(existing->manifest) == manifest);
    }
    qint64 additional = manifest.size();
    for (qsizetype i = 0; i < bundle.blocks.size(); ++i)
        if (!QFileInfo::exists(QDir(path).filePath(QString("block-%1.json").arg(i)))) additional += bundle.blocks[i].size();
    if (!diskBudget(m_directory, additional, !QFileInfo::exists(path)))
        return fail(error, "RUNTIME_BUNDLE_STORE_BUDGET");
    if (!QDir().mkpath(path) || !QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner))
        return fail(error, "RUNTIME_BUNDLE_STAGE_DIRECTORY");
    for (qsizetype i = 0; i < bundle.blocks.size(); ++i) {
        const auto blockPath=QDir(path).filePath(QString("block-%1.json").arg(i));
        if(QFileInfo::exists(blockPath)) {
            if(readFile(blockPath,RuntimeBundleLimits::BlockBytes)!=std::optional{bundle.blocks[i]})return fail(error,"RUNTIME_BUNDLE_STAGE_BLOCK_CONFLICT");
        } else if (!writeFile(blockPath, bundle.blocks[i]))
            return fail(error, "RUNTIME_BUNDLE_STAGE_BLOCK");
    }
    // The manifest is the last durable write. Orphan blocks are never loadable.
    return completed(writeFile(manifestPath, manifest) || fail(error, "RUNTIME_BUNDLE_STAGE_MANIFEST"));
}
bool RuntimeBundleStore::stageBlock(QStringView task,const RuntimeBundleManifest &m,qsizetype index,QByteArrayView bytes,QString *error) const
{
    const auto manifest=encodeRuntimeBundleManifest(m);
    if(!rootDirectory(m_directory)||!id(task)||manifest.isEmpty()||index<0||index>=m.blocks.size()
        ||bytes.size()!=m.blocks[index].byteCount||digest(bytes.toByteArray())!=m.blocks[index].sha256)
        return fail(error,"RUNTIME_BUNDLE_FRAGMENT_INVALID");
    QLockFile lock(QDir(m_directory).filePath("bundle.lock"));if(!lock.tryLock(0))return fail(error,"RUNTIME_BUNDLE_STORE_BUSY");
    const auto path=taskPath(m_directory,task);
    const auto pendingPath=QDir(path).filePath("receiving.json");
    const auto blockPath=QDir(path).filePath(QString("block-%1.json").arg(index));
    const qint64 additional=(QFileInfo::exists(pendingPath)?0:manifest.size())
        +(QFileInfo::exists(blockPath)?0:bytes.size());
    if(!diskBudget(m_directory,additional,!QFileInfo::exists(path)))return fail(error,"RUNTIME_BUNDLE_STORE_BUDGET");
    if(QFileInfo(path).isSymLink()||!QDir().mkpath(path)||!QFile::setPermissions(path,QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner))
        return fail(error,"RUNTIME_BUNDLE_FRAGMENT_DIRECTORY");
    const auto complete=QDir(path).filePath("manifest.json"),receiving=QDir(path).filePath("receiving.json");
    for(const auto &metadata:{complete,receiving})if(QFileInfo::exists(metadata)&&readFile(metadata,RuntimeBundleLimits::ManifestBytes)!=std::optional{manifest})
        return fail(error,"RUNTIME_BUNDLE_FRAGMENT_TASK_CONFLICT");
    if(!QFileInfo::exists(receiving)&&!writeFile(receiving,manifest))return fail(error,"RUNTIME_BUNDLE_FRAGMENT_MANIFEST");
    const auto block=QDir(path).filePath(QString("block-%1.json").arg(index));
    if(QFileInfo::exists(block))return readFile(block,RuntimeBundleLimits::BlockBytes)==std::optional{bytes.toByteArray()}
        ||fail(error,"RUNTIME_BUNDLE_FRAGMENT_CONFLICT");
    return writeFile(block,bytes.toByteArray())||fail(error,"RUNTIME_BUNDLE_FRAGMENT_WRITE");
}
std::optional<RuntimeBundle> RuntimeBundleStore::staged(QStringView task, QString *error) const
{
    return readBundle(m_directory, task, error);
}
bool RuntimeBundleStore::commit(QStringView task, const QByteArray &sha, quint64 expected, QString *error) const
{
    if (!rootDirectory(m_directory) || !id(task) || expected == std::numeric_limits<quint64>::max())
        return fail(error, "RUNTIME_BUNDLE_COMMIT_CONTEXT");
    QLockFile lock(QDir(m_directory).filePath("bundle.lock"));
    if (!lock.tryLock(0)) return fail(error, "RUNTIME_BUNDLE_STORE_BUSY");
    const auto current = readReceipt(m_directory);
    const auto receiptPath = QDir(m_directory).filePath("committed.json");
    if (!current && (QFileInfo::exists(receiptPath) || QFileInfo(receiptPath).isSymLink()))
        return fail(error, "RUNTIME_BUNDLE_COMMIT_RECEIPT_CORRUPT");
    const auto bundle = readBundle(m_directory, task, error);
    if (!bundle || digest(encodeRuntimeBundleManifest(bundle->manifest)) != sha)
        return fail(error, "RUNTIME_BUNDLE_COMMIT_DIGEST");
    if (current && current->publicationId == task && current->manifestSha256 == sha)
        return current->generation == expected + 1 || fail(error, "RUNTIME_BUNDLE_COMMIT_CAS");
    if ((current ? current->generation : 0) != expected)
        return fail(error, "RUNTIME_BUNDLE_COMMIT_CAS");
    const RuntimeBundleReceipt receipt{task.toString(), sha, expected + 1};
    return writeFile(receiptPath, encodeReceipt(receipt)) || fail(error, "RUNTIME_BUNDLE_COMMIT_WRITE");
}
std::optional<CommittedRuntimeBundle> RuntimeBundleStore::committed(QString *error,
    std::optional<PowerComm::ForwardModel::DecodedRuntimeBundle> *decoded) const
{
    if (decoded) decoded->reset();
    if (!rootDirectory(m_directory)) { fail(error, "RUNTIME_BUNDLE_STORE_CONTEXT"); return std::nullopt; }
    const auto receipt = readReceipt(m_directory);
    if (!receipt) { fail(error, "RUNTIME_BUNDLE_COMMITTED_RECEIPT"); return std::nullopt; }
    auto bundle = readBundle(m_directory, receipt->publicationId, error, decoded);
    if (!bundle || digest(encodeRuntimeBundleManifest(bundle->manifest)) != receipt->manifestSha256) {
        if (decoded) decoded->reset();
        fail(error, "RUNTIME_BUNDLE_COMMITTED_DIGEST"); return std::nullopt;
    }
    return CommittedRuntimeBundle{*receipt, std::move(*bundle)};
}
} // namespace PowerCommForwarder::Scada
