import assert from 'node:assert/strict';
import test from 'node:test';
import {MAX_IMPORT_BYTES, MAX_IMPORT_ERRORS, readImportFile, importBytesToBase64, inferImportFormat,
  createPointImportState, importChannelOptions, defaultImportMapping, importSelectionPatch, importInspectionPatch, importInspectionBody, importCreationBody,
  pointImportConflict, pointImportCommitError, pointImportAdoptionError, importJobIsActive, beginImportOperation, acceptImportResponse,
  acceptImportPage, importProgress, collectImportErrors} from '../src/features/management/pointImport.mjs';

const text = JSON.stringify({schemaVersion: 6, points: [], channels: [
  {id: 'input', name: '采集', protocol: 0, role: 0, enabled: true, config: {type: 'iec104-client'}},
  {id: 'output', name: '转发', protocol: 0, role: 1, enabled: true, config: {type: 'iec104-server'}},
  {id: 'disabled', protocol: 0, role: 0, enabled: false, config: {type: 'iec104-client'}},
  {id: 'udp', protocol: 3, role: 3, enabled: true, config: {type: 'udp'}},
]});
const context = {text, revision: '12', serverRevision: '12', disabled: false};
const headers = ['id', 'name', 'type', 'inputIoa', 'outputIoa', 'unit', 'description'].map((name, index) => ({name, index}));
const setup = () => ({...createPointImportState(context),
  file: {name: 'points.csv', size: 9, contentBase64: 'bm90IHBhcnNlZA=='},
  inspection: {headers, sampleRows: [], source: {fileName: 'points.csv', format: 'csv', bytes: 9, sha256: 'digest'}},
  mapping: defaultImportMapping(headers), inputChannelId: 'input', outputChannelId: 'output'});
const ready = () => ({...setup(), jobId: 'job', confirmed: true,
  detail: {id: 'job', state: 'ready', baseRevision: '12', statistics: {rowCount: 25, validRows: 25, invalidRows: 0, errorCount: 0}, preflight: {state: 'passed'}}});

test('uploads original bytes without interpreting CSV, BOMs or invalid UTF8 locally', async () => {
  const bytes = new Uint8Array([0xef, 0xbb, 0xbf, 0x69, 0x64, 0x2c, 0x22, 0xff, 0x0a]);
  let reads = 0;
  const result = await readImportFile({name: 'source.TSV', size: bytes.length, arrayBuffer: async () => {reads += 1; return bytes.buffer;}});
  assert.equal(result.format, 'tsv');
  assert.deepEqual(Buffer.from(result.file.contentBase64, 'base64'), Buffer.from(bytes));
  assert.equal(reads, 1);
  assert.deepEqual(importInspectionBody({...setup(), ...result}), {format: 'tsv', fileName: 'source.TSV', contentBase64: result.file.contentBase64});
});

test('rejects oversize and empty files before reading and makes unsupported workbook formats explicit', async () => {
  const file = {name: 'points.csv', size: MAX_IMPORT_BYTES + 1, arrayBuffer: async () => {throw new Error('must not read');}};
  await assert.rejects(readImportFile(file), /不超过 2 MiB/);
  await assert.rejects(readImportFile({...file, size: 0}), /非空/);
  assert.throws(() => importBytesToBase64(new Uint8Array()), /非空/);
  for (const extension of ['xls', 'xlsm', 'xlsb', 'ods']) assert.throws(() => inferImportFormat(`points.${extension}`), /不支持 XLS/);
  assert.equal(inferImportFormat('points.XLSX'), 'xlsx');
  assert.equal(inferImportFormat('points.txt', 'tsv'), 'tsv');
});

test('XLSX uploads preserve archive bytes and use server worksheet discovery before any mappings', async () => {
  const bytes = new Uint8Array([0x50, 0x4b, 0x03, 0x04, 0xff, 0x00, 0x80]);
  const result = await readImportFile({name: 'source.xlsx', size: bytes.length, arrayBuffer: async () => bytes.buffer});
  const state = {...setup(), ...importSelectionPatch(setup(), result)};
  assert.equal(state.format, 'xlsx');
  assert.deepEqual(Buffer.from(state.file.contentBase64, 'base64'), Buffer.from(bytes));
  assert.deepEqual(importInspectionBody(state), {format: 'xlsx', fileName: 'source.xlsx', contentBase64: state.file.contentBase64});
  assert.equal(state.inspection, null);
  assert.equal(state.mapping.id, '');
  const discovery = {sheets: [{name: 'Hidden', state: 'hidden'}, {name: 'Points', state: 'visible'}, {name: 'More', state: 'visible'}],
    selectedSheet: null, headerRow: 1, headers: [], sampleRows: [], source: {fileName: 'source.xlsx', format: 'xlsx'}};
  const discovered = {...state, ...importInspectionPatch(state, discovery)};
  assert.equal(discovered.sheetName, 'Points');
  assert.equal(discovered.inspection, null);
  assert.equal(discovered.sheets.length, 3);
  assert.throws(() => importCreationBody(discovered, context), /读取当前文件/);
});

test('worksheet and header changes clear mappings and samples while keeping bytes, channels and sheet choices', () => {
  const state = {...setup(), format: 'xlsx', sheetName: 'Points', headerRow: 2, sheets: [{name: 'Points', state: 'visible'}], confirmed: true};
  for (const selection of [{sheetName: 'More'}, {headerRow: 3}]) {
    const changed = {...state, ...importSelectionPatch(state, selection)};
    assert.equal(changed.inspection, null);
    assert.equal(changed.mapping.id, '');
    assert.equal(changed.confirmed, false);
    assert.equal(changed.file, state.file);
    assert.equal(changed.sheets, state.sheets);
    assert.equal(changed.inputChannelId, 'input');
    assert.equal(changed.outputChannelId, 'output');
  }
  for (const selection of [{format: 'tsv'}, {file: {...state.file, name: 'other.xlsx'}}]) {
    const changed = {...state, ...importSelectionPatch(state, selection)};
    assert.equal(changed.sheetName, '');
    assert.equal(changed.headerRow, 1);
    assert.deepEqual(changed.sheets, []);
  }
});

test('XLSX creation requires exact inspected worksheet and header row, while CSV omits workbook options', () => {
  const state = {...setup(), format: 'xlsx', file: {...setup().file, name: 'points.xlsx'}, sheetName: 'Points', headerRow: 3};
  const inspection = {headers, sampleRows: [], sheets: [{name: 'Points', state: 'visible'}], selectedSheet: 'Points', headerRow: 3,
    source: {fileName: 'points.xlsx', format: 'xlsx', sheetName: 'Points', headerRow: 3}};
  const inspected = {...state, ...importInspectionPatch(state, inspection)};
  const body = importCreationBody(inspected, context);
  assert.equal(body.sheetName, 'Points');
  assert.equal(body.headerRow, 3);
  for (const selection of [{sheetName: 'Other'}, {headerRow: 4}]) assert.throws(() => importCreationBody({...inspected, ...selection}, context), /已变化/);
  for (const headerRow of ['', 0, 1001, 1.5, '3']) assert.throws(() => importInspectionBody({...inspected, headerRow}), /1～1000 的整数/);
  assert.throws(() => importInspectionBody({...inspected, sheetName: 'x'.repeat(129)}), /128 个字符/);
  assert.throws(() => importCreationBody({...inspected, inspection: {...inspection, headers: []}}, context), /调整表头行/);
  assert.throws(() => importInspectionPatch({...state, headerRow: 4}, inspection), /不一致/);
  const csvBody = importCreationBody({...setup(), sheetName: 'stale', headerRow: 1001}, context);
  assert.equal(Object.hasOwn(csvBody, 'sheetName'), false);
  assert.equal(Object.hasOwn(csvBody, 'headerRow'), false);
});

test('creates an append job with numeric column zero, optional fields and exact draft precondition', () => {
  const state = setup();
  state.mapping.unit = null;
  state.mapping.description = '';
  assert.deepEqual(importCreationBody(state, context), {format: 'csv', fileName: 'points.csv', contentBase64: state.file.contentBase64,
    expectedRevision: '12', mapping: {id: 0, name: 1, type: 2, inputIoa: 3, outputIoa: 4}, inputChannelId: 'input', outputChannelId: 'output'});
  assert.equal(Object.hasOwn(importCreationBody(state, context), 'project'), false);
  // Using one source column for both addresses is legitimate; channels differ.
  state.mapping.outputIoa = 3;
  assert.equal(importCreationBody(state, context).mapping.outputIoa, 3);
});

test('mapping suggestions use server headers and leave ambiguous names for explicit selection', () => {
  assert.equal(defaultImportMapping([{index: 0, name: 'PointId'}, {index: 1, name: 'id'}]).id, '');
  assert.equal(defaultImportMapping([{index: 4, name: ' TYPE '}]).type, 4);
  const state = setup();
  state.mapping.id = '0';
  assert.throws(() => importCreationBody(state, context), /点位 ID/);
  state.mapping.id = 0;
  state.mapping.type = 100;
  assert.throws(() => importCreationBody(state, context), /类型 TI/);
});

test('only existing enabled IEC104 Client/Server channels can be selected and suggestions remain bounded', () => {
  const project = JSON.parse(text);
  assert.deepEqual(importChannelOptions(project, 'input').items.map(item => item.id), ['input']);
  assert.deepEqual(importChannelOptions(project, 'output').items.map(item => item.id), ['output']);
  for (const inputChannelId of ['disabled', 'udp', 'output', 'missing']) assert.throws(() => importCreationBody({...setup(), inputChannelId}, context), /采集 Client/);
  assert.throws(() => importCreationBody({...setup(), outputChannelId: 'input'}, context), /转发 Server/);
  project.channels.push(...Array.from({length: 1000}, (_, index) => ({...project.channels[0], id: `input-${index}`})));
  const suggestions = importChannelOptions(project, 'input', 'input-');
  assert.equal(suggestions.total, 1000);
  assert.equal(suggestions.items.length, 20);
  assert.deepEqual(importChannelOptions(null, 'input').items, []);
});

test('text, editor revision or service revision conflicts preserve the staged file and block create/commit', () => {
  const state = ready();
  for (const patch of [{text: text + '\n'}, {revision: '13'}, {serverRevision: '13'}]) {
    const changed = {...context, ...patch};
    assert.match(pointImportConflict(state, changed), /已变化/);
    assert.match(pointImportCommitError(state, changed), /已变化/);
    assert.throws(() => importCreationBody({...state, jobId: null}, changed), /已变化/);
  }
  assert.equal(state.file.contentBase64, setup().file.contentBase64);
  assert.equal(state.mapping.id, 0);
});

test('commit depends on actual ready/preflight/error state and explicit confirmation, never inferred progress', () => {
  const state = ready();
  assert.equal(pointImportCommitError(state, context), '');
  for (const jobState of ['queued', 'parsing', 'validating', 'failed', 'cancelling', 'cancelled', 'committed']) {
    assert.match(pointImportCommitError({...state, detail: {...state.detail, state: jobState}}, context), /ready 任务/);
  }
  assert.match(pointImportCommitError({...state, detail: {...state.detail, statistics: {errorCount: 1}}}, context), /存在导入错误/);
  assert.match(pointImportCommitError({...state, detail: {...state.detail, preflight: {state: 'failed'}}}, context), /预检未通过/);
  assert.match(pointImportCommitError({...state, detail: {...state.detail, baseRevision: '11'}}, context), /其他草稿修订/);
  assert.match(pointImportCommitError({...state, confirmed: false}, context), /请先确认/);
  assert.match(pointImportCommitError({...state, jobMissing: true}, context), /已失效/);
  assert.match(pointImportCommitError(state, {...context, disabled: true}), /不可用/);
  assert.equal(importJobIsActive({state: 'validating'}), true);
  assert.equal(importJobIsActive({state: 'ready'}), false);
});

test('navigation state keeps request identity and ignores late file, job and page responses', () => {
  let state = beginImportOperation(setup(), 'inspect');
  const token = {sessionId: state.sessionId, requestId: state.requestId};
  state = acceptImportResponse(state, token, {busy: null, inspection: {headers, source: state.inspection.source}});
  assert.equal(state.busy, null);
  const latest = beginImportOperation(state, 'create');
  assert.equal(acceptImportResponse(latest, token, {file: null}), latest);
  assert.equal(acceptImportResponse(null, token, {busy: null}), null);
  const withJob = {...latest, jobId: 'new-job', offsets: {preview: 25, errors: 0}};
  assert.equal(acceptImportResponse(withJob, {sessionId: state.sessionId, requestId: latest.requestId, jobId: 'old-job'}, {detail: {state: 'ready'}}), withJob);
  assert.equal(acceptImportPage(withJob, {sessionId: state.sessionId, jobId: 'new-job', kind: 'preview', offset: 0}, {items: []}), withJob);
  const page = {items: [{id: 'next'}], total: 30, offset: 25, limit: 25};
  assert.deepEqual(acceptImportPage(withJob, {sessionId: state.sessionId, jobId: 'new-job', kind: 'preview', offset: 25}, page).preview, page);
});

test('discard and reopen cannot accept an old upload with a reused request sequence', () => {
  const discarded = beginImportOperation(setup(), 'file');
  const reopened = beginImportOperation(setup(), 'file');
  assert.equal(reopened.requestId, discarded.requestId);
  assert.notEqual(reopened.sessionId, discarded.sessionId);
  const oldToken = {sessionId: discarded.sessionId, requestId: discarded.requestId};
  assert.equal(acceptImportResponse(reopened, oldToken, {file: {name: 'old.csv'}, busy: null}), reopened);
  const pageState = {...reopened, jobId: 'job'};
  assert.equal(acceptImportPage(pageState, {...oldToken, jobId: 'job', kind: 'preview', offset: 0}, {items: []}), pageState);
});

test('late committed configuration cannot overwrite intervening local text or a newer server draft', () => {
  const state = {...ready(), commitResult: {configuration: {draftRevision: '13', project: {schemaVersion: 6}}}};
  assert.equal(pointImportAdoptionError(state, context), '');
  // Status polling can observe our committed revision before the full response is adopted.
  assert.equal(pointImportAdoptionError(state, {...context, serverRevision: '13'}), '');
  assert.match(pointImportAdoptionError(state, {...context, text: text + '\n', disabled: true}), /编辑区已变化/);
  assert.match(pointImportAdoptionError(state, {...context, revision: '14'}), /编辑区已变化/);
  assert.match(pointImportAdoptionError(state, {...context, serverRevision: '14'}), /再次变化/);
  assert.match(pointImportAdoptionError(state, {...context, disabled: true}), /恢复后/);
  assert.equal(state.commitResult.configuration.draftRevision, '13');
  assert.equal(state.baselineText, text);
});

test('progress comes only from server bytes and rows, with no fabricated warmup completion', () => {
  assert.deepEqual(importProgress({progress: {bytesRead: 250, bytesTotal: 1000, rowsRead: 15}}), {bytesRead: 250, bytesTotal: 1000, rowsRead: 15, percent: 25});
  assert.equal(importProgress({state: 'parsing'}).percent, null);
  assert.equal(importProgress({progress: {bytesRead: NaN, bytesTotal: 1000}}).percent, null);
  assert.equal(importProgress({progress: {bytesRead: -1, bytesTotal: 1000}}).percent, null);
});

test('error export reads server pages and caps the report at 1000 while retaining truncation evidence', async () => {
  const calls = [], all = Array.from({length: 1300}, (_, row) => ({row: row + 2, column: 0, code: 'DUPLICATE_POINT', message: 'duplicate'}));
  const client = {pointImportErrors: async (jobId, offset, limit) => {calls.push({jobId, offset, limit}); return {items: all.slice(offset, offset + limit), total: all.length};}};
  const report = await collectImportErrors(client, {id: 'job', state: 'failed', statistics: {errorCount: 1300, errorsTruncated: true}, source: {fileName: 'points.csv'}});
  assert.equal(report.items.length, MAX_IMPORT_ERRORS);
  assert.equal(report.errorCount, 1300);
  assert.equal(report.truncated, true);
  assert.equal(calls.length, 10);
  assert.equal(Math.max(...calls.map(call => call.offset + call.limit)), 1000);
  assert.ok(calls.every(call => call.jobId === 'job' && call.limit <= 100));
});
