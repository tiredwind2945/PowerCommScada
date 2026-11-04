bool registerPartitionBrowserTrust(const persistence::mysql::MySqlProbeConfig &config,QStringView password,QByteArray fingerprint)
{
    using namespace persistence::mysql;
    auto trust=MySqlForwardNodeTrustRepository::connect(config,password);if(!trust)return false;
    identity::ForwardNodeTrustService service(*trust.value(),[]{return std::make_shared<int>(1);},[]{return true;});
    identity::ForwardNodeMutation mutation;mutation.actorId="partition-browser-fixture";
    mutation.desired.nodeId="loop-node";mutation.desired.machineIdentityId="loop-machine";
    mutation.desired.certificateSha256=QString::fromLatin1(fingerprint);mutation.desired.grants={{QStringLiteral("default-project"),true,0}};
    auto saved=service.replace(mutation);if(!saved){qWarning()<<saved.error().diagnosticCode;return false;}
    mutation.expectedRowVersion=saved.value().rowVersion;mutation.desired.enabled=mutation.desired.managed=true;
    return bool(service.replace(mutation));
}

// Explicit, disposable capacity setup. Publication itself is performed only
// through the production browser. No history/alarm/output policies are seeded.
bool seedPartitionBrowser(const persistence::mysql::MySqlProbeConfig &config, QStringView password,
                          const QVector<quint16> &ports, QByteArray fingerprint)
{
    using namespace persistence::mysql;
    auto revisions=MySqlProjectRevisionRepository::connect(config,password);
    auto channels=MySqlChannelRepository::connect(config,password);
    auto points=MySqlLogicalPointRepository::connect(config,password);
    auto trust=MySqlForwardNodeTrustRepository::connect(config,password);
    if(!revisions||!channels||!points||!trust||ports.size()!=80)return false;
    project::ProjectRevision revision;revision.projectId="default-project";revision.revisionId="partition-browser-draft";
    if(!revisions.value()->createDraft(revision,1,0))return false;
    quint64 version=1;
    for(int i=0;i<80;++i){
        project::Channel c;c.projectId=revision.projectId;c.revisionId=revision.revisionId;
        c.channelId=QString("channel-%1").arg(i,2,10,QChar('0'));c.nodeId="loop-node";c.protocolId="iec104";c.enabled=true;
        project::Iec104ClientSettings settings;settings.remoteAddress="127.0.0.1";settings.port=ports[i];settings.reconnectIntervalMs=10000;c.iec104Client=settings;
        if(!channels.value()->createInDraft(c,version++))return false;
    }
    for(int base=0;base<100000;base+=500){QVector<project::LogicalPoint> rows;
        for(int i=base;i<base+500;++i){project::LogicalPoint p;p.projectId=revision.projectId;p.revisionId=revision.revisionId;
            p.pointId=QString("point-%1").arg(i,6,10,QChar('0'));p.name=p.pointId;
            p.iec104Inputs={{QString("binding-%1").arg(i),QString("channel-%1").arg(i%80,2,10,QChar('0')),quint32(i/80+1),1,true}};rows.append(p);}
        const auto saved=points.value()->createBatchInDraft(rows,version);if(!saved){qWarning()<<saved.error().diagnosticCode;return false;}version=saved.value();
    }
    return registerPartitionBrowserTrust(config,password,fingerprint);
}

bool setPartitionBrowserTrustEnabled(const persistence::mysql::MySqlProbeConfig &config,QStringView password,bool enabled)
{
    auto repo=persistence::mysql::MySqlForwardNodeTrustRepository::connect(config,password);if(!repo)return false;
    const auto current=repo.value()->find(u"loop-node");if(!current||!current.value())return false;
    identity::ForwardNodeMutation mutation;mutation.desired=*current.value();mutation.expectedRowVersion=current.value()->rowVersion;
    mutation.desired.enabled=enabled;mutation.actorId="partition-joint-fixture";
    identity::ForwardNodeTrustService service(*repo.value(),[]{return std::make_shared<int>(1);},[]{return true;});
    return bool(service.replace(mutation));
}
