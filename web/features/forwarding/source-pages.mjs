export const SOURCE_PAGE_SIZE = 128;

// Keep only page boundaries. Jumping always re-reads an authorized source page;
// neither source contents nor this index are persisted across editor sessions.
export async function readSourcePageIndex(client, {firstPage, query, revisionRowVersion, signal, onProgress}) {
  const cursors = [''];
  let page = firstPage, count = 0, previous = '';
  for (;;) {
    signal?.throwIfAborted();
    if (page.revisionRowVersion !== revisionRowVersion) {
      const error = new Error('采集草稿已变化，请重新读取配置后选点。');
      error.status = 409;
      throw error;
    }
    count += page.points.length;
    if (count > 40000) throw Error('采集点超过 40000 点，无法完成分页统计。');
    onProgress?.(count);
    const cursor = page.nextAfterPointId;
    if (!cursor) return {cursors, count};
    if (!page.points.length || cursor <= previous) throw Error('采集点分页未向前推进，请重新读取。');
    cursors.push(cursor);
    previous = cursor;
    page = await client.sources({...query, afterPointId: cursor, limit: SOURCE_PAGE_SIZE}, signal);
  }
}
