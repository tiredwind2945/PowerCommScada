"use strict";

// Also served before the legacy SCADA shell. No framework, network or authority state.
(() => {
  const integer = (value, minimum, maximum) =>
    Number.isInteger(value) && value >= minimum && value <= maximum;
  globalThis.PowerCommCommunicationInputsV1 = Object.freeze({
    version: "1.0.0",
    port: value => integer(value, 1, 65535),
    scadaCommonAddress: value => integer(value, 1, 65535),
    forwardCommonAddress: value => integer(value, 1, 65534),
    informationObjectAddress: value => integer(value, 0, 16777215)
  });
})();
