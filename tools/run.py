#!/usr/bin/env python3
"""Run the simulation headless for one or more settings, in parallel.

Each setting overrides `constexpr` constants in src/ (normally src/sim.h) by
name, in a copy of the source (src/ itself is never changed). An empty {}
runs the code as it is.

    tools/run.py '{"current": {}, "moreDrain": {"ATTACK_DRAIN": "10.0f"}}'
    tools/run.py '{"current": {}}' --seed 7 --duration 900 --window 60

Per report window it prints population, per-species counts, hits, combat
and starvation deaths, and a change score (1 - correlation of the species
density map over 10 s: ~0 frozen, ~1 fully reshuffled). At the end it prints
the smallest species count seen and the worst energy-books error.
Build files go to build/tune/.
"""
import argparse, glob, json, os, re, shutil, subprocess
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "src")
HARNESS = os.path.join(ROOT, "tools", "harness.cpp")
OUT = os.path.join(ROOT, "build", "tune")
LIBS = ("-I/usr/local/include -L/usr/local/lib -lraylib -lGL -lm -lpthread "
        "-ldl -lrt -lX11 -lXrandr -lXinerama -lXi -lXcursor").split()

ap = argparse.ArgumentParser(description=__doc__,
                             formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument("configs", help='JSON: {"name": {"CONSTANT": "value", ...}, ...}')
ap.add_argument("--seed", type=int, default=42, help="random seed (default 42)")
ap.add_argument("--duration", type=int, default=360, help="simulated seconds (default 360)")
ap.add_argument("--window", type=int, default=30, help="report every N seconds (default 30)")
args = ap.parse_args()
os.makedirs(OUT, exist_ok=True)

def run(item):
    name, overrides = item
    work = os.path.join(OUT, name)
    shutil.rmtree(work, ignore_errors=True)
    shutil.copytree(SRC, work)
    files = glob.glob(os.path.join(work, "*.h")) + glob.glob(os.path.join(work, "*.cpp"))
    for constant, value in overrides.items():
        hits = 0
        for path in files:
            text, n = re.subn(rf"(constexpr \w+ {constant} = )[^;]+;", rf"\g<1>{value};", open(path).read())
            if n:
                open(path, "w").write(text)
                hits += n
        if hits != 1:
            raise SystemExit(f"{name}: constant {constant} found {hits} times in src/")
    exe = os.path.join(work, "harness")
    subprocess.run(["g++", "-std=c++17", "-O2", "-w", "-fopenmp", f"-I{work}",
                    f"-DSEED={args.seed}", f"-DDURATION_S={args.duration}",
                    f"-DWINDOW_S={args.window}", HARNESS, os.path.join(work, "sim.cpp"),
                    "-o", exe] + LIBS, check=True)
    return name, overrides, subprocess.run([exe], capture_output=True, text=True).stdout

with ThreadPoolExecutor(8) as pool:
    for name, overrides, output in pool.map(run, json.loads(args.configs).items()):
        print(f"=== {name} {overrides}\n{output}")
