export const listPageSize = 100;
export function listPage(items, requested = 1) {
  const pages = Math.max(1, Math.ceil(items.length / listPageSize));
  const page = Math.max(1, Math.min(pages, Number.isSafeInteger(requested) ? requested : 1));
  return {page, pages, total: items.length, rows: items.slice((page - 1) * listPageSize, page * listPageSize)};
}
