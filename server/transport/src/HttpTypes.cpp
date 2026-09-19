#include "powercommscada/transport/HttpTypes.h"

#include <QJsonDocument>

namespace powercommscada::transport {

HttpResponse HttpResponse::json(const QJsonObject &payload, int status)
{
    HttpResponse response;
    response.status = status;
    response.body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    return response;
}

QJsonObject makeErrorPayload(const QString &code,
                             const QString &message,
                             const QString &requestId,
                             const QString &resource)
{
    return QJsonObject{
        {QStringLiteral("code"), code},
        {QStringLiteral("message"), message},
        {QStringLiteral("requestId"), requestId},
        {QStringLiteral("resource"), resource},
    };
}

}  // namespace powercommscada::transport
