#include "powercommscada/project/EngineeringGenerationOperation.h"
#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/equipment/EquipmentDirectory.h"
#include <QDateTime>
#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <limits>

namespace powercommscada::project {
namespace {
bool sameBinding(const EngineeringGenerationBinding &a, const EngineeringGenerationBinding &b) {
    return a.projectId == b.projectId && a.revisionId == b.revisionId && a.operationId == b.operationId
        && a.actorUserId == b.actorUserId && a.sessionId == b.sessionId
        && a.requestSha256 == b.requestSha256 && a.recoveryEpoch == b.recoveryEpoch
        && a.expectedSetupRowVersion == b.expectedSetupRowVersion
        && a.expectedRevisionRowVersion == b.expectedRevisionRowVersion;
}
bool sameTerminal(const EngineeringGenerationTerminal &a, const EngineeringGenerationTerminal &b) {
    return a.setupRowVersion == b.setupRowVersion && a.revisionRowVersion == b.revisionRowVersion
        && a.rejectionCode == b.rejectionCode;
}
bool validTerminal(EngineeringGenerationState state, const EngineeringGenerationTerminal &t) {
    if (state == EngineeringGenerationState::Committed)
        return t.setupRowVersion > 0 && t.revisionRowVersion > 0 && t.rejectionCode.isEmpty();
    if (state == EngineeringGenerationState::Rejected) {
        static const QRegularExpression code(QStringLiteral("\\A[A-Z][A-Z0-9_]{0,63}\\z"));
        return !t.setupRowVersion && !t.revisionRowVersion && code.match(t.rejectionCode).hasMatch();
    }
    if (state == EngineeringGenerationState::Registered || state == EngineeringGenerationState::Sealed
        || state == EngineeringGenerationState::EpochInvalidated)
        return !t.setupRowVersion && !t.revisionRowVersion && t.rejectionCode.isEmpty();
    return false;
}
EngineeringGenerationChange result(EngineeringGenerationDecision decision,
    std::optional<EngineeringGenerationOperation> op = {}) { return {decision, std::move(op)}; }
void appendU64(QByteArray *out,quint64 value) {
    for(int shift=56;shift>=0;shift-=8)out->append(char((value>>shift)&0xff));
}
void appendField(QByteArray *out,QByteArrayView value) {
    // Validated identity fields are at most 64 ASCII bytes; hash and epoch
    // are fixed size. Encoding the length makes concatenation unambiguous.
    appendU64(out,quint64(value.size()));out->append(value.data(),value.size());
}
QByteArray freshnessPayload(const EngineeringGenerationBinding &b) {
    QByteArray out=QByteArrayLiteral("powercommscada.engineering-generation.freshness.v1");
    const auto project=b.projectId.toUtf8(),revision=b.revisionId.toUtf8(),operation=b.operationId.toUtf8();
    const auto actor=b.actorUserId.toUtf8(),session=b.sessionId.toUtf8();
    for(const auto &field:{project,revision,operation,actor,session,b.requestSha256,b.recoveryEpoch})appendField(&out,field);
    appendU64(&out,b.expectedSetupRowVersion);appendU64(&out,b.expectedRevisionRowVersion);
    return out;
}
QByteArray freshnessMac(const EngineeringGenerationBinding &binding,QByteArrayView key) {
    if(key.size()!=32||!validateEngineeringGenerationBinding(binding))return {};
    return QMessageAuthenticationCode::hash(freshnessPayload(binding),key,QCryptographicHash::Sha256)
        .toBase64(QByteArray::Base64UrlEncoding|QByteArray::OmitTrailingEquals);
}
}
bool validateEngineeringGenerationBinding(const EngineeringGenerationBinding &b) {
    return equipment::isEquipmentIdentifier(b.projectId) && equipment::isEquipmentIdentifier(b.revisionId)
        && equipment::isEquipmentIdentifier(b.operationId) && equipment::isEquipmentIdentifier(b.actorUserId)
        && equipment::isEquipmentIdentifier(b.sessionId) && b.requestSha256.size() == 64
        && QByteArray::fromHex(b.requestSha256).toHex() == b.requestSha256 && b.recoveryEpoch.size() == 32
        && b.expectedSetupRowVersion < std::numeric_limits<quint64>::max()
        && b.expectedRevisionRowVersion > 0 && b.expectedRevisionRowVersion < std::numeric_limits<quint64>::max();
}
bool validateEngineeringGenerationOperation(const EngineeringGenerationOperation &o) {
    return validateEngineeringGenerationBinding(o.binding) && validTerminal(o.state, o.terminal)
        && (o.state != EngineeringGenerationState::Committed
            || (o.terminal.setupRowVersion == o.binding.expectedSetupRowVersion + 1
                && o.terminal.revisionRowVersion == o.binding.expectedRevisionRowVersion + 1));
}
std::optional<EngineeringGenerationBinding> bindEngineeringGenerationRequest(const QJsonObject &request,
    QStringView actor,QStringView session,QByteArrayView epoch) {
    const QSet<QString> required{"schemaVersion","projectId","revisionId","operationId",
        "expectedSetupRowVersion","expectedRevisionRowVersion","planSha256","planToken","planCreatedAtUtc"};
    auto keys=required;
    if(request.contains("stage")) {
        if(request.value("stage")!=QStringLiteral("layout")) return {};
        keys.insert("stage");
    }
    if(request.size()!=keys.size())return {};
    for(auto it=request.begin();it!=request.end();++it)if(!keys.contains(it.key()))return {};
    if(request.value("schemaVersion")!=QStringLiteral("1"))return {};
    static const QRegularExpression hashPattern(QStringLiteral("\\A[a-f0-9]{64}\\z"));
    for(const auto *key:{"planSha256","planToken"})
        if(!request.value(key).isString()||!hashPattern.match(request.value(key).toString()).hasMatch())return {};
    const auto dateValue=request.value("planCreatedAtUtc");
    const auto issued=QDateTime::fromString(dateValue.toString(),Qt::ISODateWithMs);
    if(!dateValue.isString()||!issued.isValid()||issued.timeSpec()!=Qt::UTC
        ||issued.toString(Qt::ISODateWithMs)!=dateValue.toString())return {};
    static const QRegularExpression numberPattern(QStringLiteral("\\A(0|[1-9][0-9]*)\\z"));
    auto number=[&](const char *key,quint64 *out) {
        const auto value=request.value(key);bool ok=false;
        if(!value.isString()||!numberPattern.match(value.toString()).hasMatch())return false;
        *out=value.toString().toULongLong(&ok);return ok&&*out<std::numeric_limits<quint64>::max();
    };
    EngineeringGenerationBinding binding;
    binding.projectId=request.value("projectId").toString();binding.revisionId=request.value("revisionId").toString();
    binding.operationId=request.value("operationId").toString();binding.actorUserId=actor.toString();binding.sessionId=session.toString();
    binding.requestSha256=engineeringDigest(request);binding.recoveryEpoch=QByteArray(epoch.data(),epoch.size());
    if(!number("expectedSetupRowVersion",&binding.expectedSetupRowVersion)
        ||!number("expectedRevisionRowVersion",&binding.expectedRevisionRowVersion)
        ||!validateEngineeringGenerationBinding(binding))return {};
    return binding;
}
std::optional<EngineeringGenerationPreparedRequest> prepareEngineeringGenerationRequest(
    const QJsonObject &requestWithoutOperationId,QStringView actor,QStringView session,QByteArrayView epoch) {
    // Accepting a caller's operation ID here would let the authority sign an
    // arbitrary previously used identifier as fresh.
    if(requestWithoutOperationId.contains("operationId"))return {};
    QByteArray random;random.reserve(24);
    for(int i=0;i<6;++i) {
        const auto value=QRandomGenerator::system()->generate();
        for(int j=0;j<4;++j)random.append(char((value>>(j*8))&0xff));
    }
    auto request=requestWithoutOperationId;
    request.insert("operationId",QStringLiteral("gen-")+QString::fromLatin1(random.toHex()));
    auto binding=bindEngineeringGenerationRequest(request,actor,session,epoch);
    if(!binding)return {};
    return EngineeringGenerationPreparedRequest{std::move(request),std::move(*binding)};
}
QByteArray issueEngineeringGenerationFreshnessProof(const EngineeringGenerationPreparedRequest &prepared,
    QByteArrayView authoritySecret) {
    // The private prepared-request constructor ensures that the signer sees
    // an ID produced by prepareEngineeringGenerationRequest, not a client ID.
    return freshnessMac(prepared.binding(),authoritySecret);
}
bool verifyEngineeringGenerationFreshnessProof(const EngineeringGenerationBinding &binding,QByteArrayView proof,
    QByteArrayView authoritySecret,QStringView actor,QStringView session,QByteArrayView epoch) {
    if(actor!=QStringView(binding.actorUserId)||session!=QStringView(binding.sessionId)
        ||epoch!=QByteArrayView(binding.recoveryEpoch)||proof.size()!=43)return false;
    const auto expected=freshnessMac(binding,authoritySecret);
    if(expected.size()!=43)return false;
    volatile unsigned char difference=0;
    for(qsizetype i=0;i<expected.size();++i)
        difference|=static_cast<unsigned char>(expected[i])^static_cast<unsigned char>(proof[i]);
    return difference==0;
}
EngineeringGenerationChange registerEngineeringGeneration(const EngineeringGenerationBinding &binding,
    QByteArrayView currentEpoch, const std::optional<EngineeringGenerationOperation> &existing) {
    if (!validateEngineeringGenerationBinding(binding) || currentEpoch.size() != 32)
        return result(EngineeringGenerationDecision::Invalid);
    if (binding.recoveryEpoch != currentEpoch)
        return result(EngineeringGenerationDecision::EpochMismatch);
    if (existing) {
        if (!validateEngineeringGenerationOperation(*existing)) return result(EngineeringGenerationDecision::Invalid);
        if (!sameBinding(existing->binding, binding)) return result(EngineeringGenerationDecision::BindingMismatch);
        return result(EngineeringGenerationDecision::Replay, *existing);
    }
    return result(EngineeringGenerationDecision::Applied, EngineeringGenerationOperation{binding});
}
EngineeringGenerationChange transitionEngineeringGeneration(const EngineeringGenerationOperation &o,
    const EngineeringGenerationBinding &binding, QByteArrayView currentEpoch, EngineeringGenerationState target,
    const EngineeringGenerationTerminal &terminal) {
    if (!validateEngineeringGenerationOperation(o) || !validateEngineeringGenerationBinding(binding)
        || currentEpoch.size() != 32 || !validTerminal(target, terminal)
        || target == EngineeringGenerationState::Registered || target == EngineeringGenerationState::EpochInvalidated
        || (target == EngineeringGenerationState::Committed
            && (terminal.setupRowVersion != binding.expectedSetupRowVersion + 1
                || terminal.revisionRowVersion != binding.expectedRevisionRowVersion + 1)))
        return result(EngineeringGenerationDecision::Invalid);
    if (!sameBinding(o.binding, binding)) return result(EngineeringGenerationDecision::BindingMismatch);
    if (binding.recoveryEpoch != currentEpoch) return result(EngineeringGenerationDecision::EpochMismatch);
    if (o.state != EngineeringGenerationState::Registered) {
        if (o.state == target && sameTerminal(o.terminal, terminal)) return result(EngineeringGenerationDecision::Replay, o);
        return result(EngineeringGenerationDecision::Conflict);
    }
    auto updated = o; updated.state = target; updated.terminal = terminal;
    return result(EngineeringGenerationDecision::Applied, updated);
}
EngineeringGenerationChange invalidateEngineeringGenerationForRecovery(const EngineeringGenerationOperation &o,
    QByteArrayView newEpoch) {
    if (!validateEngineeringGenerationOperation(o) || newEpoch.size() != 32)
        return result(EngineeringGenerationDecision::Invalid);
    if (o.binding.recoveryEpoch == newEpoch) return result(EngineeringGenerationDecision::EpochMismatch);
    if (o.state == EngineeringGenerationState::EpochInvalidated) return result(EngineeringGenerationDecision::Replay, o);
    if (o.state != EngineeringGenerationState::Registered) return result(EngineeringGenerationDecision::Conflict);
    auto updated = o; updated.state = EngineeringGenerationState::EpochInvalidated;
    return result(EngineeringGenerationDecision::Applied, updated);
}
} // namespace powercommscada::project
