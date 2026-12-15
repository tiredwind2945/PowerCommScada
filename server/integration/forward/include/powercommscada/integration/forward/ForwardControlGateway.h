#pragma once

#include "powercommscada/integration/forward/ForwardControlSession.h"
#include "powercommscada/transport/QtTlsFrameServer.h"
#include <QDeadlineTimer>
#include <QTimer>

namespace powercommscada::integration::forward_ {

struct TrustedControlGateway {
    QString projectId;
    ForwardControlPeer peer;
};

// Separate mutually authenticated control-only ingress. No IEC 104 listener,
// routing of raw traffic or receipt forgery. The optional review role exclusively
// uses a distinct independently enrolled certificate and never dispatches.
// All callbacks and the repository belong to the same control worker thread.
class ForwardControlGateway final : public QObject {
public:
    using CredentialLookup=std::function<std::optional<TrustedControlGateway>(QByteArrayView fingerprint)>;

    using ReviewerLookup=std::function<std::optional<control::ControlActor>(QByteArrayView fingerprint)>;

    ForwardControlGateway(QString projectId,QVector<ForwardControlRoute> publishedRoutes,
        control::ControlService &,control::IControlRepository &,CredentialLookup,
        bool enabled=false,ReviewerLookup review={});
    ~ForwardControlGateway() override;

    // First release is deliberately loopback-only and never starts implicitly.
    bool listen(const QSslConfiguration &,quint16 port=0);
    quint16 serverPort() const;
    void close();

    // Internal path only. Caller authenticates downstream source/generation.
    ForwardControlSession::Decision deliverReceipt(QStringView project,QStringView command,quint64 generation,
        control::ControlStatus);
private:
    struct Client {
        transport::QtTlsFrameConnection *connection=nullptr;
        TrustedControlGateway identity;
        QString operation;
        quint32 lastSequence=0;
        bool awaiting=false;
        QDeadlineTimer deadline{QDeadlineTimer::Forever};
    };
    std::optional<TrustedControlGateway> credential(QByteArrayView fingerprint) const;
    std::optional<ForwardControlPeer> peer(QStringView handle) const;
    void connectReviewer(transport::QtTlsFrameConnection *);
    const ReviewerLookup m_review;
    control::ControlService &m_service;
    control::IControlRepository &m_repository;
    void connected(transport::QtTlsFrameConnection *);
    void receive(const QString &handle,const QByteArray &payload);
    void forget(const QString &handle);
    bool reply(const Client &,QStringView operation,QStringView stage,QStringView result);

    const QString m_project;
    const CredentialLookup m_lookup;
    const bool m_enabled;
    QHash<QString,Client> m_clients;
    transport::QtTlsFrameServer m_listener;
    QTimer m_timer;
    ForwardControlAdmission m_admission;
    ForwardControlSession m_session;
};
}
