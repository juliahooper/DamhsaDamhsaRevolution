"""
analyse_captures.py - summarise Damhsa logic-analyser captures (ScanaStudio VCD exports).

Usage:   python analyse_captures.py <folder with .vcd files>
Output:  a summary printed to the screen, and summary.csv in that folder.

Channel wiring (board 1 unless stated):
  CH1 = LB pad/button (IO25)    CH2 = pad ISR probe (IO18)  [in E files: board 2 beat, IO23]
  CH3 = judge probe (IO19)      CH4 = beat probe (IO23)
File names decide the analysis: A* = bounce, C* = latency, D* = beat jitter, E* = two-board start.
"overload" anywhere in the name marks a capture taken with the CPU stress test on.
"""
import csv, os, re, sys
from statistics import mean

SLOT_US = 263150          # app.h:55, the expected gap between beat edges
BURST_GAP_US = 20000      # CH1 edges closer than this belong to the same press or release


def parse(path):
    """Return {channel_name: [(time_us, level), ...]} including the initial level at t=0."""
    unit = {"s": 1e6, "ms": 1e3, "us": 1.0, "ns": 1e-3, "ps": 1e-6}
    scale, ids, chans, t = 1.0, {}, {}, 0.0
    for raw in open(path, encoding="utf-8", errors="ignore"):
        line = raw.strip()
        m = re.match(r"\$timescale\s+(\d+)\s*(\w+)", line)
        if m:
            scale = int(m.group(1)) * unit[m.group(2)]
        m = re.match(r"\$var\s+wire\s+1\s+(\S+)\s+(\S+)", line)
        if m:
            ids[m.group(1)] = m.group(2).replace("Channel_", "CH")
            chans[ids[m.group(1)]] = []
        if line.startswith("#"):
            t = int(line[1:]) * scale
        elif len(line) >= 2 and line[0] in "01" and line[1:] in ids:
            chans[ids[line[1:]]].append((t, int(line[0])))
    return chans


def edges(sig):
    """Times of real level changes (drops the initial value)."""
    out, last = [], None
    for t, v in sig:
        if last is not None and v != last:
            out.append((t, v))
        last = v
    return out


def bursts(e):
    groups = []
    for t, v in e:
        if groups and t - groups[-1][-1][0] < BURST_GAP_US:
            groups[-1].append((t, v))
        else:
            groups.append([(t, v)])
    return groups


def pulses(sig):
    """(start, width) of each high pulse."""
    out, start = [], None
    for t, v in edges(sig):
        if v == 1:
            start = t
        elif start is not None:
            out.append((start, t - start))
            start = None
    return out


def stats(xs):
    return (min(xs), mean(xs), max(xs)) if xs else (None, None, None)


def fmt(x, nd=1):
    return "-" if x is None else f"{x:,.{nd}f}"


def analyse_bounce(ch):
    rows = []
    isr = pulses(ch["CH2"])
    for b in bursts(edges(ch["CH1"])):
        kind = "press" if b[0][1] == 0 else "release"
        times = [t for t, _ in b]
        gaps = [y - x for x, y in zip(times, times[1:])]
        span = times[-1] - times[0]
        runs = [p for p in isr if times[0] - 1 <= p[0] <= times[-1] + 100]
        delays = [min((p[0] - t for p in isr if 0 <= p[0] - t < 50), default=None) for t in times]
        delays = [d for d in delays if d is not None]
        rows.append(dict(event=kind, edges=len(b), bounce_us=span,
                         shortest_gap_us=min(gaps) if gaps else None,
                         isr_runs=len(runs), isr_width_max_us=max((w for _, w in runs), default=None),
                         isr_delay_max_us=max(delays, default=None)))
    return rows


def analyse_latency(ch):
    press_starts = [b[0][0] for b in bursts(edges(ch["CH1"])) if b[0][1] == 0]
    lat = []
    for jt, w in pulses(ch["CH3"]):
        before = [p for p in press_starts if p <= jt]
        if before and jt - before[-1] < 10000:      # judge within 10 ms of a press
            lat.append(jt - before[-1])
    return lat


def beat_periods(sig):
    times = [t for t, _ in edges(sig)]
    return [y - x for x, y in zip(times, times[1:])]


def analyse_start(ch):
    a = [t for t, _ in edges(ch["CH4"])]   # board 1 beat
    b = [t for t, _ in edges(ch["CH2"])]   # board 2 beat
    pairs = []
    for t in a:                            # pair each board-1 edge with the nearest board-2 edge
        near = min(b, key=lambda x: abs(x - t), default=None)
        if near is not None and abs(near - t) < SLOT_US / 2:
            pairs.append(near - t)
    pa, pb = beat_periods(ch["CH4"]), beat_periods(ch["CH2"])
    ppm = (mean(pb) / mean(pa) - 1) * 1e6 if pa and pb else None
    caught_start = bool(a and b and a[0] > SLOT_US and b[0] > SLOT_US)   # no beat edge in the first slot: both were idle
    return pairs, ppm, caught_start


def main(folder):
    files = sorted(f for f in os.listdir(folder) if f.lower().endswith(".vcd"))
    csv_rows = []
    beat_all = {"normal": [], "overload": []}
    for f in files:
        ch = parse(os.path.join(folder, f))
        mode = "overload" if "overload" in f.lower() else "normal"
        m = re.search(r"(?<![A-Za-z])([ACDE])\d", os.path.splitext(f)[0])
        kind = m.group(1) if m else None
        tag = os.path.splitext(f)[0]
        print(f"\n== {tag}  [{mode}]")
        if kind == "A":
            for r in analyse_bounce(ch):
                print(f"  {r['event']:7s} edges {r['edges']:3d}  bounce {fmt(r['bounce_us'])} us  "
                      f"shortest gap {fmt(r['shortest_gap_us'])} us  ISR runs {r['isr_runs']}  "
                      f"ISR width max {fmt(r['isr_width_max_us'])} us  ISR delay max {fmt(r['isr_delay_max_us'])} us")
                csv_rows.append(dict(file=tag, mode=mode, test="bounce", **r))
        elif kind == "C":
            lat = analyse_latency(ch)
            lo, av, hi = stats(lat)
            print(f"  latency press->judge: n={len(lat)}  min {fmt(lo)}  avg {fmt(av)}  max {fmt(hi)} us")
            csv_rows.append(dict(file=tag, mode=mode, test="latency", n=len(lat),
                                 min_us=lo, avg_us=av, max_us=hi))
            beat_all[mode] += beat_periods(ch["CH4"])
        elif kind == "D":
            beat_all[mode] += beat_periods(ch["CH4"])
            p = beat_periods(ch["CH4"])
            lo, av, hi = stats(p)
            print(f"  beat periods: n={len(p)}  min {fmt(lo)}  avg {fmt(av)}  max {fmt(hi)} us")
        elif kind == "E":
            pairs, ppm, caught = analyse_start(ch)
            if pairs:
                print(f"  board 2 behind board 1: first {fmt(pairs[0])} us, last {fmt(pairs[-1])} us, "
                      f"pairs {len(pairs)}, clock difference {fmt(ppm)} ppm, "
                      f"start caught: {'yes' if caught else 'NO (already running)'}")
                csv_rows.append(dict(file=tag, mode=mode, test="two_board", first_offset_us=pairs[0],
                                     last_offset_us=pairs[-1], ppm=ppm, start_caught=caught))
            else:
                print("  no beat edges found on CH4 and CH2")
        else:
            print("  name doesn't start with A, C, D or E: skipped")

    print("\n== Beat jitter, all C and D files together (expected gap", SLOT_US, "us)")
    for mode, p in beat_all.items():
        if p:
            lo, av, hi = stats(p)
            print(f"  {mode:8s} n={len(p)}  min {fmt(lo)}  avg {fmt(av, 2)}  max {fmt(hi)} us  "
                  f"jitter (max-min) {fmt(hi - lo)} us  worst from expected {fmt(max(abs(x - SLOT_US) for x in p))} us")
            csv_rows.append(dict(file="ALL", mode=mode, test="beat", n=len(p), min_us=lo, avg_us=av,
                                 max_us=hi, jitter_us=hi - lo))

    keys = sorted({k for r in csv_rows for k in r}, key=lambda k: (k not in ("file", "mode", "test"), k))
    with open(os.path.join(folder, "summary.csv"), "w", newline="") as fh:
        w = csv.DictWriter(fh, fieldnames=keys)
        w.writeheader()
        for r in csv_rows:
            w.writerow({k: (round(v, 1) if isinstance(v, float) else v) for k, v in r.items()})
    print("\nSaved", os.path.join(folder, "summary.csv"))


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else ".")
