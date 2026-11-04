#include "powercommscada/app/EventInputComposition.h"

#include "powercommscada/app/ForwardEventInputService.h"
#include "powercommscada/persistence/mysql/MySqlEventInboxRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"

#include <utility>

namespace powercommscada::app {
namespace {

class ScopedPasswordWipe final
{
public:
    explicit ScopedPasswordWipe(QString &value) : m_value(value) {}
    ~ScopedPasswordWipe()
    {
        m_value.detach();
        for (QChar &character : m_value) character = QChar{};
        m_value.clear();
    }
private:
    QString &m_value;
};

} // namespace

EventInputPersister createMySqlEventInputPersister(
    const AppConfig::IdentitySettings &settings,
    std::shared_ptr<const ISecretProvider> secrets)
{
    return [settings, secrets = std::move(secrets)](const QByteArray &payload)
        -> std::optional<event::EventReceipt> {
        if (!settings.enabled || !secrets) return std::nullopt;
        QString password;
        ScopedPasswordWipe wipe(password);
        if (!settings.mysql.allowEmptyPassword) {
            const auto secret = secrets->resolve(settings.mysql.passwordSecretRef);
            if (!secret.succeeded()) return std::nullopt;
            password = QString::fromUtf8(secret.value->bytes());
        }
        persistence::mysql::MySqlProbeConfig config;
        config.host = settings.mysql.host;
        config.port = settings.mysql.port;
        config.databaseName = settings.mysql.databaseName;
        config.username = settings.mysql.username;
        config.connectOptions = settings.mysql.connectOptions;
        auto points = persistence::mysql::MySqlLogicalPointRepository::connect(config, password);
        if (!points) return std::nullopt;
        auto inbox = persistence::mysql::MySqlEventInboxRepository::connect(config, password);
        if (!inbox) return std::nullopt;
        ForwardEventInputService service(*inbox.value(),
            [&points](QStringView projectId, QStringView revisionId, QStringView nodeId, const QStringList &selectedPoints)
                -> std::optional<ForwardEventInputService::PublishedBindings> {
                auto bindings = points.value()->publishedForwardInputBindings(
                    projectId, revisionId, nodeId, true, selectedPoints);
                return bindings ? std::optional{bindings.takeValue()} : std::nullopt;
            });
        return service.persist(payload);
    };
}

} // namespace powercommscada::app
