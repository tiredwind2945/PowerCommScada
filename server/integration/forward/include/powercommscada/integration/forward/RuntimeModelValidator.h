#pragma once

#include <QByteArrayView>
#include <QString>
#include <QHash>
#include <QByteArray>
#include <QList>

namespace powercommscada::integration::forward_ {

struct PublishedInputBinding {
    QString bindingId;
    QString channelId;
    quint32 ioa = 0;
    quint8 typeId = 0;
    bool enabled = false;
    QString sourceProtocol = QStringLiteral("iec104");
    QString valueKind;
};

struct RuntimeCatalogBindingMetadata {
    QString channelId;
    QString bindingId;
    bool enabled = false;
};
struct RuntimeCatalogPointMetadata {
    QString pointId;
    QString name;
    QString unit;
    QString valueKind;
    QList<RuntimeCatalogBindingMetadata> inputs;
};
struct RuntimeCatalogChannelMetadata {
    QString channelId;
    QString name;
};
struct RuntimeCatalogModelMetadata {
    QList<RuntimeCatalogPointMetadata> points;
    QList<RuntimeCatalogChannelMetadata> channels;
};

struct RuntimeModelValidation
{
    bool valid = false;
    QString diagnosticCode;
};

struct RuntimeModelProjectionCacheMetrics {
    quint64 entries=0, chargedBytes=0, hits=0, misses=0, evictions=0;
};
using InputBindingProjectionCacheMetrics = RuntimeModelProjectionCacheMetrics;

class IRuntimeModelValidator
{
public:
    virtual ~IRuntimeModelValidator() = default;
    virtual RuntimeModelValidation validate(QByteArrayView modelJson) const = 0;
};

// Uses PowerCommFramework/app when the optional package is linked. Without it,
// validation fails closed; no publish request can be built from this adapter.
class FrameworkAppRuntimeModelValidator final : public IRuntimeModelValidator
{
public:
    bool available() const;
    bool canonicalize(QByteArrayView input, QByteArray *output, QString *error = nullptr) const;
    // An empty result is valid only for a fully validated nonempty derived
    // input extension. It grants no raw point stream or acquisition identity.
    bool inputBindings(QByteArrayView input, QHash<QString, PublishedInputBinding> *output,
                       QString *error = nullptr) const;
    static InputBindingProjectionCacheMetrics inputBindingCacheMetrics();
    static RuntimeModelProjectionCacheMetrics catalogMetadataCacheMetrics();
    bool catalogMetadata(QByteArrayView input, RuntimeCatalogModelMetadata *output,
                         QString *error = nullptr) const;
    // Verify the stored lowercase SHA-256 against input before cache lookup.
    bool catalogMetadataVerified(QByteArrayView input, QByteArrayView expectedSha256,
                                 RuntimeCatalogModelMetadata *output, QString *error = nullptr) const;
    RuntimeModelValidation validate(QByteArrayView modelJson) const override;
private:
    bool catalogMetadataImpl(QByteArrayView input, QByteArrayView expectedSha256,
                             bool verifyDigest, RuntimeCatalogModelMetadata *output,
                             QString *error) const;
};

} // namespace powercommscada::integration::forward_
