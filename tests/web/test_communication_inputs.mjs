import assert from "node:assert/strict";
import {readFileSync} from "node:fs";
import test from "node:test";
import inputs from "../../web/shared/communication-inputs/index.mjs";

const schema = JSON.parse(readFileSync(new URL("../../web/shared/communication-inputs/fields.schema.json", import.meta.url)));
for (const [name, constraint] of Object.entries(schema.$defs)) {
  test(`${name} rejects type coercion and preserves declared boundaries`, () => {
    for (const value of [constraint.minimum, constraint.maximum]) assert.equal(inputs[name](value), true);
    for (const value of [constraint.minimum - 1, constraint.maximum + 1, 1.5, NaN, Infinity,
      String(constraint.minimum), "", null, undefined, true]) assert.equal(inputs[name](value), false);
  });
}
test("product-specific public address semantics remain distinct", () => {
  assert.equal(inputs.scadaCommonAddress(65535), true);
  assert.equal(inputs.forwardCommonAddress(65535), false);
});
