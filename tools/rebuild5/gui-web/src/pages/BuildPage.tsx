import {
  Alert,
  Button,
  Label,
  Progress,
  Radio,
  Select,
  TextInput,
  Timeline,
  TimelineContent,
  TimelineItem,
  TimelinePoint,
  TimelineTime,
  ToggleSwitch,
} from "flowbite-react";
import { memo, useEffect, useRef, useState } from "react";
import type { Act, FullPlan, LogLine, Stage, State } from "../api";
import { StageIcon } from "../icons";
import { Ask, Bar } from "../parts";
import {
  AMBER,
  LINE,
  QUIET,
  RED,
  STATE,
  capital,
  duration,
  roughly,
} from "../words";

interface Props {
  state: State;
  log: LogLine[];
  act: Act;
  showResult: () => void;
}

export function BuildPage({ state, log, act, showResult }: Props) {
  const { build, stages } = state;
  const [dry, setDry] = useState(false);
  const [plan, setPlan] = useState<FullPlan | null>(null);
  const [stopping, setStopping] = useState(false);
  const [picked, setPicked] = useState<string | null>(null);

  const start = async () => {
    if (dry) await act("build", { dry: true });
    else setPlan((await act<FullPlan>("plan", {})) ?? null);
  };
  return (
    <>
      <Bar title="Build">
        {build.running ? (
          <Button
            size="sm"
            color="red"
            data-stop
            onClick={() => setStopping(true)}
          >
            {build.dry ? "Stop dry run" : "Stop build"}
          </Button>
        ) : (
          <>
            <ToggleSwitch
              sizing="sm"
              checked={dry}
              onChange={setDry}
              label="Dry run"
            />
            <Button
              size="sm"
              data-main
              disabled={Boolean(state.plan.problem)}
              onClick={start}
            >
              {dry ? "Start dry run" : "Start build"}
            </Button>
          </>
        )}
      </Bar>
      {/* wide: stages beside the log, each scrolls. Narrow: one under the other, and the whole pane scrolls. */}
      <div className="flex min-h-0 grow flex-col overflow-y-auto min-[760px]:overflow-hidden">
        <div className="shrink-0 px-4 py-3 min-[760px]:max-h-[55%] min-[760px]:overflow-y-auto">
          {build.running ? (
            <Running state={state} />
          ) : (
            <Choices
              state={state}
              act={act}
              dry={dry}
              showResult={showResult}
            />
          )}
        </div>
        <div
          className={`flex shrink-0 grow flex-col border-t min-[760px]:grid min-[760px]:min-h-0 min-[760px]:shrink min-[760px]:grid-cols-[20rem_1fr] min-[760px]:grid-rows-1 ${LINE}`}
        >
          <Stages stages={stages} picked={picked} pick={setPicked} />
          <Log
            key={picked}
            lines={log}
            stage={stages.find((s) => s.name === picked)}
            all={() => setPicked(null)}
          />
        </div>
      </div>
      {plan && (
        <Ask
          title="Start the build?"
          no="Not now"
          close={() => setPlan(null)}
          answers={[
            {
              text: plan.warnings.length ? "Build anyway" : "Start build",
              color: plan.warnings.length ? "red" : undefined,
              run: () => act("build", { dry: false, accepted: plan.warnings }),
            },
          ]}
        >
          {plan.warnings.map((warning) => (
            <Alert key={warning} color="warning">
              {warning}
            </Alert>
          ))}
          <p>
            {plan.stages.length > 4
              ? `${plan.stages.length} stages`
              : capital(
                  plan.stages
                    .map((name) => stages.find((s) => s.name === name)?.title)
                    .join(", "),
                )}
            {plan.minutes > 0 && `, usually ${roughly(plan.minutes * 60)}`}, and
            up to {Math.round(plan.need)} GB in{" "}
            <span className="font-medium break-all">{plan.work}</span>. Stages
            that are already done there are skipped.
          </p>
          <p>
            Keep the computer awake. You can close this window and leave the
            build running.
          </p>
        </Ask>
      )}
      {stopping && build.running && (
        <Ask
          title={build.dry ? "Stop the dry run?" : "Stop the build?"}
          no="Go on"
          close={() => setStopping(false)}
          answers={[
            {
              text: build.dry ? "Stop dry run" : "Stop build",
              color: "red",
              run: () => act("stop", {}),
            },
          ]}
        >
          <p>
            Finished stages are kept.
            {build.current &&
              ` The next build goes on with "${stages.find((s) => s.name === build.current)?.title}", or does that whole stage again if it cannot be continued.`}
          </p>
        </Ask>
      )}
    </>
  );
}

function Running({ state }: { state: State }) {
  const { build, stages, choice } = state;
  const now = stages.find((s) => s.name === build.current);
  const place = now ? build.chosen.indexOf(now.name) + 1 : 0;
  const slow = now && now.minutes > 0 && (now.seconds ?? 0) > now.minutes * 60;
  const title = build.dry
    ? "Dry run: looking at what would be done"
    : now
      ? `${capital(now.title)}, stage ${place} of ${build.chosen.length}`
      : "Getting ready";
  return (
    <>
      <div className="flex flex-wrap items-baseline justify-between gap-x-4">
        <p id="now" className="text-xl font-semibold">
          {title}
        </p>
        <p className="text-sm tabular-nums">
          <span className={QUIET}>{duration(build.seconds)} so far</span>
          {build.left !== null && (
            <span className="font-medium">, {roughly(build.left)} left</span>
          )}
        </p>
      </div>
      {build.percent !== null && (
        <>
          <Progress
            className="mt-2"
            size="sm"
            color="blue"
            progress={build.percent}
          />
          <p className={`mt-1.5 text-xs ${QUIET}`}>
            About {build.percent} %. The time left is an estimate from the usual
            times.{slow && ` ${capital(now.title)} takes longer than usual.`}
          </p>
        </>
      )}
      <p className={`mt-0.5 truncate text-xs ${QUIET}`} title={choice.work}>
        Work folder: {choice.work}
      </p>
    </>
  );
}

const TONE = {
  done: "success",
  dry: "info",
  stopped: "warning",
  failed: "failure",
};

function Choices({
  state,
  act,
  dry,
  showResult,
}: {
  state: State;
  act: Act;
  dry: boolean;
  showResult: () => void;
}) {
  const { choice, plan, stages } = state;
  const { outcome } = state.build;
  const choose = (what: object) => act("choose", what);
  // these are settings of the tool; the Setup screen shows them too
  const set = (values: object) => act("setup", { values });
  const row =
    "grid items-center gap-x-3 gap-y-1 min-[760px]:grid-cols-[9rem_1fr]";
  return (
    <div className="space-y-3">
      {outcome && (
        <Alert color={TONE[outcome.kind]}>
          <div id="outcome" className="flex flex-wrap items-center gap-3">
            <span className="can-select break-words">{outcome.text}</span>
            {outcome.kind === "done" && (
              <Button size="xs" color="alternative" onClick={showResult}>
                Show result
              </Button>
            )}
          </div>
        </Alert>
      )}
      <div className={row}>
        <Label htmlFor="work">Work folder</Label>
        <div className="flex min-w-0 gap-2">
          <WorkFolder
            key={choice.work}
            value={choice.work}
            save={(work) => set({ work })}
          />
          <Button
            size="sm"
            color="alternative"
            aria-label="Browse for the work folder"
            onClick={async () => {
              const chosen = await act<{ value: string | null }>("browse", {
                name: "work",
              });
              if (chosen?.value) await set({ work: chosen.value });
            }}
          >
            Browse
          </Button>
        </div>
        <p
          className={`text-xs min-[760px]:col-start-2 ${plan.problem ? RED : plan.little_space ? AMBER : QUIET}`}
        >
          {plan.problem ??
            `${plan.free === null ? "" : `${Math.floor(plan.free)} GB free. `}This run needs up to ${Math.round(plan.need)} GB${plan.little_space ? ", so it would probably fail" : ""}.`}
        </p>
      </div>
      <div className={row}>
        <Label htmlFor="variant">Picture</Label>
        <Select
          id="variant"
          sizing="sm"
          value={choice.variant}
          onChange={(e) => set({ variant: e.target.value })}
        >
          {Object.entries(choice.variants).map(([name, words]) => (
            <option key={name} value={name}>
              {words}
            </option>
          ))}
        </Select>
      </div>
      <fieldset className={row}>
        <legend className="contents">
          <span className="text-sm font-medium">Stages</span>
        </legend>
        <div className="flex flex-wrap items-center gap-x-5 gap-y-2 text-sm">
          <Label className="flex items-center gap-2 font-normal">
            <Radio
              name="range"
              checked={choice.whole}
              onChange={() => choose({ whole: true })}
            />
            Everything
          </Label>
          <Label className="flex items-center gap-2 font-normal">
            <Radio
              name="range"
              checked={!choice.whole}
              onChange={() => choose({ whole: false })}
            />
            Only a part
          </Label>
          {!choice.whole && (
            <span className="flex items-center gap-2">
              {(["first", "last"] as const).map((end) => (
                <span key={end} className="flex items-center gap-2">
                  {end === "first" ? "from" : "to"}
                  <Select
                    sizing="sm"
                    aria-label={end === "first" ? "First stage" : "Last stage"}
                    value={choice[end]}
                    onChange={(e) => choose({ [end]: e.target.value })}
                  >
                    {stages.map((s) => (
                      <option key={s.name} value={s.name}>
                        {capital(s.title)}
                      </option>
                    ))}
                  </Select>
                </span>
              ))}
            </span>
          )}
        </div>
        {dry && (
          <p className={`text-xs min-[760px]:col-start-2 ${QUIET}`}>
            A dry run only shows what would be done.
          </p>
        )}
      </fieldset>
      <fieldset className={row}>
        <legend className="contents">
          <span className="text-sm font-medium">Also make</span>
        </legend>
        <ToggleSwitch
          id="package"
          sizing="sm"
          checked={choice.package}
          onChange={(on) => set({ package: on })}
          label="Install package (.pkg)"
        />
        {choice.package && (
          <p className={`text-xs min-[760px]:col-start-2 ${AMBER}`}>
            A package holds the game's code and data. Never share it.
          </p>
        )}
      </fieldset>
    </div>
  );
}

function WorkFolder({
  value,
  save,
}: {
  value: string;
  save: (value: string) => void;
}) {
  const [text, setText] = useState(value);
  return (
    <TextInput
      id="work"
      className="grow"
      sizing="sm"
      spellCheck={false}
      value={text}
      title={value}
      onChange={(e) => setText(e.target.value)}
      onBlur={() => text.trim() !== value && save(text)}
      onKeyDown={(e) => e.key === "Enter" && e.currentTarget.blur()}
    />
  );
}

function times({ state, seconds, minutes, percent }: Stage) {
  const typical = minutes >= 1 && `usually ${roughly(minutes * 60)}`;
  if (state === "running")
    return [
      duration(seconds ?? 0),
      percent === null ? typical : `${percent} % of it done`,
    ]
      .filter(Boolean)
      .join(", ");
  return seconds !== null ? `took ${duration(seconds)}` : typical;
}

function Stages({
  stages,
  picked,
  pick,
}: {
  stages: Stage[];
  picked: string | null;
  pick: (name: string | null) => void;
}) {
  return (
    <div
      className={`shrink-0 border-b py-2 min-[760px]:min-h-0 min-[760px]:overflow-y-auto min-[760px]:border-r min-[760px]:border-b-0 ${LINE}`}
    >
      <Timeline className="mr-2 ml-7">
        {stages.map((stage) => {
          const { word, tone } = STATE[stage.state];
          const on = picked === stage.name;
          return (
            <TimelineItem key={stage.name}>
              <TimelinePoint
                className="relative top-2.5"
                icon={(p) => <StageIcon state={stage.state} {...p} />}
                theme={{
                  marker: { icon: { base: `h-5 w-5 ${tone}` } },
                }}
              />
              <TimelineContent>
                <button
                  type="button"
                  aria-pressed={on}
                  title={stage.name}
                  onClick={() => pick(on ? null : stage.name)}
                  className={`ml-5 block w-[calc(100%-1.25rem)] rounded-md px-2 py-2 text-left ${on ? "bg-gray-200 dark:bg-gray-700" : stage.state === "running" ? "bg-gray-100 dark:bg-gray-800" : "hover:bg-gray-100 dark:hover:bg-gray-800"}`}
                >
                  <span className="flex items-baseline justify-between gap-2">
                    <span className="text-sm font-medium">
                      {capital(stage.title)}
                    </span>
                    <span
                      className={`text-xs font-medium whitespace-nowrap ${tone}`}
                    >
                      {word}
                    </span>
                  </span>
                  <TimelineTime className="block tabular-nums">
                    {times(stage)}
                  </TimelineTime>
                </button>
              </TimelineContent>
            </TimelineItem>
          );
        })}
      </Timeline>
    </div>
  );
}

const Line = memo(({ text, stage }: { text: string; stage: string | null }) => (
  <div className={stage ? QUIET : ""}>
    {stage && `${stage.slice(0, 3)}  `}
    {text || " "}
  </div>
));

function Log({
  lines,
  stage,
  all,
}: {
  lines: LogLine[];
  stage?: Stage;
  all: () => void;
}) {
  const pane = useRef<HTMLDivElement>(null);
  const [follow, setFollow] = useState(true);
  const name = stage?.name;
  const shown = name
    ? lines.filter(
        ([, text, of]) => of === name || text.startsWith(`== ${name}`),
      )
    : lines;
  useEffect(() => {
    if (follow && pane.current)
      pane.current.scrollTop = pane.current.scrollHeight;
  });
  return (
    <section className="flex min-h-72 min-w-0 grow basis-0 flex-col bg-gray-50 min-[760px]:min-h-0 dark:bg-gray-950">
      <div className="flex min-h-11 shrink-0 items-center gap-2 px-4">
        <h2 className="grow text-sm font-semibold">
          {stage ? `Log: ${stage.title}` : "Log"}
        </h2>
        {!follow && (
          <Button size="xs" color="alternative" onClick={() => setFollow(true)}>
            Follow the end
          </Button>
        )}
        {name && (
          <Button size="xs" color="alternative" onClick={all}>
            Show whole log
          </Button>
        )}
      </div>
      {stage?.reason && (
        <p className={`px-4 pb-2 text-xs ${QUIET}`}>
          Why it runs: {stage.reason}
        </p>
      )}
      <div
        ref={pane}
        tabIndex={0}
        aria-label="Log lines"
        onScroll={(e) => {
          const { scrollHeight, scrollTop, clientHeight } = e.currentTarget;
          setFollow(scrollHeight - scrollTop - clientHeight < 24);
        }}
        className="can-select min-h-0 grow overflow-y-auto px-4 pb-3 font-mono text-xs leading-5 break-words whitespace-pre-wrap"
      >
        {shown.map(([n, text, of]) => (
          <Line key={n} text={text} stage={name ? null : of} />
        ))}
        {!shown.length && (
          <p className={`font-sans ${QUIET}`}>
            {name && lines.length
              ? "Nothing from this stage yet."
              : "What the tool says appears here once a build or dry run starts."}
          </p>
        )}
      </div>
    </section>
  );
}
