#!/usr/bin/env python3
"""Read Palm IR key patterns on CardputerZero and emit configurable Linux keys."""

from __future__ import annotations

import argparse
import configparser
import json
import os
import pwd
import queue
import select
import signal
import shutil
import subprocess
import sys
import threading
import time
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parent
LOCAL_CONFIG = ROOT / "config/keymap.ini"
if not LOCAL_CONFIG.exists():
    LOCAL_CONFIG = ROOT / "work/palm-ir-remapper/config/keymap.ini"
if not LOCAL_CONFIG.exists():
    LOCAL_CONFIG = ROOT / "palm-ir-remapper-default-keymap.ini"
SYSTEM_ROOT = Path("/usr/share/APPLaunch/share/palm-ir-remapper")
LOCAL_TEMPLATES = ROOT / "config/palm_ir_templates.json"
if not LOCAL_TEMPLATES.exists():
    LOCAL_TEMPLATES = ROOT / "work/palm-ir-remapper/config/palm_ir_templates.json"
if not LOCAL_TEMPLATES.exists():
    LOCAL_TEMPLATES = ROOT / "palm-ir-pulse-templates.json"
DEFAULT_TEMPLATES = SYSTEM_ROOT / "palm_ir_templates.json" if (SYSTEM_ROOT / "palm_ir_templates.json").exists() else LOCAL_TEMPLATES
CALIB_CMD_PATH = Path("/tmp/palm-ir-calib-cmd.json")
CALIB_EVENTS_PATH = Path("/tmp/palm-ir-calib-events.jsonl")
STATE_PATH = Path("/tmp/palm-ir-state.json")


def user_config_dir() -> Path:
    override = os.environ.get("PALM_IR_CONFIG_DIR")
    if override:
        return Path(override)
    user = os.environ.get("SUDO_USER")
    if user:
        return Path(f"/home/{user}") / ".config/palm-ir-remapper"
    if os.geteuid() == 0:
        for candidate in sorted(Path("/home").glob("*/.config/palm-ir-remapper")):
            if candidate.is_dir():
                return candidate
        try:
            return Path(pwd.getpwuid(1000).pw_dir) / ".config/palm-ir-remapper"
        except KeyError:
            pass
    return Path(os.environ.get("HOME", "/root")) / ".config/palm-ir-remapper"


@dataclass
class Burst:
    start: float
    widths_us: tuple[int, ...]


def load_config(path: Path | None):
    config = configparser.ConfigParser(interpolation=None)
    config.optionxform = str
    paths = []
    if path:
        paths.append(path)
    else:
        system = SYSTEM_ROOT / "keymap.ini"
        paths.append(system if system.exists() else LOCAL_CONFIG)
        paths.append(user_config_dir() / "keymap.ini")
    if not config.read(paths):
        raise RuntimeError(f"cannot read mapping config: {paths}")
    return config


def load_templates(path: Path) -> dict[str, list[tuple[int, ...]]]:
    data = json.loads(path.read_text())
    user_path = user_config_dir() / "palm_ir_templates.json"
    if user_path.exists() and user_path.resolve() != path.resolve():
        try:
            user_data = json.loads(user_path.read_text())
            if isinstance(user_data, dict):
                data.update(user_data)
        except Exception as exc:
            print(f"warning: failed to read {user_path}: {exc}", flush=True)
    return {name: [tuple(int(v) for v in sample) for sample in samples]
            for name, samples in data.items()}


WAVE_BIN_US = 25
WAVE_NBINS = 192  # 4800 us after P0 rising edge


def burst_to_bitmask(widths: tuple[float, ...] | list[float]) -> int:
    mask = 0
    t = 0.0
    for idx, dur in enumerate(widths[1:]):
        if idx % 2 == 1:  # pulse
            s = max(0, int((t + WAVE_BIN_US * 0.5) // WAVE_BIN_US))
            e = min(WAVE_NBINS, int((t + dur + WAVE_BIN_US * 0.5) // WAVE_BIN_US))
            if e > s:
                mask |= ((1 << (e - s)) - 1) << s
        t += dur
    return mask


def burst_error(a: tuple[float, ...], b: tuple[float, ...]) -> float:
    n = len(a)
    p0_err = abs(a[0] - b[0])
    if n == 1:
        return p0_err
    post_n = n - 1
    raw_sum = 0.0
    cum_sum = 0.0
    ca = cb = 0.0
    for x, y in zip(a[1:], b[1:]):
        raw_sum += abs(x - y)
        ca += x
        cb += y
        cum_sum += abs(ca - cb)
    return 0.65 * (cum_sum / post_n) + 0.25 * (raw_sum / post_n) + 0.10 * p0_err


def build_wave_index(templates: dict[str, list[tuple[int, ...]]]) -> dict[str, list[int]]:
    return {label: [burst_to_bitmask(s) for s in samples] for label, samples in templates.items()}


def popcount(x: int) -> int:
    return x.bit_count() if hasattr(x, "bit_count") else bin(x).count("1")


def match(
    widths: tuple[int, ...],
    templates,
    limit_us: float,
    wave_index: dict[str, list[int]] | None = None,
) -> tuple[str | None, float, float, int]:
    bw = burst_to_bitmask(widths)
    if wave_index is None:
        wave_index = build_wave_index(templates)
    best_per_label: dict[str, tuple[float, int]] = {}
    for label, samples in templates.items():
        masks = wave_index.get(label)
        for idx, sample in enumerate(samples):
            tw = masks[idx] if masks and idx < len(masks) else burst_to_bitmask(sample)
            extra = popcount(bw & ~tw)
            missing = popcount(~bw & tw)
            if len(widths) == len(sample):
                # Same pulse count: symmetric bin cost + exact timing refinement so wider pulses (W)
                # don't swallow narrower pulses (D) on a 1-bin edge jitter.
                score = 1.0 * (extra + missing) + 0.05 * burst_error(widths, sample)
            else:
                # Pulse dropout case: 38kHz demodulator drops marginal ~90us pulses, rarely invents them.
                score = 1.5 * extra + 0.7 * missing + 0.006 * abs(widths[0] - sample[0])
            prev = best_per_label.get(label)
            if prev is None or score < prev[0]:
                best_per_label[label] = (score, idx)
    if not best_per_label:
        return None, float("inf"), float("inf"), -1
    ranked = sorted((sc, label, idx) for label, (sc, idx) in best_per_label.items())
    score, label, idx = ranked[0]
    second_score = ranked[1][0] if len(ranked) > 1 else float("inf")
    # Short 3-5 element templates (0-1 middle pulse) are much easier for release noise
    # to hit accidentally, so require a tighter score on them than on longer bursts.
    matched_len = len(templates[label][idx])
    max_score = 3.5 if matched_len <= 5 else max(4.5, limit_us / 5.5)
    if score > max_score:
        return None, score, second_score, -1
    if score > 1.8 and (second_score - score) < 1.2:
        return None, score, second_score, -1
    return label, score, second_score, idx


def parse_lines(lines) -> list[Burst]:
    bursts, widths = [], []
    first_fall = last_fall = pending_fall = last_rise = None

    def finish():
        nonlocal widths, first_fall, last_fall, pending_fall, last_rise
        if widths and first_fall is not None:
            bursts.append(Burst(first_fall, tuple(widths)))
        widths = []
        first_fall = last_fall = pending_fall = last_rise = None

    for line in lines:
        parts = line.split()
        if len(parts) < 2:
            continue
        timestamp = float(parts[0])
        if parts[1] == "falling":
            if last_fall is not None and timestamp - last_fall > 0.02:
                finish()
            if first_fall is None:
                first_fall = timestamp
            if last_rise is not None:
                widths.append(round((timestamp - last_rise) * 1_000_000))
            last_fall = pending_fall = timestamp
        elif parts[1] == "rising" and pending_fall is not None:
            widths.append(round((timestamp - pending_fall) * 1_000_000))
            last_rise = timestamp
            pending_fall = None
    finish()
    return bursts


def replay(path: Path, templates, limit_us: float) -> int:
    bursts = parse_lines(path.open())
    wave_index = build_wave_index(templates)
    hits = 0
    for burst in bursts:
        if len(burst.widths_us) < 3 or sum(burst.widths_us) > 6500:
            continue
        label, score, _, _ = match(burst.widths_us, templates, limit_us, wave_index)
        if label:
            hits += 1
            print(f"{burst.start:.3f} {label:12s} score={score:.2f}")
    print(f"matched {hits} key-like bursts out of {len(bursts)} captured bursts")
    return hits


def live(args, templates, config):
    from evdev import InputDevice, UInput, ecodes

    base = dict(config.items("base")) if config.has_section("base") else {}
    fn = dict(config.items("fn")) if config.has_section("fn") else {}
    actions = dict(config.items("actions")) if config.has_section("actions") else {}
    options = dict(config.items("options")) if config.has_section("options") else {}
    limit_us = float(options.get("match_limit_us", "30"))
    guard = int(options.get("repeat_guard_ms", "100")) / 1000
    shift_mode, fn_mode = options.get("shift_mode", "oneshot"), options.get("fn_mode", "oneshot")
    key_codes = {name: getattr(ecodes, name) for name in dir(ecodes) if name.startswith("KEY_")}

    if not args.dry_run and not Path("/dev/uinput").exists():
        raise RuntimeError("/dev/uinput is missing")
    device = "ir-receiver@d"
    driver = Path("/sys/bus/platform/drivers/gpio_ir_recv")
    unbind, bind = driver / "unbind", driver / "bind"
    was_bound = (Path("/sys/bus/platform/devices") / device / "driver").exists()
    if was_bound:
        unbind.write_text(device)

    ui = process = physical = mirror_thread = emit_thread = None
    capture_file = args.capture_log.open("w", buffering=1) if args.capture_log else None
    stop_mirror = threading.Event()
    uinput_lock = threading.Lock()
    emit_queue: queue.Queue[str | None] = queue.Queue()
    alias = Path("/dev/input/by-path/platform-3f804000.i2c-event")
    old_alias_target = None
    alias_redirected = False
    widths, first_fall, last_fall, pending_fall, last_rise = [], None, None, None, None
    last_emit = {}
    shift_latched = fn_latched = False
    state_seq = 0

    def find_m5ioe1_chip() -> str | None:
        for p in sorted(Path("/sys/bus/i2c/devices/1-004f").glob("gpiochip*")):
            return p.name
        return None

    led_chip = find_m5ioe1_chip() if shutil.which("gpioset") else None
    led_procs: dict[int, subprocess.Popen] = {}
    led_state: dict[int, bool] = {}

    def set_hw_led(line: int, on: bool):
        if not led_chip:
            return
        if led_state.get(line) == on:
            return
        led_state[line] = on
        proc = led_procs.pop(line, None)
        if proc is not None:
            try:
                proc.terminate()
                proc.wait(timeout=0.5)
            except Exception:
                pass
        try:
            if on:
                # Active-low LEDs on m5ioe1: line 7 = Shift/CapsLock, line 8 = Fn
                led_procs[line] = subprocess.Popen(
                    ["gpioset", "-c", led_chip, f"{line}=0"],
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                )
            else:
                subprocess.run(
                    ["gpioset", "-c", led_chip, "-t", "10ms,0", f"{line}=1"],
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                    timeout=1,
                )
        except Exception:
            pass

    def publish_state(last_mod: str = ""):
        nonlocal state_seq
        state_seq += 1
        set_hw_led(7, shift_latched)
        set_hw_led(8, fn_latched)
        try:
            STATE_PATH.write_text(json.dumps({
                "shift": shift_latched,
                "fn": fn_latched,
                "last": last_mod,
                "seq": state_seq,
            }) + "\n")
            os.chmod(STATE_PATH, 0o644)
        except Exception:
            pass

    def emit(code):
        if ui is None:
            return
        with uinput_lock:
            ui.write(ecodes.EV_KEY, code, 1)
            ui.syn()
            ui.write(ecodes.EV_KEY, code, 0)
            ui.syn()

    def emit_value_sync(value):
        if not value:
            return
        if value.startswith("key:"):
            emit(key_codes.get(value[4:], 0))
        elif value.startswith("chord:"):
            codes = [key_codes.get(part, 0) for part in value[6:].split("+")]
            codes = [code for code in codes if code]
            if ui is not None and codes:
                with uinput_lock:
                    for code in codes:
                        ui.write(ecodes.EV_KEY, code, 1)
                        ui.syn()
                        time.sleep(0.010)
                    for code in reversed(codes):
                        ui.write(ecodes.EV_KEY, code, 0)
                        ui.syn()
                        time.sleep(0.008)
        elif value.startswith("KEY_"):
            emit(key_codes.get(value, 0))

    def emit_worker():
        while True:
            item = emit_queue.get()
            if item is None:
                return
            try:
                emit_value_sync(item)
            except (OSError, ValueError):
                pass

    def emit_value(value):
        if value and ui is not None:
            emit_queue.put(value)

    calib_mode = "live"
    calib_seq = -1
    calib_last_cmd_mtime = 0.0
    calib_last_capture = 0.0
    calib_ignore_until = 0.0
    user_keymap_path = user_config_dir() / "keymap.ini"
    user_templates_path = user_config_dir() / "palm_ir_templates.json"
    last_keymap_mtime = user_keymap_path.stat().st_mtime if user_keymap_path.exists() else 0.0
    last_templates_mtime = user_templates_path.stat().st_mtime if user_templates_path.exists() else 0.0
    wave_index = build_wave_index(templates)

    def reload_runtime_data():
        nonlocal templates, wave_index, base, fn, actions, options, limit_us, guard, shift_mode, fn_mode
        try:
            new_cfg = load_config(args.config)
            base = dict(new_cfg.items("base")) if new_cfg.has_section("base") else {}
            fn = dict(new_cfg.items("fn")) if new_cfg.has_section("fn") else {}
            actions = dict(new_cfg.items("actions")) if new_cfg.has_section("actions") else {}
            options = dict(new_cfg.items("options")) if new_cfg.has_section("options") else {}
            limit_us = float(options.get("match_limit_us", "30"))
            guard = int(options.get("repeat_guard_ms", "100")) / 1000
            shift_mode = options.get("shift_mode", "oneshot")
            fn_mode = options.get("fn_mode", "oneshot")
            templates = load_templates(args.templates)
            wave_index = build_wave_index(templates)
            print(f"Reloaded config and {len(templates)} templates", flush=True)
        except Exception as exc:
            print(f"Reload failed: {exc}", flush=True)

    def poll_control_files():
        nonlocal calib_mode, calib_seq, calib_last_cmd_mtime, calib_last_capture, calib_ignore_until
        nonlocal last_keymap_mtime, last_templates_mtime
        if CALIB_CMD_PATH.exists():
            try:
                mtime = CALIB_CMD_PATH.stat().st_mtime
                if mtime != calib_last_cmd_mtime:
                    calib_last_cmd_mtime = mtime
                    cmd = json.loads(CALIB_CMD_PATH.read_text())
                    mode = str(cmd.get("mode", "live"))
                    seq = int(cmd.get("seq", 0))
                    if mode == "capture":
                        if seq != calib_seq or calib_mode != "capture":
                            calib_seq = seq
                            calib_ignore_until = time.monotonic() + 0.25
                            CALIB_EVENTS_PATH.write_text("")
                            os.chmod(CALIB_EVENTS_PATH, 0o644)
                        calib_mode = "capture"
                    elif mode == "pause":
                        calib_mode = "pause"
                    elif mode == "reload":
                        calib_mode = "live"
                        reload_runtime_data()
                    else:
                        calib_mode = "live"
            except Exception:
                pass
        elif calib_mode != "live":
            calib_mode = "live"

        try:
            km_mtime = user_keymap_path.stat().st_mtime if user_keymap_path.exists() else 0.0
            tp_mtime = user_templates_path.stat().st_mtime if user_templates_path.exists() else 0.0
            if km_mtime != last_keymap_mtime or tp_mtime != last_templates_mtime:
                last_keymap_mtime = km_mtime
                last_templates_mtime = tp_mtime
                reload_runtime_data()
        except Exception:
            pass

    def is_release_or_glued(pulse_widths: list[int]) -> bool:
        if len(pulse_widths) < 3 or sum(pulse_widths) > 6500:
            return True
        # Palm keyboard universal key-release ("all keys up") burst (~9 elements)
        if len(pulse_widths) == 9:
            release_refs = (
                (545, 574, 91, 1560, 93, 536, 396, 945, 363),
                (545, 574, 91, 1513, 174, 503, 395, 949, 363),
                (522, 575, 89, 1252, 91, 845, 396, 942, 364),
            )
            for ref in release_refs:
                if sum(abs(a - b) for a, b in zip(pulse_widths, ref)) / 9 <= 45:
                    return True
        return False

    def classify(start, pulse_widths):
        nonlocal shift_latched, fn_latched, calib_last_capture
        if start is None or not pulse_widths:
            return
        poll_control_files()
        if calib_mode == "pause":
            return
        if calib_mode == "capture":
            now = time.monotonic()
            if now < calib_ignore_until:
                return
            if is_release_or_glued(pulse_widths):
                return
            if (now - calib_last_capture) >= 0.65:
                calib_last_capture = now
                record = {"seq": calib_seq, "ts": round(now, 3), "widths": list(pulse_widths)}
                try:
                    with CALIB_EVENTS_PATH.open("a") as f:
                        f.write(json.dumps(record) + "\n")
                    os.chmod(CALIB_EVENTS_PATH, 0o644)
                except Exception:
                    pass
                print(f"calib seq={calib_seq} widths={list(pulse_widths)}", flush=True)
            return
        if is_release_or_glued(pulse_widths):
            return
        label, error, second_err, sample_idx = match(tuple(pulse_widths), templates, limit_us, wave_index)
        if label is None:
            if args.verbose:
                print(f"raw {tuple(pulse_widths)}", flush=True)
            return
        # Gentle adaptive drift tracking (EMA) for unambiguous, same-length high-confidence hits.
        if error <= 1.2 and (second_err - error) >= 2.5 and sample_idx >= 0:
            old = templates[label][sample_idx]
            if len(old) == len(pulse_widths):
                updated = tuple(0.95 * o + 0.05 * w for o, w in zip(old, pulse_widths))
                templates[label][sample_idx] = updated
                wave_index[label][sample_idx] = burst_to_bitmask(updated)
        now = time.monotonic()
        if now - last_emit.get(label, -1) < guard:
            return
        last_emit[label] = now
        if label in ("LeftShift", "RightShift"):
            if shift_mode == "toggle":
                shift_latched = not shift_latched
            else:
                shift_latched = True
            publish_state(f"{label} {'on' if shift_latched else 'off'}")
            print(f"Shift {'on' if shift_latched else 'off'} ({error:.0f}us)", flush=True)
            return
        if label in ("Fn", "RightFn"):
            if fn_mode == "toggle":
                fn_latched = not fn_latched
            else:
                fn_latched = True
            publish_state(f"{label} {'on' if fn_latched else 'off'}")
            print(f"Fn {'on' if fn_latched else 'off'} ({error:.0f}us)", flush=True)
            return
        use_fn = fn_latched
        value = (fn if use_fn else base).get(label, "")
        if label in actions and not use_fn:
            value = actions[label]
        if shift_latched:
            if value.startswith("KEY_"):
                value = "chord:KEY_LEFTSHIFT+" + value
            elif value.startswith("key:"):
                value = "chord:KEY_LEFTSHIFT+" + value[4:]
            elif value.startswith("chord:") and "KEY_LEFTSHIFT" not in value:
                value = "chord:KEY_LEFTSHIFT+" + value[6:]
        emit_value(value)
        print(f"{label} -> {value or '(disabled)'} ({error:.0f}us)", flush=True)
        cleared = False
        if shift_mode == "oneshot" and shift_latched:
            shift_latched = False
            cleared = True
        if fn_mode == "oneshot" and fn_latched:
            fn_latched = False
            cleared = True
        if cleared:
            publish_state("")

    try:
        if not args.dry_run:
            if args.composite:
                if not alias.is_symlink():
                    raise RuntimeError(f"expected input symlink at {alias}")
                old_alias_target = os.readlink(alias)
                physical = InputDevice(str(alias))
                capabilities = physical.capabilities(absinfo=True)
                capabilities.pop(ecodes.EV_SYN, None)
                capabilities.pop(ecodes.EV_FF, None)
                codes = set(capabilities.get(ecodes.EV_KEY, []))
                codes.discard(ecodes.KEY_RESERVED)
                for value in list(base.values()) + list(fn.values()) + list(actions.values()):
                    for part in value.removeprefix("chord:").split("+"):
                        code = key_codes.get(part.removeprefix("key:"), 0)
                        if code:
                            codes.add(code)
                codes.update([ecodes.KEY_LEFTSHIFT, ecodes.KEY_RIGHTSHIFT])
                capabilities[ecodes.EV_KEY] = sorted(codes)
                ui = UInput(events=capabilities, name="Cardputer keyboard + Palm IR")
                alias.unlink()
                os.symlink(f"../{Path(ui.device.path).name}", alias)
                alias_redirected = True

                def mirror_physical_keys():
                    try:
                        for event in physical.read_loop():
                            if stop_mirror.is_set():
                                return
                            if event.type == ecodes.EV_SYN:
                                if event.code == ecodes.SYN_REPORT:
                                    with uinput_lock:
                                        ui.syn()
                            else:
                                with uinput_lock:
                                    ui.write(event.type, event.code, event.value)
                    except (OSError, ValueError):
                        return

                mirror_thread = threading.Thread(target=mirror_physical_keys, daemon=True)
                mirror_thread.start()
            else:
                configured = set(base.values()) | set(fn.values()) | set(actions.values())
                codes = {code for name, code in key_codes.items() if name in configured}
                ui = UInput({ecodes.EV_KEY: sorted(codes)}, name="Palm IR keyboard")
            emit_thread = threading.Thread(target=emit_worker, daemon=True)
            emit_thread.start()
        stdbuf = shutil.which("stdbuf")
        command = ([stdbuf, "-oL"] if stdbuf else []) + ["gpiomon", "-c", "gpiochip0", "--event-clock", "monotonic", "13"]
        process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, bufsize=1)
        def terminate_as_interrupt(_signum, _frame):
            raise KeyboardInterrupt
        signal.signal(signal.SIGTERM, terminate_as_interrupt)
        print("GPIO13 listening; Fn and Shift use one-shot modifiers", flush=True)
        assert process.stdout is not None
        stdout_fd = process.stdout.fileno()
        while True:
            # 6ms silence cleanly separates 5.1ms single-frame MAKE bursts from
            # 12.0ms double-frame RELEASE bursts (which have only a ~1.8ms internal gap).
            timeout = 0.006 if widths else 0.05
            ready, _, _ = select.select([stdout_fd], [], [], timeout)
            if not ready:
                if widths:
                    classify(first_fall, widths)
                    widths, first_fall, last_fall, pending_fall, last_rise = [], None, None, None, None
                poll_control_files()
                if process.poll() is not None:
                    break
                continue
            line = process.stdout.readline()
            if not line:
                break
            if capture_file:
                capture_file.write(line)
            parts = line.split()
            if len(parts) < 2:
                continue
            timestamp = float(parts[0])
            if parts[1] == "falling":
                if last_fall is not None and timestamp - last_fall > 0.008:
                    classify(first_fall, widths)
                    widths, first_fall, last_rise = [], None, None
                if first_fall is None:
                    first_fall = timestamp
                if last_rise is not None:
                    widths.append(round((timestamp - last_rise) * 1_000_000))
                pending_fall = last_fall = timestamp
            elif parts[1] == "rising" and pending_fall is not None:
                widths.append(round((timestamp - pending_fall) * 1_000_000))
                last_rise = timestamp
                pending_fall = None
    except KeyboardInterrupt:
        pass
    finally:
        if process is not None:
            process.terminate()
            process.wait(timeout=2)
        if capture_file:
            capture_file.close()
        classify(first_fall, widths)
        stop_mirror.set()
        if physical is not None:
            physical.close()
        if mirror_thread is not None:
            mirror_thread.join(timeout=1)
        if emit_thread is not None:
            emit_queue.put(None)
            emit_thread.join(timeout=1)
        set_hw_led(7, False)
        set_hw_led(8, False)
        if ui is not None:
            ui.close()
        if alias_redirected and old_alias_target is not None:
            try:
                alias.unlink()
            except FileNotFoundError:
                pass
            os.symlink(old_alias_target, alias)
        if was_bound:
            bind.write_text(device)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", type=Path)
    parser.add_argument("--templates", type=Path, default=DEFAULT_TEMPLATES)
    parser.add_argument("--replay", type=Path)
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("--verbose", action="store_true")
    parser.add_argument("--composite", action="store_true")
    parser.add_argument("--capture-log", type=Path)
    args = parser.parse_args()
    config, templates = load_config(args.config), load_templates(args.templates)
    limit = float(config.get("options", "match_limit_us", fallback="30"))
    if args.replay:
        return replay(args.replay, templates, limit)
    live(args, templates, config)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
