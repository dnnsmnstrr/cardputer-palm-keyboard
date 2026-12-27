from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path


@dataclass
class Burst:
    start: float
    widths_us: list[float]
    onsets: list[float]


def load_bursts(path: Path) -> list[Burst]:
    result: list[Burst] = []
    first_fall: float | None = None
    last_fall: float | None = None
    widths: list[float] = []
    onsets: list[float] = []
    pending_fall: float | None = None

    def finish() -> None:
        nonlocal first_fall, last_fall, widths, onsets
        if widths and first_fall is not None:
            result.append(Burst(first_fall, widths, onsets))
        first_fall = last_fall = None
        widths = []
        onsets = []

    for line in path.read_text().splitlines():
        parts = line.split()
        if len(parts) < 2:
            continue
        timestamp = float(parts[0])
        edge = parts[1]
        if edge == "falling":
            if last_fall is not None and timestamp - last_fall > 0.02:
                finish()
            if first_fall is None:
                first_fall = timestamp
            pending_fall = timestamp
            onsets.append(timestamp)
            last_fall = timestamp
        elif edge == "rising" and pending_fall is not None:
            widths.append((timestamp - pending_fall) * 1_000_000)
            pending_fall = None
    finish()
    return result


def key_for(t: float) -> str:
    if t < 2458.0:
        return "Space"
    if t < 2470.3:
        return "Enter"
    if t < 2482.7:
        return "Backspace"
    return "Shift"


def signature(b: Burst) -> str:
    return ",".join(str(round(x)) for x in b.widths_us)


def distance(a: Burst, b: Burst) -> float:
    """DTW over pulse widths and onset-to-onset spacing, in 100us units."""
    def point(burst: Burst, i: int) -> tuple[float, float]:
        gap = (burst.onsets[i + 1] - burst.onsets[i]) * 1_000_000 if i + 1 < len(burst.onsets) else 0
        return burst.widths_us[i] / 100, gap / 200

    rows = len(a.widths_us) + 1
    cols = len(b.widths_us) + 1
    dp = [[float("inf")] * cols for _ in range(rows)]
    dp[0][0] = 0.0
    for i in range(1, rows):
        dp[i][0] = dp[i - 1][0] + 2.0
    for j in range(1, cols):
        dp[0][j] = dp[0][j - 1] + 2.0
    for i in range(1, rows):
        aw, ag = point(a, i - 1)
        for j in range(1, cols):
            bw, bg = point(b, j - 1)
            local = abs(aw - bw) + abs(ag - bg)
            dp[i][j] = local + min(dp[i - 1][j], dp[i][j - 1], dp[i - 1][j - 1])
    return dp[-1][-1] / max(rows, cols)


def main() -> None:
    bursts = load_bursts(Path("work/palm_gpio_events.log"))
    labeled = [(key_for(b.start), b) for b in bursts]
    for key in ("Space", "Enter", "Backspace", "Shift"):
        samples = [b for label, b in labeled if label == key]
        print(f"{key}: {len(samples)} bursts")
        for sample in samples[:8]:
            print(f"  {sample.start:.3f}: {signature(sample)}")

    print("\nNearest-neighbor agreement (leave one burst out):")
    correct = 0
    counts: dict[str, int] = {}
    for i, (label, sample) in enumerate(labeled):
        other = [(distance(sample, candidate), candidate_label) for j, (candidate_label, candidate) in enumerate(labeled) if i != j]
        predicted = min(other)[1]
        counts[label] = counts.get(label, 0) + 1
        if predicted == label:
            correct += 1
    print(f"  {correct}/{len(labeled)} bursts classified with their labeled time window")
    print("This is an exploratory score from one capture; repeats in a window are correlated.")

    # Each separately tapped key has a long idle gap before its first packet.
    # Use that first packet as a make-frame candidate, excluding repeats/releases.
    first_packets: list[tuple[str, Burst]] = []
    last_start: float | None = None
    for label, burst in labeled:
        if last_start is None or burst.start - last_start > 0.5:
            first_packets.append((label, burst))
        last_start = burst.start
    print("\nFirst burst after each >500ms idle gap:")
    for label, burst in first_packets:
        print(f"  {label:10s} {burst.start:.3f}: {signature(burst)}")
    correct = 0
    for i, (label, sample) in enumerate(first_packets):
        other = [(distance(sample, candidate), candidate_label) for j, (candidate_label, candidate) in enumerate(first_packets) if i != j]
        predicted = min(other)[1]
        correct += predicted == label
    print(f"First-packet nearest-neighbor agreement: {correct}/{len(first_packets)}")

    # Exact pulse-count, width-only match estimates how many repeat/release
    # packets could be mistaken for a new key-down packet.
    def width_score(a: Burst, b: Burst) -> float:
        if len(a.widths_us) != len(b.widths_us):
            return float("inf")
        return sum(abs(x - y) for x, y in zip(a.widths_us, b.widths_us)) / len(a.widths_us)

    accepted = {key: 0 for key in ("Space", "Enter", "Backspace", "Shift")}
    false_accepts = {key: 0 for key in accepted}
    for label, burst in labeled:
        nearest = min((width_score(burst, template), template_label) for template_label, template in first_packets)
        score, predicted = nearest
        if score <= 45:
            accepted[predicted] += 1
            if predicted != label:
                false_accepts[predicted] += 1
    print("\nAll-burst matches within 45us mean pulse-width error:")
    for key in accepted:
        print(f"  {key:10s}: {accepted[key]} accepted, {false_accepts[key]} from another labeled window")


if __name__ == "__main__":
    main()
