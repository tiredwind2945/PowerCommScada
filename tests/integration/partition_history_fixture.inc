// Read-only, disposable test evidence; never used by production composition.
QJsonObject publishPartitionUpdates(
    const std::vector<std::unique_ptr<PowerComm::Iec104::Iec104Server>> &sources,
    const QVector<QPair<int,PowerComm::Iec104::DataUpdate>> &updates)
{
    // requestPointUpdate returns acceptance only. Wait for each wire submission
    // receipt; one simulated peer per source permits retry of explicit queue-full
    // rejection without confusing partial multicast delivery with success.
    QEventLoop loop;QTimer timeout;timeout.setSingleShot(true);
    QDeadlineTimer deadline(2000);QHash<quint64,int> pending;QSet<int> channels;
    int completed=0,failed=0,retries=0;QString lastError;
    std::function<void(int)> send;
    send=[&](int index){
        if(deadline.hasExpired()){++failed;lastError="SOURCE_SUBMISSION_TIMEOUT";loop.quit();return;}
        const auto &update=updates[index];const auto id=sources[size_t(update.first)]->requestPointUpdate(update.second);
        if(id)pending.insert(id,index);else {++failed;lastError="SOURCE_REQUEST_REJECTED";loop.quit();}
    };
    for(const auto &update:updates)channels.insert(update.first);
    QVector<QMetaObject::Connection> connections;
    for(int channel:channels)connections.append(QObject::connect(sources[size_t(channel)].get(),
        &PowerComm::Iec104::Iec104Server::pointUpdateFinished,&loop,[&](quint64 id,const PowerComm::Error &error){
            const auto found=pending.find(id);if(found==pending.end())return;
            const auto index=*found;pending.erase(found);
            if(!error)++completed;
            else if(error.message==QStringLiteral("部分或全部提交失败：连接发送队列已满")&&!deadline.hasExpired()){
                ++retries;QTimer::singleShot(2,&loop,[&,index]{send(index);});return;
            }else {++failed;lastError=error.message;}
            if(completed+failed==updates.size())loop.quit();
        }));
    QObject::connect(&timeout,&QTimer::timeout,&loop,&QEventLoop::quit);timeout.start(2000);
    for(int i=0;i<updates.size();++i)send(i);
    if(!failed)loop.exec();
    for(const auto &connection:connections)QObject::disconnect(connection);
    return {{"updated",updates.size()},{"completed",completed},{"failed",updates.size()-completed},
        {"queueFullRetries",retries},{"error",lastError}};
}

QJsonObject partitionHistoryInventory(const persistence::mysql::MySqlProbeConfig &config,QStringView password,bool verify)
{
    QJsonObject result{{"ok",false}};
    const QString name="partition-history-inventory";
    {
        auto db=QSqlDatabase::addDatabase("QMYSQL",name);
        db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(config.databaseName);
        if(db.open(config.username,password.toString())) {
            QSqlQuery q(db);
            bool ok=q.exec("SELECT COUNT(*),COUNT(DISTINCT point_id) FROM history_samples")&&q.next();
            if(ok){result["rows"]=q.value(0).toInt();result["points"]=q.value(1).toInt();}q.finish();
            ok=ok&&q.exec("SELECT COUNT(*),COUNT(DISTINCT point_id) FROM history_event_samples")&&q.next();
            if(ok){result["eventRows"]=q.value(0).toInt();result["eventPoints"]=q.value(1).toInt();}q.finish();
            ok=ok&&q.exec("SELECT COUNT(*),SUM(history_policy IS NOT NULL) FROM logical_points WHERE revision_id='partition-history-draft'")&&q.next();
            if(ok){result["draftPoints"]=q.value(0).toInt();result["policies"]=q.value(1).toInt();}q.finish();
            if(ok&&verify){
                q.setForwardOnly(true);
                ok=q.exec("SELECT p.point_name,h.sample_bytes FROM history_samples h JOIN logical_points p ON p.revision_id=h.config_revision AND p.point_id=h.point_id ORDER BY h.point_id,h.sequence");
                int checked=0,invalid=0;
                while(ok&&q.next()) {
                    ++checked;history::HistorySample sample;bool number=false;
                    const int index=q.value(0).toString().mid(6).toInt(&number);
                    if(!number||!history::HistorySampleCodec::decode(q.value(1).toByteArray(),&sample)
                        ||sample.identity.configRevision!="partition-history-draft"||(index>=80&&sample.point.sourceTime)
                        ||sample.point.quality.validity!=realtime::Validity::Good
                        ||sample.point.quality.freshness!=realtime::Freshness::Fresh) {++invalid;continue;}
                    if(index<((qEnvironmentVariableIntValue("POWERCOMMSCADA_FORWARD_80")==1||qEnvironmentVariableIntValue("POWERCOMMSCADA_CENTRAL_HISTORY_60")==1)?59920:99920)){const auto *value=std::get_if<bool>(&sample.point.value);if(!value||*value!=(index%2!=0))++invalid;}
                    else {const auto *value=std::get_if<double>(&sample.point.value);if(!value||(*value!=11.0+index%80&&*value!=13.0+index%80))++invalid;}
                }
                result["checked"]=checked;result["invalid"]=invalid;
            }
            result["ok"]=ok;db.close();
        }
    }
    QSqlDatabase::removeDatabase(name);return result;
}
void jointDigestAccumulate(QByteArray &digest,int channel,qint64 millis,bool value)
{
    const auto bytes=QByteArray::number(channel)+'/'+QByteArray::number(millis)+'/'+(value?'1':'0');
    const auto hash=QCryptographicHash::hash(bytes,QCryptographicHash::Sha256);
    for(int i=0;i<32;++i)digest[i]=char(quint8(digest[i])^quint8(hash[i]));
}
QJsonObject partitionJointInventory(const persistence::mysql::MySqlProbeConfig &config,QStringView password,qint64 verifySinceMs=0)
{
    QJsonObject result{{"ok",false}};const QString name="partition-joint-inventory";
    {auto db=QSqlDatabase::addDatabase("QMYSQL",name);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(config.databaseName);
    if(db.open(config.username,password.toString())){QSqlQuery q(db);bool ok=true;
        for(const auto &entry:QVector<QPair<QString,QString>>{{"events","SELECT COUNT(*) FROM event_inputs"},{"uniqueEvents","SELECT COUNT(DISTINCT event_id) FROM event_inputs"},
            {"eventHistoryRows","SELECT COUNT(*) FROM history_event_samples"},{"history","SELECT COUNT(*) FROM history_samples"},{"alarmStates","SELECT COUNT(*) FROM alarm_runtime_states"},{"alarmTransitions","SELECT COUNT(*) FROM alarm_transitions"},
            {"eventHistoryLag","SELECT COALESCE(SUM(s.next_sequence-COALESCE(c.next_sequence,1)),0) FROM event_input_streams s LEFT JOIN event_consumer_checkpoints c ON c.project_id=s.project_id AND c.node_id=s.node_id AND c.stream_id=s.stream_id AND c.consumer_id='history-events-v1'"}}){
            if(!q.exec(entry.second)||!q.next()){ok=false;result["queryFailure"]=entry.first;break;}result[entry.first]=double(q.value(0).toULongLong());q.finish();}
        QJsonArray kinds;if(ok&&q.exec("SELECT JSON_UNQUOTE(JSON_EXTRACT(CONVERT(transition_json USING utf8mb4),'$.transition.kind')),COUNT(*) FROM alarm_transitions GROUP BY 1")){while(q.next())kinds.append(QJsonObject{{"kind",q.value(0).toString()},{"count",q.value(1).toInt()}});}else {ok=false;result["queryFailure"]="alarmKinds";result["queryError"]=q.lastError().text();}q.finish();result["alarmKinds"]=kinds;
        QJsonArray recent;if(ok&&q.exec("SELECT event_bytes FROM event_inputs ORDER BY stream_id DESC,sequence DESC LIMIT 100")){while(q.next())recent.append(QJsonDocument::fromJson(q.value(0).toByteArray()).object());}else {result["recentUnavailable"]=true;}result["recentEvents"]=recent;
        q.finish();
        if(ok&&verifySinceMs>0) {
            QByteArray digest(32,char(0));quint64 checked=0,jointCount=0,invalid=0;
            QHash<QString,int> eventPoints;
            ok=q.exec("SELECT point_id,point_name FROM logical_points WHERE revision_id='partition-history-draft' AND point_name LIKE 'point-0000%' LIMIT 101");
            while(ok&&q.next()){bool number=false;const int index=q.value(1).toString().mid(6).toInt(&number);if(number&&index>=0&&index<80)eventPoints.insert(q.value(0).toString(),index);}
            q.finish();ok=ok&&eventPoints.size()==80;
            q.setForwardOnly(true);
            QHash<QString,QPair<bool,quint64>> previous;QString previousStream;
            quint64 expectedEventHistory=0;QByteArray expectedHistoryDigest(32,char(0));
            auto eventDigest=[](QByteArray &out,const QString &id){const auto hash=QCryptographicHash::hash(id.toUtf8(),QCryptographicHash::Sha256);for(int i=0;i<32;++i)out[i]=char(quint8(out[i])^quint8(hash[i]));};
            ok=ok&&q.exec("SELECT event_bytes,stream_id FROM event_inputs ORDER BY stream_id,sequence");
            while(ok&&q.next()) {
                ++checked;
                integration::forward_::ForwardEvent event;
                if(!integration::forward_::EventBatchCodec::decodeEvent(QJsonDocument::fromJson(q.value(0).toByteArray()).object(),&event)
                    ||!event.pointId||!eventPoints.contains(*event.pointId)
                    ||event.effectiveConfigRevision!="partition-history-draft"||!event.sourceTime||!event.value
                    ||!std::holds_alternative<bool>(*event.value)||event.quality.validity!=realtime::Validity::Good
                    ||event.kind!=integration::forward_::ForwardEventKind::PointTransition){++invalid;continue;}
                const auto stream=q.value(1).toString();if(stream!=previousStream){previous.clear();previousStream=stream;}
                // The configured policy records a new source generation even
                // when reconnect resumes at the same boolean value.
                const auto value=qMakePair(std::get<bool>(*event.value),event.sourceGeneration);
                if(!previous.contains(*event.pointId)||previous.value(*event.pointId)!=value){++expectedEventHistory;previous[*event.pointId]=value;eventDigest(expectedHistoryDigest,event.eventId);}
                const qint64 millis=event.sourceTime->instant.seconds*1000+event.sourceTime->instant.nanos/1000000;
                if(millis>=verifySinceMs){++jointCount;jointDigestAccumulate(digest,eventPoints.value(*event.pointId),millis,std::get<bool>(*event.value));}
            }
            if(q.lastError().isValid())ok=false;q.finish();
            result["eventVerified"]=double(checked);result["eventInvalid"]=double(invalid);result["jointEvents"]=double(jointCount);result["sourceDigest"]=QString::fromLatin1(digest.toHex());
            quint64 historyChecked=0,historyInvalid=0;QByteArray actualHistoryDigest(32,char(0));
            ok=ok&&q.exec("SELECT sample_bytes FROM history_event_samples ORDER BY stream_id,sequence");
            while(ok&&q.next()) {++historyChecked;history::EventHistorySample sample;
                if(!integration::forward_::EventHistorySampleCodec::decode(q.value(0).toByteArray(),&sample)){++historyInvalid;continue;}
                eventDigest(actualHistoryDigest,sample.event.value("eventId").toString());
            }
            if(q.lastError().isValid())ok=false;q.finish();
            result["expectedEventHistory"]=double(expectedEventHistory);result["historyEventVerified"]=double(historyChecked);result["historyEventInvalid"]=double(historyInvalid);
            result["historyEventIdentitiesMatch"]=actualHistoryDigest==expectedHistoryDigest;
            quint64 transitions=0,badTransitions=0;
            ok=ok&&q.exec("SELECT transition_json FROM alarm_transitions ORDER BY ordinal");
            while(ok&&q.next()) {
                ++transitions;alarm::AlarmTransitionRecord record;
                if(!alarm::decodeAlarmTransitionRecord(q.value(0).toByteArray(),&record)
                    ||record.rule.configRevision!="partition-history-draft"
                    ||!std::holds_alternative<bool>(record.transition.point.value)
                    ||(record.transition.kind==alarm::AlarmTransitionKind::Activated&&!std::get<bool>(record.transition.point.value))
                    ||(record.transition.kind==alarm::AlarmTransitionKind::Recovered&&std::get<bool>(record.transition.point.value)))++badTransitions;
            }
            if(q.lastError().isValid())ok=false;q.finish();
            result["transitionsVerified"]=double(transitions);result["transitionsInvalid"]=double(badTransitions);
        }
        result["ok"]=ok;db.close();}}
    QSqlDatabase::removeDatabase(name);return result;
}
