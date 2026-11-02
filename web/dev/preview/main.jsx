import React from "react";
import {createRoot} from "react-dom/client";
import {DemoApp} from "./DemoApp.jsx";
import "../../forward/src/styles.css";
createRoot(document.getElementById("root")).render(<DemoApp/>);
