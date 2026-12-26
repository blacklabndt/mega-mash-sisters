import {
  Alert,
  DarkThemeToggle,
  Kbd,
  Sidebar,
  SidebarItem,
  SidebarItemGroup,
  SidebarItems,
  ThemeProvider,
  Toast,
  ToastToggle,
  useThemeMode,
} from "flowbite-react";
import { useCallback, useEffect, useRef, useState } from "react";
import type { Act, LogLine, State } from "./api";
import { Refused, WrongToken, call } from "./api";
import { Folder, Heart, Play, Quit, Report, Shield } from "./icons";
import { BuildPage } from "./pages/BuildPage";
import { CheckPage } from "./pages/CheckPage";
import { CreditsPage } from "./pages/CreditsPage";
import { ResultPage } from "./pages/ResultPage";
import { SetupPage } from "./pages/SetupPage";
import { Ask } from "./parts";
import { theme } from "./theme";
import { LINE, QUIET } from "./words";

const PAGES = [
  ["Setup", Folder],
  ["Check", Shield],
  ["Build", Play],
  ["Result", Report],
  ["Credits", Heart],
] as const;
type Page = (typeof PAGES)[number][0];

const LOG_LIMIT = 4000;
const LOST =
  "The program behind this window does not answer. Close the window and open it again with Rebuild Tool.cmd. A build that was running goes on.";

function useNarrow() {
  const [narrow, setNarrow] = useState(false);
  useEffect(() => {
    const query = matchMedia("(max-width: 899px)");
    const look = () => setNarrow(query.matches);
    look();
    query.addEventListener("change", look);
    return () => query.removeEventListener("change", look);
  }, []);
  return narrow;
}

/** Asks for the state again and again: often while something runs, seldom otherwise. */
function useServer() {
  const [state, setState] = useState<State | null>(null);
  const [log, setLog] = useState<LogLine[]>([]);
  const [trouble, setTrouble] = useState<string | null>(null);
  const again = useRef(async () => {});

  useEffect(() => {
    let timer = 0;
    let turn = 0;
    let failed = 0;
    let next = 0;
    const poll = async () => {
      clearTimeout(timer);
      const mine = ++turn;
      let wait = 1500;
      try {
        const now = await call<State | { problem: string }>(
          `state?log=${next}`,
        );
        if (mine !== turn) return; // a later call has the same lines
        failed = 0;
        if (now.problem !== null) {
          setTrouble(now.problem);
          return;
        }
        setTrouble(null);
        next = now.log.next;
        const { first, lines } = now.log;
        setLog((old) =>
          lines.length || (old.length && old[0][0] < first)
            ? [...old.filter(([n]) => n >= first), ...lines].slice(-LOG_LIMIT)
            : old,
        );
        setState(now);
        if (lines.length >= 2000) wait = 0;
        else if (now.build.running || now.check.running) wait = 700;
      } catch (error) {
        if (mine !== turn) return;
        if (error instanceof WrongToken) {
          setTrouble(LOST);
          return;
        }
        if (++failed >= 3) setTrouble(LOST);
      }
      timer = window.setTimeout(poll, wait);
    };
    const shown = () => {
      if (document.visibilityState === "visible") void poll();
    };
    again.current = poll;
    void poll();
    document.addEventListener("visibilitychange", shown);
    return () => {
      turn = Infinity;
      clearTimeout(timer);
      document.removeEventListener("visibilitychange", shown);
    };
  }, []);
  return { state, log, trouble, again };
}

export default function App() {
  const { state, log, trouble, again } = useServer();
  const [chosen, setPage] = useState<Page | null>(null);
  const [message, setMessage] = useState<string | null>(null);
  const [leaving, setLeaving] = useState(false);
  const [ended, setEnded] = useState(false);
  const { computedMode, setMode } = useThemeMode();
  const narrow = useNarrow();

  const running = Boolean(state?.build.running);
  const building = running && !state?.build.dry;
  const own = state?.window.own ?? true;
  // A window that opens while a build runs shows that build.
  const [first, setFirst] = useState<Page | null>(null);
  if (state && !first) setFirst(running ? "Build" : "Setup");
  const page = chosen ?? first ?? "Setup";

  const act: Act = useCallback(
    async <T,>(action: string, body: object = {}) => {
      try {
        const answer = await call<T>(action, body);
        await again.current();
        return answer;
      } catch (error) {
        setMessage(
          error instanceof Refused ? error.message : "That did not work.",
        );
        await again.current();
      }
    },
    [again],
  );

  // The window was asked to close while a build runs (app.py counts it).
  const asked = state?.window.close_asked ?? 0;
  const [seen, setSeen] = useState(0);
  if (asked > seen) {
    setSeen(asked);
    setLeaving(true);
  }

  useEffect(() => {
    if (!message) return;
    const timer = setTimeout(() => setMessage(null), 6000);
    return () => clearTimeout(timer);
  }, [message]);

  useEffect(() => {
    const press = (e: KeyboardEvent) => {
      if (!e.ctrlKey || e.altKey || document.querySelector('[role="dialog"]'))
        return;
      const click = (what: string) =>
        document.querySelector<HTMLButtonElement>(`[${what}]`)?.click();
      if (PAGES[Number(e.key) - 1]) setPage(PAGES[Number(e.key) - 1][0]);
      else if (e.key === "Enter") click("data-main");
      else if (e.key === ".") click("data-stop");
      else return;
      e.preventDefault();
    };
    document.addEventListener("keydown", press);
    return () => document.removeEventListener("keydown", press);
  }, []);

  useEffect(() => {
    if (own || !building || ended) return;
    const hold = (e: BeforeUnloadEvent) => e.preventDefault();
    window.addEventListener("beforeunload", hold);
    return () => window.removeEventListener("beforeunload", hold);
  }, [own, building, ended]);

  const quit = async (stop_build: boolean) => {
    setEnded(true);
    await call("quit", { stop_build }).catch(() => undefined);
  };
  const turn = () => {
    const dark = computedMode !== "dark";
    setMode(dark ? "dark" : "light");
    void act("look", { dark });
  };

  const entry = ([name, icon]: (typeof PAGES)[number]) => (
    <SidebarItem
      key={name}
      as="button"
      icon={icon}
      active={name === page}
      aria-current={name === page ? "page" : undefined}
      title={`Ctrl+${PAGES.findIndex(([other]) => other === name) + 1}`}
      onClick={() => setPage(name)}
    >
      {name}
    </SidebarItem>
  );

  if (ended)
    return (
      <p className="p-6 text-sm">
        The Rebuild Tool has ended. You can close this page.
      </p>
    );
  return (
    <ThemeProvider theme={theme}>
      <div className="flex h-full bg-white text-gray-900 dark:bg-gray-900 dark:text-gray-50">
        <aside
          className={`flex shrink-0 flex-col border-r bg-gray-100 dark:bg-gray-950 ${LINE}`}
        >
          <Sidebar
            className="min-h-0 grow"
            collapsed={narrow}
            aria-label="Screens"
          >
            <SidebarItems>
              <SidebarItemGroup>
                {PAGES.slice(0, -1).map(entry)}
              </SidebarItemGroup>
              <SidebarItemGroup>
                {entry(PAGES[PAGES.length - 1])}
              </SidebarItemGroup>
            </SidebarItems>
          </Sidebar>
          <div
            className={`flex items-center justify-between gap-1 p-2 text-xs ${QUIET} ${narrow ? "flex-col" : ""}`}
          >
            <DarkThemeToggle
              className="p-2"
              title="Light or dark"
              onClick={turn}
            />
            {!own && (
              <button
                type="button"
                title="Quit"
                aria-label="Quit"
                className="rounded-lg p-2 hover:bg-gray-200 dark:hover:bg-gray-700"
                onClick={() => (building ? setLeaving(true) : quit(false))}
              >
                <Quit className="h-5 w-5" />
              </button>
            )}
            {!narrow && (
              <span>
                Main action <Kbd>Ctrl Enter</Kbd>
              </span>
            )}
          </div>
        </aside>
        <main className="flex min-w-0 grow flex-col">
          <img
            src="/banner.jpg"
            alt="Mega Mash Sisters"
            width={2000}
            height={236}
            draggable={false}
            className="block h-auto w-full shrink-0 select-none [@media(max-height:620px)]:hidden"
          />
          {trouble && (
            <Alert color="failure" className="m-4 shrink-0">
              {trouble}
            </Alert>
          )}
          {state && page === "Setup" && (
            <SetupPage act={act} say={setMessage} />
          )}
          {state && page === "Check" && (
            <CheckPage check={state.check} act={act} />
          )}
          {state && page === "Build" && (
            <BuildPage
              state={state}
              log={log}
              act={act}
              showResult={() => setPage("Result")}
            />
          )}
          {state && page === "Result" && (
            <ResultPage
              state={state}
              act={act}
              toBuild={() => setPage("Build")}
            />
          )}
          {state && page === "Credits" && <CreditsPage act={act} />}
        </main>
      </div>
      <div aria-live="polite" className="fixed right-4 bottom-4 z-40">
        {message && (
          <Toast>
            <span className="text-sm">{message}</span>
            <ToastToggle onDismiss={() => setMessage(null)} />
          </Toast>
        )}
      </div>
      {leaving && building && (
        <Ask
          title="A build is still running"
          no="Keep window open"
          close={() => setLeaving(false)}
          answers={[
            {
              text: "Stop build and close",
              color: "red",
              run: () => quit(true),
            },
            { text: "Leave running and close", run: () => quit(false) },
          ]}
        >
          <p>
            It can go on without this window. Open the window again to see how
            far it is.
          </p>
          <p>If you stop it, finished stages are kept.</p>
        </Ask>
      )}
    </ThemeProvider>
  );
}
