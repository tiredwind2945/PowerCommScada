namespace {
// The producer row must already be locked. Do not move a protection floor
// past an unaccounted physical input even when the head counters are zero.
DbResult<bool> producerInboxEmpty(QSqlDatabase &db)
{
    QSqlQuery check(db);
    if(!check.exec("SELECT 1 FROM history_retention_producer_inputs WHERE producer_id='calculated-history' "
        "AND input_state='pending' LIMIT 1 FOR UPDATE"))
        return DbResult<bool>::failure(error(DbErrorCode::Unavailable,"RETENTION_PRODUCER_PENDING_UNAVAILABLE"));
    const bool pending=check.next();
    if(check.lastError().isValid())return DbResult<bool>::failure(error(DbErrorCode::Unavailable,"RETENTION_PRODUCER_PENDING_UNAVAILABLE"));
    return DbResult<bool>::success(!pending);
}

// Both callers hold the producer head lock. Fetch the whole bounded identity
// set under row locks, then validate replay and sequence in the caller's FIFO.
DbResult<QHash<QString,Record>> lockedProducerInputs(QSqlDatabase &db,const QSet<QString> &ids)
{
    using R=DbResult<QHash<QString,Record>>;
    using Producer=MySqlRetentionTaskRepository;
    if(ids.isEmpty()||ids.size()>Producer::MaximumProducerAdmission)
        return R::failure(error(DbErrorCode::InvalidData,"RETENTION_PRODUCER_BATCH_INVALID"));
    const auto unavailable=[] {return R::failure(error(DbErrorCode::Unavailable,"RETENTION_RECORD_UNAVAILABLE"));};
    QSqlQuery query(db);query.setForwardOnly(true);
    QStringList keys=ids.values();
    keys.sort(Qt::CaseSensitive);
    QHash<QString,Record> records;
    qsizetype prepared=0;
    for(qsizetype first=0;first<keys.size();first+=Producer::MaximumProducerBatch){
        const auto count=qMin(Producer::MaximumProducerBatch,keys.size()-first);
        if(prepared!=count){
            if(!query.prepare(QStringLiteral("SELECT input_id,row_version,record_bytes FROM history_retention_producer_inputs "
                "WHERE input_id IN (")+QStringLiteral("?,").repeated(count).chopped(1)+QStringLiteral(") FOR UPDATE")))
                return unavailable();
            prepared=count;
        }
        for(qsizetype i=0;i<count;++i)query.bindValue(int(i),keys.at(first+i));
        if(!query.exec())return unavailable();
        while(query.next()){
            const auto id=query.value(0).toString();Record record;
            if(!history::decodeRetentionTaskRecord(query.value(2).toByteArray(),&record)
                ||record.recordType!=u"producerInput"||record.recordId!=id||record.rowVersion!=query.value(1).toULongLong())
                return R::failure(error(DbErrorCode::InvalidData,"RETENTION_RECORD_INVALID"));
            records.insert(id,std::move(record));
        }
        if(query.lastError().isValid())return unavailable();
        query.finish();
    }
    return R::success(std::move(records));
}

// Reuse the exact encoded bytes charged to the pending/receipt budgets.
// New inputs must insert, and only the locked pending rows may be retired.
struct ProducerInputWrite {Record record;QByteArray bytes;};
DbResult<void> writeProducerInputs(QSqlDatabase &db,const QVector<ProducerInputWrite> &rows,bool retire)
{
    using R=DbResult<void>;
    if(rows.isEmpty())return R::success();
    if(rows.size()>MySqlRetentionTaskRepository::MaximumProducerBatch)
        return R::failure(error(DbErrorCode::InvalidData,"RETENTION_PRODUCER_BATCH_INVALID"));
    const auto failed=[] {return R::failure(error(DbErrorCode::Unavailable,"RETENTION_RECORD_WRITE_FAILED"));};
    QSqlQuery query(db);
    if(retire){
        if(!query.prepare(QStringLiteral("UPDATE history_retention_producer_inputs SET "
            "row_version=row_version+1,input_state=CASE input_id ")
            +QStringLiteral("WHEN ? THEN ? ").repeated(rows.size())
            +QStringLiteral("ELSE input_state END,record_bytes=CASE input_id ")
            +QStringLiteral("WHEN ? THEN CAST(? AS BINARY) ").repeated(rows.size())
            +QStringLiteral("ELSE record_bytes END WHERE producer_id='calculated-history' AND input_state='pending' AND input_id IN (")
            +QStringLiteral("?,").repeated(rows.size()).chopped(1)+QLatin1Char(')')))return failed();
        for(const auto &row:rows){query.addBindValue(row.record.recordId);query.addBindValue(row.record.payload["state"].toString());}
        for(const auto &row:rows){query.addBindValue(row.record.recordId);query.addBindValue(row.bytes);}
        for(const auto &row:rows)query.addBindValue(row.record.recordId);
    }else{
        if(!query.prepare(QStringLiteral("INSERT INTO history_retention_producer_inputs "
            "(input_id,row_version,record_bytes,producer_id,producer_sequence,project_id,point_id,input_state) VALUES ")
            +QStringLiteral("(?,?,?,?,?,?,?,?),").repeated(rows.size()).chopped(1)))return failed();
        for(const auto &row:rows){
            const auto &r=row.record;
            query.addBindValue(r.recordId);query.addBindValue(QString::number(r.rowVersion));query.addBindValue(row.bytes);
            query.addBindValue(r.payload["producerId"].toString());query.addBindValue(r.payload["sequence"].toString());
            query.addBindValue(r.target.projectId);query.addBindValue(r.target.pointId);query.addBindValue(r.payload["state"].toString());
        }
    }
    if(!query.exec()||query.numRowsAffected()!=rows.size())return failed();
    return R::success();
}

// The locked producer head describes the entire contiguous pending interval.
// Walk the sequence index outside that interval, not the clustered table or
// the large pending payloads. Include the unexpected high tail so corrupt
// physical rows above the head cannot silently bypass the receipt budget.
QString producerReceiptRange()
{
    return QStringLiteral(" FROM history_retention_producer_inputs FORCE INDEX (uq_retention_producer_sequence)"
        " WHERE producer_id='calculated-history' AND (producer_sequence<=CAST(? AS UNSIGNED)"
        " OR producer_sequence>=CAST(? AS UNSIGNED))");
}

void bindProducerReceiptRange(QSqlQuery &query,const Record &producer)
{
    query.addBindValue(producer.payload["retiredThrough"].toString());
    query.addBindValue(producer.payload["nextSequence"].toString());
}

DbError receiptSqlFailure(const QSqlQuery &query,const char *stage,const QElapsedTimer &timer)
{
    // Only driver classification and timings can escape. In particular, a
    // disconnected DELETE says nothing about whether a receipt changed.
    auto failure=history_retention::guardUnavailable(query,stage).error();
    qWarning()<<"HISTORY_PRODUCER_RECEIPT_FAILURE"<<"stage"<<failure.diagnosticCode
              <<"elapsed_ms"<<timer.elapsed();
    return failure;
}

// The caller already owns the instance retention guard and producer head in
// its transaction. Receipt expiry and admission must roll back together with
// a failed input batch. This helper never changes the cleanup protection floor.
DbResult<bool> applyProducerBarrier(QSqlDatabase &db,Record &producer,realtime::UtcInstant minimum)
{
    using R=DbResult<bool>;
    if(minimum.nanos>=1000000000)return R::failure(error(DbErrorCode::InvalidData,"RETENTION_PRODUCER_WATERMARK_INVALID"));
    if(rt::before(minimum,rt::instant(producer.payload["minimumAcceptedAt"])))
        return R::failure(error(DbErrorCode::Conflict,"RETENTION_PRODUCER_WATERMARK_REVERSED"));
    QElapsedTimer timer;timer.start();
    QSqlQuery q(db);q.setForwardOnly(true);
    static_assert(history::RetentionTaskBudget::ProducerReceiptRecords==4096);
    if(!q.prepare(QStringLiteral("SELECT input_id,producer_sequence,input_state,row_version,record_bytes")
                  +producerReceiptRange()+QStringLiteral(" ORDER BY producer_sequence LIMIT 4097 FOR UPDATE")))
        return R::failure(receiptSqlFailure(q,"RETENTION_PRODUCER_RECEIPT_READ_PREPARE",timer));
    bindProducerReceiptRange(q,producer);
    if(!q.exec())return R::failure(receiptSqlFailure(q,"RETENTION_PRODUCER_RECEIPT_READ",timer));
    const auto through=producer.payload["retiredThrough"].toString().toULongLong();
    QStringList remove;quint64 count=0,bytes=0;
    while(q.next()){
        if(count+quint64(remove.size())>=history::RetentionTaskBudget::ProducerReceiptRecords)
            return R::failure(error(DbErrorCode::CapacityExceeded,"RETENTION_PRODUCER_RECEIPT_BUDGET"));
        Record record;const auto encoded=q.value(4).toByteArray();
        const auto sequence=q.value(1).toULongLong();
        if(sequence>through||!history::decodeRetentionTaskRecord(encoded,&record)||record.recordType!=u"producerInput"
            ||record.recordId!=q.value(0).toString()||record.rowVersion!=q.value(3).toULongLong()
            ||record.payload["state"]==QJsonValue("pending")||record.payload["state"].toString()!=q.value(2).toString()
            ||record.payload["sequence"].toString().toULongLong()!=sequence)
            return R::failure(error(DbErrorCode::InvalidData,"RETENTION_PRODUCER_RECEIPT_INVALID"));
        const QJsonValue at=record.payload.value("sample").isObject()?record.payload.value("sample").toObject().value("calculatedAt"):record.payload.value("calculatedAt");
        if(rt::before(rt::instant(at),minimum))remove.append(record.recordId);
        else{++count;bytes+=quint64(encoded.size());}
    }
    if(q.lastError().isValid())return R::failure(receiptSqlFailure(q,"RETENTION_PRODUCER_RECEIPT_FETCH",timer));
    q.finish();
    if(count>history::RetentionTaskBudget::ProducerReceiptRecords||bytes>history::RetentionTaskBudget::ProducerReceiptBytes)
        return R::failure(error(DbErrorCode::CapacityExceeded,"RETENTION_PRODUCER_RECEIPT_BUDGET"));
    if(!remove.isEmpty()){
        // Only a fully expired prefix permits a range DELETE. Timestamps may
        // repeat or arrive out of order, so mixed expiry still uses exact IDs.
        QSqlQuery purge(db);
        QString statement=QStringLiteral("DELETE FROM history_retention_producer_inputs "
            "WHERE producer_id='calculated-history' AND input_state<>'pending' AND ");
        statement+=count==0?QStringLiteral("producer_sequence<=CAST(? AS UNSIGNED)")
            :QStringLiteral("input_id IN (")+QStringLiteral("?,").repeated(remove.size()).chopped(1)+QLatin1Char(')');
        timer.restart();
        if(!purge.prepare(statement))
            return R::failure(receiptSqlFailure(purge,"RETENTION_PRODUCER_RECEIPT_DELETE_PREPARE",timer));
        if(count==0)purge.addBindValue(QString::number(through));
        else for(const auto &id:remove)purge.addBindValue(id);
        if(!purge.exec())
            return R::failure(receiptSqlFailure(purge,"RETENTION_PRODUCER_RECEIPT_DELETE",timer));
        if(purge.numRowsAffected()!=remove.size())
            return R::failure(error(DbErrorCode::Conflict,"RETENTION_PRODUCER_RECEIPT_CHANGED"));
    }
    const bool changed=!remove.isEmpty()||producer.payload["minimumAcceptedAt"]!=rt::at(minimum);
    producer.payload["minimumAcceptedAt"]=rt::at(minimum);return R::success(changed);
}
}
DbResult<QJsonObject> MySqlRetentionTaskRepository::producerBegin(QString runId)
{
    if(!m_impl->owner.verifyAccess(u"retention-producer")||!event_storage::id(runId))
        return Result::failure(error(DbErrorCode::InvalidData,"RETENTION_PRODUCER_RUN_INVALID"));
    auto &db=m_impl->db;
    // An existing run only needs a fresh, fully decoded committed head. This
    // return is not a write lease: every subsequent mutation locks the guard
    // and rechecks runId, just as it did after the former read-only rollback.
    auto current=rt::find(db,"producer",u"calculated-history",false);
    if(!current)return Result::failure(current.error());
    if(current.value()&&current.value()->payload["runId"]==QJsonValue(runId))
        return Result::success(rt::json(*current.value()));
    if(!db.transaction())return Result::failure(error(DbErrorCode::Unavailable,"RETENTION_BEGIN_FAILED"));
    auto fail=[&](DbError e){db.rollback();return Result::failure(e);};
    auto guard=history_retention::lockGuard(db);if(!guard)return fail(guard.error());
    auto old=rt::find(db,"producer",u"calculated-history");if(!old)return fail(old.error());Record p;
    if(old.value()){
        p=*old.value();if(p.payload["runId"]==QJsonValue(runId)){db.rollback();return Result::success(rt::json(p));}
        const bool clean=p.payload["state"]==QJsonValue("sealed")&&!p.payload["unclean"].toBool()&&p.payload["pendingCount"]==QJsonValue("0");
        ++p.rowVersion;p.payload["runId"]=runId;p.payload["state"]=clean?"running":"interrupted";p.payload["unclean"]=true;
        if(!clean&&p.payload["lastFailureCode"].toString().isEmpty())p.payload["lastFailureCode"]="CALCULATED_PRODUCER_PREVIOUS_RUN_UNSEALED";
    }else{
        const auto lower=rt::at({std::numeric_limits<qint64>::min(),0});
        p={"producer","calculated-history",rt::producerTarget(),1,{{"state","running"},{"runId",runId},{"protectedFrom",lower},{"minimumAcceptedAt",lower},{"nextSequence","1"},{"retiredThrough","0"},{"unclean",true},{"pendingCount","0"},{"pendingBytes","0"},{"lastFailureCode",""}}};
    }
    auto saved=rt::store(db,p);if(!saved)return fail(saved.error());saved=rt::commit(db);
    return saved?Result::success(rt::json(p)):Result::failure(saved.error());
}
DbResult<void> MySqlRetentionTaskRepository::producerBarrier(QStringView runId,realtime::UtcInstant minimum)
{
    using R=DbResult<void>;
    if(!m_impl->owner.verifyAccess(u"retention-producer"))return R::failure(error(DbErrorCode::InvalidData,"RETENTION_THREAD_INVALID"));
    auto &db=m_impl->db;if(!db.transaction())return R::failure(error(DbErrorCode::Unavailable,"RETENTION_BEGIN_FAILED"));
    auto fail=[&](DbError e){db.rollback();return R::failure(e);};
    history_retention::AppendGuardTiming guardTiming("HISTORY_PRODUCER_BARRIER_TIMING");
    auto guard=guardTiming.acquire(db);if(!guard)return fail(guard.error());
    auto head=rt::find(db,"producer",u"calculated-history");if(!head)return fail(head.error());
    if(!head.value()||head.value()->payload["runId"]!=QJsonValue(runId.toString()))return fail(error(DbErrorCode::Conflict,"RETENTION_PRODUCER_RUN_CHANGED"));
    auto producer=*head.value();const QJsonValue oldMinimum=producer.payload["minimumAcceptedAt"];
    auto applied=applyProducerBarrier(db,producer,minimum);if(!applied)return fail(applied.error());
    if(producer.payload["minimumAcceptedAt"]!=oldMinimum){++producer.rowVersion;auto saved=rt::store(db,producer);if(!saved)return fail(saved.error());}
    return rt::commit(db);
}
Result MySqlRetentionTaskRepository::producerEnqueue(QStringView runId,const QJsonObject &sample)
{
    auto result=producerEnqueueBatch(runId,{sample});
    return result?Result::success(result.value().first()):Result::failure(result.error());
}
DbResult<QVector<QJsonObject>> MySqlRetentionTaskRepository::producerEnqueueBatch(
    QStringView runId,const QVector<QJsonObject> &samples,ProducerAdmission *admission)
{
    return producerEnqueueBatchImpl(runId,samples,std::nullopt,admission);
}
DbResult<QVector<QJsonObject>> MySqlRetentionTaskRepository::producerBarrierAndEnqueueBatch(
    QStringView runId,realtime::UtcInstant minimum,const QVector<QJsonObject> &samples,ProducerAdmission *admission)
{
    return producerEnqueueBatchImpl(runId,samples,minimum,admission);
}
DbResult<QVector<QJsonObject>> MySqlRetentionTaskRepository::producerEnqueueBatchImpl(
    QStringView runId,const QVector<QJsonObject> &samples,std::optional<realtime::UtcInstant> minimum,
    ProducerAdmission *admission)
{
    using R=DbResult<QVector<QJsonObject>>;
    if(admission)*admission={};
    if(!m_impl->owner.verifyAccess(u"retention-producer")||!event_storage::id(runId)
        ||samples.isEmpty()||samples.size()>MaximumProducerAdmission)
        return R::failure(error(DbErrorCode::InvalidData,"RETENTION_PRODUCER_BATCH_INVALID"));
    struct Sample {QJsonObject value;history::HistorySample parsed;QString sha,id;};
    QVector<Sample> validated;QSet<QString> ids;
    for(const auto &sample:samples){
        history::HistorySample parsed;
        if(!history::HistorySampleCodec::fromCalculated(sample,&parsed))
            return R::failure(error(DbErrorCode::InvalidData,"RETENTION_PRODUCER_SAMPLE_INVALID"));
        const auto id=rt::digest(QJsonDocument(QJsonArray{parsed.identity.projectId,sample["executionId"],sample["sequence"],parsed.point.pointId}).toJson(QJsonDocument::Compact));
        if(ids.contains(id))return R::failure(error(DbErrorCode::InvalidData,"RETENTION_PRODUCER_BATCH_DUPLICATE"));
        ids.insert(id);validated.append({sample,std::move(parsed),rt::digest(QJsonDocument(sample).toJson(QJsonDocument::Compact)),id});
    }
    auto &db=m_impl->db;if(!db.transaction())return R::failure(error(DbErrorCode::Unavailable,"RETENTION_BEGIN_FAILED"));
    const auto fail=[&](DbError e){db.rollback();return R::failure(std::move(e));};
    history_retention::AppendGuardTiming guardTiming("HISTORY_PRODUCER_ENQUEUE_TIMING");
    auto guard=guardTiming.acquire(db);if(!guard)return fail(guard.error());
    auto head=rt::find(db,"producer",u"calculated-history");if(!head)return fail(head.error());
    if(!head.value()||head.value()->payload["runId"]!=QJsonValue(runId.toString()))
        return fail(error(DbErrorCode::Conflict,"RETENTION_PRODUCER_RUN_CHANGED"));
    auto producer=*head.value();QVector<QJsonObject> result;bool modified=false,headModified=false;std::optional<quint64> previous;
    if(minimum){
        const QJsonValue oldMinimum=producer.payload["minimumAcceptedAt"];
        auto applied=applyProducerBarrier(db,producer,*minimum);if(!applied)return fail(applied.error());
        modified=applied.value();headModified=producer.payload["minimumAcceptedAt"]!=oldMinimum;
    }
    quint64 count=producer.payload["pendingCount"].toString().toULongLong();
    quint64 bytes=producer.payload["pendingBytes"].toString().toULongLong();
    quint64 sequence=producer.payload["nextSequence"].toString().toULongLong();
    auto existing=lockedProducerInputs(db,ids);if(!existing)return fail(existing.error());
    QVector<ProducerInputWrite> inserted;inserted.reserve(validated.size());
    for(const auto &sample:validated){
        const auto old=existing.value().constFind(sample.id);
        if(old!=existing.value().cend()){
            if(old->payload["sampleSha256"]!=QJsonValue(sample.sha))
                return fail(error(DbErrorCode::Conflict,"RETENTION_PRODUCER_IDEMPOTENCY_CONFLICT"));
            const auto oldSequence=old->payload["sequence"].toString().toULongLong();
            if(previous&&oldSequence<=*previous)return fail(error(DbErrorCode::Conflict,"RETENTION_PRODUCER_ENQUEUE_ORDER"));
            previous=oldSequence;
            result.append(rt::json(*old));continue;
        }
        if(producer.payload["state"]==QJsonValue("sealed")||producer.payload["state"]==QJsonValue("archived"))
            return fail(error(DbErrorCode::Conflict,"RETENTION_PRODUCER_RUN_CHANGED"));
        if(rt::before(sample.parsed.point.receivedTime,rt::instant(producer.payload["minimumAcceptedAt"])))
            return fail(error(DbErrorCode::Conflict,"CALCULATED_PRODUCER_TIME_BEFORE_WATERMARK"));
        Record input{"producerInput",sample.id,{"history",sample.parsed.identity.projectId,sample.parsed.point.pointId,{},{}},1,
            {{"producerId","calculated-history"},{"sequence",QString::number(sequence)},{"state","pending"},
             {"sample",sample.value},{"sampleSha256",sample.sha},{"acceptedAt",rt::stamp()},{"errorCode",""}}};
        auto encoded=history::encodeRetentionTaskRecord(input);
        const auto size=quint64(encoded.size());
        if(!size||count>=history::RetentionTaskBudget::ProducerPendingRecords
            ||bytes>history::RetentionTaskBudget::ProducerPendingBytes
            ||size>history::RetentionTaskBudget::ProducerPendingBytes-bytes
            ||sequence==std::numeric_limits<quint64>::max())
            return fail({DbErrorCode::CapacityExceeded,{},"RETENTION_PRODUCER_INBOX_BUDGET",true});
        ++count;bytes+=size;previous=sequence;++sequence;modified=headModified=true;
        result.append(QJsonDocument::fromJson(encoded).object());
        inserted.append({std::move(input),std::move(encoded)});
    }
    const auto confirmed=[&]{
        if(admission){
            // A replay may include receipts or omit older pending inputs.
            // Only the complete contiguous FIFO can bypass producerPending.
            bool complete=count==quint64(result.size());
            auto through=producer.payload["retiredThrough"].toString().toULongLong();
            for(const auto &input:result){
                const auto payload=input["payload"].toObject();
                if(payload["state"]!=QJsonValue("pending")
                    ||payload["sequence"].toString().toULongLong()!=++through){complete=false;break;}
            }
            *admission={count,bytes,complete};
        }
        return R::success(std::move(result));
    };
    if(!modified){
        if(!db.rollback())return R::failure(error(DbErrorCode::Unavailable,"RETENTION_ROLLBACK_FAILED"));
        return confirmed();
    }
    // Every input and replay was checked against the same locked producer.
    // Do not expose a receipt or advance its head between INSERTs.
    for(qsizetype first=0;first<inserted.size();first+=MaximumProducerBatch){
        auto saved=writeProducerInputs(db,inserted.mid(first,MaximumProducerBatch),false);
        if(!saved)return fail(saved.error());
    }
    if(headModified){
        ++producer.rowVersion;producer.payload["pendingCount"]=QString::number(count);
        producer.payload["pendingBytes"]=QString::number(bytes);producer.payload["nextSequence"]=QString::number(sequence);
        auto stored=rt::store(db,producer);if(!stored)return fail(stored.error());
    }
    auto committed=rt::commit(db);return committed?confirmed():R::failure(committed.error());
}
DbResult<QVector<QJsonObject>> MySqlRetentionTaskRepository::producerPending(int limit)
{
    using R=DbResult<QVector<QJsonObject>>;
    if(!m_impl->owner.verifyAccess(u"retention-producer")||limit<1||limit>256)
        return R::failure(error(DbErrorCode::InvalidData,"RETENTION_PRODUCER_LIMIT_INVALID"));
    const auto unavailable=[] {return R::failure(error(DbErrorCode::Unavailable,"RETENTION_PRODUCER_PENDING_UNAVAILABLE"));};
    QSqlQuery query(m_impl->db);query.setForwardOnly(true);
    if(!query.prepare("SELECT record_bytes FROM history_retention_producer_inputs WHERE producer_id='calculated-history' "
        "AND input_state='pending' ORDER BY producer_sequence LIMIT ?"))return unavailable();
    query.addBindValue(limit);if(!query.exec())return unavailable();
    QVector<QJsonObject> rows;
    while(query.next()){
        const auto bytes=query.value(0).toByteArray();Record record;
        if(!history::decodeRetentionTaskRecord(bytes,&record)||record.recordType!=u"producerInput"
            ||record.payload["state"]!=QJsonValue("pending"))
            return R::failure(error(DbErrorCode::InvalidData,"RETENTION_PRODUCER_INPUT_INVALID"));
        rows.append(QJsonDocument::fromJson(bytes).object());
    }
    if(query.lastError().isValid())return unavailable();
    return R::success(std::move(rows));
}
DbResult<void> MySqlRetentionTaskRepository::producerRetire(QStringView runId,QStringView inputId,QStringView disposition,QString code)
{
    return producerRetireBatch(runId,{{inputId.toString(),disposition.toString(),std::move(code)}});
}
DbResult<void> MySqlRetentionTaskRepository::producerRetireBatch(
    QStringView runId,const QVector<ProducerRetirement> &inputs)
{
    auto retired=producerRetireBatchImpl(runId,inputs,std::nullopt);
    return retired?DbResult<void>::success():DbResult<void>::failure(retired.error());
}
DbResult<bool> MySqlRetentionTaskRepository::producerRetireAndAdvanceIfDrained(
    QStringView runId,const QVector<ProducerRetirement> &inputs,realtime::UtcInstant minimum)
{
    return producerRetireBatchImpl(runId,inputs,minimum);
}
DbResult<bool> MySqlRetentionTaskRepository::producerRetireBatchImpl(
    QStringView runId,const QVector<ProducerRetirement> &inputs,std::optional<realtime::UtcInstant> minimum)
{
    using R=DbResult<bool>;
    if(!m_impl->owner.verifyAccess(u"retention-producer")||!event_storage::id(runId)
        ||inputs.isEmpty()||inputs.size()>MaximumProducerBatch)
        return R::failure(error(DbErrorCode::InvalidData,"RETENTION_PRODUCER_BATCH_INVALID"));
    QSet<QString> ids;
    for(const auto &input:inputs){
        if(!event_storage::id(input.inputId)||ids.contains(input.inputId)
            ||(input.disposition!=u"committed"&&input.disposition!=u"filtered"&&input.disposition!=u"rejected"))
            return R::failure(error(DbErrorCode::InvalidData,"RETENTION_PRODUCER_DISPOSITION_INVALID"));
        ids.insert(input.inputId);
    }
    auto &db=m_impl->db;if(!db.transaction())return R::failure(error(DbErrorCode::Unavailable,"RETENTION_BEGIN_FAILED"));
    const auto fail=[&](DbError e){db.rollback();return R::failure(std::move(e));};
    history_retention::AppendGuardTiming guardTiming("HISTORY_PRODUCER_RETIRE_TIMING");
    auto guard=guardTiming.acquire(db);if(!guard)return fail(guard.error());
    auto head=rt::find(db,"producer",u"calculated-history");if(!head)return fail(head.error());
    if(!head.value()||head.value()->payload["runId"]!=QJsonValue(runId.toString()))
        return fail(error(DbErrorCode::Conflict,"RETENTION_PRODUCER_RUN_CHANGED"));
    auto producer=*head.value();quint64 through=producer.payload["retiredThrough"].toString().toULongLong();
    quint64 count=producer.payload["pendingCount"].toString().toULongLong();
    quint64 bytes=producer.payload["pendingBytes"].toString().toULongLong();
    auto existing=lockedProducerInputs(db,ids);if(!existing)return fail(existing.error());
    QVector<ProducerInputWrite> changed;quint64 receiptBytes=0;std::optional<quint64> previous;
    for(const auto &input:inputs){
        const auto found=existing.value().constFind(input.inputId);
        if(found==existing.value().cend())return fail(error(DbErrorCode::NotFound,"RETENTION_PRODUCER_RECEIPT_EXPIRED"));
        auto record=*found;const auto sequence=record.payload["sequence"].toString().toULongLong();
        if(previous&&sequence!=*previous+1)return fail(error(DbErrorCode::Conflict,"RETENTION_PRODUCER_RETIRE_ORDER"));
        previous=sequence;
        if(record.payload["state"]!=QJsonValue("pending")){
            if(record.payload["state"]!=QJsonValue(input.disposition)||record.payload["errorCode"]!=QJsonValue(input.errorCode))
                return fail(error(DbErrorCode::Conflict,"RETENTION_PRODUCER_DISPOSITION_CHANGED"));
            continue;
        }
        if(sequence!=through+1)return fail(error(DbErrorCode::Conflict,"RETENTION_PRODUCER_RETIRE_ORDER"));
        const auto size=quint64(history::encodeRetentionTaskRecord(record).size());
        if(!count||size>bytes)return fail(error(DbErrorCode::InvalidData,"RETENTION_PRODUCER_COUNTER_INVALID"));
        const auto original=record.payload["sample"].toObject();QJsonObject identity;
        for(const auto *field:{"executionId","sequence","configRevision","definitionSha256","dependencies"})identity[field]=original[field];
        ++record.rowVersion;record.payload["state"]=input.disposition;record.payload["errorCode"]=input.errorCode;
        record.payload["sample"]=QJsonValue::Null;record.payload["sampleIdentity"]=identity;record.payload["calculatedAt"]=original["calculatedAt"];
        auto encoded=history::encodeRetentionTaskRecord(record);
        if(encoded.isEmpty())return fail(error(DbErrorCode::InvalidData,"RETENTION_PRODUCER_INPUT_INVALID"));
        receiptBytes+=quint64(encoded.size());changed.append({std::move(record),std::move(encoded)});--count;bytes-=size;++through;
        if(input.disposition==u"rejected"){
            producer.payload["state"]="interrupted";
            if(producer.payload["lastFailureCode"].toString().isEmpty())producer.payload["lastFailureCode"]=input.errorCode;
        }
    }
    if(changed.isEmpty()){
        if(!db.rollback())return R::failure(error(DbErrorCode::Unavailable,"RETENTION_ROLLBACK_FAILED"));
        return R::success(false);
    }
    // Use the original locked head: the current batch is still pending in
    // MySQL and is charged separately below using its new compact bytes.
    QElapsedTimer timer;timer.start();
    QSqlQuery receipts(db);
    if(!receipts.prepare(QStringLiteral("SELECT COUNT(*),COALESCE(SUM(OCTET_LENGTH(record_bytes)),0),"
        "COALESCE(MAX(producer_sequence),0),COALESCE(MAX(input_state='pending'),0)")+producerReceiptRange()))
        return fail(receiptSqlFailure(receipts,"RETENTION_PRODUCER_RECEIPT_BUDGET_PREPARE",timer));
    bindProducerReceiptRange(receipts,producer);
    if(!receipts.exec()||!receipts.next())
        return fail(receiptSqlFailure(receipts,"RETENTION_PRODUCER_RECEIPT_BUDGET_READ",timer));
    const auto retainedCount=receipts.value(0).toULongLong(),retainedBytes=receipts.value(1).toULongLong();
    const bool invalid=receipts.value(2).toULongLong()>producer.payload["retiredThrough"].toString().toULongLong()
        ||receipts.value(3).toInt()!=0;
    receipts.finish();
    if(invalid)return fail(error(DbErrorCode::InvalidData,"RETENTION_PRODUCER_RECEIPT_INVALID"));
    if(retainedCount+quint64(changed.size())>history::RetentionTaskBudget::ProducerReceiptRecords
        ||retainedBytes>history::RetentionTaskBudget::ProducerReceiptBytes
        ||receiptBytes>history::RetentionTaskBudget::ProducerReceiptBytes-retainedBytes)
        return fail({DbErrorCode::CapacityExceeded,{},"RETENTION_PRODUCER_RECEIPT_BUDGET",true});
    auto saved=writeProducerInputs(db,changed,true);if(!saved)return fail(saved.error());
    ++producer.rowVersion;producer.payload["retiredThrough"]=QString::number(through);
    producer.payload["pendingCount"]=QString::number(count);producer.payload["pendingBytes"]=QString::number(bytes);
    bool advanced=false;
    if(minimum&&!count&&!bytes&&producer.payload["state"]==QJsonValue("running")
        &&producer.payload["lastFailureCode"].toString().isEmpty()
        &&producer.payload["nextSequence"].toString().toULongLong()==through+1
        &&producer.payload["minimumAcceptedAt"]==rt::at(*minimum)){
        const auto empty=producerInboxEmpty(db);
        if(!empty)return fail(empty.error());
        if(!empty.value())return fail(error(DbErrorCode::InvalidData,"RETENTION_PRODUCER_COUNTER_INVALID"));
        producer.payload["protectedFrom"]=rt::at(*minimum);
        advanced=true;
    }
    auto stored=rt::store(db,producer);if(!stored)return fail(stored.error());
    const auto committed=rt::commit(db);return committed?R::success(advanced):R::failure(committed.error());
}
DbResult<QJsonObject> MySqlRetentionTaskRepository::producerState(QStringView runId)
{
    if(!m_impl->owner.verifyAccess(u"retention-producer")||!event_storage::id(runId))
        return Result::failure(error(DbErrorCode::InvalidData,"RETENTION_PRODUCER_RUN_INVALID"));
    auto head=rt::find(m_impl->db,"producer",u"calculated-history",false);
    if(!head)return Result::failure(head.error());
    if(!head.value()||head.value()->payload["runId"]!=QJsonValue(runId.toString()))
        return Result::failure(error(DbErrorCode::Conflict,"RETENTION_PRODUCER_RUN_CHANGED"));
    return Result::success(rt::json(*head.value()));
}
DbResult<bool> MySqlRetentionTaskRepository::producerAdvanceIfIdle(QStringView runId,realtime::UtcInstant minimum)
{
    return producerAdvanceImpl(runId,minimum,Advance::IdleBarrier);
}

DbResult<void> MySqlRetentionTaskRepository::producerAdvance(QStringView runId,realtime::UtcInstant minimum,bool seal)
{
    const auto result=producerAdvanceImpl(runId,minimum,seal?Advance::Seal:Advance::Normal);
    return result?DbResult<void>::success():DbResult<void>::failure(result.error());
}

DbResult<bool> MySqlRetentionTaskRepository::producerAdvanceImpl(QStringView runId,realtime::UtcInstant minimum,Advance mode)
{
    using R=DbResult<bool>;
    if(!m_impl->owner.verifyAccess(u"retention-producer"))
        return R::failure(error(DbErrorCode::InvalidData,"RETENTION_THREAD_INVALID"));
    auto &db=m_impl->db;
    if(!db.transaction())return R::failure(error(DbErrorCode::Unavailable,"RETENTION_BEGIN_FAILED"));
    const auto fail=[&](DbError e){db.rollback();return R::failure(std::move(e));};
    const bool seal=mode==Advance::Seal,idle=mode==Advance::IdleBarrier;
    history_retention::AppendGuardTiming timing(idle?"HISTORY_PRODUCER_IDLE_TIMING":"HISTORY_PRODUCER_ADVANCE_TIMING");
    auto guard=seal?history_retention::lockGuard(db):timing.acquire(db);
    if(!guard)return fail(guard.error());
    // Cleanup and takeover require the exclusive guard. Concurrent appends
    // still serialize on this producer row before touching its inputs.
    auto head=rt::find(db,"producer",u"calculated-history");
    if(!head)return fail(head.error());
    if(!head.value()||head.value()->payload["runId"]!=QJsonValue(runId.toString()))
        return fail(error(DbErrorCode::Conflict,"RETENTION_PRODUCER_RUN_CHANGED"));
    auto p=*head.value();
    const bool pending=p.payload["pendingCount"]!=QJsonValue("0")||p.payload["pendingBytes"]!=QJsonValue("0")
        ||p.payload["nextSequence"].toString().toULongLong()!=p.payload["retiredThrough"].toString().toULongLong()+1;
    if(idle){
        const auto fallback=[&]{
            if(!db.rollback())return R::failure(error(DbErrorCode::Unavailable,"RETENTION_ROLLBACK_FAILED"));
            return R::success(false);
        };
        if(pending||p.payload["state"]!=QJsonValue("running")||!p.payload["lastFailureCode"].toString().isEmpty())
            return fallback();
        // Retain the ordinary worker's independent check of the physical inbox
        // even if the head claims there are no remaining samples.
        const auto empty=producerInboxEmpty(db);
        if(!empty)return fail(empty.error());
        if(!empty.value())return fallback();
        const auto barrier=applyProducerBarrier(db,p,minimum);
        if(!barrier)return fail(barrier.error());
    }else{
        if(pending)return fail(error(DbErrorCode::Conflict,"RETENTION_PRODUCER_PENDING"));
        if(rt::before(minimum,rt::instant(p.payload["minimumAcceptedAt"])))
            return fail(error(DbErrorCode::Conflict,"RETENTION_PRODUCER_WATERMARK_REVERSED"));
        p.payload["minimumAcceptedAt"]=rt::at(minimum);
    }
    ++p.rowVersion;
    if(p.payload["state"]!=QJsonValue("interrupted")&&p.payload["state"]!=QJsonValue("archived")){
        p.payload["protectedFrom"]=rt::at(minimum);
        p.payload["state"]=seal?"sealed":"running";p.payload["unclean"]=!seal;
    }
    auto saved=rt::store(db,p);if(!saved)return fail(saved.error());
    const auto committed=rt::commit(db);
    return committed?R::success(true):R::failure(committed.error());
}
DbResult<void> MySqlRetentionTaskRepository::producerFault(QStringView runId,QString code){using R=DbResult<void>;auto &db=m_impl->db;if(!m_impl->owner.verifyAccess(u"retention-producer")||!db.transaction())return R::failure(error(DbErrorCode::Unavailable,"RETENTION_BEGIN_FAILED"));auto g=history_retention::lockGuard(db);if(!g){db.rollback();return g;}auto head=rt::find(db,"producer",u"calculated-history");if(!head||!head.value()||head.value()->payload["runId"]!=QJsonValue(runId.toString())){db.rollback();return R::failure(error(DbErrorCode::Conflict,"RETENTION_PRODUCER_RUN_CHANGED"));}auto p=*head.value();const auto minimum=rt::at({std::numeric_limits<qint64>::min(),0});if(p.payload["state"]==QJsonValue("interrupted")&&p.payload["protectedFrom"]==QJsonValue(minimum)&&!p.payload["lastFailureCode"].toString().isEmpty()){db.rollback();return R::success();}++p.rowVersion;p.payload["state"]="interrupted";p.payload["unclean"]=true;if(p.payload["lastFailureCode"].toString().isEmpty())p.payload["lastFailureCode"]=code;p.payload["protectedFrom"]=rt::at({std::numeric_limits<qint64>::min(),0});auto s=rt::store(db,p);if(!s){db.rollback();return s;}return rt::commit(db);}
DbResult<void> MySqlRetentionTaskRepository::pin(QString id,const Target &t,QString kind,QString owner,QJsonValue from,QJsonValue through){using R=DbResult<void>;Record pin{"fixedPin",id,t,1,{{"ownerKind",kind},{"ownerId",owner},{"state","active"},{"from",from},{"through",through},{"createdAt",rt::stamp()}}};if(!m_impl->owner.verifyAccess(u"retention-pin")||!history::validateRetentionTaskRecord(pin))return R::failure(error(DbErrorCode::InvalidData,"RETENTION_PIN_INVALID"));auto &db=m_impl->db;if(!db.transaction())return R::failure(error(DbErrorCode::Unavailable,"RETENTION_BEGIN_FAILED"));auto g=history_retention::lockGuard(db);if(!g){db.rollback();return g;}auto old=rt::find(db,"fixedPin",id);if(!old){db.rollback();return R::failure(old.error());}if(old.value()){const auto &p=*old.value();const bool same=history::retentionTargetKey(p.target)==history::retentionTargetKey(t)&&p.payload["ownerKind"]==QJsonValue(kind)&&p.payload["ownerId"]==QJsonValue(owner)&&p.payload["from"]==from&&p.payload["through"]==through&&p.payload["state"]==QJsonValue("active");db.rollback();return same?R::success():R::failure(error(DbErrorCode::Conflict,"RETENTION_PIN_ID_CONFLICT"));}auto s=rt::store(db,pin);if(!s){db.rollback();return s;}return rt::commit(db);}
DbResult<void> MySqlRetentionTaskRepository::releasePin(QStringView id,QStringView owner){using R=DbResult<void>;if(!m_impl->owner.verifyAccess(u"retention-pin"))return R::failure(error(DbErrorCode::InvalidData,"RETENTION_THREAD_INVALID"));auto &db=m_impl->db;if(!db.transaction())return R::failure(error(DbErrorCode::Unavailable,"RETENTION_BEGIN_FAILED"));auto g=history_retention::lockGuard(db);if(!g){db.rollback();return g;}auto old=rt::find(db,"fixedPin",id);if(!old){db.rollback();return R::failure(old.error());}if(!old.value()||old.value()->payload["ownerId"]!=QJsonValue(owner.toString())){db.rollback();return R::failure(error(DbErrorCode::PermissionDenied,"RETENTION_PIN_OWNER_MISMATCH"));}auto p=*old.value();if(p.payload["state"]==QJsonValue("released")){db.rollback();return R::success();}if(p.payload["state"]!=QJsonValue("active")){db.rollback();return R::failure(error(DbErrorCode::Conflict,"RETENTION_PIN_ARCHIVED"));}++p.rowVersion;p.payload["state"]="released";auto s=rt::store(db,p);if(!s){db.rollback();return s;}return rt::commit(db);}
