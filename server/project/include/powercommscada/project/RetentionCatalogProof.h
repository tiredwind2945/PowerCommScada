#pragma once
#include "powercommscada/history/RetentionTask.h"
#include <QCryptographicHash>
#include <QMap>
#include <memory>
namespace powercommscada::project {
// Bounded evidence validator shared by native capture and authenticated package
// projection. Leaf commitments prove archival positions, never replay payloads.
class RetentionCatalogProof final {
public:
 explicit RetentionCatalogProof(quint64 maximumMetadataBytes=32ULL*1024*1024):m_maximumMetadataBytes(maximumMetadataBytes){}
 quint64 metadataBytes()const{return m_metadataBytes;}
 bool observe(const history::RetentionTaskRecord &,QString *error=nullptr);
 bool close(QString *error=nullptr) const;
 quint64 retainedFrom(const history::RetentionTarget &)const;
 const QMap<QString,history::RetentionTaskRecord> &heads()const{return m_heads;}
 const history::RetentionTaskRecord *baseline(const history::RetentionTarget &)const;
 const history::RetentionTaskRecord *head(const history::RetentionTarget &)const;
private:
 struct Group{quint64 first=0,last=0,count=0,bytes=0;std::shared_ptr<QCryptographicHash> hash;QString lastRecordSha256;QJsonObject lastPosition;quint64 positionCharge=0;};
 QMap<QString,history::RetentionTaskRecord> m_heads,m_baselines,m_archives,m_chunks,m_producers;
 QMap<QString,Group> m_groups;
 QMap<QString,QMap<quint64,QString>> m_chains;
 bool m_failed=false;
 bool observeRecord(const history::RetentionTaskRecord &,QString *);
 QMap<QString,quint64> m_prefixNext,m_pendingCount,m_pendingBytes,m_pendingFirst,m_pendingLast,m_receiptCount,m_receiptBytes;
 quint64 m_records=0,m_metadataBytes=0,m_maximumMetadataBytes;
 bool charge(quint64,QString *);
};
}
