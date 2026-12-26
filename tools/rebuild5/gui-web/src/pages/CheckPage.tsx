import { Alert, Button } from "flowbite-react";
import type { Act, Check } from "../api";
import { Bad, Done, Running, Warn } from "../icons";
import { Bar } from "../parts";
import { AMBER, BLUE, GREEN, LINE, QUIET, RED, capital, count } from "../words";

const LEVEL = {
  ok: { Icon: Done, tone: GREEN, word: "Fine" },
  warn: { Icon: Warn, tone: AMBER, word: "Warning" },
  fail: { Icon: Bad, tone: RED, word: "Problem" },
};

function verdict(check: Check) {
  if (check.running)
    return { Icon: Running, tone: BLUE, text: "Checking the results" };
  if (check.failures === null)
    return check.over
      ? { Icon: Bad, tone: RED, text: "The check did not finish" }
      : null;
  if (check.failures)
    return {
      Icon: Bad,
      tone: RED,
      text: `${count(check.failures, "result")} missing or not valid`,
    };
  if (check.warnings)
    return {
      Icon: Warn,
      tone: AMBER,
      text: `Usable, with ${count(check.warnings, "warning")}`,
    };
  return { Icon: Done, tone: GREEN, text: "Everything is made and valid" };
}

export function CheckPage({ check, act }: { check: Check; act: Act }) {
  const shown = verdict(check);
  return (
    <>
      <Bar title="Check">
        {check.running ? (
          <Button
            size="sm"
            color="alternative"
            data-stop
            onClick={() => act("stop-check", {})}
          >
            Cancel check
          </Button>
        ) : (
          <Button size="sm" data-main onClick={() => act("check", {})}>
            {check.over ? "Check again" : "Check now"}
          </Button>
        )}
      </Bar>
      <div className="grow space-y-5 overflow-y-auto px-4 py-4">
        {shown ? (
          <div aria-live="polite">
            <p
              id="verdict"
              className={`flex items-center gap-2 text-xl font-semibold ${shown.tone}`}
            >
              <shown.Icon className="h-5 w-5" />
              {shown.text}
            </p>
            {check.failures !== null && (
              <p className={`mt-1 text-sm ${QUIET}`}>
                {count(check.failures, "problem")},{" "}
                {count(check.warnings ?? 0, "warning")}, {check.ok} fine
                {check.when &&
                  `. Checked at ${new Date(check.when * 1000).toLocaleTimeString([], { hour: "2-digit", minute: "2-digit" })}`}
              </p>
            )}
          </div>
        ) : (
          <div className="max-w-prose text-sm">
            <p className="font-medium">
              See what is made already and whether it is valid.
            </p>
            <p className={`mt-1 ${QUIET}`}>
              The check asks every stage about its results. Before the first
              build every stage says that something is missing. It changes
              nothing.
            </p>
          </div>
        )}
        {check.over && check.failures === null && check.other.length > 0 && (
          <Alert color="failure">
            <span className="can-select font-mono text-xs break-words whitespace-pre-wrap">
              {check.other.join("\n")}
            </span>
          </Alert>
        )}
        {check.sections.map((section) => (
          <section key={section.title}>
            <h2 className="mb-1 text-sm font-semibold">
              {capital(section.title)}
            </h2>
            <ul
              className={`divide-y divide-gray-200 border-y text-sm dark:divide-gray-700 ${LINE}`}
            >
              {section.items.map((item, i) => {
                const { Icon, tone, word } = LEVEL[item.level];
                return (
                  <li key={i} className="flex gap-2 py-1.5">
                    <Icon className={`h-5 w-5 shrink-0 ${tone}`} />
                    <div className="can-select min-w-0 break-words">
                      <span
                        className={
                          item.level === "ok"
                            ? "sr-only"
                            : `font-medium ${tone}`
                        }
                      >
                        {word}:{" "}
                      </span>
                      {item.text}
                      {item.more.map((line, j) => (
                        <p key={j} className={`text-xs leading-5 ${QUIET}`}>
                          {line}
                        </p>
                      ))}
                    </div>
                  </li>
                );
              })}
            </ul>
          </section>
        ))}
      </div>
    </>
  );
}
