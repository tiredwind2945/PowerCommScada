// Keep only the start cursor for each reached page, never the entire result set.
export function logPageRequest(page, number, nextCursor) {
  if (!page || !Number.isSafeInteger(number) || number<1 || number>page.number+1 || number===page.number) return null;
  if (number===page.number+1 && nextCursor==null) return null;
  if (number<=page.number && number>page.starts.length) return null;
  const cursor=number<=page.number?page.starts[number-1]:nextCursor;
  return {number,cursor,starts:[...page.starts.slice(0,number-1),cursor]};
}
export const firstLogPage={number:1,cursor:null,starts:[null]};
