import subprocess, pathlib, json, sys
build=pathlib.Path('/tmp/point-check-submit-build')
planner=['localPointImportKeepsFullPlanDecisionsAndSourceOrder','localPointImportMatchesFullPlanForWorkbooks','pointFileCheckKeepsConflictsAfterPreviewRows','pointFileCheckFallsBackForExistingOrNonisolatedInputs','automaticTextFileAllowsTenThousandRowsAndBoundedFooters','automaticDeviceChannelTemplateUsesFormulaInputsAndKeepsDuplicateNames','auxiliaryAutomaticWorkbookUsesBothSheetsAndPreservesRowIdentity','automaticWorkbookReportsOtherSheets','sequentialIoaUsesDataOrderAndPreservesExplicitValues','defaultsHistoryOnlyForNewPoints']
runs=[('xlsx','tests/forward/powercommforwarder_xlsxpointtable_tests',[]),('planner','tests/unit/powercommscada_unit_engineering_setup',planner),('http','tests/unit/powercommscada_unit_engineering_http_api',[]),('local-model','tests/forward/powercommforwarder_local_model_tests',[])]
results={}
for name,binary,args in runs:
    print('Starting',name,flush=True)
    path=pathlib.Path('/tmp/point-check-submit-'+name+'.log')
    with path.open('w') as log:
        result=subprocess.run([str(build/binary)]+args,cwd='/tmp/point-check-submit-source',stdout=log,stderr=subprocess.STDOUT)
    results[name]=result.returncode
    print(name,'exit',result.returncode,flush=True)
    for line in path.read_text().splitlines():
        if 'Totals:' in line or 'FAIL!' in line or 'SKIP' in line:print(line,flush=True)
pathlib.Path('/tmp/point-check-submit-test-results.json').write_text(json.dumps(results,indent=2)+'\n')
sys.exit(any(results.values()))
