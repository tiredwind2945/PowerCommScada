void TestControlHttpApi::partialConfigurationSecurityAndReceipt(){
    Harness h;ControlConfigurationPatch p;p.projectId="project-1";p.revisionId="revision-live";p.operationId="patch-1";
    p.expectedRowVersion=1;p.expectedRevisionRowVersion=4;p.upsertTargets={target()};
    auto request=h.post(controlConfigurationPatchToJson(p));request.path="/api/v2/control/targets/patch";
    auto badOrigin=request;badOrigin.headers["origin"]="https://untrusted.example";
    QCOMPARE(wait(h.api.patchTargets(badOrigin)).status,403);QCOMPARE(h.state->saves.load(),0);
    auto noCsrf=request;noCsrf.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.patchTargets(noCsrf)).status,403);
    auto extra=controlConfigurationPatchToJson(p);extra["approved"]=true;QCOMPARE(wait(h.api.patchTargets(h.post(extra))).status,400);
    auto response=wait(h.api.patchTargets(request));QCOMPARE(response.status,200);auto receipt=json(response);
    QCOMPARE(receipt["recordType"].toString(),QString("controlConfigurationReceipt"));QVERIFY(!receipt.contains("targets"));
    QCOMPARE(h.state->saves.load(),1);QCOMPARE(h.state->dispatches.load(),0);
    const auto lookup=h.get("/api/v2/control/target-operations","schemaVersion=2&projectId=project-1&operationId=patch-1");
    QCOMPARE(json(wait(h.api.patchOperation(lookup))),receipt);
    QCOMPARE(wait(h.api.patchOperation(h.asReviewer(lookup))).status,404);
    p.operationId="stale-patch";QCOMPARE(wait(h.api.patchTargets(h.post(controlConfigurationPatchToJson(p)))).status,409);
    h.state->authorization.bindings.clear();QCOMPARE(wait(h.api.patchOperation(lookup)).status,403);
    QCOMPARE(wait(h.api.patchTargets(request)).status,403);QCOMPARE(h.state->saves.load(),1);
}
