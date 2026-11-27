// Every file using sequential numbering needs complete server-provided samples.
export function sequentialAddressFiles(setup) {
  return (setup?.sources || []).flatMap(source => (source.files || [])
    .filter(file => file.ioaStart !== undefined || file.sheetReviews?.some(review=>review.address))
    .map(file => ({source, file})));
}

export function completeAddressSamples(plan, setup) {
  if (!plan?.ready || !Array.isArray(plan.files)) return false;
  return sequentialAddressFiles(setup).every(({source, file}) => {
    const evidence = plan.files.filter(item => item.fileId === file.fileId && item.channelId === source.channelId);
    return evidence.length > 0 && evidence.every(item => Array.isArray(item.sampleRows) && item.sampleRows.length > 0
      && item.sampleRows.every(row => Number.isInteger(row.plannedIoa) && Number.isInteger(row.resultIoa)));
  });
}
