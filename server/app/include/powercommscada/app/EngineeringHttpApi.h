#pragma once
#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/project/IEngineeringSetupRepository.h"
#include "powercommscada/integration/cad/OdaDwgConverter.h"
#include "powercommscada/integration/cad/PdfReader.h"
#include "powercommscada/integration/cad/PdfUploadStore.h"
#include <QMutex>
#include <QThreadPool>
#include "powercommscada/identity/audit/AuditEvent.h"

namespace powercommscada::app {
bool completeEngineeringAddressSamples(const QJsonObject &setup,const QJsonObject &report);
using EngineeringBackendFactory=std::function<std::unique_ptr<project::IEngineeringSetupRepository>()>;
EngineeringBackendFactory createMySqlEngineeringBackendFactory(AppConfig::IdentitySettings,std::shared_ptr<const ISecretProvider>);
class EngineeringHttpApi final {
public:
    // Reserve one worker for published point pages. All other engineering
    // operations, including setup reads and imports, still share one slot.
    static constexpr qsizetype MaximumInFlightPerClass=1;
    static constexpr qsizetype MaximumInFlight=2*MaximumInFlightPerClass;
    static constexpr qsizetype MaximumBodyBytes=project::MaximumEngineeringSetupBytes+8192;
    using NodesForProject=std::function<QStringList(QStringView)>;
    EngineeringHttpApi(identity::BoundedAuthenticationWorker &,AuthenticationHttpPolicy,EngineeringBackendFactory,NodesForProject={},integration::cad::DwgConverter={},integration::cad::PdfReader={},QString fixedBusiness={},identity::audit::AuditEventRecorder auditRecorder={});
    ~EngineeringHttpApi();
    QFuture<transport::HttpResponse> setup(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> publicationImpact(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> publishedPage(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> initialize(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> siteDraft(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> sitePublished(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> siteSave(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> siteUpload(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> siteOperation(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> save(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> stateDefaultsPage(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> plan(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> checkPointFile(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> generate(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> operation(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> file(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> convertCad(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> uploadScl(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> inspectScl(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> uploadPdf(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> forwardBackup(const transport::HttpRequest &, bool auxiliary = false);
    QFuture<transport::HttpResponse> forwardBackupPreview(const transport::HttpRequest &, bool auxiliary = false);
    QFuture<transport::HttpResponse> forwardBackupImport(const transport::HttpRequest &, bool auxiliary = false);
    QFuture<transport::HttpResponse> inspection(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> startInspection(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> stepInspection(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> cancelInspection(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> staging(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> startStaging(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> stepStaging(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> cancelStaging(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> purgeStaging(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> stagingPage(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> decideStaging(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> commitStaging(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> verifyStaging(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> prepareStaging(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> reviewStaging(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> stagingOwners(const transport::HttpRequest &);
    void resume();void stop();qsizetype inFlight()const;quint64 rejectedCount()const;
private:
    enum class Mode {SiteUpload,SiteDraft,SitePublished,SiteSave,SiteOperation,Staging,StagingStart,StagingStep,StagingCancel,StagingPurge,StagingPage,StagingDecision,StagingReview,StagingOwners,StagingPrepare,StagingVerify,StagingCommit,Inspection,InspectionStart,InspectionStep,InspectionCancel,Setup,PublishedPage,PublicationImpact,Initialize,Save,Plan,StateDefaultsPage,CheckPointFile,Generate,Operation,File,ConvertCad,UploadPdf,UploadScl,InspectScl,ForwardBackup,ForwardBackupPreview,ForwardBackupImport};
    QFuture<transport::HttpResponse> handle(const transport::HttpRequest &,Mode,bool auxiliaryBackup=false);
    identity::BoundedAuthenticationWorker &m_auth;AuthenticationHttpPolicy m_policy;
    identity::audit::AuditEventRecorder m_auditRecorder;
    EngineeringBackendFactory m_backend;NodesForProject m_nodes;QByteArray m_planKey;
    integration::cad::DwgConverter m_dwgConverter;
    integration::cad::PdfReader m_pdfReader;
    QString m_fixedBusiness;
    integration::cad::PdfUploadStore m_pdfUploads;
    integration::cad::PdfUploadStore m_siteUploads{integration::cad::PdfUploadStore::Format::Glb};
    integration::cad::PdfUploadStore m_sclUploads{integration::cad::PdfUploadStore::Format::Scl};
    QThreadPool m_pool;
    mutable QMutex m_mutex;
    qsizetype m_generalInFlight=0, m_publishedPageInFlight=0;
    quint64 m_rejected=0;
    bool m_stopping=false;
    qsizetype &inFlightFor(Mode mode) { // caller holds m_mutex
        return mode==Mode::PublishedPage ? m_publishedPageInFlight : m_generalInFlight;
    }
};
}
