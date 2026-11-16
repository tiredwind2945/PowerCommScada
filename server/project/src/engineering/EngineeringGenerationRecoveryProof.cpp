#include "powercommscada/project/EngineeringGenerationRecoveryProof.h"
#include "powercommscada/equipment/EquipmentDirectory.h"
#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <memory>

namespace powercommscada::project {
namespace {
using Context=std::unique_ptr<EVP_CIPHER_CTX,decltype(&EVP_CIPHER_CTX_free)>;
constexpr qsizetype NonceSize=12,TagSize=16,MaxSessionSize=64;
struct Wipe { QByteArray &data;~Wipe(){data.detach();volatile char *p=data.data();for(qsizetype i=0;i<data.size();++i)p[i]=0;} };
void appendU64(QByteArray *out,quint64 value) {for(int shift=56;shift>=0;shift-=8)out->append(char((value>>shift)&0xff));}
void appendField(QByteArray *out,QByteArrayView value) {appendU64(out,quint64(value.size()));out->append(value.data(),value.size());}
EngineeringGenerationBinding materialize(const EngineeringGenerationRecoveryIdentity &i,QString session) {
    return {i.projectId,i.revisionId,i.operationId,i.actorUserId,std::move(session),i.requestSha256,i.recoveryEpoch,
        i.expectedSetupRowVersion,i.expectedRevisionRowVersion};
}
QByteArray aad(const EngineeringGenerationRecoveryIdentity &i) {
    auto out=QByteArrayLiteral("powercommscada.engineering-generation.recoverable-proof.v1");
    const auto p=i.projectId.toUtf8(),r=i.revisionId.toUtf8(),o=i.operationId.toUtf8(),a=i.actorUserId.toUtf8();
    for(const auto &field:{p,r,o,a,i.requestSha256,i.recoveryEpoch})appendField(&out,field);
    appendU64(&out,i.expectedSetupRowVersion);appendU64(&out,i.expectedRevisionRowVersion);return out;
}
QByteArray deriveKey(QByteArrayView secret) {
    if(secret.size()!=32)return {};
    return QMessageAuthenticationCode::hash(QByteArrayLiteral("powercommscada.engineering-generation.recoverable-proof.aes256.v1"),
        secret,QCryptographicHash::Sha256);
}
}
EngineeringGenerationRecoveryIdentity engineeringGenerationRecoveryIdentity(const EngineeringGenerationBinding &b) {
    return {b.projectId,b.revisionId,b.operationId,b.actorUserId,b.requestSha256,b.recoveryEpoch,
        b.expectedSetupRowVersion,b.expectedRevisionRowVersion};
}
QByteArray issueRecoverableEngineeringGenerationProof(const EngineeringGenerationPreparedRequest &prepared,QByteArrayView secret) {
    const auto &binding=prepared.binding();if(!validateEngineeringGenerationBinding(binding))return {};
    auto key=deriveKey(secret);Wipe wipeKey{key};if(key.size()!=32)return {};
    auto session=binding.sessionId.toUtf8();Wipe wipeSession{session};
    if(session.isEmpty()||session.size()>MaxSessionSize)return {};
    const auto identity=engineeringGenerationRecoveryIdentity(binding);const auto associated=aad(identity);
    QByteArray nonce(NonceSize,Qt::Uninitialized),cipher(session.size()+EVP_MAX_BLOCK_LENGTH,Qt::Uninitialized),tag(TagSize,Qt::Uninitialized);
    if(RAND_bytes(reinterpret_cast<unsigned char*>(nonce.data()),int(nonce.size()))!=1)return {};
    Context ctx(EVP_CIPHER_CTX_new(),EVP_CIPHER_CTX_free);int n=0,total=0,tail=0;
    if(!ctx||EVP_EncryptInit_ex(ctx.get(),EVP_aes_256_gcm(),nullptr,reinterpret_cast<const unsigned char*>(key.constData()),reinterpret_cast<const unsigned char*>(nonce.constData()))!=1
        ||EVP_EncryptUpdate(ctx.get(),nullptr,&n,reinterpret_cast<const unsigned char*>(associated.constData()),int(associated.size()))!=1
        ||EVP_EncryptUpdate(ctx.get(),reinterpret_cast<unsigned char*>(cipher.data()),&total,reinterpret_cast<const unsigned char*>(session.constData()),int(session.size()))!=1
        ||EVP_EncryptFinal_ex(ctx.get(),reinterpret_cast<unsigned char*>(cipher.data()+total),&tail)!=1||total+tail!=session.size()
        ||EVP_CIPHER_CTX_ctrl(ctx.get(),EVP_CTRL_GCM_GET_TAG,int(tag.size()),tag.data())!=1)return {};
    cipher.resize(total+tail);QByteArray token(1,char(1));token+=nonce;token+=cipher;token+=tag;
    return token.toBase64(QByteArray::Base64UrlEncoding|QByteArray::OmitTrailingEquals);
}
std::optional<EngineeringGenerationBinding> recoverEngineeringGenerationProof(const EngineeringGenerationRecoveryIdentity &identity,
    QByteArrayView proof,QByteArrayView secret,QStringView actor,QStringView session,QByteArrayView epoch) {
    if(actor!=QStringView(identity.actorUserId)||!equipment::isEquipmentIdentifier(session)
        ||epoch!=QByteArrayView(identity.recoveryEpoch)||proof.size()<40||proof.size()>124
        ||!validateEngineeringGenerationBinding(materialize(identity,QStringLiteral("placeholder"))))return {};
    const auto encoded=proof.toByteArray();
    auto decoded=QByteArray::fromBase64Encoding(encoded,QByteArray::Base64UrlEncoding|QByteArray::AbortOnBase64DecodingErrors);
    if(!decoded||decoded.decoded.toBase64(QByteArray::Base64UrlEncoding|QByteArray::OmitTrailingEquals)!=encoded)return {};
    const auto &token=decoded.decoded;
    if(token.size()<1+NonceSize+1+TagSize||token.size()>1+NonceSize+MaxSessionSize+TagSize||token[0]!=char(1))return {};
    const auto nonce=token.mid(1,NonceSize),cipher=token.mid(1+NonceSize,token.size()-1-NonceSize-TagSize);
    auto tag=token.right(TagSize);const auto associated=aad(identity);auto key=deriveKey(secret);Wipe wipeKey{key};
    if(key.size()!=32)return {};
    QByteArray plain(cipher.size()+EVP_MAX_BLOCK_LENGTH,Qt::Uninitialized);Wipe wipePlain{plain};
    Context ctx(EVP_CIPHER_CTX_new(),EVP_CIPHER_CTX_free);int n=0,total=0,tail=0;
    if(!ctx||EVP_DecryptInit_ex(ctx.get(),EVP_aes_256_gcm(),nullptr,reinterpret_cast<const unsigned char*>(key.constData()),reinterpret_cast<const unsigned char*>(nonce.constData()))!=1
        ||EVP_DecryptUpdate(ctx.get(),nullptr,&n,reinterpret_cast<const unsigned char*>(associated.constData()),int(associated.size()))!=1
        ||EVP_DecryptUpdate(ctx.get(),reinterpret_cast<unsigned char*>(plain.data()),&total,reinterpret_cast<const unsigned char*>(cipher.constData()),int(cipher.size()))!=1
        ||EVP_CIPHER_CTX_ctrl(ctx.get(),EVP_CTRL_GCM_SET_TAG,int(tag.size()),tag.data())!=1
        ||EVP_DecryptFinal_ex(ctx.get(),reinterpret_cast<unsigned char*>(plain.data()+total),&tail)!=1||total+tail!=cipher.size())return {};
    plain.resize(total+tail);const auto originalSession=QString::fromUtf8(plain);
    if(originalSession.toUtf8()!=plain||!equipment::isEquipmentIdentifier(originalSession))return {};
    return materialize(identity,originalSession);
}
bool verifyRecoverableEngineeringGenerationProofForDispatch(const EngineeringGenerationBinding &binding,QByteArrayView proof,
    QByteArrayView secret,QStringView actor,QStringView session,QByteArrayView epoch) {
    const auto recovered=recoverEngineeringGenerationProof(engineeringGenerationRecoveryIdentity(binding),proof,secret,actor,session,epoch);
    return recovered&&recovered->sessionId==binding.sessionId&&QStringView(recovered->sessionId)==session;
}
} // namespace powercommscada::project
