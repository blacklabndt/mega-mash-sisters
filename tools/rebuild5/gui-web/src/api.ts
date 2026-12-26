// The calls to ..\gui\server.py and the shape of its answers (core.py makes them).

export type StageState =
  | "waiting"
  | "running"
  | "done"
  | "skipped"
  | "failed"
  | "stopped"
  | "would run"
  | "not in this run"
  | "finished"
  | "interrupted"
  | "not run";

export interface Stage {
  name: string;
  title: string;
  state: StageState;
  seconds: number | null;
  minutes: number;
  percent: number | null;
  reason: string | null;
}

export interface Plan {
  problem: string | null;
  free: number | null;
  need: number;
  little_space: boolean;
  minutes: number;
  stages: string[];
}

export interface FullPlan extends Plan {
  warnings: string[];
  work: string;
}

export interface CheckItem {
  level: "ok" | "warn" | "fail";
  text: string;
  more: string[];
}

export interface Check {
  sections: { title: string; items: CheckItem[] }[];
  summary: string | null;
  failures: number | null;
  warnings: number | null;
  ok: number | null;
  other: string[];
  running: boolean;
  over: boolean;
  when: number | null;
}

export interface Result {
  output: string;
  app: {
    title_id: string | null;
    title_name: string | null;
    variant: string | null;
    eboot_sha256: string | null;
    bytes: number | null;
    files: number | null;
  } | null;
  other_variant: boolean;
  shaders: { name: string; bytes: number }[];
  places: string[];
}

export type LogLine = [number: number, text: string, stage: string | null];

export interface State {
  problem: null;
  window: { own: boolean; close_asked: number; dark: boolean | null };
  choice: {
    work: string;
    whole: boolean;
    first: string;
    last: string;
    variant: string;
    variants: Record<string, string>;
    package: boolean;
  };
  plan: Plan;
  stages: Stage[];
  check: Check;
  build: {
    running: boolean;
    dry: boolean;
    current: string | null;
    seconds: number | null;
    percent: number | null;
    left: number | null;
    outcome: {
      kind: "done" | "failed" | "stopped" | "dry";
      text: string;
    } | null;
    chosen: string[];
  };
  result: Result;
  log: { first: number; next: number; lines: LogLine[] };
}

export type Value = string | number | boolean;

export interface Field {
  name: string;
  label: string;
  kind: "file" | "folder" | "text" | "number" | "switch" | "choice";
  value: Value;
  original: Value;
  choices: Record<string, string> | null;
  optional: boolean;
  /** false: a program, which can only be chosen with Browse */
  typed: boolean;
  /** null: there is nothing to look for */
  found: boolean | null;
}

export interface Setup {
  problem: string | null;
  sections: { title: string; fields: Field[] }[];
  changed: boolean;
  wrong: string[];
}

/** Runs one action. Shows the reason if it is refused, and then returns undefined. */
export type Act = <T = object>(
  action: string,
  body?: object,
) => Promise<T | undefined>;

// The address has the token of this start. It is taken out of the address at once and kept for a reload only.
const given = new URLSearchParams(location.hash.slice(1));
if (given.has("token")) {
  sessionStorage.setItem("token", given.get("token")!);
  history.replaceState(null, "", location.pathname);
}
export const look = given.get("look");
const token = sessionStorage.getItem("token") ?? "";

export class Refused extends Error {}
export class WrongToken extends Error {}

export async function call<T>(name: string, body?: object): Promise<T> {
  const answer = await fetch(`/api/${name}`, {
    method: body ? "POST" : "GET",
    headers: {
      "X-Token": token,
      ...(body && { "Content-Type": "application/json" }),
    },
    body: body && JSON.stringify(body),
  });
  if (answer.status === 401) throw new WrongToken();
  const data = await answer.json();
  if (!answer.ok) throw new Refused(data.error);
  return data as T;
}
