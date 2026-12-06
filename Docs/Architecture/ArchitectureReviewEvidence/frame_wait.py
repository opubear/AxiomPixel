"""Read a compressed Pixel PerfTest trace and summarize the measured frames after warmup."""
import argparse
import gzip
import json
import math
import statistics

def percentiles(values):
    ordered = sorted(values)
    return statistics.median(ordered), ordered[math.ceil(.95 * len(ordered)) - 1]

def summarize(events, warmup):
    frames = [e["args"] for e in events if e["name"] == "frame.end" and not e["args"].get("cancelled")][warmup:]
    ends = [(e["name"], e["tid"], e["args"]["start_ns"], e["args"]["end_ns"]) for e in events if e["ph"] == "E"]
    metrics = {name: [] for name in ("frame", "dispatch_to_worker", "worker_execution", "render_join", "game_join", "main_sync_total")}
    hops = []
    for frame in frames:
        stages = [(n, t, a, b) for n, t, a, b in ends if frame["start_ns"] <= a <= b <= frame["end_ns"]]
        def select(name):
            return sorted((a, b, t) for n, t, a, b in stages if n == name)
        parallel, render = select("engine.parallel")[0], select("engine.render")[0]
        dispatches, jobs, callers = (select(n) for n in ("simulation.dispatch", "simulation.worker_job", "simulation.caller_work"))
        assert len(dispatches) == len(jobs) == len(callers)
        hops.append((len(select("engine.game_tick")), sum(t == 1 for a,b,t in dispatches), sum(t == 2 for a,b,t in dispatches)))
        metrics["frame"].append(frame["duration_ns"])
        metrics["render_join"].append(parallel[1] - render[1])
        sync = 0
        for (a,b,tid), (w,z,_), (x,y,caller) in zip(dispatches,jobs,callers):
            assert a <= w <= z <= b and a <= x <= y <= b and caller == tid
            metrics["dispatch_to_worker"].append(w-a)
            metrics["worker_execution"].append(z-w)
            if tid == 2:
                metrics["game_join"].append(b-y)
            else:
                sync += b-a
        metrics["main_sync_total"].append(sync)
    print(f"{len(frames)} frames; (main→game, main→simulation, game→simulation) jobs/frame: {set(hops)}")
    for name, values in metrics.items():
        p50,p95 = percentiles(values)
        print(f"{name:20} {p50/1e6:.3f} / {p95/1e6:.3f} ms")

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", nargs="+")
    parser.add_argument("--warmup", type=int, default=30)
    args = parser.parse_args()
    for path in args.trace:
        print(path)
        with gzip.open(path, "rt") as source:
            summarize(json.load(source)["traceEvents"], args.warmup)
