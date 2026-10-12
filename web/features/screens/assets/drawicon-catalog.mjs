// Generated from the original SVG designs in tests/tools/generate_drawicon_catalog.mjs.
// Category references only; these are newly drawn static electrical symbols.
export const drawiconCatalog = {
  "schemaVersion": 1,
  "origin": "redrawn",
  "symbols": [
    {
      "kind": "drawiconSwitch",
      "label": "开关",
      "category": "switches",
      "templateVersion": 1,
      "origin": "redrawn",
      "sourceName": "开关",
      "geometrySha256": "70b50d75403b5d0dd28bbedd9355b01ee86ea02271df99bdd2e22d3f0cfb8514",
      "viewBox": {
        "x": 0,
        "y": 0,
        "width": 100,
        "height": 100
      },
      "defaultSize": {
        "width": 58,
        "height": 78
      },
      "primitives": [
        {
          "type": "path",
          "d": "M 50 0 V 31 M 50 69 V 100",
          "fill": "none"
        },
        {
          "type": "rect",
          "x": 34,
          "y": 31,
          "width": 32,
          "height": 38,
          "rx": 0,
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 41 42 L 59 58 M 59 42 L 41 58",
          "fill": "none",
          "position": "open"
        },
        {
          "type": "rect",
          "x": 34,
          "y": 31,
          "width": 32,
          "height": 38,
          "rx": 0,
          "fill": "currentColor",
          "position": "closed"
        }
      ],
      "terminals": [
        {
          "number": 0,
          "x": 50,
          "y": 0,
          "center": false,
          "field": 0
        },
        {
          "number": 1,
          "x": 50,
          "y": 100,
          "center": false,
          "field": 0
        }
      ],
      "invalidTerminalCount": 0
    },
    {
      "kind": "drawiconDisconnector",
      "label": "刀闸",
      "category": "switches",
      "templateVersion": 1,
      "origin": "redrawn",
      "sourceName": "刀闸",
      "geometrySha256": "ba7a64f58516a84a07677ba7fb950c4cb7a7ddb35c949d7da891c2c8929c6eb3",
      "viewBox": {
        "x": 0,
        "y": 0,
        "width": 100,
        "height": 100
      },
      "defaultSize": {
        "width": 58,
        "height": 78
      },
      "primitives": [
        {
          "type": "path",
          "d": "M 50 0 V 26 M 50 74 V 100",
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 50,
          "cy": 28,
          "r": 2.4,
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 50,
          "cy": 72,
          "r": 2.4,
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 50 72 L 75 33",
          "fill": "none",
          "position": "open"
        },
        {
          "type": "path",
          "d": "M 50 72 V 28",
          "fill": "none",
          "position": "closed"
        }
      ],
      "terminals": [
        {
          "number": 0,
          "x": 50,
          "y": 0,
          "center": false,
          "field": 0
        },
        {
          "number": 1,
          "x": 50,
          "y": 100,
          "center": false,
          "field": 0
        }
      ],
      "invalidTerminalCount": 0
    },
    {
      "kind": "drawiconEarthSwitch",
      "label": "地刀",
      "category": "switches",
      "templateVersion": 1,
      "origin": "redrawn",
      "sourceName": "地刀",
      "geometrySha256": "f94b0576b198489eeab3049627e013f3b94fb0ef84a90ea970abf9639e434361",
      "viewBox": {
        "x": 0,
        "y": 0,
        "width": 100,
        "height": 100
      },
      "defaultSize": {
        "width": 58,
        "height": 78
      },
      "primitives": [
        {
          "type": "path",
          "d": "M 50 0 V 24 M 50 62 V 76",
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 50,
          "cy": 27,
          "r": 2.4,
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 50,
          "cy": 62,
          "r": 2.4,
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 50 62 L 75 32",
          "fill": "none",
          "position": "open"
        },
        {
          "type": "path",
          "d": "M 50 62 V 27",
          "fill": "none",
          "position": "closed"
        },
        {
          "type": "path",
          "d": "M 29 77 H 71",
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 36.56 86 H 63.44",
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 44.12 95 H 55.88",
          "fill": "none"
        }
      ],
      "terminals": [
        {
          "number": 0,
          "x": 50,
          "y": 0,
          "center": false,
          "field": 0
        }
      ],
      "invalidTerminalCount": 0
    },
    {
      "kind": "drawiconTruckSwitch",
      "label": "小车开关",
      "category": "switches",
      "templateVersion": 1,
      "origin": "redrawn",
      "sourceName": "小车开关",
      "geometrySha256": "abb34f38da3e3b082f9111ec525047ad4c04764019096cdb3337fed489fe29cc",
      "viewBox": {
        "x": 0,
        "y": 0,
        "width": 100,
        "height": 100
      },
      "defaultSize": {
        "width": 66,
        "height": 84
      },
      "primitives": [
        {
          "type": "path",
          "d": "M 50 0 V 15 M 50 27 V 35 M 50 65 V 73 M 50 85 V 100",
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 41 16 L 50 25 L 59 16 M 41 84 L 50 75 L 59 84",
          "fill": "none"
        },
        {
          "type": "rect",
          "x": 33,
          "y": 35,
          "width": 34,
          "height": 30,
          "rx": 0,
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 41 42 L 59 58 M 59 42 L 41 58",
          "fill": "none",
          "position": "open"
        },
        {
          "type": "rect",
          "x": 33,
          "y": 35,
          "width": 34,
          "height": 30,
          "rx": 0,
          "fill": "currentColor",
          "position": "closed"
        },
        {
          "type": "rect",
          "x": 21,
          "y": 29,
          "width": 58,
          "height": 42,
          "rx": 0,
          "fill": "none",
          "dash": [
            4,
            4
          ]
        }
      ],
      "terminals": [
        {
          "number": 0,
          "x": 50,
          "y": 0,
          "center": false,
          "field": 0
        },
        {
          "number": 1,
          "x": 50,
          "y": 100,
          "center": false,
          "field": 0
        }
      ],
      "invalidTerminalCount": 0
    },
    {
      "kind": "drawiconBusTieSwitch",
      "label": "母联开关",
      "category": "switches",
      "templateVersion": 1,
      "origin": "redrawn",
      "sourceName": "母联开关",
      "geometrySha256": "2b49db1ab233aa6cb2bd70c4932aebc5c68fff25cecf0c9f74f14e29e1fce333",
      "viewBox": {
        "x": 0,
        "y": 0,
        "width": 100,
        "height": 100
      },
      "defaultSize": {
        "width": 90,
        "height": 58
      },
      "primitives": [
        {
          "type": "path",
          "d": "M 0 50 H 34 M 66 50 H 100 M 9 19 V 81 M 91 19 V 81",
          "fill": "none"
        },
        {
          "type": "rect",
          "x": 34,
          "y": 34,
          "width": 32,
          "height": 32,
          "rx": 0,
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 41 42 L 59 58 M 59 42 L 41 58",
          "fill": "none",
          "position": "open"
        },
        {
          "type": "rect",
          "x": 34,
          "y": 34,
          "width": 32,
          "height": 32,
          "rx": 0,
          "fill": "currentColor",
          "position": "closed"
        }
      ],
      "terminals": [
        {
          "number": 0,
          "x": 0,
          "y": 50,
          "center": false,
          "field": 0
        },
        {
          "number": 1,
          "x": 100,
          "y": 50,
          "center": false,
          "field": 0
        }
      ],
      "invalidTerminalCount": 0
    },
    {
      "kind": "drawiconYY",
      "label": "Y-Y变压器",
      "category": "transformers",
      "templateVersion": 1,
      "origin": "redrawn",
      "sourceName": "Y-Y",
      "geometrySha256": "7dbba151ec5cac8272f7892c1ccacafe349474b0348bb60ec9408e8d8ad4b7eb",
      "viewBox": {
        "x": 0,
        "y": 0,
        "width": 100,
        "height": 100
      },
      "defaultSize": {
        "width": 84,
        "height": 84
      },
      "primitives": [
        {
          "type": "path",
          "d": "M 50 0 V 20 M 50 80 V 100",
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 50,
          "cy": 38,
          "r": 18,
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 50,
          "cy": 62,
          "r": 18,
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 43.6 31.4 L 50 37 L 56.4 31.4 M 50 37 V 45",
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 43.6 57.4 L 50 63 L 56.4 57.4 M 50 63 V 71",
          "fill": "none"
        }
      ],
      "terminals": [
        {
          "number": 0,
          "x": 50,
          "y": 0,
          "center": false,
          "field": 0
        },
        {
          "number": 1,
          "x": 50,
          "y": 100,
          "center": false,
          "field": 0
        }
      ],
      "invalidTerminalCount": 0
    },
    {
      "kind": "drawiconYD",
      "label": "Y-D变压器",
      "category": "transformers",
      "templateVersion": 1,
      "origin": "redrawn",
      "sourceName": "Y-D",
      "geometrySha256": "31f2bc6700458a9e4ce31ecfeea3bfdca9a802fe0a90cb3bf7d64edd775d2ada",
      "viewBox": {
        "x": 0,
        "y": 0,
        "width": 100,
        "height": 100
      },
      "defaultSize": {
        "width": 84,
        "height": 84
      },
      "primitives": [
        {
          "type": "path",
          "d": "M 50 0 V 20 M 50 80 V 100",
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 50,
          "cy": 38,
          "r": 18,
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 50,
          "cy": 62,
          "r": 18,
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 43.6 31.4 L 50 37 L 56.4 31.4 M 50 37 V 45",
          "fill": "none"
        },
        {
          "type": "polygon",
          "points": [
            {
              "x": 50,
              "y": 55
            },
            {
              "x": 43.2,
              "y": 68.2
            },
            {
              "x": 56.8,
              "y": 68.2
            }
          ],
          "fill": "none"
        }
      ],
      "terminals": [
        {
          "number": 0,
          "x": 50,
          "y": 0,
          "center": false,
          "field": 0
        },
        {
          "number": 1,
          "x": 50,
          "y": 100,
          "center": false,
          "field": 0
        }
      ],
      "invalidTerminalCount": 0
    },
    {
      "kind": "drawiconDD",
      "label": "D-D变压器",
      "category": "transformers",
      "templateVersion": 1,
      "origin": "redrawn",
      "sourceName": "D-D",
      "geometrySha256": "de07874f952bef45fd595fd18ee1b81c012833f769b686b7836af459a7c702d8",
      "viewBox": {
        "x": 0,
        "y": 0,
        "width": 100,
        "height": 100
      },
      "defaultSize": {
        "width": 84,
        "height": 84
      },
      "primitives": [
        {
          "type": "path",
          "d": "M 50 0 V 20 M 50 80 V 100",
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 50,
          "cy": 38,
          "r": 18,
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 50,
          "cy": 62,
          "r": 18,
          "fill": "none"
        },
        {
          "type": "polygon",
          "points": [
            {
              "x": 50,
              "y": 29
            },
            {
              "x": 43.2,
              "y": 42.2
            },
            {
              "x": 56.8,
              "y": 42.2
            }
          ],
          "fill": "none"
        },
        {
          "type": "polygon",
          "points": [
            {
              "x": 50,
              "y": 55
            },
            {
              "x": 43.2,
              "y": 68.2
            },
            {
              "x": 56.8,
              "y": 68.2
            }
          ],
          "fill": "none"
        }
      ],
      "terminals": [
        {
          "number": 0,
          "x": 50,
          "y": 0,
          "center": false,
          "field": 0
        },
        {
          "number": 1,
          "x": 50,
          "y": 100,
          "center": false,
          "field": 0
        }
      ],
      "invalidTerminalCount": 0
    },
    {
      "kind": "drawiconYYD",
      "label": "Y-Y-D变压器",
      "category": "transformers",
      "templateVersion": 1,
      "origin": "redrawn",
      "sourceName": "Y-Y-D",
      "geometrySha256": "45c772633b6a2f128c26d8317388a393afafe5641b8c603cce2861418ebd7e5b",
      "viewBox": {
        "x": 0,
        "y": 0,
        "width": 100,
        "height": 100
      },
      "defaultSize": {
        "width": 96,
        "height": 96
      },
      "primitives": [
        {
          "type": "path",
          "d": "M 50 0 V 12 M 31 77 V 89 H 18 V 100 M 69 77 V 89 H 82 V 100",
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 50,
          "cy": 29,
          "r": 17,
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 31,
          "cy": 60,
          "r": 17,
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 69,
          "cy": 60,
          "r": 17,
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 44.4 23.1 L 50 28 L 55.6 23.1 M 50 28 V 35",
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 25.4 55.1 L 31 60 L 36.6 55.1 M 31 60 V 67",
          "fill": "none"
        },
        {
          "type": "polygon",
          "points": [
            {
              "x": 69,
              "y": 53
            },
            {
              "x": 63.05,
              "y": 64.55
            },
            {
              "x": 74.95,
              "y": 64.55
            }
          ],
          "fill": "none"
        }
      ],
      "terminals": [
        {
          "number": 0,
          "x": 50,
          "y": 0,
          "center": false,
          "field": 0
        },
        {
          "number": 1,
          "x": 18,
          "y": 100,
          "center": false,
          "field": 0
        },
        {
          "number": 2,
          "x": 82,
          "y": 100,
          "center": false,
          "field": 0
        }
      ],
      "invalidTerminalCount": 0
    },
    {
      "kind": "drawiconAutotransformer",
      "label": "自耦变",
      "category": "transformers",
      "templateVersion": 1,
      "origin": "redrawn",
      "sourceName": "自耦变",
      "geometrySha256": "51e694ca695a9b0300929d2ea86bd97c3b473f723064fe10a40bcf88fcfab134",
      "viewBox": {
        "x": 0,
        "y": 0,
        "width": 100,
        "height": 100
      },
      "defaultSize": {
        "width": 88,
        "height": 88
      },
      "primitives": [
        {
          "type": "path",
          "d": "M 42 0 V 17 M 42 81 V 100 M 42 49 H 100",
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 42 17 C 72 17 72 33 42 33 C 72 33 72 49 42 49 C 72 49 72 65 42 65 C 72 65 72 81 42 81",
          "fill": "none"
        }
      ],
      "terminals": [
        {
          "number": 0,
          "x": 42,
          "y": 0,
          "center": false,
          "field": 0
        },
        {
          "number": 1,
          "x": 42,
          "y": 100,
          "center": false,
          "field": 0
        },
        {
          "number": 2,
          "x": 100,
          "y": 49,
          "center": false,
          "field": 0
        }
      ],
      "invalidTerminalCount": 0
    },
    {
      "kind": "drawiconPT1",
      "label": "单相PT",
      "category": "transformers",
      "templateVersion": 1,
      "origin": "redrawn",
      "sourceName": "PT1",
      "geometrySha256": "c61b8d73c89cad7409aa4d78986355e352010e49a9568e4aaa8c07954aac80a9",
      "viewBox": {
        "x": 0,
        "y": 0,
        "width": 100,
        "height": 100
      },
      "defaultSize": {
        "width": 88,
        "height": 88
      },
      "primitives": [
        {
          "type": "path",
          "d": "M 42 0 V 19 M 42 79 V 84 M 58 50 H 100 M 58 70 H 100",
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 42,
          "cy": 38,
          "r": 19,
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 42,
          "cy": 60,
          "r": 19,
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 26 84 H 58",
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 31.759999999999998 90 H 52.24",
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 37.519999999999996 96 H 46.480000000000004",
          "fill": "none"
        }
      ],
      "terminals": [
        {
          "number": 0,
          "x": 42,
          "y": 0,
          "center": false,
          "field": 0
        },
        {
          "number": 1,
          "x": 100,
          "y": 50,
          "center": false,
          "field": 0
        },
        {
          "number": 2,
          "x": 100,
          "y": 70,
          "center": false,
          "field": 0
        }
      ],
      "invalidTerminalCount": 0
    },
    {
      "kind": "drawiconPT5",
      "label": "三相PT",
      "category": "transformers",
      "templateVersion": 1,
      "origin": "redrawn",
      "sourceName": "PT5",
      "geometrySha256": "b37bef7773e5569a79f3519348a0d55ea0ca60041a6018bf4e6f6ba150d09101",
      "viewBox": {
        "x": 0,
        "y": 0,
        "width": 100,
        "height": 100
      },
      "defaultSize": {
        "width": 96,
        "height": 96
      },
      "primitives": [
        {
          "type": "path",
          "d": "M 18 0 V 17 M 50 0 V 17 M 82 0 V 17 M 18 69 V 82 H 82 V 69 M 50 69 V 88",
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 18,
          "cy": 29,
          "r": 12,
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 18,
          "cy": 57,
          "r": 12,
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 50,
          "cy": 29,
          "r": 12,
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 50,
          "cy": 57,
          "r": 12,
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 82,
          "cy": 29,
          "r": 12,
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 82,
          "cy": 57,
          "r": 12,
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 38 88 H 62",
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 42.32 93 H 57.68",
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 46.64 98 H 53.36",
          "fill": "none"
        }
      ],
      "terminals": [
        {
          "number": 0,
          "x": 18,
          "y": 0,
          "center": false,
          "field": 0
        },
        {
          "number": 1,
          "x": 50,
          "y": 0,
          "center": false,
          "field": 0
        },
        {
          "number": 2,
          "x": 82,
          "y": 0,
          "center": false,
          "field": 0
        }
      ],
      "invalidTerminalCount": 0
    },
    {
      "kind": "drawiconCapacitorStar",
      "label": "星形电容器",
      "category": "protection",
      "templateVersion": 1,
      "origin": "redrawn",
      "sourceName": "电容器星型",
      "geometrySha256": "cd1fcfe693c33b3b1fff9aca98339d09250d690964c1a14656b2a25c82144edc",
      "viewBox": {
        "x": 0,
        "y": 0,
        "width": 100,
        "height": 100
      },
      "defaultSize": {
        "width": 86,
        "height": 86
      },
      "primitives": [
        {
          "type": "polyline",
          "points": [
            {
              "x": 50,
              "y": 51
            },
            {
              "x": 50,
              "y": 29
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 50,
              "y": 22
            },
            {
              "x": 50,
              "y": 0
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 40,
              "y": 29
            },
            {
              "x": 60,
              "y": 29
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 40,
              "y": 22
            },
            {
              "x": 60,
              "y": 22
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 50,
              "y": 51
            },
            {
              "x": 27.49974,
              "y": 73.05025
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 22.50026,
              "y": 77.94975
            },
            {
              "x": 0,
              "y": 100
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 34.49903,
              "y": 80.19238
            },
            {
              "x": 20.50046,
              "y": 65.90812
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 29.49954,
              "y": 85.09188
            },
            {
              "x": 15.50097,
              "y": 70.80762
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 50,
              "y": 51
            },
            {
              "x": 72.50026,
              "y": 73.05025
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 77.49974,
              "y": 77.94975
            },
            {
              "x": 100,
              "y": 100
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 79.49954,
              "y": 65.90812
            },
            {
              "x": 65.50097,
              "y": 80.19238
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 84.49903,
              "y": 70.80762
            },
            {
              "x": 70.50046,
              "y": 85.09188
            }
          ],
          "fill": "none"
        },
        {
          "type": "circle",
          "cx": 50,
          "cy": 51,
          "r": 1.6,
          "fill": "none"
        }
      ],
      "terminals": [
        {
          "number": 0,
          "x": 50,
          "y": 0,
          "center": false,
          "field": 0
        },
        {
          "number": 1,
          "x": 0,
          "y": 100,
          "center": false,
          "field": 0
        },
        {
          "number": 2,
          "x": 100,
          "y": 100,
          "center": false,
          "field": 0
        }
      ],
      "invalidTerminalCount": 0
    },
    {
      "kind": "drawiconCapacitorDelta",
      "label": "三角形电容器",
      "category": "protection",
      "templateVersion": 1,
      "origin": "redrawn",
      "sourceName": "电容器三角形",
      "geometrySha256": "3930c1f3736994997adfb2f6897096d7397316f26a549ce1acdf15ae0374dd12",
      "viewBox": {
        "x": 0,
        "y": 0,
        "width": 100,
        "height": 100
      },
      "defaultSize": {
        "width": 92,
        "height": 86
      },
      "primitives": [
        {
          "type": "polyline",
          "points": [
            {
              "x": 50,
              "y": 9
            },
            {
              "x": 32.61607,
              "y": 42.39544
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 29.38393,
              "y": 48.60456
            },
            {
              "x": 12,
              "y": 82
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 39.71222,
              "y": 46.08932
            },
            {
              "x": 25.51993,
              "y": 38.70156
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 36.48007,
              "y": 52.29844
            },
            {
              "x": 22.28778,
              "y": 44.91068
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 12,
              "y": 82
            },
            {
              "x": 46.5,
              "y": 82
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 53.5,
              "y": 82
            },
            {
              "x": 88,
              "y": 82
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 46.5,
              "y": 74
            },
            {
              "x": 46.5,
              "y": 90
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 53.5,
              "y": 74
            },
            {
              "x": 53.5,
              "y": 90
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 88,
              "y": 82
            },
            {
              "x": 70.61607,
              "y": 48.60456
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 67.38393,
              "y": 42.39544
            },
            {
              "x": 50,
              "y": 9
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 63.51993,
              "y": 52.29844
            },
            {
              "x": 77.71222,
              "y": 44.91068
            }
          ],
          "fill": "none"
        },
        {
          "type": "polyline",
          "points": [
            {
              "x": 60.28778,
              "y": 46.08932
            },
            {
              "x": 74.48007,
              "y": 38.70156
            }
          ],
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 50 0 V 9 M 0 100 L 12 82 M 100 100 L 88 82",
          "fill": "none"
        }
      ],
      "terminals": [
        {
          "number": 0,
          "x": 50,
          "y": 0,
          "center": false,
          "field": 0
        },
        {
          "number": 1,
          "x": 0,
          "y": 100,
          "center": false,
          "field": 0
        },
        {
          "number": 2,
          "x": 100,
          "y": 100,
          "center": false,
          "field": 0
        }
      ],
      "invalidTerminalCount": 0
    },
    {
      "kind": "drawiconSeriesCapacitor",
      "label": "串联电容器",
      "category": "protection",
      "templateVersion": 1,
      "origin": "redrawn",
      "sourceName": "串联电容器",
      "geometrySha256": "38f5bd00bcb3fe0943fbb79de1a9731f6a8d8cd78d660962a992e2b353164cb5",
      "viewBox": {
        "x": 0,
        "y": 0,
        "width": 100,
        "height": 100
      },
      "defaultSize": {
        "width": 94,
        "height": 56
      },
      "primitives": [
        {
          "type": "path",
          "d": "M 0 50 H 43 M 57 50 H 100 M 43 30 V 70 M 57 30 V 70",
          "fill": "none"
        }
      ],
      "terminals": [
        {
          "number": 0,
          "x": 0,
          "y": 50,
          "center": false,
          "field": 0
        },
        {
          "number": 1,
          "x": 100,
          "y": 50,
          "center": false,
          "field": 0
        }
      ],
      "invalidTerminalCount": 0
    },
    {
      "kind": "drawiconSeriesReactor",
      "label": "串联电抗器",
      "category": "protection",
      "templateVersion": 1,
      "origin": "redrawn",
      "sourceName": "串联电抗器",
      "geometrySha256": "b55071c51e42f651cd3c7a4a65102c0d946919230b13ddd2744f9785b8e87339",
      "viewBox": {
        "x": 0,
        "y": 0,
        "width": 100,
        "height": 100
      },
      "defaultSize": {
        "width": 96,
        "height": 56
      },
      "primitives": [
        {
          "type": "path",
          "d": "M 0 50 H 18 M 82 50 H 100",
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 18 50 C 18 30 34 30 34 50 C 34 30 50 30 50 50 C 50 30 66 30 66 50 C 66 30 82 30 82 50",
          "fill": "none"
        }
      ],
      "terminals": [
        {
          "number": 0,
          "x": 0,
          "y": 50,
          "center": false,
          "field": 0
        },
        {
          "number": 1,
          "x": 100,
          "y": 50,
          "center": false,
          "field": 0
        }
      ],
      "invalidTerminalCount": 0
    },
    {
      "kind": "drawiconArcSuppressionCoil",
      "label": "消弧线圈",
      "category": "protection",
      "templateVersion": 1,
      "origin": "redrawn",
      "sourceName": "消弧线圈2",
      "geometrySha256": "2a89fbb371847f4a62e2fdd529f6cdc07fe74d7d9b616a293190c4e98c740198",
      "viewBox": {
        "x": 0,
        "y": 0,
        "width": 100,
        "height": 100
      },
      "defaultSize": {
        "width": 60,
        "height": 88
      },
      "primitives": [
        {
          "type": "path",
          "d": "M 42 0 V 16 M 42 72 V 81",
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 42 16 C 69 16 69 30 42 30 C 69 30 69 44 42 44 C 69 44 69 58 42 58 C 69 58 69 72 42 72",
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 22 82 H 62",
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 29.2 89 H 54.8",
          "fill": "none"
        },
        {
          "type": "path",
          "d": "M 36.4 96 H 47.6",
          "fill": "none"
        }
      ],
      "terminals": [
        {
          "number": 0,
          "x": 42,
          "y": 0,
          "center": false,
          "field": 0
        }
      ],
      "invalidTerminalCount": 0
    },
    {
      "kind": "drawiconLoad",
      "label": "负荷",
      "category": "sources",
      "templateVersion": 1,
      "origin": "redrawn",
      "sourceName": "负荷",
      "geometrySha256": "0a368857b319a77482b53f646e027bbd1119f4e9de679f78d951ddbea4db9145",
      "viewBox": {
        "x": 0,
        "y": 0,
        "width": 100,
        "height": 100
      },
      "defaultSize": {
        "width": 56,
        "height": 76
      },
      "primitives": [
        {
          "type": "path",
          "d": "M 50 0 V 49",
          "fill": "none"
        },
        {
          "type": "polygon",
          "points": [
            {
              "x": 31,
              "y": 49
            },
            {
              "x": 69,
              "y": 49
            },
            {
              "x": 50,
              "y": 82
            }
          ],
          "fill": "none"
        }
      ],
      "terminals": [
        {
          "number": 0,
          "x": 50,
          "y": 0,
          "center": false,
          "field": 0
        }
      ],
      "invalidTerminalCount": 0
    }
  ]
};
