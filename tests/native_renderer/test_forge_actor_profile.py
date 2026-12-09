"""BUILD166 Forge-Profile actor clocks: the device writer (forge_actor_profile.cpp
fixture) through analyze_forge_gameplay.py, on a synthetic level-8 receipt."""
import csv
import hashlib
import json
import stat
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / "tools/native_renderer/pipeline"))
from analyze_forge_gameplay import TICK_HZ, actor_names, analyze

PHASES = ("worker_start_tick,source_2d_ticks,bridge_ticks,draw_ticks,game_completed_during_worker_ticks,"
          "route_2d,total_bank_loads,total_evictions,validate_ticks,begin_ticks,resources_ticks,dynamic_ticks,"
          "preflight_ticks,plan_ticks,geometry_ticks,compose_ticks,finish_ticks,"
          "native_2d_draws,fallback_2d,tone_2d,upload_2d_bytes,"
          "profiled,logic_ticks,capture_ticks,skin_ticks,capture_models,capture_materials_ticks,"
          "capture_poses_ticks,capture_normals_ticks,capture_lighting_ticks,capture_append_ticks,"
          "validate_lighting_ticks,preflight_models_ticks,preflight_2d_ticks,preflight_shadows_ticks").split(",")
LEVEL = ("window,action,observed_level,area,character,scene,frame,end_tick,update_ticks,render_ticks,bank_ticks,"
         "gpu_us,error,package_sd_reads,package_sd_bytes,package_play_sd_reads,preload_misses").split(",") + PHASES
STATES = "window,action,updates,controlled,paused,start_x,start_y,start_z,end_x,end_y,end_z,airborne_jump_updates,reported"
LOGIC = 26811  # 0.1 ms
CAPTURE, SKIN = 1000, 500


def write_csv(path, header, rows):
    with path.open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=header)
        writer.writeheader()
        writer.writerows(rows)


def main(fixture):
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        subprocess.run([fixture, work], check=True)
        frame = 0
        level_rows = []
        for window, count in (("3", 4), ("5", 3)):
            for _ in range(count):
                frame += 1
                row = dict.fromkeys(LEVEL, "0")
                row.update(window=window, action="correr" if window == "3" else "nadar", observed_level="8",
                           scene="3", frame=str(frame), end_tick=str(frame * TICK_HZ // 30),
                           update_ticks=str(LOGIC + CAPTURE + SKIN), render_ticks="100000", profiled="1",
                           logic_ticks=str(LOGIC), capture_ticks=str(CAPTURE), skin_ticks=str(SKIN), capture_models="9")
                level_rows.append(row)
        write_csv(work / "level-08.csv", LEVEL, level_rows)
        write_csv(work / "states-08.csv", STATES.split(","),
                  [dict(zip(STATES.split(","), (w, a, "10", "10", "0", "0", "0", "0", "0", "0", "0", "-1", "1")))
                   for w, a in (("3", "correr"), ("5", "nadar"))])
        (work / "summary.csv").write_text(
            "level,reports,windows,intervals,empty_windows,overflow,render_errors,verdict,detail,boot,transition_action,missing_actions\n"
            "8,2,2,5,0,0,0,pass,,0,,\n")
        (work / "stage.txt").write_text("SM64DS 7 1 0")

        def receipt():
            files = {p.name: {"sha256": hashlib.sha256(p.read_bytes()).hexdigest()}
                     for p in [*work.glob("*.csv"), work / "stage.txt"]}
            (work / "receipt.json").write_text(json.dumps(dict(run="host", source_sha256="host", state="host", files=files)))

        # Names: the id table (read at analysis time) and the ELF's vtables via nm.
        names_tsv = work / "names.tsv"
        names_tsv.write_text("3\tSTAGE\t0x0\n147\tFISH\t0x0\n191\tPLAYER\t0x0\n")
        nm = work / "nm"
        nm.write_text("#!/bin/sh\necho '0210a83c V vtable for Player'\necho '020a0000 V vtable for daFish_c'\n")
        nm.chmod(nm.stat().st_mode | stat.S_IEXEC)
        names = actor_names(names_tsv, work / "fake.elf", nm)
        assert names[0][147] == "FISH" and names[1][0x0210a844] == "Player" and names[1][0x020a0008] == "daFish_c"

        receipt()
        level, = analyze(work, class_names=names)["levels"]
        assert level["verdict"] == "pass" and level["budget"]["images"] == 7
        profile = level["actor_profile"]
        assert profile["windows"] == 2 and profile["frames"] == 5 and profile["dropped"] is None
        assert profile["profiled_images"] == 7
        ms = lambda ticks: round(ticks * 1000 / TICK_HZ, 4)
        assert profile["logic_mean_ms"] == ms(LOGIC)
        assert profile["capture_skin_mean_ms"] == ms(CAPTURE) + ms(SKIN)
        assert profile["clock_reads_per_frame"] == round((57 + 37) / 5, 1)
        assert profile["overhead_ms_per_frame"] == ms((57 + 37) * 120 / 5)
        fish = profile["top_by_mean"][0]
        assert (fish["kind"], fish["id"], fish["debug_name"], fish["cpp_class"]) == ("behavior", 147, "FISH", "daFish_c")
        assert fish["mean_ms"] == ms(806000 / 5) and fish["max_ms"] == ms(800000)
        assert fish["p99_ms"] == ms(800000) and fish["p50_ms"] < 0.01
        assert fish["calls_per_frame"] == 2.0 and fish["share_of_logic"] == round(ms(806000 / 5) / ms(LOGIC), 4)
        by_key = {(c["kind"], c["id"]): c for c in profile["top_by_mean"]}
        ground = by_key[("collision_ground", 191)]
        assert ground["debug_name"] == "PLAYER" and ground["cpp_class"] == "Player" and ground["mean_ms"] == ms(3500 / 5)
        render = by_key[("render", 191)]
        assert render["share_of_logic"] is None and render["mean_ms"] == ms(4500 / 5)
        assert profile["render_pass_ms"] == ms(4500 / 5)
        assert profile["top_by_p99"][0]["id"] == 147
        assert profile["phases"]["vblank_present_1a4bc"]["mean_ms"] == ms(250000 / 5)
        assert profile["phases"]["process_manager"]["calls_per_frame"] == 1.0
        # Logic side: every logic kind and phase but the VBlank/present wait.
        logic_side = 806000 + 16500 + 10000 + 3500 + 500 + 200 + 150
        assert profile["logic_side_ms"] == ms(logic_side / 5)
        assert profile["attributed_ms"]["max_ms"] == ms(807070)

        # Every actor window must be a recorded harness window.
        with (work / "actors-08.csv").open() as f:
            text = f.read()
        (work / "actors-08.csv").write_text(text.replace("\n5,", "\n6,"))
        receipt()
        try:
            analyze(work, class_names=names)
        except ValueError as error:
            assert "actors-08.csv" in str(error)
        else:
            raise AssertionError("an unknown actor window was accepted")
        # Without actors-NN.csv the receipt analyzes as before.
        (work / "actors-08.csv").unlink()
        receipt()
        assert "actor_profile" not in analyze(work)["levels"][0]
    print("forge actor profile analyzer ok")


if __name__ == "__main__":
    main(sys.argv[1])
