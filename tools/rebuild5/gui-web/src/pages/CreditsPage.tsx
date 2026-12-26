import { Button } from "flowbite-react";
import type { Act } from "../api";
import credits from "../credits.json";
import { Bar } from "../parts";
import { LINE, QUIET } from "../words";

const GROUPS = [
  ["bundle", "Tools and sources", "What the build uses."],
  ["app", "In this window", "What the window itself is made of."],
] as const;

/** Whose work this is. credits.json has the list. */
export function CreditsPage({ act }: { act: Act }) {
  const list = `divide-y divide-gray-200 border-y text-sm dark:divide-gray-700 ${LINE}`;
  return (
    <>
      <Bar title="Credits">
        <Button
          size="sm"
          color="alternative"
          onClick={() => act("open-notices", { what: "licences" })}
        >
          Licence texts
        </Button>
        <Button
          size="sm"
          data-main
          onClick={() => act("open-notices", { what: "notices" })}
        >
          Open notices
        </Button>
      </Bar>
      <div className="grow space-y-6 overflow-y-auto px-4 py-4">
        <div className="max-w-prose space-y-2 text-sm">
          <p>
            This app stands on the work of many people. Thank you to all of
            them, above all to the makers of OpenSmash.
          </p>
          <p className={QUIET}>
            The tool and the port are under the GNU GPL, version 3 or later. The
            other parts have the licences below. The banner is original artwork.
          </p>
          <Button
            size="xs"
            color="alternative"
            onClick={() => act("open-notices", { what: "readme" })}
          >
            How to use the tool
          </Button>
        </div>
        {GROUPS.map(([where, title, text]) => (
          <section key={where}>
            <h2 className="text-sm font-semibold">{title}</h2>
            <p className={`mb-1 text-xs ${QUIET}`}>{text}</p>
            <ul className={list}>
              {credits.parts
                .filter((part) => part.where === where)
                .map((part) => (
                  <li
                    key={part.name}
                    className="can-select grid gap-x-4 py-2 min-[760px]:grid-cols-2"
                  >
                    <div className="min-w-0 break-words">
                      <p className="font-medium">{part.name}</p>
                      <p className={`text-xs leading-5 ${QUIET}`}>{part.use}</p>
                    </div>
                    <div className="min-w-0 break-words">
                      <p>{part.licence}</p>
                      {part.version && (
                        <p className={`text-xs leading-5 ${QUIET}`}>
                          Version {part.version}
                        </p>
                      )}
                    </div>
                  </li>
                ))}
            </ul>
          </section>
        ))}
        <section>
          <h2 className="text-sm font-semibold">Never included</h2>
          <p className={`mb-1 text-xs ${QUIET}`}>
            What you bring yourself, and what nobody may pass on.
          </p>
          <ul className={list}>
            {credits.never.map((item) => (
              <li key={item.name} className="can-select py-2 break-words">
                <p className="font-medium">{item.name}</p>
                <p className={`text-xs leading-5 ${QUIET}`}>{item.why}</p>
              </li>
            ))}
          </ul>
        </section>
      </div>
    </>
  );
}
