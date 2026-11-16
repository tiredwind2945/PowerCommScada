#include "powercommscada/project/EngineeringGenerationArchive.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

namespace powercommscada::project {
namespace {
QString name(EngineeringGenerationState s) {
    switch (s) {
    case EngineeringGenerationState::Registered: return QStringLiteral("registered");
    case EngineeringGenerationState::Committed: return QStringLiteral("committed");
    case EngineeringGenerationState::Sealed: return QStringLiteral("sealed");
    case EngineeringGenerationState::Rejected: return QStringLiteral("rejected");
    case EngineeringGenerationState::EpochInvalidated: return QStringLiteral("epochInvalidated");
    }
    return {};
}
bool parseState(const QString &s, EngineeringGenerationState *out) {
    for (const auto v : {EngineeringGenerationState::Registered, EngineeringGenerationState::Committed,
                         EngineeringGenerationState::Sealed, EngineeringGenerationState::Rejected,
                         EngineeringGenerationState::EpochInvalidated})
        if (name(v) == s) { *out = v; return true; }
    return false;
}
bool failure(QString *error) { if (error) *error = QStringLiteral("生成操作历史归档无效"); return false; }
bool number(const QJsonValue &v, quint64 *out) {
    if (!v.isString()) return false;
    bool ok = false; *out = v.toString().toULongLong(&ok);
    return ok && v.toString() == QString::number(*out);
}
}
PackageParticipantDescriptor EngineeringGenerationArchiveCodec::candidateDescriptor() {
    return {QStringLiteral("project.engineeringGenerationOperations"), QStringLiteral("project"), 1,
        {QStringLiteral("project.revisions"), QStringLiteral("identity.accounts")}, {PackageCoverage::FullBackup}, 60};
}
QByteArray EngineeringGenerationArchiveCodec::encode(const EngineeringGenerationOperation &op, PackageCoverage coverage) {
    if (coverage != PackageCoverage::FullBackup || !validateEngineeringGenerationOperation(op)) return {};
    const auto &b = op.binding; const auto &t = op.terminal;
    return QJsonDocument(QJsonObject{{"recordType", "engineeringGenerationArchive"}, {"schemaVersion", 1},
        {"projectId", b.projectId}, {"revisionId", b.revisionId}, {"operationId", b.operationId},
        {"actorUserId", b.actorUserId}, {"sessionId", b.sessionId}, {"requestSha256", QString::fromLatin1(b.requestSha256)},
        {"recoveryEpoch", QString::fromLatin1(b.recoveryEpoch.toBase64())}, {"state", name(op.state)},
        {"expectedSetupRowVersion", QString::number(b.expectedSetupRowVersion)}, {"expectedRevisionRowVersion", QString::number(b.expectedRevisionRowVersion)},
        {"setupRowVersion", QString::number(t.setupRowVersion)}, {"revisionRowVersion", QString::number(t.revisionRowVersion)},
        {"rejectionCode", t.rejectionCode}}).toJson(QJsonDocument::Compact);
}
bool EngineeringGenerationArchiveCodec::decode(QByteArrayView raw, ProjectPackageImportMode mode,
    std::optional<EngineeringGenerationArchive> *out, QString *error) {
    if (!out) return failure(error);
    out->reset();
    if ((mode != ProjectPackageImportMode::ProjectImport && mode != ProjectPackageImportMode::Clone
         && mode != ProjectPackageImportMode::BackupRestore) || raw.isEmpty() || raw.size() > 4096) return failure(error);
    QJsonParseError parse; const auto doc = QJsonDocument::fromJson(raw.toByteArray(), &parse); const auto o = doc.object();
    const QSet<QString> keys{"recordType","schemaVersion","projectId","revisionId","operationId","actorUserId",
        "sessionId","requestSha256","recoveryEpoch","state","expectedSetupRowVersion","expectedRevisionRowVersion","setupRowVersion","revisionRowVersion","rejectionCode"};
    if (parse.error != QJsonParseError::NoError || !doc.isObject() || o.size() != keys.size()) return failure(error);
    for (auto i = o.begin(); i != o.end(); ++i) if (!keys.contains(i.key())) return failure(error);
    if (o["recordType"] != QJsonValue("engineeringGenerationArchive") || o["schemaVersion"] != QJsonValue(1)) return failure(error);
    for (const auto *key : {"projectId","revisionId","operationId","actorUserId","sessionId","requestSha256",
                            "recoveryEpoch","state","expectedSetupRowVersion","expectedRevisionRowVersion","setupRowVersion","revisionRowVersion","rejectionCode"})
        if (!o[key].isString()) return failure(error);
    EngineeringGenerationOperation op;
    auto &b = op.binding; auto &t = op.terminal;
    b.projectId=o["projectId"].toString(); b.revisionId=o["revisionId"].toString(); b.operationId=o["operationId"].toString();
    b.actorUserId=o["actorUserId"].toString(); b.sessionId=o["sessionId"].toString(); b.requestSha256=o["requestSha256"].toString().toLatin1();
    const auto encodedEpoch=o["recoveryEpoch"].toString().toLatin1(); b.recoveryEpoch=QByteArray::fromBase64(encodedEpoch);
    t.rejectionCode=o["rejectionCode"].toString();
    if (b.recoveryEpoch.toBase64()!=encodedEpoch || !parseState(o["state"].toString(), &op.state)
        || !number(o["expectedSetupRowVersion"], &b.expectedSetupRowVersion) || !number(o["expectedRevisionRowVersion"], &b.expectedRevisionRowVersion)
        || !number(o["setupRowVersion"], &t.setupRowVersion) || !number(o["revisionRowVersion"], &t.revisionRowVersion)
        || !validateEngineeringGenerationOperation(op)) return failure(error);
    if (mode == ProjectPackageImportMode::BackupRestore) *out = EngineeringGenerationArchive{b, op.state, t};
    else out->reset();
    if (error) error->clear(); return true;
}
bool EngineeringGenerationArchiveCodec::validateSnapshotEvidence(const EngineeringGenerationOperation &op,
    QStringView revisionOwnerProjectId, const std::optional<EngineeringOperationRecord> &receipt) {
    if (!validateEngineeringGenerationOperation(op) || revisionOwnerProjectId != op.binding.projectId) return false;
    if (op.state != EngineeringGenerationState::Committed) return !receipt;
    if (!receipt || !validateEngineeringOperationRecord(*receipt)) return false;
    const auto &b = op.binding; const auto &t = op.terminal; const auto &r = *receipt;
    return r.projectId == b.projectId && r.revisionId == b.revisionId && r.operationId == b.operationId
        && r.actorUserId == b.actorUserId && r.action == u"generate" && r.requestSha256 == b.requestSha256
        && r.setupRowVersion == t.setupRowVersion && r.revisionRowVersion == t.revisionRowVersion;
}
}
