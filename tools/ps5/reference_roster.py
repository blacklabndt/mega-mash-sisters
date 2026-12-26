"""Validate desktop NRO traces and print the union of modules needed by the observed runs."""
import argparse
import csv
import struct
from pathlib import Path


def game_modules(root):
    modules = {}
    for image in sorted((root / "dump/nro").glob("*.nro")):
        with image.open("rb") as stream:
            header = stream.read(96)
        if len(header) != 96 or header[16:20] != b"NRO0":
            raise ValueError(f"Invalid NRO header in {image}")
        key = header[64:96].hex().upper().rstrip("0") or "0"
        if key in modules:
            raise ValueError(f"Duplicate runtime build ID {key}")
        modules[key] = image.stem
    if len(modules) != 98:
        raise ValueError(f"Expected 98 optional modules, found {len(modules)}")
    return modules


def observed_startup(path, raw_ids):
    """Return only genuine requests seen before the title input, including a final unavailable request."""
    names = set()
    with path.open(newline="", encoding="utf-8") as stream:
        for sequence, row in enumerate(csv.DictReader(stream, delimiter="\t"), 1):
            if int(row["sequence"]) != sequence or (sequence == 1 and row["event"] != "startup"):
                raise ValueError(f"{path}: invalid startup trace at {sequence}")
            if row["event"] == "sampled-A":
                break
            if row["event"] == "request":
                name = raw_ids.get(row["build_id"])
                if name is None:
                    raise ValueError(f"{path}: unknown raw build ID at {sequence}")
                names.add(name)
    if not names:
        raise ValueError(f"{path}: no startup requests")
    return names


def read_run(path, modules, menu_sequence):
    requests, bound, ready = set(), set(), set()
    init_thread = {}
    start_seen = False
    capture_seen = False
    sampled_input = False
    notice_path = path.parent / 'first-play-ack.txt'
    notice_frame = int(notice_path.read_text()) if notice_path.is_file() else None
    notice_seen = notice_sampled = False
    menu_seen = False
    sequence = 0
    with path.open(newline="", encoding="utf-8") as stream:
        for sequence, row in enumerate(csv.DictReader(stream, delimiter="\t"), 1):
            event = row["event"]
            key = row["build_id"].rstrip("0") or "0"
            if int(row["sequence"]) != sequence or (sequence == 1 and event != "startup"):
                raise ValueError(f"{path}: broken trace at row {sequence}")
            if event == "startup":
                if start_seen:
                    raise ValueError(f"{path}: multiple launches in one file")
                start_seen = True
            elif event == "request":
                if len(row["build_id"]) != 64 or key not in modules:
                    raise ValueError(f"{path}: unexpected requested ID {row['build_id']}")
                requests.add(key)
            elif event in ("bound", "init-complete", "reuse", "first-dispatch"):
                if key not in requests or modules.get(key) != row["module"]:
                    raise ValueError(f"{path}: unmatched {event} for {key}")
                if event == "bound":
                    if key in bound:
                        raise ValueError(f"{path}: duplicate bind of {key}")
                    bound.add(key)
                    init_thread[key] = row["thread"]
                elif key not in bound:
                    raise ValueError(f"{path}: {event} before binding {key}")
                elif key not in ready and row["thread"] != init_thread[key]:
                    raise ValueError(f"{path}: {event} on another thread before {key} finished initialization")
                elif event == "init-complete":
                    if key in ready:
                        raise ValueError(f"{path}: duplicate initialization of {key}")
                    ready.add(key)
            elif event == "frame-capture":
                frame = path.parent / "frames" / f"frame_{int(row['base'], 16):03}.bmp"
                with frame.open("rb") as image:
                    header = image.read(26)
                if (len(header) != 26 or header[:2] != b"BM" or frame.stat().st_size < 54 or
                    struct.unpack_from("<I", header, 2)[0] != frame.stat().st_size):
                    raise ValueError(f"{path}: missing or incomplete frame {frame.name}")
                capture_seen = True
                if sequence == notice_frame:
                    text = (path.parent / 'screen-text.log').read_text(encoding='utf-8').splitlines()
                    notice_seen = sampled_input and any(line.startswith(frame.name + chr(9)) and 'milestones' in line.lower() and 'started playing' in line.lower() for line in text)
            elif event == "sampled-A":
                if sampled_input and notice_seen and not notice_sampled:
                    notice_sampled = True
                elif not capture_seen or sampled_input:
                    raise ValueError(f"{path}: expected one sampled A press after the first frame")
                sampled_input = True
            elif event != "unload-request":
                raise ValueError(f"{path}: unexpected or failed event {event}")
            if sequence == menu_sequence:
                if event != "frame-capture" or not sampled_input:
                    raise ValueError(f"{path}: menu cutoff must be a captured frame after the sampled A press")
                menu_seen = True
    if (notice_frame is not None and (not notice_sampled or menu_sequence <= notice_frame)) or not menu_seen or not start_seen or ready != requests:
        raise ValueError(f"{path}: missing startup or incomplete module initialization")
    return {modules[key] for key in ready}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("traces", nargs=2, type=Path, help="Two independent runs through the observed milestone")
    parser.add_argument("--menu-sequences", type=int, nargs=2, required=True,
                        help="Last sequence captured when the main menu was visually confirmed in each run")
    args = parser.parse_args()
    if args.traces[0].samefile(args.traces[1]):
        parser.error("Two distinct traces are required")
    registry = game_modules(Path(__file__).resolve().parents[2])
    selected = set.union(*(read_run(path, registry, end) for path, end in zip(args.traces, args.menu_sequences)))
    print("\n".join(sorted(selected)))
