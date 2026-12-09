"""Summarize completed renderer intervals within each physically recorded action."""
import argparse
from bisect import bisect_left
import csv
import hashlib
import json
import math
import os
from itertools import accumulate
from collections import defaultdict
from pathlib import Path

TICK_HZ = 268111856

HITCH_TICKS = ("update_ticks", "render_ticks", "source_2d_ticks", "bridge_ticks", "draw_ticks",
               "validate_ticks", "begin_ticks", "resources_ticks", "dynamic_ticks", "preflight_ticks",
               "plan_ticks", "geometry_ticks", "compose_ticks", "finish_ticks")
HITCH_FIELDS = ("run", "source_sha256", "level", "area", "window", "action", "previous_frame", "frame",
                "interval_ms", "before_worker_ms", "loads", "evictions", "sd_reads", "sd_bytes", "route_2d", "error",
                *(field.removesuffix("_ticks") + "_ms" for field in HITCH_TICKS))
PREPARE_PHASES = ("wait", "dialogue", "seal", "engine_a", "map", "engine_b", "sky")


def read_preparation(stream):
    samples = {}
    for row in csv.DictReader(stream):
        key = (row["window"], row["scene"], row["frame"])
        phases = {name: int(row[name + "_ticks"]) for name in PREPARE_PHASES}
        if key in samples or min(phases.values()) < 0:
            raise ValueError("Repeated or invalid game-thread sample")
        samples[key] = (int(row["start_tick"]), phases)
    return samples

def hitch(report, level, previous, row, elapsed):
    def ms(ticks):
        return round(ticks * 1000 / TICK_HZ, 3)
    def change(key):
        if row.get(key) and previous.get(key):
            return int(row[key]) - int(previous[key])
    result = dict(run=report["run"], source_sha256=report["source_sha256"], level=level,
                  area=row["area"], window=row["window"], action=row["action"],
                  previous_frame=previous["frame"], frame=row["frame"], interval_ms=ms(elapsed),
                  before_worker_ms=(ms(int(row["worker_start_tick"])-int(previous["end_tick"]))
                                    if row.get("worker_start_tick") else None),
                  loads=change("total_bank_loads"), evictions=change("total_evictions"),
                  sd_reads=change("package_sd_reads"), sd_bytes=change("package_sd_bytes"),
                  route_2d=row.get("route_2d"), error=row.get("error"))
    for field in HITCH_TICKS:
        result[field.removesuffix("_ticks") + "_ms"] = ms(int(row[field])) if row.get(field) else None
    return result

def describe(intervals):
    ordered = sorted(intervals)
    if not ordered:
        return {"intervals": 0, "fps": None, "p95_ms": None, "p99_ms": None,
                "max_ms": None, "over_50ms": 0}
    def percentile(p):
        return round(ordered[math.ceil(len(ordered) * p) - 1], 3)
    return {"intervals": len(ordered), "fps": round(1000 * len(ordered) / sum(ordered), 3),
            "p95_ms": percentile(.95), "p99_ms": percentile(.99), "max_ms": round(ordered[-1], 3),
            "over_50ms": sum(x > 50 for x in ordered)}


def protocol_window(ticks):
    """DuskLight rule, evaluated within one uninterrupted action and boot."""
    ends = list(accumulate(ticks, initial=0))
    slow = list(accumulate((delta * 20 > TICK_HZ for delta in ticks), initial=0))
    worst = sustained = None
    for start, begin in enumerate(ends[:-1]):
        end = bisect_left(ends, begin + 2 * TICK_HZ, lo=start + 1)
        if end == len(ends):
            break
        elapsed, count = ends[end] - begin, end - start
        fps = count * TICK_HZ / elapsed
        worst = fps if worst is None else min(worst, fps)
        nslow = slow[end] - slow[start]
        if (count * TICK_HZ < 20 * elapsed and nslow >= 3 and 2 * nslow >= count
                and elapsed - max(ticks[start:end]) >= TICK_HZ):
            sustained = fps if sustained is None else min(sustained, fps)
    return (round(worst, 3) if worst is not None else None,
            round(sustained, 3) if sustained is not None else None)


# BUILD164 Forge-Profile columns (forge_phases.hpp SM64DS_FORGE_PROFILE):
# update_ticks = logic + capture + skin + source_2d.
CORE0_BUDGET_MS = 23.3  # locked 30 FPS with 30 % of the Old 3DS core left
PROFILE_UPDATE = ("logic_ticks", "capture_ticks", "skin_ticks", "source_2d_ticks")
PROFILE_CAPTURE = ("capture_materials_ticks", "capture_poses_ticks", "capture_normals_ticks",
                   "capture_lighting_ticks", "capture_append_ticks")
PROFILE_RENDER = ("validate_ticks", "begin_ticks", "resources_ticks", "dynamic_ticks", "preflight_ticks",
                  "plan_ticks", "geometry_ticks", "compose_ticks", "finish_ticks", "validate_lighting_ticks",
                  "preflight_models_ticks", "preflight_2d_ticks", "preflight_shadows_ticks")


def worst_window_fps(ticks, seconds=1):
    """Lowest frame rate over any whole `seconds` window of consecutive intervals."""
    ends = list(accumulate(ticks, initial=0))
    worst = None
    for start, begin in enumerate(ends[:-1]):
        end = bisect_left(ends, begin + seconds * TICK_HZ, lo=start + 1)
        if end == len(ends):
            break
        fps = (end - start) * TICK_HZ / (ends[end] - begin)
        worst = fps if worst is None else min(worst, fps)
    return round(worst, 3) if worst is not None else None


def budget(rows, window_ticks):
    """Core-0 cost per image (update + render) and where it goes, from a
    Forge-Profile receipt. Percentiles over every completed image; peaks per
    action. Render is the worker's wall time (it shares core 0 on Old 3DS)."""
    def ms(row, field):
        return int(row[field]) * 1000 / TICK_HZ
    def stats(values):
        ordered = sorted(values)
        if not ordered:
            return None
        pick = lambda p: round(ordered[min(len(ordered) - 1, math.ceil(len(ordered) * p) - 1)], 3)
        return dict(p50=pick(.5), p99=pick(.99), max=round(ordered[-1], 3))
    rows = [row for row in rows if row.get("profiled") == "1"]
    if not rows:
        return None
    core0 = [ms(r, "update_ticks") + ms(r, "render_ticks") for r in rows]
    result = dict(images=len(rows), core0_ms=stats(core0), budget_ms=CORE0_BUDGET_MS,
                  over_budget=sum(v > CORE0_BUDGET_MS for v in core0),
                  update_ms=stats([ms(r, "update_ticks") for r in rows]),
                  render_ms=stats([ms(r, "render_ticks") for r in rows]),
                  worst_1s_fps=min((fps for fps in (worst_window_fps(t) for t in window_ticks) if fps is not None), default=None))
    for group in (PROFILE_UPDATE, PROFILE_CAPTURE, PROFILE_RENDER):
        for field in group:
            if field in rows[0]:
                result[field.removesuffix("_ticks") + "_ms"] = stats([ms(r, field) for r in rows])
    result["capture_models"] = stats([int(r["capture_models"]) for r in rows])
    peaks = defaultdict(list)
    for row, value in zip(rows, core0):
        peaks[row["action"]].append((value, row))
    result["actions"] = {}
    for action, values in peaks.items():
        value, row = max(values, key=lambda pair: pair[0])
        result["actions"][action] = dict(
            images=len(values), core0_p99_ms=stats([v for v, _ in values])["p99"], peak_ms=round(value, 3), peak_frame=int(row["frame"]),
            peak_split_ms={field.removesuffix("_ticks"): round(ms(row, field), 3)
                           for field in (*PROFILE_UPDATE, "render_ticks", "preflight_ticks", "plan_ticks", "geometry_ticks")})
    return result


# BUILD166 Forge-Profile actor clocks (tests/native_renderer/forge_actor_profile.hpp):
# actors-NN.csv, exclusive ticks per (kind, actor class) and per engine phase.
ACTOR_KINDS_LOGIC = ("behavior", "init", "cleanup", "collision_ground", "collision_line", "collision_sphere",
                     "particles_update")
ACTOR_KINDS_RENDER = ("render", "particles_render")  # the game's render pass: holds the model capture and skin
NOT_LOGIC_PHASES = ("vblank_present_1a4bc", "attributed")
ACTOR_NO_CLASS = {510: "(no actor)", 511: "(id>=511)", 1023: "(other)"}
DEBUG_NAMES = Path(__file__).resolve().parents[3] / "upstream/symbols/actor_debug_names.tsv"


def actor_names(debug_tsv=None, elf=None, nm=None):
    """id -> debug name (the decomp's actor table, read at analysis time) and
    vptr -> C++ class (the Forge-Profile ELF's vtable symbols)."""
    import shutil
    import subprocess
    ids, vtables = {}, {}
    path = Path(debug_tsv) if debug_tsv else DEBUG_NAMES
    if path.is_file():
        for line in path.read_text().splitlines():
            fields = line.split("\t")
            if len(fields) >= 2 and fields[0].isdigit():
                ids[int(fields[0])] = fields[1]
    if elf:
        tool = nm or os.environ.get("ARM_NM") or shutil.which("arm-none-eabi-nm") or str(
            Path(os.environ.get("DEVKITARM", "/opt/devkitpro/devkitARM")) / "bin/arm-none-eabi-nm")
        listing = subprocess.run([tool, "-C", "--defined-only", elf], check=True, capture_output=True, text=True).stdout
        for line in listing.splitlines():
            address, _, name = line.split(" ", 2) if line.count(" ") >= 2 else (None, None, None)
            if name and name.startswith("vtable for "):
                # An Itanium vptr points two words into its vtable.
                vtables[int(address, 16) + 8] = name.removeprefix("vtable for ")
    return ids, vtables


def hist_percentile(hist, edges, zeros, q, max_ticks):
    """Per-frame percentile from the device histogram; `zeros` frames add to the first bucket."""
    counts = [hist[0] + zeros, *hist[1:]]
    total = sum(counts)
    if not total:
        return 0.0
    target = max(1, math.ceil(total * q))
    seen = 0
    for i, count in enumerate(counts):
        if seen + count >= target:
            low = edges[i - 1] if i else 0
            high = min(edges[i], max_ticks) if i < len(edges) else max_ticks
            if i == 0 and zeros and target <= zeros:
                return 0.0
            within = (target - seen) / count
            return low + (max(high, low) - low) * within
        seen += count
    return float(max_ticks)


def actor_profile(rows, profiled_rows, names=None, top=25):
    """Summarize actors-NN.csv for one level: top classes by mean and p99 ms
    per frame and their share of the logic column of level-NN.csv."""
    ids, vtables = names or ({}, {})
    ms = lambda ticks: round(ticks * 1000 / TICK_HZ, 4)
    edges = [int(field[4:-2]) * TICK_HZ // 1000000 for field in rows[0] if field.startswith("h_lt")] if rows else []
    buckets = [field for field in (rows[0] if rows else ()) if field.startswith("h_")]
    windows = [r for r in rows if r["kind"] == "window"]
    frames = sum(int(r["frames"]) for r in windows)
    if not frames:
        return dict(windows=len(windows), frames=0)
    reads = sum(int(r["calls"]) for r in windows)
    tick_cost = max(int(r["max_ticks"]) for r in windows)
    dropped = defaultdict(int)
    for r in rows:
        if r["kind"] == "dropped":
            dropped["window_slots"] += int(r["frames"])
            dropped["stack"] += int(r["calls"])
            dropped["records"] += int(r["sum_ticks"])
    keys = {}
    kinds = defaultdict(int)
    for r in rows:
        if r["kind"] in ("window", "dropped"):
            continue
        key = (r["kind"], int(r["id"]))
        k = keys.setdefault(key, dict(name=r["name"], vptr=0, frames=0, calls=0, sum=0, max=0,
                                      hist=[0] * len(buckets)))
        k["frames"] += int(r["frames"]); k["calls"] += int(r["calls"]); k["sum"] += int(r["sum_ticks"])
        k["max"] = max(k["max"], int(r["max_ticks"]))
        k["vptr"] = k["vptr"] or int(r["vptr"], 16)
        k["hist"] = [a + int(r[b]) for a, b in zip(k["hist"], buckets)]
        if not (r["kind"] == "phase" and r["name"] == "attributed"):
            kinds[r["kind"]] += int(r["sum_ticks"])

    def stats(k):
        zeros = max(0, frames - k["frames"]) if k["frames"] else frames
        return dict(mean_ms=ms(k["sum"] / frames),
                    p50_ms=ms(hist_percentile(k["hist"], edges, zeros, .5, k["max"])) if k["frames"] else None,
                    p99_ms=ms(hist_percentile(k["hist"], edges, zeros, .99, k["max"])) if k["frames"] else None,
                    max_ms=ms(k["max"]), calls_per_frame=round(k["calls"] / frames, 2))

    def mean_ms(field):
        values = [int(r[field]) for r in profiled_rows if field in r]
        return ms(sum(values) / len(values)) if values else None
    logic = mean_ms("logic_ticks")
    capture_skin = (mean_ms("capture_ticks") or 0) + (mean_ms("skin_ticks") or 0) if profiled_rows else None
    phases = {name: dict(stats(k), calls_per_frame=round(k["calls"] / frames, 2))
              for (kind, _), k in sorted(keys.items(), key=lambda item: -item[1]["sum"])
              if kind == "phase" for name in (k["name"],)}
    logic_side = sum(kinds[kind] for kind in ACTOR_KINDS_LOGIC) + sum(
        keys[key]["sum"] for key in keys if key[0] == "phase" and keys[key]["name"] not in NOT_LOGIC_PHASES)
    render_pass = sum(kinds[kind] for kind in ACTOR_KINDS_RENDER)
    classes = []
    for (kind, cid), k in sorted(keys.items(), key=lambda item: -item[1]["sum"]):
        if kind == "phase":
            continue
        entry = dict(kind=kind, id=cid, debug_name=ACTOR_NO_CLASS.get(cid) or ids.get(cid),
                     cpp_class=vtables.get(k["vptr"]), vptr=f"0x{k['vptr']:08x}" if k["vptr"] else None, **stats(k))
        # One clock read per scope boundary lands in the scope: about one read per call.
        entry["est_overhead_ms"] = ms(k["calls"] * tick_cost / frames)
        entry["share_of_logic"] = (round(entry["mean_ms"] / logic, 4)
                                   if logic and kind in ACTOR_KINDS_LOGIC else None)
        classes.append(entry)
    by_p99 = sorted((c for c in classes if c["p99_ms"] is not None), key=lambda c: -c["p99_ms"])[:top]
    attributed = next((dict(stats(k)) for (kind, _), k in keys.items() if kind == "phase" and k["name"] == "attributed"), None)
    render_minus = ms(render_pass / frames) - capture_skin if capture_skin is not None else None
    return dict(
        # frames: game updates folded in report windows; profiled_images: level-NN.csv
        # images of this level (one per update at the 30 Hz cadence). Far fewer
        # frames than images means the clocks stopped folding.
        windows=len(windows), frames=frames, profiled_images=len(profiled_rows),
        tick_cost_us=round(tick_cost * 1e6 / TICK_HZ, 3),
        clock_reads_per_frame=round(reads / frames, 1), overhead_ms_per_frame=ms(reads * tick_cost / frames),
        dropped=dict(dropped) or None, logic_mean_ms=logic, capture_skin_mean_ms=capture_skin,
        attributed_ms=attributed, kinds_ms={kind: ms(ticks / frames) for kind, ticks in sorted(kinds.items(), key=lambda i: -i[1])},
        logic_side_ms=ms(logic_side / frames), render_pass_ms=ms(render_pass / frames),
        render_minus_capture_skin_ms=round(render_minus, 4) if render_minus is not None else None,
        logic_coverage=(round((ms(logic_side / frames) + max(render_minus or 0, 0)) / logic, 3) if logic else None),
        phases=phases, top_by_mean=classes[:top], top_by_p99=by_p99)


def display_windows(samples):
    """Count top-screen requests consumed by GSP between adjacent VBlank callbacks."""
    windows = {}
    intervals = defaultdict(list)
    previous = None
    last_image = None
    for item in samples:
        row = {key: int(value) for key, value in item.items()}
        window = row["window"]
        # One pending request can still be consumed. Replacing a pending
        # request permanently removes its predecessor from the accepted count.
        accepted = row["top_submissions"] - row["replaced_before_ack"] - row["pending"]
        stats = windows.setdefault(window, dict(refreshes=0, comparable_pairs=0, unknown_pairs=0,
                                                accepted_buffers=0, elapsed_ticks=0, replaced=0,
                                                longest_repeat_refreshes=0))
        stats["refreshes"] += 1
        if previous is not None and previous[0]["window"] == window:
            last, last_accepted, repeats = previous
            ticks = row["tick"] - last["tick"]
            delta = accepted - last_accepted
            # A delayed IRQ may deliver several events back-to-back. Keep
            # their raw records, but do not assign an image to a guessed refresh.
            if (row["refresh"] == last["refresh"] + 1 and last["coherent"] and row["coherent"]
                    and TICK_HZ // 120 < ticks < TICK_HZ // 40 and delta in (0, 1)):
                stats["comparable_pairs"] += 1
                stats["accepted_buffers"] += delta
                stats["elapsed_ticks"] += ticks
                stats["replaced"] += row["replaced_before_ack"] - last["replaced_before_ack"]
                if delta:
                    if last_image is not None:
                        intervals[window][-1].append(row["tick"] - last_image)
                    else:
                        intervals[window].append([])
                    last_image = row["tick"]
                repeats = repeats + 1 if delta == 0 else 0
                stats["longest_repeat_refreshes"] = max(stats["longest_repeat_refreshes"], repeats)
            else:
                stats["unknown_pairs"] += 1
                last_image = None
                repeats = 0
        else:
            last_image = None
            repeats = 0
        previous = row, accepted, repeats
    for window, stats in windows.items():
        runs = intervals[window]
        stats["between_accepted_buffers"] = describe([t * 1000 / TICK_HZ for run in runs for t in run])
        worst = [fps for run in runs if (fps := protocol_window(run)[0]) is not None]
        stats["worst_2s_accepted_fps"] = min(worst, default=None)
        ticks = stats["elapsed_ticks"]
        stats["accepted_hz_in_comparable_pairs"] = round(stats["accepted_buffers"] * TICK_HZ / ticks, 3) if ticks else None
    return windows


def analyze(folder, protocol_rows=None, hitch_rows=None, class_names=None, actor_top=25):
    receipt = json.loads((folder / "receipt.json").read_text())
    # A receipt records collection, even when the game failed. Preserve both.
    def verified(name):
        path = folder / name
        if hashlib.sha256(path.read_bytes()).hexdigest() != receipt["files"][name]["sha256"]:
            raise ValueError(f"{path} differs from the physical run")
        return path
    result = []
    report = {"run": receipt["run"], "source_sha256": receipt["source_sha256"],
              "stage": verified("stage.txt").read_text().strip(), "verdict": receipt["state"],
              "reason": receipt.get("reason"), "levels": result}
    display = None
    if "display.csv" in receipt["files"]:
        with verified("display.csv").open() as f:
            display = list(csv.DictReader(f))
            report["top_gsp_windows"] = display_windows(display)
    preparation = None
    if "prepare.csv" in receipt["files"]:
        with verified("prepare.csv").open() as f:
            preparation = read_preparation(f)
        report["preparation"] = dict(samples=len(preparation), matched=0, unmatched_renderer=0, hitches=[])
    if "summary.csv" not in receipt["files"] and receipt["state"] == "failed":
        report["missing_summary"] = True
        return report
    with verified("summary.csv").open() as f:
        levels = list(csv.DictReader(f))
    segments = defaultdict(list)
    for row in levels:
        boots = segments[int(row["level"])]
        if int(row.get("boot", 0)) != len(boots) or (boots and boots[-1]["verdict"] != "reenter"):
            raise ValueError("Unexpected or duplicate boot in device summary")
        boots.append(row)
    for level_id, boots in segments.items():
        level = boots[-1]
        def total(field):
            return sum(int(boot[field]) for boot in boots)
        filename = f"level-{level_id:02}.csv"
        # A window can have input evidence but no completed render intervals.
        # Preserve those windows, including actions interrupted by a level exit.
        with verified(f"states-{level_id:02}.csv").open() as stream:
            state_rows = list(csv.DictReader(stream))
            states = {row["window"]: row for row in state_rows}
        if len(states) != len(state_rows) or len(states) != total("windows"):
            raise ValueError(f"Level {level_id} has missing or duplicate input windows")
        timed = defaultdict(list)
        per_window = defaultdict(list)
        profiled_rows, window_ticks = [], defaultdict(list)
        frame_counts = defaultdict(int)
        # data.sm64ds SD reads inside recorded windows (columns since the level
        # preload; None for older receipts). Gameplay must keep them at 0.
        package = dict(play_sd_reads=None, play_sd_bytes=None, preload_misses=None, windows_with_sd_reads=[])
        display_bounds = {}
        with verified(filename).open() as stream:
            previous = None
            for row in csv.DictReader(stream):
                frame_counts[row["window"]] += 1
                if display is not None and int(row["observed_level"]) == level_id:
                    tick = int(row["end_tick"])
                    bounds = display_bounds.setdefault(int(row["window"]), [tick, tick])
                    bounds[1] = tick
                phase_ms = None
                if preparation is not None:
                    sample = preparation.pop((row["window"], row["scene"], row["frame"]), None)
                    if sample is None:
                        report["preparation"]["unmatched_renderer"] += 1
                    else:
                        start, phases = sample
                        elapsed_prepare = sum(phases.values())
                        if (elapsed_prepare != int(row["source_2d_ticks"]) or
                                start + elapsed_prepare > int(row["worker_start_tick"])):
                            raise ValueError(f"{filename} disagrees with the producer timestamps")
                        report["preparation"]["matched"] += 1
                        phase_ms = {k: round(v * 1000 / TICK_HZ, 3) for k, v in phases.items()}
                if row["action"] != states[row["window"]]["action"]:
                    raise ValueError(f"{filename} input and render actions differ")
                if previous and previous["window"] == row["window"] and row.get("package_sd_reads"):
                    reads = int(row["package_play_sd_reads"]) - int(previous["package_play_sd_reads"])
                    read_bytes = int(row["package_sd_bytes"]) - int(previous["package_sd_bytes"])
                    misses = int(row["preload_misses"]) - int(previous["preload_misses"])
                    package["play_sd_reads"] = (package["play_sd_reads"] or 0) + reads
                    package["play_sd_bytes"] = (package["play_sd_bytes"] or 0) + (read_bytes if reads else 0)
                    package["preload_misses"] = (package["preload_misses"] or 0) + misses
                    if reads and int(row["window"]) not in package["windows_with_sd_reads"]:
                        package["windows_with_sd_reads"].append(int(row["window"]))
                if "profiled" in row and int(row["observed_level"]) == level_id:
                    profiled_rows.append(row)
                if previous and previous["window"] == row["window"]:
                    elapsed = int(row["end_tick"]) - int(previous["end_tick"])
                    if elapsed <= 0:
                        raise ValueError(f"{filename} has out-of-order frame times")
                    window_ticks[row["window"]].append(elapsed)
                    timed[row["action"]].append(elapsed * 1000 / TICK_HZ)
                    if phase_ms is not None and elapsed * 20 > TICK_HZ:
                        report["preparation"]["hitches"].append(dict(level=level_id, frame=int(row["frame"]),
                            window=int(row["window"]), action=row["action"], phases_ms=phase_ms))
                    if hitch_rows is not None and elapsed * 20 > TICK_HZ:
                        hitch_rows.append(hitch(report, level_id, previous, row, elapsed))
                    if protocol_rows is not None:
                        per_window[row["window"]].append(elapsed)
                previous = row
        if display is not None and len(segments) == 1 and len(boots) == 1:
            # A single-visit test can retain its last action label while the game
            # exits. Count refreshes inside the render evidence for this level.
            report["top_gsp_during_observed_level"] = display_windows(
                r for r in display if int(r["window"]) in display_bounds
                and display_bounds[int(r["window"])][0] <= int(r["tick"]) <= display_bounds[int(r["window"])][1])
        all_intervals = [value for values in timed.values() for value in values]
        if len(all_intervals) != total("intervals"):
            raise ValueError(f"{filename} interval count differs from the device summary")
        if protocol_rows is not None:
            for window, state in states.items():
                ticks = per_window[window]
                worst, sustained = protocol_window(ticks)
                protocol_rows.append(dict(run=report["run"], source_sha256=report["source_sha256"],
                    level=level_id, window=window, action=state["action"],
                    start_x=state.get("start_x"), start_y=state.get("start_y"), start_z=state.get("start_z"),
                    intervals=len(ticks), mean_fps=round(len(ticks)*TICK_HZ/sum(ticks), 3) if ticks else None,
                    worst_2s_fps=worst, sustained_under20_fps=sustained,
                    max_ms=round(max(ticks)*1000/TICK_HZ, 3) if ticks else None,
                    reported=state.get("reported")))
        def active_updates(action, field):
            samples = [int(state[field]) for state in states.values()
                       if state["action"] == action and state.get(field) is not None]
            return sum(samples) if samples else None

        missing = level["missing_actions"].split() if "missing_actions" in level else None
        names = dict.fromkeys([*(state["action"] for state in states.values()), *(missing or [])])
        actions = {}
        for name in names:
            attempts = [row for row in state_rows if row["action"] == name]
            actions[name] = describe(timed[name])
            if "boot" in level:
                windows = [dict(window=int(row["window"]), frames=frame_counts[row["window"]],
                                reported=int(row["reported"])) for row in attempts]
                actions[name].update(attempts=len(windows), reported=sum(w["reported"] for w in windows),
                                     windows=windows)
        if "boot" in level and sum(a["reported"] for a in actions.values()) != total("reports"):
            raise ValueError(f"Level {level_id} report count differs from its state evidence")
        result.append(dict(level=level_id, verdict="partial" if level["verdict"]=="reenter" else level["verdict"],
                           detail=level["detail"], reports=total("reports"), **describe(all_intervals),
                           empty_windows=total("empty_windows"), render_errors=max(int(b["render_errors"]) for b in boots),
                           missing_actions=missing, transitions=[
                               dict(boot=int(b["boot"]), action=b["transition_action"], detail=b["detail"])
                               for b in boots if b.get("transition_action")],
                           airborne_jump_updates=active_updates("salto", "airborne_jump_updates"),
                           paused_updates=active_updates("pausa", "paused"), package=package, actions=actions))
        if profiled_rows:
            result[-1]["budget"] = budget(profiled_rows, window_ticks.values())
        actors = f"actors-{level_id:02}.csv"
        if actors in receipt["files"]:
            with verified(actors).open() as stream:
                actor_rows = list(csv.DictReader(stream))
            known = {state_row["window"] for state_row in state_rows}
            if any(row["window"] not in known for row in actor_rows):
                raise ValueError(f"{actors} has windows absent from states-{level_id:02}.csv")
            result[-1]["actor_profile"] = actor_profile(actor_rows, profiled_rows, class_names, actor_top)
    if preparation is not None:
        report["preparation"]["unmatched_producer"] = len(preparation)
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path, nargs="+")
    parser.add_argument("--csv", type=Path, help="Write protocol measurements per physical action window")
    parser.add_argument("--hitches", type=Path, help="Write intervals over 50 ms with available phase timings")
    parser.add_argument("--elf", type=Path, help="Forge-Profile ELF: names actor classes by their vtables (actors-NN.csv)")
    parser.add_argument("--actor-names", type=Path, help=f"Actor id names TSV (default {DEBUG_NAMES})")
    parser.add_argument("--actor-top", type=int, default=25, help="Classes listed per level (actors-NN.csv)")
    parser.add_argument("--actor-table", type=Path, help="Write every level's actor classes and phases as one CSV")
    args = parser.parse_args()
    rows = [] if args.csv else None
    hitches = [] if args.hitches else None
    class_names = actor_names(args.actor_names, args.elf)
    reports = [analyze(folder, rows, hitches, class_names, args.actor_top) for folder in args.run]
    if args.actor_table:
        fields = ("run", "level", "kind", "id", "debug_name", "cpp_class", "mean_ms", "p50_ms", "p99_ms", "max_ms",
                  "calls_per_frame", "share_of_logic", "est_overhead_ms")
        with args.actor_table.open("w", newline="") as output:
            writer = csv.DictWriter(output, fieldnames=fields, extrasaction="ignore")
            writer.writeheader()
            for report in reports:
                for level in report.get("levels", ()):
                    profile = level.get("actor_profile") or {}
                    for name, phase in (profile.get("phases") or {}).items():
                        writer.writerow(dict(phase, run=report["run"], level=level["level"], kind="phase", debug_name=name))
                    for entry in profile.get("top_by_mean", ()):
                        writer.writerow(dict(entry, run=report["run"], level=level["level"]))
    if args.hitches:
        with args.hitches.open("w", newline="") as output:
            writer = csv.DictWriter(output, fieldnames=HITCH_FIELDS)
            writer.writeheader()
            writer.writerows(hitches)
    if args.csv:
        if not rows:
            parser.error("No physical action windows in these receipts")
        with args.csv.open("w", newline="") as output:
            writer = csv.DictWriter(output, fieldnames=list(rows[0]))
            writer.writeheader()
            writer.writerows(rows)
    print(json.dumps(reports, indent=2))
