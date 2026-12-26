import type { StageState } from "./api";

/** 75 s: "1 min 15 s", 3720 s: "1 h 02 min" */
export function duration(seconds: number | null): string {
  if (seconds === null) return "";
  const s = Math.floor(seconds);
  const two = (n: number) => String(n).padStart(2, "0");
  if (s >= 3600)
    return `${Math.floor(s / 3600)} h ${two(Math.floor((s % 3600) / 60))} min`;
  return s >= 60 ? `${Math.floor(s / 60)} min ${two(s % 60)} s` : `${s} s`;
}

/** An estimate is not shown more exactly than it is. */
export function roughly(seconds: number): string {
  const minutes = seconds / 60;
  if (minutes < 1.5) return "about a minute";
  const step = minutes > 20 ? 5 : 1;
  const m = Math.round(minutes / step) * step;
  if (m < 60) return `about ${m} min`;
  return `about ${Math.floor(m / 60)} h${m % 60 ? ` ${m % 60} min` : ""}`;
}

export const capital = (text: string) =>
  text.charAt(0).toUpperCase() + text.slice(1);

export const count = (n: number, one: string, more = one + "s") =>
  `${n.toLocaleString("en")} ${n === 1 ? one : more}`;

export const GREEN = "text-green-700 dark:text-green-400";
export const BLUE = "text-blue-700 dark:text-blue-400";
export const AMBER = "text-amber-700 dark:text-amber-400";
export const RED = "text-red-700 dark:text-red-400";
export const QUIET = "text-gray-600 dark:text-gray-400";
export const LINE = "border-gray-200 dark:border-gray-700";

export const STATE: Record<StageState, { word: string; tone: string }> = {
  waiting: { word: "Waiting", tone: QUIET },
  running: { word: "Running", tone: BLUE },
  done: { word: "Done", tone: GREEN },
  skipped: { word: "Already done", tone: GREEN },
  finished: { word: "Done earlier", tone: GREEN },
  failed: { word: "Failed", tone: RED },
  stopped: { word: "Stopped", tone: AMBER },
  interrupted: { word: "Not finished", tone: AMBER },
  "would run": { word: "Would run", tone: BLUE },
  "not in this run": { word: "Not in this run", tone: QUIET },
  "not run": { word: "Not built", tone: QUIET },
};
