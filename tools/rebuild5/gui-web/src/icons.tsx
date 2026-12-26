import type { ComponentProps } from "react";
import type { StageState } from "./api";

type P = ComponentProps<"svg">;

const Icon = ({ d, ...props }: P & { d: string }) => (
  <svg fill="none" viewBox="0 0 24 24" aria-hidden {...props}>
    <path
      stroke="currentColor"
      strokeLinecap="round"
      strokeLinejoin="round"
      strokeWidth="2"
      d={d}
    />
  </svg>
);

const RING = "M21 12a9 9 0 1 1-18 0 9 9 0 0 1 18 0Z";

export const Folder = (p: P) => (
  <Icon
    {...p}
    d="M3 7a2 2 0 0 1 2-2h4l2 2h8a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V7Z"
  />
);
export const Shield = (p: P) => (
  <Icon
    {...p}
    d="m9 12 2 2 4-4m-3-9 8 3v6c0 5-3.5 8.5-8 11-4.5-2.5-8-6-8-11V4l8-3Z"
  />
);
export const Play = (p: P) => <Icon {...p} d="M8 5v14l11-7L8 5Z" />;
export const Report = (p: P) => (
  <Icon
    {...p}
    d="M9 4H6a1 1 0 0 0-1 1v15a1 1 0 0 0 1 1h12a1 1 0 0 0 1-1V5a1 1 0 0 0-1-1h-3M9 3h6v3H9V3Zm0 11 2 2 4-4"
  />
);
export const Mods = (p: P) => (
  <Icon {...p} d="M4 4h6v6H4V4Zm10 0h6v6h-6V4ZM4 14h6v6H4v-6Zm13 0v6m-3-3h6" />
);
export const Heart = (p: P) => (
  <Icon
    {...p}
    d="M12 20s-7.5-4.6-9-9.3C2 7.500 4 5 6.700 5c2.200 0 4 1.300 5.300 3.300C13.300 6.300 15.100 5 17.300 5 20 5 22 7.500 21 10.700 19.500 15.400 12 20 12 20Z"
  />
);
export const Quit = (p: P) => (
  <Icon {...p} d="M14 8V5H5v14h9v-3m-4-4h11m-3-3 3 3-3 3" />
);
export const Done = (p: P) => (
  <Icon {...p} d={"m8.5 12 2.5 2.5 4.5-5" + RING} />
);
export const Bad = (p: P) => <Icon {...p} d={"m9 9 6 6m0-6-6 6" + RING} />;
export const Warn = (p: P) => (
  <Icon
    {...p}
    d="M12 9v4m0 3.5v.01M10.3 4 2.6 17.5A2 2 0 0 0 4.3 20.5h15.4a2 2 0 0 0 1.7-3L13.7 4a2 2 0 0 0-3.4 0Z"
  />
);
export const Wait = (p: P) => <Icon {...p} strokeDasharray="2 3.65" d={RING} />;
export const Running = ({ className, ...p }: P) => (
  <Icon
    {...p}
    className={`motion-safe:animate-spin ${className ?? ""}`}
    d="M21 12a9 9 0 1 1-9-9"
  />
);

const SHAPE: Partial<Record<StageState, (p: P) => React.JSX.Element>> = {
  running: Running,
  done: Done,
  skipped: Done,
  finished: Done,
  failed: Bad,
  stopped: Warn,
  interrupted: Warn,
  "would run": Play,
};

export function StageIcon({ state, ...props }: P & { state: StageState }) {
  const Shape = SHAPE[state] ?? Wait;
  return <Shape {...props} />;
}
