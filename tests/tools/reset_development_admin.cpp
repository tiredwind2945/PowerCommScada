// Test fixture maintenance only. Never installed with the product.
#include "powercommscada/identity/PasswordHasher.h"
#include "powercommscada/persistence/mysql/MySqlIdentityMaintenance.h"
#include "powercommscada/persistence/mysql/MySqlIdentityRepository.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QHostAddress>

using namespace powercommscada;
namespace {
class Pepper final : public identity::IPasswordPepperProvider {
public:
    std::optional<QByteArray> resolve(QStringView ref) const override {
        if (ref != u"identity.password.pepper.v1") return {};
        auto bytes=qgetenv("POWERCOMMSCADA_LOOP_PEPPER");
        return bytes.isEmpty() ? std::nullopt : std::optional<QByteArray>{std::move(bytes)};
    }
};
}
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    persistence::mysql::MySqlProbeConfig c;
    c.host=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_HOST");
    bool portOk=false;const auto port=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PORT").toUInt(&portOk);
    c.databaseName=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    c.username=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_USERNAME");
    const auto previous=qEnvironmentVariable("POWERCOMMSCADA_TEST_PREVIOUS_ADMIN_PASSWORD");
    QHostAddress address;
    if(qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=u"1"
       ||!c.databaseName.startsWith(u"powercommscada_loop_")||!address.setAddress(c.host)||!address.isLoopback()
       ||!portOk||port==0||port>65535||c.username.isEmpty()||previous.isEmpty()) {
        qCritical()<<"Development fixture parameters rejected";return 2;
    }
    c.port=quint16(port);
    const auto password=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD");
    auto lease=persistence::mysql::MySqlIdentityMaintenance::acquire(c,password);
    if(!lease){qCritical()<<"Fixture instance must be stopped before maintenance";return 3;}
    auto repository=persistence::mysql::MySqlIdentityRepository::connect(c,password);
    if(!repository){qCritical()<<"Development identity store unavailable";return 4;}
    auto account=repository.value()->findForLogin(u"admin");
    if(!account||!account.value()){qCritical()<<"Development administrator unavailable";return 4;}
    const Pepper peppers;identity::PasswordHasher hasher;
    const auto &user=account.value()->user;
    if(!user.enabled||hasher.verify(previous,account.value()->password,peppers)!=identity::PasswordVerification::Match){
        qCritical()<<"Current development credential does not match";return 5;
    }
    auto replacement=hasher.create(u"admin123",peppers);
    if(!replacement.succeeded()||!lease.value()->verifyLease()){qCritical()<<"Cannot prepare development credential";return 6;}
    identity::audit::AuditContext audit;audit.sourceId=QStringLiteral("local-test-fixture");audit.reasonCode=QStringLiteral("DEVELOPMENT_PASSWORD_RESET");
    const auto changed=repository.value()->changePasswordAudited(user.userId,user.rowVersion,*replacement.record,QDateTime::currentDateTimeUtc(),audit);
    if(!changed){qCritical()<<"Development credential update failed:"<<changed.error().diagnosticCode;return 7;}
    if(!lease.value()->verifyLease()){qCritical()<<"Credential updated but lease confirmation failed";return 8;}
    qInfo()<<"Development administrator credential updated; roles and projects retained";return 0;
}
