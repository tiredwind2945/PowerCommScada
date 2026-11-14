import {createScadaRequester, ScadaApiError} from '../../shared/http/scada-http.mjs';
import {validId, validateDiagnosticReport} from './model.mjs';

export function createDiagnosticsClient(fetcher = globalThis.fetch) {
  const request = createScadaRequester(fetcher);
  return {
    async point({projectId, pointId, expectedRevisionId}, signal) {
      if (!validId(projectId) || !validId(pointId)) throw new ScadaApiError(400, '请填写有效的工程 ID 和逻辑点 ID。');
      const query = new URLSearchParams({projectId, pointId});
      const body = await request(`/api/v1/diagnostics/point?${query}`, {signal});
      if (!validateDiagnosticReport(body, projectId, pointId)) throw new ScadaApiError(502, '诊断响应的范围、版本或内容未通过校验，请重新查询。');
      if (expectedRevisionId && body.published.revisionId !== expectedRevisionId) throw new ScadaApiError(409, '点表版本已变化，请重新读取点表后诊断。');
      return body;
    }
  };
}
