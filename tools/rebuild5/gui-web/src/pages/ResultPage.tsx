import { Alert, Button } from "flowbite-react";
import type { Act, State } from "../api";
import { Done, Wait } from "../icons";
import { Bar } from "../parts";
import { GREEN, LINE, QUIET, count, duration } from "../words";

const OPEN = [
  ["install", "Open INSTALL.md"],
  ["package", "Open package folder"],
  ["output", "Open output folder"],
] as const;

const size = (bytes: number) =>
  bytes >= 1e9
    ? `${(bytes / 1e9).toFixed(1)} GB`
    : `${(bytes / 1e6).toFixed(1)} MB`;

interface Props {
  state: State;
  act: Act;
  toBuild: () => void;
}

export function ResultPage({ state, act, toBuild }: Props) {
  const { result, build, choice, stages } = state;
  const { app, shaders, places } = result;
  const variant = app?.variant ?? "";
  const facts = app && [
    ["Title", app.title_name],
    ["Title id", app.title_id],
    ["Picture", choice.variants[variant] ?? variant],
    [
      "Folder",
      app.bytes &&
        `${size(app.bytes)}${app.files ? ` in ${count(app.files, "file")}` : ""}`,
    ],
    ["Checksum of eboot.bin", app.eboot_sha256],
  ];
  const Icon = app ? Done : Wait;
  return (
    <>
      <Bar title="Result">
        {OPEN.filter(([what]) => places.includes(what)).map(([what, text]) => (
          <Button
            key={what}
            size="sm"
            color="alternative"
            onClick={() => act("open-output", { what })}
          >
            {text}
          </Button>
        ))}
      </Bar>
      <div className="grow space-y-6 overflow-y-auto px-4 py-5">
        <section>
          <p
            id="verdict"
            className={`flex items-center gap-2.5 text-3xl font-bold tracking-tight ${app ? GREEN : QUIET}`}
          >
            <Icon className="h-8 w-8 shrink-0" />
            {app ? "The title is made" : "Not made yet"}
          </p>
          <p className="mt-1.5 text-sm">
            {app
              ? "INSTALL.md says what goes where on the console."
              : build.running && !build.dry
                ? "The build is still running. Its result appears here when it ends."
                : "Start a build. Its result appears here."}
          </p>
          <p className={`mt-1 text-xs break-all ${QUIET}`}>
            Output folder: <span className="can-select">{result.output}</span>
          </p>
          {!app && (
            <Button
              className="mt-4"
              size="sm"
              color="alternative"
              onClick={toBuild}
            >
              {build.running ? "Show the build" : "Go to Build"}
            </Button>
          )}
          {facts && (
            <dl className="mt-4 grid gap-x-4 gap-y-1 text-sm min-[760px]:grid-cols-[auto_1fr]">
              {facts
                .filter(([, value]) => value)
                .map(([name, value]) => (
                  <div key={name} className="contents">
                    <dt className={QUIET}>{name}</dt>
                    <dd className="can-select break-all">{value}</dd>
                  </div>
                ))}
            </dl>
          )}
        </section>
        {result.other_variant && (
          <Alert color="warning">
            This title was made for the other picture setting. Build again to
            change it.
          </Alert>
        )}
        {app && (
          <Alert color="warning">
            The output holds the game. It is for your own console only. Never
            share it.
          </Alert>
        )}
        <section>
          <h2 className="mb-1 text-sm font-semibold">Prepared shaders</h2>
          {shaders.length ? (
            <ul
              className={`divide-y divide-gray-200 border-y text-sm dark:divide-gray-700 ${LINE}`}
            >
              {shaders.map((file) => (
                <li key={file.name} className="flex justify-between py-1.5">
                  <span className="can-select">{file.name}</span>
                  <span className="tabular-nums">{size(file.bytes)}</span>
                </li>
              ))}
            </ul>
          ) : (
            <p className={`text-sm ${QUIET}`}>
              None yet. The game also runs without them, but the console then
              makes each shader when it first needs it.
            </p>
          )}
        </section>
        <section>
          <h2 className="mb-1 text-sm font-semibold">Stages</h2>
          <ul
            className={`divide-y divide-gray-200 border-y text-sm dark:divide-gray-700 ${LINE}`}
          >
            {stages.map((s) => (
              <li key={s.name} className="flex justify-between gap-3 py-1.5">
                <span className="min-w-0 break-words">{s.title}</span>
                <span className={`shrink-0 tabular-nums ${QUIET}`}>
                  {["done", "finished", "skipped"].includes(s.state)
                    ? duration(s.seconds) || "Done"
                    : "Not finished"}
                </span>
              </li>
            ))}
          </ul>
        </section>
      </div>
    </>
  );
}
