import { Button, Modal, ModalBody, ModalFooter } from "flowbite-react";
import type { ReactNode } from "react";
import { LINE } from "./words";

/** The top of every screen: its name, and its commands at the right. */
export function Bar({
  title,
  children,
}: {
  title: string;
  children?: ReactNode;
}) {
  return (
    <header
      className={`flex min-h-14 shrink-0 flex-wrap items-center gap-x-3 gap-y-2 border-b px-4 py-2 ${LINE}`}
    >
      <h1 className="grow text-lg font-semibold">{title}</h1>
      {children}
    </header>
  );
}

export interface Answer {
  text: string;
  run: () => void;
  color?: string;
}

/** A question. The first button changes nothing and has the focus; Escape means the same. */
export function Ask({
  title,
  children,
  no,
  answers,
  close,
}: {
  title: string;
  children: ReactNode;
  no: string;
  answers: Answer[];
  close: () => void;
}) {
  return (
    <Modal show size="lg" dismissible onClose={close} aria-label={title}>
      <ModalBody>
        <h2 className="text-lg font-semibold">{title}</h2>
        <div className="mt-2 space-y-3 text-sm text-gray-700 dark:text-gray-300">
          {children}
        </div>
      </ModalBody>
      <ModalFooter>
        <Button size="sm" color="alternative" onClick={close} autoFocus>
          {no}
        </Button>
        {answers.map(({ text, run, color }) => (
          <Button
            key={text}
            size="sm"
            color={color ?? "default"}
            onClick={() => {
              close();
              run();
            }}
          >
            {text}
          </Button>
        ))}
      </ModalFooter>
    </Modal>
  );
}
