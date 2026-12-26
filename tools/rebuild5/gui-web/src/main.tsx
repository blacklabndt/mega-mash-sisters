import { initThemeMode } from "flowbite-react";
import { StrictMode } from "react";
import { createRoot } from "react-dom/client";
import { ThemeInit } from "../.flowbite-react/init";
import App from "./App.tsx";
import { look } from "./api";
import "./index.css";

// The server remembers light or dark: the page has another address, and so other storage, at every start.
if (look) localStorage.setItem("flowbite-theme-mode", look);
initThemeMode();
if (import.meta.env.PROD)
  document.addEventListener("contextmenu", (e) => e.preventDefault());

createRoot(document.getElementById("root")!).render(
  <StrictMode>
    <ThemeInit />
    <App />
  </StrictMode>,
);
