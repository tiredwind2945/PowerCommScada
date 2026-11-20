void MySqlControlTest::deviceOperationCapacityStorageAndPages() {
    if (!m_available) QSKIP("Disposable fixture unavailable");
    auto projects=MySqlProjectRepository::connect(m_config,{});QVERIFY(projects);
    auto revisions=MySqlProjectRevisionRepository::connect(m_config,{});QVERIFY(revisions);
    project::Project project;project.projectId="devices-v2";project.name="千设备万动作隔离配置";
    project.status=project::ProjectStatus::PendingActivation;QVERIFY(projects.value()->create(project));
    project::ProjectRevision revision;revision.projectId=project.projectId;revision.revisionId="devices-v2-r1";
    QVERIFY(revisions.value()->createDraft(revision,1,0));
    auto channels=MySqlChannelRepository::connect(m_config,{});QVERIFY(channels);
    for(int i=0;i<2;++i){project::Channel c;c.projectId=project.projectId;c.revisionId=revision.revisionId;c.channelId=QString("dv-channel-%1").arg(i);c.nodeId=QString("dv-node-%1").arg(i);c.protocolId="iec104";c.enabled=true;project::Iec104ClientSettings settings;settings.remoteAddress="127.0.0.1";settings.port=quint16(19380+i);c.iec104Client=settings;QVERIFY(channels.value()->createInDraft(c,quint64(i+1)));}
    equipment::EquipmentDirectory directory;directory.projectId=project.projectId;directory.stations={{"station","测试站",{}, {}}};
    ControlTargetSet set;set.schemaVersion=2;set.projectId=project.projectId;set.revisionId=revision.revisionId;
    QSqlQuery q(m_fixture);QVERIFY(m_fixture.transaction());
    for(int i=0;i<1000;++i){
        const auto suffix=QString::number(i).rightJustified(4,'0');
        const auto device="device-"+suffix,point="state-"+suffix,feedback="feedback-"+suffix;
        const auto channel=QString("dv-channel-%1").arg(i%2),node=QString("dv-node-%1").arg(i%2);
        equipment::Equipment equipment;equipment.equipmentId=device;equipment.stationId="station";equipment.name="设备 "+suffix;equipment.category="fan";
        equipment.pointSlots={{"state","许可状态",{equipment::PointSemantic::SinglePoint},{},true},{"feedback","独立反馈",{equipment::PointSemantic::SinglePoint},{},true}};
        equipment.pointBindings={{"device-state-"+suffix,"state",point},{"device-feedback-"+suffix,"feedback",feedback}};directory.equipment.append(equipment);
        for(int k=0;k<2;++k){const auto id=k?feedback:point;
            q.prepare("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at,iec104_inputs) VALUES(?,?,'single_point',?,'',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?)");
            q.addBindValue(set.revisionId);q.addBindValue(id);q.addBindValue(id);q.addBindValue(QString::fromUtf8(project::encodeIec104InputBindings({{id+"-input",channel,quint32(i*2+k+1),1,true}})));QVERIFY2(q.exec(),qPrintable(q.lastError().text()));
        }
        for(int j=0;j<10;++j){ControlTarget t;t.targetId=QString("target-%1-%2").arg(suffix).arg(j);t.equipmentId=device;t.nodeId=node;t.pointId=point;t.targetBindingId=point+"-input";t.configRevision=set.revisionId;t.sourceGeneration="1";t.enabled=true;t.action=ControlAction::Start;t.executionMode="protocol";
            t.operation=ControlOperation{"启动",{},{},{},0};t.protocolControl=ControlProtocol{channel,1,50000+i*10+j,false,ControlEncoding{45,"fixed","1","1","0"}};
            t.feedback=ControlFeedback{feedback,feedback+"-input","1",false,5000,ControlPredicate{"boolean","true","",""},false};
            t.permissives={{"permit",point,point+"-input","1",false,node,ControlPredicate{"boolean","true","",""},0}};
            set.targets.append(t);
        }
    }
    const auto directoryBytes=equipment::encodeEquipmentDirectory(directory);QVERIFY(!directoryBytes.isEmpty());
    q.prepare("INSERT INTO project_equipment_directories(revision_id,row_version,directory_json) VALUES(?,1,?)");q.addBindValue(set.revisionId);q.addBindValue(directoryBytes);QVERIFY(q.exec());QVERIFY(m_fixture.commit());
    for(int i=0;i<100;++i){ControlScene scene;scene.sceneId=QString("scene-%1").arg(i);scene.name="跨节点顺序场景";scene.enabled=true;scene.durationSeconds=300;for(int j=0;j<16;++j)scene.steps.append({set.targets[i*16+j*10].targetId,{}});set.scenes.append(scene);}
    QElapsedTimer timer;timer.start();
    auto saved=m_repository->saveDraft(set,0,3,u"save-device-v2",u"engineer",[]{return true;});
    QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));qInfo()<<"v2 save 1000 devices / 10000 targets / 100 scenes ms"<<timer.elapsed();
    QCOMPARE(saved.value().rowVersion,quint64(1));QCOMPARE(saved.value().revisionRowVersion,quint64(4));
    q.prepare("SELECT OCTET_LENGTH(targets_json) FROM project_control_targets WHERE revision_id=?");q.addBindValue(set.revisionId);QVERIFY(q.exec());QVERIFY(q.next());QVERIFY(q.value(0).toInt()<1024);q.finish();
    q.prepare("SELECT COUNT(*) FROM project_control_items WHERE revision_id=?");q.addBindValue(set.revisionId);QVERIFY(q.exec());QVERIFY(q.next());QCOMPARE(q.value(0).toInt(),10100);q.finish();
    auto loaded=m_repository->findTargets(set.projectId,set.revisionId);QVERIFY(loaded&&loaded.value());QCOMPARE(encodeControlTargetSet(*loaded.value()),encodeControlTargetSet(saved.value()));
    auto replay=m_repository->saveDraft(set,0,3,u"save-device-v2",u"engineer",[]{return true;});QVERIFY(replay);QCOMPARE(replay.value().rowVersion,quint64(1));
    auto page=m_repository->targetPage(set.projectId,set.revisionId,u"device-0001",{},1,100,[](const auto &t){return t.targetId.endsWith("0")||t.targetId.endsWith("2");});
    QVERIFY2(page,page?"":qPrintable(page.error().diagnosticCode));QCOMPARE(page.value().targets.size(),2);QVERIFY(page.value().nextAfter.isEmpty());
    QVERIFY(!m_repository->targetPage(set.projectId,set.revisionId,{},u"target-0000-0",0,100,[](const auto&){return true;}));
    QVERIFY(!m_repository->targetPage(set.projectId,set.revisionId,{},{},2,100,[](const auto&){return true;}));
    QString after;QSet<QString> seen;int pages=0;timer.restart();
    do{page=m_repository->targetPage(set.projectId,set.revisionId,{},after,1,100,[](const auto&){return true;});QVERIFY(page);QCOMPARE(page.value().targets.size(),100);for(const auto &t:page.value().targets){QVERIFY(!seen.contains(t.targetId));seen.insert(t.targetId);}after=page.value().nextAfter;++pages;}while(!after.isEmpty());
    QCOMPARE(pages,100);QCOMPARE(seen.size(),10000);qInfo()<<"v2 100 pages ms"<<timer.elapsed();
    auto overflow=set;auto extra=overflow.targets.first();extra.targetId="overflow";overflow.targets.append(extra);QVERIFY(!m_repository->saveDraft(overflow,1,4,u"overflow-device-v2",u"engineer"));
    auto denied=set;denied.targets.first().operation->name="修改";QVERIFY(!m_repository->saveDraft(denied,1,4,u"revoked-device-v2",u"engineer",[]{return false;}));
    QVERIFY(q.exec("CREATE TRIGGER device_v2_fail_item BEFORE INSERT ON project_control_items FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='isolated item failure'"));
    QVERIFY(!m_repository->saveDraft(denied,1,4,u"failed-device-v2",u"engineer",[]{return true;}));QVERIFY(q.exec("DROP TRIGGER device_v2_fail_item"));
    loaded=m_repository->findTargets(set.projectId,set.revisionId);QVERIFY(loaded&&loaded.value());QCOMPARE(encodeControlTargetSet(*loaded.value()),encodeControlTargetSet(saved.value()));
    auto receipt=m_repository->findTargetOperation(set.projectId,u"failed-device-v2",u"engineer");QVERIFY(receipt&&!receipt.value());
    const auto package=project::ControlTargetPackageCodec::encode(saved.value());ControlTargetSet restored;
    QVERIFY(project::ControlTargetPackageCodec::decode(package,project::ProjectPackageImportMode::BackupRestore,{},&restored));QCOMPARE(encodeControlTargetSet(restored),encodeControlTargetSet(saved.value()));
    QVERIFY(project::ControlTargetPackageCodec::decode(package,project::ProjectPackageImportMode::ProjectImport,{},&restored));QCOMPARE(restored.targets.size(),10000);for(const auto&t:restored.targets){QVERIFY(!t.enabled);QVERIFY(t.nodeId.isEmpty());}
    q.prepare("UPDATE project_revisions SET revision_status='published' WHERE revision_id=?");q.addBindValue(set.revisionId);QVERIFY(q.exec());
    q.prepare("UPDATE projects SET project_status='active',active_revision_id=?,row_version=row_version+1 WHERE project_id=?");q.addBindValue(set.revisionId);q.addBindValue(set.projectId);QVERIFY(q.exec());
    auto single=m_repository->findPublishedTarget(set.projectId,set.targets.last().targetId);QVERIFY(single&&single.value());QCOMPARE(controlTargetToJson(*single.value()),controlTargetToJson(set.targets.last()));
    auto projectRecord=projects.value()->findById(set.projectId);QVERIFY(projectRecord&&projectRecord.value());
    project::ProjectRevision next;next.projectId=set.projectId;next.revisionId="devices-v2-r2";next.basedOnRevisionId=set.revisionId;
    const auto inherited=revisions.value()->createDraft(next,projectRecord.value()->rowVersion,4);QVERIFY2(inherited,inherited?"":qPrintable(inherited.error().diagnosticCode));
    loaded=m_repository->findTargets(set.projectId,next.revisionId);QVERIFY(loaded&&loaded.value());QCOMPARE(loaded.value()->targets.size(),10000);QCOMPARE(loaded.value()->scenes.size(),100);QCOMPARE(loaded.value()->targets.last().configRevision,next.revisionId);
    // Partial saves keep untouched rows byte-identical and return a compact receipt.
    ControlConfigurationPatch patch;patch.projectId=set.projectId;patch.revisionId=next.revisionId;patch.operationId="patch-device-v2";
    patch.expectedRowVersion=loaded.value()->rowVersion;patch.expectedRevisionRowVersion=loaded.value()->revisionRowVersion;
    auto changed=loaded.value()->targets.last();changed.operation->name="更新动作名称";patch.upsertTargets={changed};
    q.prepare("SELECT record_json FROM project_control_items WHERE revision_id=? AND item_kind='target' AND item_id=?");q.addBindValue(next.revisionId);q.addBindValue(loaded.value()->targets.first().targetId);QVERIFY(q.exec());QVERIFY(q.next());const auto untouched=q.value(0).toByteArray();q.finish();
    timer.restart();auto patched=m_repository->patchDraft(patch,u"engineer",[]{return true;},[](const auto&){return true;});
    QVERIFY2(patched,patched?"":qPrintable(patched.error().diagnosticCode));qInfo()<<"v2 partial save 1 of 10000 targets ms"<<timer.elapsed();
    QCOMPARE(patched.value().rowVersion,patch.expectedRowVersion+1);QCOMPARE(patched.value().targetCount,10000);
    QVERIFY(QJsonDocument(controlConfigurationReceiptToJson(patched.value())).toJson(QJsonDocument::Compact).size()<1024);
    auto patchReplay=m_repository->patchDraft(patch,u"engineer",[]{return true;},[](const auto&){return true;});QVERIFY(patchReplay);QCOMPARE(patchReplay.value().rowVersion,patched.value().rowVersion);
    auto patchReceipt=m_repository->findPatchOperation(set.projectId,patch.operationId,u"engineer");QVERIFY(patchReceipt&&patchReceipt.value());
    q.prepare("SELECT record_json FROM project_control_items WHERE revision_id=? AND item_kind='target' AND item_id=?");q.addBindValue(next.revisionId);q.addBindValue(loaded.value()->targets.first().targetId);QVERIFY(q.exec());QVERIFY(q.next());QCOMPARE(q.value(0).toByteArray(),untouched);q.finish();
    loaded=m_repository->findTargets(set.projectId,next.revisionId);QVERIFY(loaded&&loaded.value());QCOMPARE(loaded.value()->targets.last().operation->name,changed.operation->name);
    patch.expectedRowVersion=patched.value().rowVersion;patch.expectedRevisionRowVersion=patched.value().revisionRowVersion;
    patch.operationId="delete-referenced-v2";patch.upsertTargets.clear();patch.removeTargetIds={loaded.value()->scenes.first().steps.first().targetId};
    QVERIFY(!m_repository->patchDraft(patch,u"engineer",[]{return true;},[](const auto&){return true;}));
    patch.operationId="denied-patch-v2";patch.removeTargetIds.clear();patch.upsertTargets={changed};
    QVERIFY(!m_repository->patchDraft(patch,u"engineer",[]{return true;},[](const auto&){return false;}));
    patch.operationId="failed-patch-v2";
    QVERIFY(q.exec("CREATE TRIGGER device_v2_fail_patch BEFORE INSERT ON project_control_operations FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='isolated receipt failure'"));
    QVERIFY(!m_repository->patchDraft(patch,u"engineer",[]{return true;},[](const auto&){return true;}));QVERIFY(q.exec("DROP TRIGGER device_v2_fail_patch"));
    auto unchanged=m_repository->findTargets(set.projectId,next.revisionId);QVERIFY(unchanged&&unchanged.value());QCOMPARE(encodeControlTargetSet(*unchanged.value()),encodeControlTargetSet(*loaded.value()));
    patchReceipt=m_repository->findPatchOperation(set.projectId,patch.operationId,u"engineer");QVERIFY(patchReceipt&&!patchReceipt.value());
    // A corrupt index header must not be silently repaired by a write.
    q.prepare("SELECT targets_json FROM project_control_targets WHERE revision_id=?");q.addBindValue(next.revisionId);QVERIFY(q.exec());QVERIFY(q.next());const auto correctHeader=q.value(0).toByteArray();q.finish();
    auto corrupt=QJsonDocument::fromJson(correctHeader).object();corrupt["contentSha256"]=QString(64,'0');
    q.prepare("UPDATE project_control_targets SET targets_json=? WHERE revision_id=?");q.addBindValue(QJsonDocument(corrupt).toJson(QJsonDocument::Compact));q.addBindValue(next.revisionId);QVERIFY(q.exec());
    patch.operationId="corrupt-patch-v2";QVERIFY(!m_repository->patchDraft(patch,u"engineer",[]{return true;},[](const auto&){return true;}));
    q.prepare("UPDATE project_control_targets SET targets_json=? WHERE revision_id=?");q.addBindValue(correctHeader);q.addBindValue(next.revisionId);QVERIFY(q.exec());

}
