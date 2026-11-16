import {pageReferences, validCalculatedHistory} from './model.mjs';
import {createCalculationClient} from '../calculations/client.mjs';

// Capture one authorized, bounded snapshot for the current directory page.
export async function captureReceiveTimes({client, projectId, revisionId, points, signal, calculationClient = createCalculationClient({projectId})}) {
  const times = {};
  const references = pageReferences(points);
  for (let i = 0; i < references.length; i += 32) {
    const body = await client.pointSet(references.slice(i, i + 32), revisionId, points, signal);
    for (const item of body.points) if (item.state?.point?.receivedTime) times[item.pointId] = item.state.point.receivedTime;
  }
  const calculated = points.filter(point => point.canReadRealtime && point.sourceStatus === 'calculated');
  for (let i = 0; i < calculated.length; i += 8) {
    await Promise.all(calculated.slice(i, i + 8).map(async point => {
      try {
        const value = await calculationClient.latest(point.pointId, signal);
        if (!validCalculatedHistory(value, point.pointId) || value.projectId !== projectId || value.configRevision !== revisionId) throw new Error('计算点时间或版本无效，请刷新后重试。');
        times[point.pointId] = value.calculatedAt;
      } catch (error) {if (error.status !== 404) throw error;}
    }));
  }
  return times;
}
