#pragma once
#include "powercommscada/identity/audit/AuditEvent.h"
#include <deque>
#include <memory>

namespace powercommscada::app {
// Worker-owned delivery copies of existing safe audit entities, not a business database.
class AuditSpool final {
public:
    struct Options { QString directory,instanceId,journalId; quint64 maximumBytes=64*1024*1024; };
    struct Entry { quint64 order=0,bytes=0; QDateTime queuedAt; identity::audit::PreparedAuditEvent record; };
    enum class PutResult { Stored, Full, Failed };
    static constexpr quint64 MaximumFiles=4096;
    explicit AuditSpool(Options options);
    ~AuditSpool();
    bool open();
    PutResult put(const identity::audit::PreparedAuditEvent &record);
    bool acknowledge();
    const std::deque<Entry> &entries() const;
    quint64 bytes() const;
private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
};
}
