    void MySqlRuntimeBundleTest::formalPartitionPublication_data(){QTest::addColumn<int>("pointCount");QTest::addColumn<bool>("pacedFeed");QTest::newRow("two-partitions")<<4<<false;QTest::newRow("two-partitions-expired-scope")<<4<<false;QTest::newRow("single-partition-5000")<<5000<<false;QTest::newRow("source-reconnect-2500")<<2500<<false;QTest::newRow("source-reconnect-100000")<<100000<<false;QTest::newRow("20000-points-80-output")<<20000<<false;QTest::newRow("100000-points-80-partitions")<<100000<<true;QTest::newRow("100000-points-80-simultaneous-gi")<<100000<<false;QTest::newRow("168744-points-79-partitions")<<168744<<true;QTest::newRow("168744-points-79-simultaneous-gi")<<168744<<false;QTest::newRow("168744-points-79-compact")<<168744<<false;QTest::newRow("168744-points-79-output")<<168744<<true;QTest::newRow("200000-points-80-simultaneous-gi")<<200000<<false;QTest::newRow("200000-points-80-compact")<<200000<<false;QTest::newRow("200000-points-80-compact-output")<<200000<<false;}
    void MySqlRuntimeBundleTest::formalPartitionPublication(){
        QFETCH(int,pointCount);QFETCH(bool,pacedFeed);
        using formal_restart_timing::record;
        record("formal_begin", {{"points",pointCount}});
        const bool sourceReconnect=QString::fromLatin1(QTest::currentDataTag()).startsWith("source-reconnect-");
        const bool extended=QString::fromLatin1(QTest::currentDataTag())=="single-partition-5000";
        const bool compact=extended||QString::fromLatin1(QTest::currentDataTag()).contains("-compact");
        if(extended&&qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_EXTENDED_FORMAL_POINTS")==100000)pointCount=100000;
        const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        if(!database.startsWith("powercommscada_runtime_bundle_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Requires disposable MySQL");
        const int channelCount=extended?1:pointCount<=2500?2:pointCount==168744?79:80;const QString suffix=QString::number(pointCount)+(pacedFeed?"-paced":"-gi");
        const bool output = QString::fromLatin1(QTest::currentDataTag()).endsWith("-output");
        const bool mixed = pointCount == 20000 || pointCount == 168744 || pointCount == 200000;
        const int singlePerChannel = pointCount == 20000 ? 125 : pointCount == 200000 ? 1250 : 1246;
        const int pointsPerChannel = output ? pointCount / channelCount : 0;
        const int readyTimeout = output ? 720000 : pointCount >= 100000 ? 240000 : 120000;
        const auto analog = [mixed, channelCount, singlePerChannel](int i) { return mixed && i / channelCount >= singlePerChannel; };
        const auto address = [&, channelCount](int i) { return analog(i) ? 0x4001 + i / channelCount - singlePerChannel : i / channelCount + 1; };
        const auto analogValue = [](int i) { return float(10 + i % 100); };
        const QString pid="formal-"+suffix,rid="formal-revision-"+suffix,node="formal-node-"+suffix,uid="formal-publisher-"+suffix;
        MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
        auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=config;options.actor="formal-bundle-test";options.backupConfirmed=true;
        const auto migrated=MySqlMigrationRunner::apply(options,{},migrations.value());QVERIFY2(migrated,qPrintable(migrated?QString{}:migrated.error().diagnosticCode));record("disposable_schema_ready");
        auto projects=MySqlProjectRepository::connect(config,{});auto revisions=MySqlProjectRevisionRepository::connect(config,{});auto channels=MySqlChannelRepository::connect(config,{});auto points=MySqlLogicalPointRepository::connect(config,{});QVERIFY(projects&&revisions&&channels&&points);
        project::Project p;p.projectId=pid;p.name=pid;p.status=project::ProjectStatus::PendingActivation;QVERIFY(projects.value()->create(p));
        project::ProjectRevision revision;revision.projectId=pid;revision.revisionId=rid;QVERIFY(revisions.value()->createDraft(revision,1,0));quint64 version=1;
        std::vector<std::unique_ptr<PowerComm::Iec104::Iec104Server>> devices;
        QVector<quint16> devicePorts;
        int giCompleted=0,giPoints=0,giFailures=0;
        const auto giSummary=qScopeGuard([&]{qInfo()<<"Source GI totals"<<giCompleted<<giPoints<<"failed"<<giFailures;});
        for(int i=0;i<channelCount;++i){QTcpServer probe;QVERIFY(probe.listen(QHostAddress::LocalHost,0));const auto port=probe.serverPort();probe.close();auto device=std::make_unique<PowerComm::Iec104::Iec104Server>();connect(device.get(),&PowerComm::Iec104::Iec104Server::interrogationEvent,this,[&](const PowerComm::Iec104::ServerInterrogationEvent &e){
            using Stage=PowerComm::Iec104::InterrogationStage;
            if(e.stage==Stage::Submitted){++giCompleted;giPoints+=e.pointCount;
                if(giCompleted%channelCount==0 || giCompleted%channelCount==1)
                    record("source_gi_submitted",{{"totalGis",giCompleted},{"totalPoints",giPoints}});
            }
            if(e.stage==Stage::Rejected||e.stage==Stage::TimedOut||e.stage==Stage::Aborted)++giFailures;
        });for(int point=i;point<pointCount;point+=channelCount)device->setPointValue(address(point),analog(point)?2:1,(point%2)==0,analogValue(point));device->start("127.0.0.1",port,1);QTRY_VERIFY_WITH_TIMEOUT(device->isRunning(),5000);devicePorts.append(port);devices.push_back(std::move(device));}
        for(int i=0;i<channelCount;++i){project::Channel c;c.projectId=pid;c.revisionId=rid;c.channelId=QString("channel-%1").arg(i);c.nodeId=node;c.protocolId="iec104";c.enabled=true;project::Iec104ClientSettings settings;settings.remoteAddress="127.0.0.1";settings.port=devicePorts[i];settings.reconnectIntervalMs=10000;c.iec104Client=settings;QVERIFY(channels.value()->createInDraft(c,version++));}
        for(int base=0;base<pointCount;base+=500){QVector<project::LogicalPoint> rows;for(int i=base;i<std::min(base+500,pointCount);++i){project::LogicalPoint point;point.projectId=pid;point.revisionId=rid;point.pointId=QString("point-%1").arg(i,6,10,QChar('0'));point.name=point.pointId;if(analog(i))point.type=project::LogicalPointType::Analog;point.iec104Inputs={{QString("binding-%1").arg(i),QString("channel-%1").arg(i%channelCount),quint32(address(i)),quint8(analog(i)?13:1),true}};rows.append(point);}const auto saved=points.value()->createBatchInDraft(rows,version);QVERIFY(saved);version=saved.value();}
        record("source_and_input_seed_ready");
        quint16 outputPort=0;
        if(output){
            QTcpServer probe;QVERIFY(probe.listen(QHostAddress::LocalHost,0));outputPort=probe.serverPort();probe.close();
            project::ForwardingConfiguration forwardingConfig;forwardingConfig.projectId=pid;
            project::ForwardingDestination destination;destination.destinationId="receiver";destination.name="Receiver";destination.nodeId=node;
            destination.enabled=true;destination.protocol=project::ForwardingProtocol::Iec104Server;
            destination.qualityLossPolicy=project::ForwardingQualityLossPolicy::AllowWithDiagnostic;
            project::ForwardingIec104ServerSettings settings;settings.listenAddress="127.0.0.1";settings.port=outputPort;destination.iec104Server=settings;
            forwardingConfig.destinations.append(destination);
            for(int c=0;c<channelCount;++c){
                const auto channel=QString("channel-%1").arg(c);
                forwardingConfig.iec104Ranges.append({QString("yx-%1").arg(c),"receiver",channel,1,1,quint32(singlePerChannel),quint32(c*pointsPerChannel+1),1,true});
                forwardingConfig.iec104Ranges.append({QString("yc-%1").arg(c),"receiver",channel,13,0x4001,quint32(0x4001+pointsPerChannel-singlePerChannel-1),quint32(c*pointsPerChannel+singlePerChannel+1),13,true});
            }
            project::ForwardingConfigurationRecord record;record.projectId=pid;record.revisionId=rid;
            record.configurationJson=project::encodeForwardingConfiguration(forwardingConfig);QVERIFY(!record.configurationJson.isEmpty());
            auto forwarding=MySqlForwardingRepository::connect(config,{});QVERIFY(forwarding);
            auto saved=forwarding.value()->saveDraft(record,0,version,u"formal-output-save",u"test-publisher",[]{return true;});
            QVERIFY2(saved,qPrintable(saved?QString{}:saved.error().diagnosticCode));version=saved.value().revisionRowVersion;
        }
        {
            // Persisted bundle is loaded later through production repositories.
            // Do not retain the additional large preparation result throughout
            // the test's independent dispatch and recovery phases.
            const auto artifact=revisions.value()->prepareRuntimeBundle(rid,version,node,0,nullptr,compact?200000:4096);
            QVERIFY2(artifact,qPrintable(artifact?QString{}:artifact.error().diagnosticCode));
            if(extended){QCOMPARE(artifact.value().bundle.manifest.schemaVersion,2);QCOMPARE(artifact.value().plan.partitions.size(),1);}
        }
        record("artifact_ready");
        auto db=QSqlDatabase::addDatabase("QMYSQL","formal-authority-"+suffix);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(database);db.setUserName("root");QVERIFY(db.open());QString token;auto publisher=installPublisher(db,pid,uid,&token);QVERIFY(publisher.succeeded());
        app::AppConfig::IdentitySettings identitySettings;identitySettings.enabled=true;identitySettings.mysql.host=config.host;identitySettings.mysql.port=config.port;identitySettings.mysql.databaseName=database;identitySettings.mysql.username="root";identitySettings.mysql.allowEmptyPassword=true;
        qputenv("POWERCOMMSCADA_FORMAL_TEST_PEPPER",QByteArray(32,'p'));
        const auto clearPepper=qScopeGuard([]{qunsetenv("POWERCOMMSCADA_FORMAL_TEST_PEPPER");});
        identitySettings.passwordPepperSecretRefs.insert("identity.password.pepper.v1","env:POWERCOMMSCADA_FORMAL_TEST_PEPPER");
        auto secrets=std::make_shared<app::EnvironmentSecretProvider>();QString error;
        auto auth=app::createMySqlAuthenticationWorker(identitySettings,secrets,&error);QVERIFY2(auth,qPrintable(error));QVERIFY2(auth->start(&error),qPrintable(error));
        const auto authStop=qScopeGuard([&]{auth->stop();});
        auto scope=std::make_shared<app::ScopeRuntime>(identitySettings,secrets);scope->setAuthorizationLeaseProof(auth->authorizationLeaseProof());QVERIFY2(scope->start(&error),qPrintable(error));scope->allowStartup();
        QTemporaryDir directory;QVERIFY(directory.isValid());
        for(const auto &name:{QString("localhost"),QString("client")}){QProcess cert;cert.setWorkingDirectory(directory.path());cert.start("openssl",{"req","-x509","-newkey","rsa:2048","-nodes","-days","1","-keyout",name+".key","-out",name+".crt","-subj","/CN="+name,"-addext","subjectAltName=DNS:localhost"});QVERIFY(cert.waitForFinished(10000));QCOMPARE(cert.exitCode(),0);}
        const auto fingerprint=QCryptographicHash::hash(QSslCertificate::fromPath(directory.filePath("client.crt")).first().toDer(),QCryptographicHash::Sha256).toHex();
        auto trustRepo=MySqlForwardNodeTrustRepository::connect(config,{});QVERIFY(trustRepo);
        identity::ForwardNodeTrustService trustService(*trustRepo.value(),[]{return std::make_shared<int>(1);},[]{return true;});
        identity::ForwardNodeMutation mutation;mutation.actorId=uid;mutation.desired.nodeId=node;mutation.desired.machineIdentityId=("formal-machine-"+suffix);mutation.desired.certificateSha256=QString::fromLatin1(fingerprint);mutation.desired.grants={{pid,true,0}};
        const auto registered=trustService.replace(mutation);QVERIFY2(registered,qPrintable(registered?QString{}:registered.error().diagnosticCode));mutation.expectedRowVersion=registered.value().rowVersion;mutation.desired.enabled=mutation.desired.managed=true;QVERIFY(trustService.replace(mutation));
        app::AppConfig::ForwardIngressSettings ingressSettings;ingressSettings.enabled=true;ingressSettings.port=0;ingressSettings.nodeTrustMode="database_v1";ingressSettings.partitionedPublication=true;ingressSettings.serverCertificatePath=directory.filePath("localhost.crt");ingressSettings.serverPrivateKeyPath=directory.filePath("localhost.key");ingressSettings.caCertificatePath=directory.filePath("client.crt");ingressSettings.registrations={{fingerprint,node,("formal-machine-"+suffix),{pid}}};
        auto trust=app::createMySqlForwardNodeTrustRuntime(identitySettings,secrets,ingressSettings.registrations,auth->authorizationLeaseProof());QVERIFY(trust);QVERIFY2(trust->start(&error),qPrintable(error));
        using Budget=PowerComm::ForwardWire::RuntimeBundleBudget;auto budget=std::make_shared<Budget>(Budget::MaximumBytes);
        auto worker=app::createMySqlPublicationPreparationWorker(identitySettings,secrets,{pid},&error,budget);QVERIFY(worker);QVERIFY2(worker->start(&error),qPrintable(error));
        app::ForwardIngress ingress;QVERIFY(ingress.setNodeTrustGuardFactory([trust](QStringView n){return trust->guard(n);}));
        // Match Application's production partition transport budget for this
        // one-node fixture, including when a legacy plan is being restored.
        const auto frameBudget=integration::forward_::SharedPartitionFrameBudget::extendedSnapshots(1);
        if(sourceReconnect)ingress.setPartitionAlarmBoundary([](QStringView,const realtime::PointPartitionSnapshot &){QThread::msleep(250);return true;});
        if(sourceReconnect)QVERIFY(ingress.setPartitionHistoryFactory([](const auto &)->std::optional<integration::forward_::PartitionFrameReceiver::DeltaConsumer>{
            return integration::forward_::PartitionFrameReceiver::DeltaConsumer{[](QStringView,const realtime::PointPartitionBatch &){QThread::msleep(20);return true;}};
        }));
        const auto factory=app::createMySqlPublicationTaskRepositoryFactory(identitySettings,secrets);
        QVERIFY(ingress.configurePartitionRuntime([factory]{QString error;return factory(&error);},budget,[scope](QStringView p,QStringView,QStringView r){return scope->guardCommittedRevision(p,r);},frameBudget));
        connect(&ingress,&app::ForwardIngress::isolatedCommittedPartitionRouteLoaded,this,[](const QString &id,bool installed){qInfo()<<"Committed route loaded"<<id<<installed;});
        connect(scope.get(),&app::ScopeRuntime::refreshed,this,[scope,pid](const QString &,bool ready){qInfo()<<"Scope refreshed"<<ready<<scope->installation(pid);});
        QSet<QString> supported{"runtimeBundleV1","partitionedPointStreamV1","configEmptyStateV1"};if(compact)supported.insert("pointSnapshotCompactV2");
        QVERIFY(ingress.setSupportedOptionalCapabilities(supported));
        QVERIFY2(ingress.start(ingressSettings,{},&error),qPrintable(error));
        app::PublicationDispatchService dispatch(*auth,*worker,ingress);connect(&dispatch,&app::PublicationDispatchService::aboutToActivate,this,[scope](const QString &p){scope->closeProject(p);});
        app::PublicationBatchService service(*auth,dispatch,ingress,scope,app::createMySqlPublicationBatchRepositoryFactory(identitySettings,secrets,budget));
        auto initialized=service.initialize();QTRY_VERIFY_WITH_TIMEOUT(initialized.isFinished(),10000);QVERIFY(initialized.result());
        const auto forwardExecutable=qEnvironmentVariable("POWERCOMMSCADA_TEST_FORWARD_EXECUTABLE",QStringLiteral(FORWARDER_TEST_EXECUTABLE));
        QProcess forward;QByteArray forwardDiagnostics;
        auto forwardEnvironment=QProcessEnvironment::systemEnvironment();
        forwardEnvironment.insert("POWERCOMMSCADA_TEST_TRACE_ACTIVATION_STOP","1");
        forward.setProcessEnvironment(forwardEnvironment);
        const auto readForwardDiagnostics=[&]{forwardDiagnostics+=forward.readAllStandardError();return QString::fromUtf8(forwardDiagnostics).right(12000);};
        // Keep the child's stderr pipe drained even while the ready predicate
        // is waiting; a full pipe otherwise stalls the process under test.
        const auto diagnosticConnection=connect(&forward,&QProcess::readyReadStandardError,this,[&]{forwardDiagnostics+=forward.readAllStandardError();});
        const auto forwardSummary=qScopeGuard([&]{
            readForwardDiagnostics();
            disconnect(diagnosticConnection);
            qInfo()<<"Forward diagnostic counts"<<"timeouts"<<forwardDiagnostics.count("PARTITION_SENDER_TIMEOUT")
                <<"senderResync"<<forwardDiagnostics.count("PARTITION_SENDER_RESYNC")
                <<"journalRejected"<<forwardDiagnostics.count("PARTITION_JOURNAL_REJECTED");
            int examples=0;
            for(const auto &line:forwardDiagnostics.split('\n'))
                if(line.startsWith("FORWARD_PARTITION_INPUT_READY "))qInfo().noquote()<<line;
                else if(examples<8&&(line.startsWith("PARTITION_SENDER_TIMEOUT")||line.startsWith("PARTITION_JOURNAL_REJECTED")
                                     ||line.startsWith("PARTITION_SENDER_RESYNC")||line.startsWith("PARTITION_SENDER_ACK_MISMATCH")))
                    {qInfo().noquote()<<line;++examples;}
        });
        const auto inputDeliveryComplete=[&]{
            readForwardDiagnostics();
            for(const auto &line:forwardDiagnostics.split('\n')){
                const QByteArray prefix="FORWARD_PARTITION_INPUT_READY ";if(!line.startsWith(prefix))continue;
                const auto status=QJsonDocument::fromJson(line.mid(prefix.size())).object();
                if(status["latestInputPoints"].toInt()!=pointCount||status["missingInputPoints"].toInt()!=0)continue;
                const auto expectedStoreSequence=QString::number(qint64(pointCount)*(output?2:1));
                if(!pacedFeed&&(status["receivedProtocolEvents"].toString()!=QString::number(pointCount)
                    ||status["storeSequence"].toString()!=expectedStoreSequence
                    ||status["observedStoreSequence"].toString()!=expectedStoreSequence
                    ||status["inputDeferredEvents"]!=status["inputRetriedEvents"]))continue;
                if(status["inputPendingEvents"].toInt()!=0||status["runtimeQueueFullErrors"].toString()!="0"
                    ||status["inputDiscardedEvents"].toString()!="0"||status["inputOverflows"].toString()!="0")continue;
                qInfo().noquote()<<"Verified Forward input delivery"<<QJsonDocument(status).toJson(QJsonDocument::Compact);return true;
            }return false;
        };
        const auto stopForward=qScopeGuard([&]{forward.terminate();if(!forward.waitForFinished(5000)){forward.kill();forward.waitForFinished();}service.stop();dispatch.stop();ingress.stop();worker->stop();trust->stop();scope->stop();});
        const QStringList arguments{"--managed-snapshot",directory.filePath("applied.json"),"--managed-node-id",node,"--managed-authority-id","formal-test","--managed-machine-id",("formal-machine-"+suffix),"--scada-host","127.0.0.1","--scada-port",QString::number(ingress.listeningPort()),"--scada-peer-name","localhost","--scada-client-cert",directory.filePath("client.crt"),"--scada-client-key",directory.filePath("client.key"),"--scada-ca",directory.filePath("localhost.crt"),"--allow-first-activation"};
        forward.start(forwardExecutable,arguments);QVERIFY(forward.waitForStarted(5000));
        QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(node),15000);
        auto source=service.sources(pid,rid,token);QTRY_VERIFY_WITH_TIMEOUT(source.isFinished(),60000);QVERIFY2(source.result(),qPrintable(source.result()?QString{}:source.result().error().diagnosticCode));
        project::PublicationBatchCreate request;request.projectId=pid;request.revisionId=rid;request.batchId="formal-batch-"+suffix;request.operationId="formal-create-"+suffix;request.expectedRevisionRowVersion=version;request.expectedProjectRowVersion=source.result().value()["projectRowVersion"].toString().toULongLong();request.nodes={{node,1}};
        auto created=service.create(request,token);QTRY_VERIFY_WITH_TIMEOUT(created.isFinished(),60000);QVERIFY2(created.result(),qPrintable(created.result()?QString{}:created.result().error().diagnosticCode));
        QCOMPARE(created.result().value().nodes[0].inputCount,quint64(pointCount));QVERIFY(!scope->isOpen(pid));
        {
            // Verify the migrated SQL constraint itself, without changing the
            // committed batch: 200000 is admitted, 200001 is rejected.
            QVERIFY(db.transaction());QSqlQuery limit(db);
            QVERIFY(limit.prepare("UPDATE project_publication_batch_nodes SET partition_input_count=? WHERE batch_id=? AND node_id=?"));
            limit.addBindValue(199999);limit.addBindValue(request.batchId);limit.addBindValue(node);
            QVERIFY2(limit.exec(),qPrintable(limit.lastError().text()));
            limit.bindValue(0,200000);QVERIFY2(limit.exec(),qPrintable(limit.lastError().text()));QCOMPARE(limit.numRowsAffected(),qint64(1));
            limit.bindValue(0,200001);QVERIFY(!limit.exec());QVERIFY(db.rollback());
        }
        auto duplicate=service.create(request,token);QTRY_VERIFY_WITH_TIMEOUT(duplicate.isFinished(),10000);QVERIFY(duplicate.result());QCOMPARE(project::publicationBatchJson(duplicate.result().value()),project::publicationBatchJson(created.result().value()));
        const bool expireScope=QByteArray(QTest::currentDataTag())=="two-partitions-expired-scope";
        if(expireScope){
            // Advance only this disposable fixture's plan clock after the node
            // applies, without sleeping for the real five-minute lifetime.
            QSqlQuery trigger(db);
            QVERIFY2(trigger.exec("CREATE TRIGGER formal_expire_scope AFTER UPDATE ON project_publication_tasks FOR EACH ROW "
                "UPDATE project_scope_plans SET plan_json=IF(NEW.task_status='node_applied_pending_commit',"
                "JSON_SET(CONVERT(plan_json USING utf8mb4),'$.createdAt','2020-01-01T00:00:00.000Z','$.expiresAt','2020-01-01T00:05:00.000Z'),plan_json),"
                "created_at=IF(NEW.task_status='node_applied_pending_commit','2020-01-01 00:00:00',created_at),"
                "expires_at=IF(NEW.task_status='node_applied_pending_commit','2020-01-01 00:05:00',expires_at) "
                "WHERE publication_id=NEW.publication_id"),qPrintable(trigger.lastError().text()));
        }
        project::PublicationBatchCommand command{pid,request.batchId,"formal-start-"+suffix,{}, {},created.result().value().rowVersion,{}};
        record("initial_publication_start");
        auto started=service.start(command,token,true);QTRY_VERIFY_WITH_TIMEOUT(started.isFinished(),10000);QVERIFY2(started.result(),qPrintable(started.result()?QString{}:started.result().error().diagnosticCode));
        // Deliberate bounded fresh observations after the simultaneous GI burst.
        // This proves total model/partition capacity, not an unbounded GI-rate SLA.
        int feedIndex=0;QTimer feed;feed.setInterval(50);
        connect(&feed,&QTimer::timeout,this,[&]{
            if(feedIndex>=pointCount||!ingress.partitionedPointStore(node,pid)||!ingress.activeSession(node))return;
            const auto session=ingress.activeSession(node);if(session->reportedActualRevision()!=rid)return;
            for(int count=0;count<160&&feedIndex<pointCount;++count,++feedIndex)
                devices[feedIndex%channelCount]->setPointValue(address(feedIndex),analog(feedIndex)?2:1,feedIndex%2==0,analogValue(feedIndex),0,true);
        });if(pacedFeed)feed.start();
        auto batches=MySqlPublicationBatchRepository::connect(config,{},budget);QVERIFY(batches);std::optional<project::PublicationBatch> current;QString previous;QElapsedTimer timer;timer.start();qint64 lastLog=0;bool confirmedInputOverflow=false;
        const auto ready=[&]{auto result=batches.value()->find(pid,request.batchId);if(!result||!result.value())return false;current=*result.value();if(timer.elapsed()-lastLog>10000){lastLog=timer.elapsed();if(auto diagnostic=ingress.partitionedPointStore(node,pid)){const auto status=diagnostic->status();qInfo()<<"Partition status"<<status.current<<status.stale<<status.missing<<status.points<<status.applied<<status.rejected<<"session"<<bool(ingress.activeSession(node));}qInfo()<<"Source GI progress"<<giCompleted<<giPoints<<giFailures;qInfo()<<"Formal waiting"<<project::publicationTaskStatusName(current->nodes[0].task.status)<<"scope"<<scope->installation(pid)<<"guard"<<bool(scope->guardCommittedRevision(pid,rid))<<"routes"<<ingress.partitionStats().routes<<"missing"<<ingress.partitionStats().unloadedRoutes<<"forward"<<forward.state()<<readForwardDiagnostics();}
        if(previous!=current->status){record("initial_publication_state",{{"state",current->status}});previous=current->status;qInfo()<<"Formal publication"<<pointCount<<previous<<timer.elapsed();}
        static const QRegularExpression overflowTrace(QStringLiteral("FORWARD_TEST_RUNTIME_ERROR[^\\n]*overflows\\s+([1-9][0-9]*)"));
        if(pointCount>=100000&&forwardDiagnostics.contains("BUNDLE_RUNTIME_STATE 6")&&overflowTrace.match(QString::fromUtf8(forwardDiagnostics)).hasMatch()){
            confirmedInputOverflow=true;qWarning()<<"Confirmed input queue overflow and stopped runtime; test exits before center task reaches its terminal state";return true;}
        const int resyncLimit=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_STOP_AFTER_RESYNCS");
        if(resyncLimit>0&&forwardDiagnostics.count("PARTITION_SENDER_RESYNC")>=resyncLimit){
            qWarning()<<"Diagnostic run stopped after repeated sender resynchronizations";return true;}
        if(current->status==u"blocked"){qWarning()<<QString::fromUtf8(forward.readAllStandardError()).right(24000);return true;}return service.runtimeReady(*current);};
        QTRY_VERIFY_WITH_TIMEOUT(ready(),readyTimeout);
        QVERIFY2(!confirmedInputOverflow,"Input queue overflow stopped Forward before publication became ready");
        QCOMPARE(current->status,QString("ready"));QVERIFY(scope->isOpen(pid));
        if(expireScope){QSqlQuery receipt(db);QVERIFY(receipt.exec("SELECT COUNT(*) FROM project_scope_operations WHERE JSON_UNQUOTE(JSON_EXTRACT(CONVERT(receipt_json USING utf8mb4),'$.kind'))='plan.renewed' AND project_id='formal-4-gi'"));QVERIFY(receipt.next());QCOMPARE(receipt.value(0).toInt(),1);}
        const auto store=ingress.partitionedPointStore(node,pid);QVERIFY(store);const auto evidence=store->captureReadiness();QVERIFY(evidence.allReady());QCOMPARE(evidence.partitions.size(),channelCount);QCOMPARE(store->status().points,pointCount);
        const auto valuesMatch=[&](const auto &data){
            for(int base=0;base<pointCount;base+=288){QVector<QString> ids;for(int i=base;i<std::min(base+288,pointCount);++i)ids.append(QString("point-%1").arg(i,6,10,QChar('0')));
                const auto read=data->read(ids);if(!read||read->points.size()!=ids.size())return false;
                for(int i=0;i<ids.size();++i){const auto &point=read->points[i];if(point.pointId!=ids[i]||!point.value||point.value->sourceTime)return false;
                    if(analog(base+i)){if(!std::holds_alternative<double>(point.value->value)||std::get<double>(point.value->value)!=analogValue(base+i))return false;}
                    else if(!std::holds_alternative<bool>(point.value->value)||std::get<bool>(point.value->value)!=((base+i)%2==0))return false;}
            }return true;
        };QVERIFY(valuesMatch(store));QVERIFY(inputDeliveryComplete());QCOMPARE(giFailures,0);QCOMPARE(giCompleted,channelCount);QCOMPARE(giPoints,pointCount);
        std::optional<FormalMixed104Receiver> receiver;
        const auto completeOutputGi=[&]{
            QElapsedTimer deadline;deadline.start();int rejected=0;
            while(deadline.elapsed()<720000){
                if(!receiver->beginGi() || !QTest::qWaitFor([&]{return receiver->finished();},180000))return false;
                if(receiver->passed()){qInfo()<<"Output GI completed after negative confirmations"<<rejected;return true;}
                // Only explicit negative ACT_CON without any data can be retried.
                // A successful partial GI, a timeout, duplicates or bad data fail.
                if(!receiver->negativeConfirmation())return false;
                ++rejected;QTest::qWait(250);
            }
            return false;
        };
        if(output){receiver.emplace(channelCount,singlePerChannel,pointsPerChannel-singlePerChannel);receiver->connectTo(outputPort);QTRY_VERIFY_WITH_TIMEOUT(receiver->isConnected(),15000);
            QVERIFY2(completeOutputGi(),qPrintable(receiver->diagnostic()));}
        if(extended){
            const auto firstValue=[&](bool expected){const auto value=store->read({QStringLiteral("point-000000")});
                return value&&value->points.first().value&&std::holds_alternative<bool>(value->points.first().value->value)
                    &&std::get<bool>(value->points.first().value->value)==expected;};
            devices[0]->setPointValue(1,1,false,0,0,true);QTRY_VERIFY_WITH_TIMEOUT(firstValue(false),10000);
            devices[0]->setPointValue(1,1,true,0,0,true);QTRY_VERIFY_WITH_TIMEOUT(firstValue(true),10000);
        }
        const auto state=projects.value()->findById(pid);QVERIFY(state&&state.value());QCOMPARE(state.value()->activeRevisionId,rid);
        const auto savedTask=current->nodes[0].task;QCOMPARE(savedTask.status,project::PublicationTaskStatus::Completed);
        qInfo()<<"Formal MySQL + Forward process + TLS all partitions ready"<<pointCount<<channelCount<<timer.elapsed();
        if(sourceReconnect){
            QTimer changes;changes.setInterval(1000);int cycle=0;bool excluded=false;
            connect(&changes,&QTimer::timeout,this,[&]{++cycle;for(int i=excluded?1:0;i<channelCount;++i)devices[i]->setPointValue(1,1,(cycle+i)%2==0,0,0,true);});
            changes.start();QTest::qWait(3000);excluded=true;
            devices[0]->stop();QTest::qWait(3000);QVERIFY(!scope->isOpen(pid));
            devices[0]->start("127.0.0.1",devicePorts[0],1);QTest::qWait(6000);excluded=false;
            QTRY_VERIFY_WITH_TIMEOUT(ready(),60000);
            QCOMPARE(store->captureReadiness().sessionEpoch,evidence.sessionEpoch);
            QCOMPARE(store->status().current,channelCount);
            qInfo()<<"Source reconnect restored the same authenticated publication session";
            return;
        }
        // A missing partition invalidates user reads synchronously, before the
        // service timer or a new SQL receipt can run.
        const auto committedGuard=scope->guardCommittedRevision(pid,rid);QVERIFY(committedGuard);
        const auto beforeResync=store->read({QString("point-000000")});QVERIFY(beforeResync);
        auto resyncSnapshot=*beforeResync->points.first().view.materializeSnapshot();
        const auto resyncCursor=beforeResync->points.first().cursor;
        QSignalSpy freshnessInvalidated(scope.get(),&app::ScopeRuntime::invalidated);
        QVERIFY(store->resynchronize(resyncCursor));QVERIFY(!scope->isOpen(pid));QVERIFY(!service.runtimeReady(*current));
        emit ingress.pointPartitionChanged(node,pid);
        QTest::qWait(300);QVERIFY(committedGuard([]{}));QCOMPARE(freshnessInvalidated.size(),1);
        if(pointCount==4){
            resyncSnapshot.identity.streamId="fresh-authenticated-stream";resyncSnapshot.snapshotId="fresh-snapshot";resyncSnapshot.nextSequence=1;
            const auto fresh=*store->cursor(resyncCursor.partitionId);
            QVERIFY(store->installSnapshot(fresh,resyncSnapshot));QVERIFY(!scope->isOpen(pid));
            QVERIFY(store->completeSynchronization(fresh,{resyncSnapshot.identity.streamId,resyncSnapshot.snapshotId,1}));
            emit ingress.pointPartitionChanged(node,pid);
            QVERIFY(scope->isOpen(pid));QVERIFY(service.runtimeReady(*current));QVERIFY(committedGuard([]{}));
            QVERIFY(!store->validateReadiness(evidence));
        }
        auto tasks=MySqlPublicationTaskRepository::connect(config,{});QVERIFY(tasks);auto taskAfter=tasks.value()->find(savedTask.publicationId);QVERIFY(taskAfter&&taskAfter.value());QCOMPARE(taskAfter.value()->status,project::PublicationTaskStatus::Completed);
        auto startup=tasks.value()->activeRevisionsForPartitionRuntime({pid});QVERIFY(startup);QCOMPARE(startup.value().value(pid),rid);const auto startupTasks=tasks.value()->committedPartitionTasks({pid});QVERIFY(startupTasks);QCOMPARE(startupTasks.value().size(),1);
        QVERIFY(!tasks.value()->activeRevisions({pid}));
        if(pointCount==4){
            const auto dispatched=dispatch.metrics().accepted;
            project::PublicationBatchCommand check{pid,request.batchId,"formal-recheck-"+suffix,{}, {},current->rowVersion,{}};
            auto checked=service.start(check,token,false);QTRY_VERIFY_WITH_TIMEOUT(checked.isFinished(),10000);QVERIFY(checked.result());
            QTRY_VERIFY_WITH_TIMEOUT(ready(),15000);QCOMPARE(current->status,QString("ready"));QCOMPARE(dispatch.metrics().accepted,dispatched);
            QVERIFY(!ingress.partitionedPointStore(node,pid)->validateReadiness(evidence));
        }

        // Restart the production components and the actual Forward process.
        // SQL completion is durable, but all previous session proofs are stale.
        const auto dispatchCount=dispatch.metrics().accepted;
        auto priorEvidence=evidence;
        const bool compareModes=output && !formal_restart_timing::path().isEmpty()
            && qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_RESTART_MATRIX")==1;
        const int rounds=compareModes ? 2 : 1;
        for(int round=0;round<rounds;++round) {
            const int previousGis=giCompleted,previousPoints=giPoints;
            if(compareModes){forwardEnvironment.insert("POWERCOMM_IEC104_BATCH_OUTPUT",QString::number(round));forward.setProcessEnvironment(forwardEnvironment);}
            const auto roundMode=forwardEnvironment.value("POWERCOMM_IEC104_BATCH_OUTPUT","0").toInt();
            record("joint_restart_shutdown_begin",{{"round",round+1},{"batchOutput",roundMode}});
            const auto fixedPort=ingress.listeningPort();if(output)receiver->disconnect();service.stop();dispatch.stop();forward.terminate();QVERIFY(forward.waitForFinished(10000));
            if(pointCount==4){readForwardDiagnostics();QVERIFY(forwardDiagnostics.contains("FORWARD_PROCESS_STOP_REQUESTED"));
                QVERIFY(forwardDiagnostics.contains("FORWARD_TEST_STOP service_destructor"));}
            ingress.stop();worker->stop();scope->stop();feedIndex=0;forwardDiagnostics.clear();record("joint_restart_shutdown_done");
            QVERIFY2(worker->start(&error),qPrintable(error));QCOMPARE(worker->startupPartitionTasks().size(),1);
            app::PublicationBatchService recovered(*auth,dispatch,ingress,scope,app::createMySqlPublicationBatchRepositoryFactory(identitySettings,secrets,budget));
            auto recovery=recovered.initialize();QTRY_VERIFY_WITH_TIMEOUT(recovery.isFinished(),10000);QVERIFY(recovery.result());
            QVERIFY2(scope->start(&error),qPrintable(error));scope->setPartitionReadiness(pid,rid,{});scope->allowStartup();QVERIFY(!scope->isOpen(pid));
            QVERIFY(ingress.configurePartitionRuntime([factory]{QString why;return factory(&why);},budget,[scope](QStringView p,QStringView,QStringView r){return scope->guardCommittedRevision(p,r);},frameBudget));
            QVERIFY(ingress.setPartitionStartupTasks(worker->startupPartitionTasks()));ingressSettings.port=fixedPort;
            QVERIFY2(ingress.start(ingressSettings,worker->startupActiveRevisions(),&error),qPrintable(error));dispatch.resume();
            record("forward_restart_spawn",{{"round",round+1},{"batchOutput",roundMode}});
            forward.start(forwardExecutable,arguments);QVERIFY(forward.waitForStarted(5000));
            record("forward_restart_spawned");
            auto pending=batches.value()->find(pid,request.batchId);QVERIFY(pending&&pending.value());QCOMPARE(pending.value()->status,QString("committed_waiting_ready"));
            project::PublicationBatchCommand resume{pid,request.batchId,"formal-resume-"+suffix+(round?QStringLiteral("-second"):QString{}),{}, {},pending.value()->rowVersion,{}};
            auto resumed=recovered.start(resume,token,false);QTRY_VERIFY_WITH_TIMEOUT(resumed.isFinished(),10000);QVERIFY(resumed.result());
            const auto restored=[&]{auto result=batches.value()->find(pid,request.batchId);if(!result||!result.value())return false;current=*result.value();return recovered.runtimeReady(*current);};
            QTRY_VERIFY_WITH_TIMEOUT(restored(),readyTimeout);
            record("center_restart_ready");
            QCOMPARE(dispatch.metrics().accepted,dispatchCount);QCOMPARE(current->nodes[0].task.rowVersion,savedTask.rowVersion);
            const auto restoredStore=ingress.partitionedPointStore(node,pid);QVERIFY(restoredStore);const auto restoredProof=restoredStore->captureReadiness();QVERIFY(restoredProof.allReady());QVERIFY(restoredProof.instanceId!=priorEvidence.instanceId);QCOMPARE(restoredProof.partitions.size(),channelCount);
            QVERIFY(!restoredStore->validateReadiness(priorEvidence));QVERIFY(valuesMatch(restoredStore));QVERIFY(inputDeliveryComplete());QCOMPARE(giFailures,0);QCOMPARE(giCompleted-previousGis,channelCount);QCOMPARE(giPoints-previousPoints,pointCount);
            if(output){record("secondary_receiver_connect");receiver->connectTo(outputPort);QTRY_VERIFY_WITH_TIMEOUT(receiver->isConnected(),15000);
                record("secondary_receiver_connected");
                QVERIFY2(completeOutputGi(),qPrintable(receiver->diagnostic()));}
            record("formal_restart_verified",{{"round",round+1},{"batchOutput",roundMode}});
            qInfo()<<"Formal restart recovered original completed task without activation"<<pointCount<<channelCount;
            if(pointCount==4){
                auto backup=MySqlPackageSnapshotRepository::connect(config,{});QVERIFY(backup);int archived=0;
                const auto captured=backup.value()->captureInstance([&](QStringView participant,QByteArrayView bytes,QString*){
                    if(participant!=u"project.publicationBatchNodes")return true;
                    std::optional<QJsonObject> decoded;if(!project::PublicationBatchPackageCodec::decode(u"node",bytes,project::ProjectPackageImportMode::BackupRestore,&decoded)||!decoded)return false;
                    if((*decoded)["batchId"]!=QJsonValue(request.batchId))return true;++archived;
                    return (*decoded)["artifactFormat"]==QJsonValue("bundle_v1")&&(*decoded)["readyProof"]==QJsonValue(current->nodes[0].readyProof);
                });QVERIFY2(captured,qPrintable(captured?QString{}:captured.error().diagnosticCode));QCOMPARE(archived,1);
            }

            if(pointCount==4){
                auto mutation=scope->authorizationMutation();QVERIFY(mutation);QVERIFY(!scope->isOpen(pid));recovered.stop();mutation.reset();
                bool reloaded=false;auto reloadedConnection=connect(scope.get(),&app::ScopeRuntime::refreshed,this,[&](const QString &,bool){reloaded=true;});
                QTRY_VERIFY_WITH_TIMEOUT(reloaded,10000);disconnect(reloadedConnection);QVERIFY(!scope->isOpen(pid));
            }
            priorEvidence=restoredProof;
            recovered.stop();
        }

    }
