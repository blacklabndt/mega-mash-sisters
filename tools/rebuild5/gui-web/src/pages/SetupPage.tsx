import {
  Alert,
  Button,
  Label,
  Select,
  TextInput,
  ToggleSwitch,
} from "flowbite-react";
import { useEffect, useState } from "react";
import type { Act, Field, Setup, Value } from "../api";
import { call } from "../api";
import { Bad, Done, Wait } from "../icons";
import { Ask, Bar } from "../parts";
import { GREEN, LINE, QUIET, RED } from "../words";

export function SetupPage({
  act,
  say,
}: {
  act: Act;
  say: (text: string) => void;
}) {
  const [setup, setSetup] = useState<Setup | null>(null);
  const [asking, setAsking] = useState(false);

  useEffect(() => {
    call<Setup>("setup").then(setSetup, () => undefined); // App shows when the tool does not answer
  }, []);

  const save = async (values: Record<string, Value>, done: string) => {
    const now = await act<Setup>("setup", { values });
    if (now) {
      setSetup(now);
      say(done);
    }
    return Boolean(now);
  };
  const browse = async (field: Field) => {
    const chosen = await act<{ value: string | null }>("browse", {
      name: field.name,
    });
    if (chosen?.value && chosen.value !== field.value)
      await save({ [field.name]: chosen.value }, "Saved");
  };
  const all = setup?.sections.flatMap((s) => s.fields) ?? [];
  const missing = all.filter((f) => f.found === false).length;

  return (
    <>
      <Bar title="Setup">
        {setup?.changed && (
          <Button size="sm" color="alternative" onClick={() => setAsking(true)}>
            Restore original settings
          </Button>
        )}
      </Bar>
      <div className="grow space-y-6 overflow-y-auto px-4 py-4">
        {setup?.problem && <Alert color="failure">{setup.problem}</Alert>}
        {setup && !setup.problem && (
          <p className="text-sm">
            {missing
              ? `${missing === 1 ? "One place is" : `${missing} places are`} missing. Show the tool where to look.`
              : "Every file and folder that the tool needs is in its place."}{" "}
            <span className={QUIET}>Changes are saved at once.</span>
          </p>
        )}
        {setup?.wrong.map((text) => (
          <Alert key={text} color="warning">
            {text}
          </Alert>
        ))}
        {setup?.sections.map(({ title, fields }) => (
          <section key={title}>
            <h2 className="mb-1 text-sm font-semibold">{title}</h2>
            <ul
              className={`divide-y divide-gray-200 border-y dark:divide-gray-700 ${LINE}`}
            >
              {fields.map((field) => (
                <Row
                  key={`${field.name} ${field.value}`}
                  field={field}
                  save={(value) => save({ [field.name]: value }, "Saved")}
                  browse={() => browse(field)}
                />
              ))}
            </ul>
          </section>
        ))}
        {setup && (
          <p className={`text-xs ${QUIET}`}>
            Only the places are shown. The window never opens your key files,
            and it never changes rebuild5.toml.
          </p>
        )}
      </div>
      {asking && (
        <Ask
          title="Restore the original settings?"
          no="Keep my changes"
          close={() => setAsking(false)}
          answers={[
            {
              text: "Restore settings",
              run: () =>
                save(
                  Object.fromEntries(all.map((f) => [f.name, f.original])),
                  "Original settings restored",
                ),
            },
          ]}
        >
          <p>
            All settings go back to what rebuild5.toml says. Your files are not
            touched.
          </p>
        </Ask>
      )}
    </>
  );
}

const LOOK = {
  yes: { Icon: Done, tone: GREEN, word: "Found" },
  no: { Icon: Bad, tone: RED, word: "Missing" },
  none: { Icon: Wait, tone: QUIET, word: "Not set" },
};

function Status({ field }: { field: Field }) {
  if (field.kind !== "file" && field.kind !== "folder") return <span />;
  if (field.found === null && field.value !== "") return <span />;
  const { Icon, tone, word } =
    LOOK[field.found === null ? "none" : field.found ? "yes" : "no"];
  return (
    <span className={`flex items-center gap-1 text-xs font-medium ${tone}`}>
      <Icon className="h-4 w-4" />
      {word}
    </span>
  );
}

function Row({
  field,
  save,
  browse,
}: {
  field: Field;
  save: (value: Value) => Promise<boolean>;
  browse: () => void;
}) {
  const { name, label, kind, choices } = field;
  const [text, setText] = useState(String(field.value));
  const leave = async () => {
    if (text.trim() !== String(field.value) && !(await save(text)))
      setText(String(field.value));
  };
  return (
    <li className="grid grid-cols-[1fr_auto] items-center gap-x-3 gap-y-1 py-2 min-[760px]:grid-cols-[14rem_5.5rem_1fr_5rem]">
      <Label htmlFor={name}>
        {label}
        {field.optional && (
          <span className={`font-normal ${QUIET}`}> (if needed)</span>
        )}
      </Label>
      <Status field={field} />
      <div className="min-w-0">
        {kind === "switch" ? (
          <ToggleSwitch
            id={name}
            sizing="sm"
            aria-label={label}
            checked={field.value === true}
            onChange={(on) => void save(on)}
          />
        ) : choices ? (
          <Select
            id={name}
            sizing="sm"
            value={String(field.value)}
            onChange={(e) => void save(e.target.value)}
          >
            {Object.entries(choices).map(([value, words]) => (
              <option key={value} value={value}>
                {value}: {words}
              </option>
            ))}
          </Select>
        ) : (
          <TextInput
            id={name}
            sizing="sm"
            value={text}
            title={String(field.value)}
            readOnly={!field.typed}
            inputMode={kind === "number" ? "numeric" : undefined}
            spellCheck={false}
            onChange={(e) => setText(e.target.value)}
            onBlur={leave}
            onKeyDown={(e) => e.key === "Enter" && e.currentTarget.blur()}
          />
        )}
      </div>
      {(kind === "file" || kind === "folder") && (
        <Button
          size="sm"
          color="alternative"
          onClick={browse}
          aria-label={`Browse for ${label}`}
        >
          Browse
        </Button>
      )}
    </li>
  );
}
