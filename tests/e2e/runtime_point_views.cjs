"use strict";

function runtimePointRow(page, pointName) {
  return page.locator("#data-browser-root").getByRole("row")
    .filter({has:page.getByRole("button", {name:pointName, exact:true})});
}

async function openRuntimePointTable(page, pointName) {
  const realtime = page.locator("#ops-tab-realtime");
  const auxiliaryMenu = page.getByRole("button", {name:"运行功能", exact:true});
  await realtime.or(auxiliaryMenu).filter({visible:true}).first().waitFor();
  if (await realtime.isVisible()) {
    if (await realtime.getAttribute("aria-selected") !== "true") await realtime.click();
  } else {
    await auxiliaryMenu.click();
    await page.getByRole("dialog", {name:"运行功能"}).getByRole("button", {name:"实时数据", exact:true}).click();
  }

  const row = runtimePointRow(page, pointName);
  const inputTable = page.getByRole("table", {name:"采集与转发通道详情"})
    .getByRole("row").filter({hasText:"采集通道 ·"}).getByRole("button", {name:/点表$/}).first();
  await row.or(inputTable).first().waitFor();
  if (!await row.isVisible()) await inputTable.click();
  await row.waitFor();
  return row;
}

module.exports = {openRuntimePointTable, runtimePointRow};
