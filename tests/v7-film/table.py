#!/usr/bin/env python3
"""What every pair of a film reel looks like with either motion engine: the table a console film step looks up.

    table.py <film folder> <reel folder> <reel> <eval program> [work folder]

Each scene: its sources as the player decodes them (from the reel itself), the real pictures between them (from the
lossless scene), and the pictures both engines make (tests/v7-native5/motion/eval.cpp: the player's own code), scored
against the real ones. The console plays the reel, notes which engine drew which pair and what was missed, and looks the
rest up here: no picture has to be read back or compared while it plays."""
import csv, os, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
film, out, reel, ev = sys.argv[1:5]
work = sys.argv[5] if len(sys.argv) > 5 else out + "/work"
here = os.path.dirname(os.path.abspath(__file__))
line = next(l.split() for l in open(here + "/reels.txt") if l.split()[:1] == [reel])
step, rate = int(line[1]), line[2]
scenes = [(a, int(b), int(c)) for a, b, c in (l.split() for l in open(f"{out}/{reel}.scenes"))]
os.makedirs(work, exist_ok=True)
revision = next(l.split('"')[1] for l in open(here + "/../../src/player/enhance/selection.h") if "ENGINE_REVISION" in l)

def scene(s):
    name, at, n = s
    real, src = f"{work}/{reel}-{name}-real.yuv", f"{work}/{reel}-{name}-src.yuv"
    mix = "tmix=frames=2:weights='1 1'," if step == 3 else ""
    subprocess.run(["ffmpeg", "-nostdin", "-v", "fatal", "-y", "-i", f"{film}/hdr60/{name}.mkv", "-vf", mix + "setpts=N",
                    "-fps_mode", "passthrough", "-frames:v", str((n - 1) * step + 1), "-f", "rawvideo", "-pix_fmt", "yuv420p", real], check=True)
    subprocess.run(["ffmpeg", "-nostdin", "-v", "fatal", "-y", "-i", f"{out}/{reel}-1080p.mkv", "-map", "0:v", "-vf",
                    f"select='between(n,{at},{at + n - 1})'", "-fps_mode", "passthrough", "-frames:v", str(n), "-f", "rawvideo", "-pix_fmt", "yuv420p", src], check=True)
    got = {}
    for engine in ("native4", "selection"):
        d = f"{work}/{engine}"; os.makedirs(d, exist_ok=True)
        subprocess.run([ev, f"{reel}-{name}", "1920", "1080", real, str(step), d], check=True, stdout=subprocess.DEVNULL,
                       env=dict(os.environ, EVAL_SOURCE=src, EVAL_ENGINE=engine))
        got[engine] = [list(map(float, r)) for r in csv.reader(open(f"{d}/{reel}-{name}.csv"))]
    os.remove(real); os.remove(src)
    return name, at, n, got

def main():
    with ThreadPoolExecutor(int(os.environ.get("JOBS", "4"))) as pool:
        done = list(pool.map(scene, scenes))
    with open(f"{out}/{reel}-1080p.v7film", "w") as f:
        f.write(f"v7film 1 {revision} {rate} {sum(n for _, n in ((s[1], s[2]) for s in scenes))}\n")
        for name, at, n, got in done:
            f.write(f"scene {name} {at} {n}\n")
            for p in range(n - 1):
                row = [p + at]
                for engine in ("native4", "selection"):
                    r = [x for x in got[engine] if int(x[0]) == p]
                    # the pair's worst picture: torn edges (1/1000 per mille), blocks nothing explains, wrong blocks (1/100 %), PSNR (1/10 dB, the mean)
                    row += [round(1000 * max(x[15] for x in r)), round(100 * max(x[11] for x in r)), round(100 * max(x[4] for x in r)),
                            round(10 * min(99, sum(x[2] for x in r) / len(r))), int(max(x[8] for x in r))]
                f.write("pair " + " ".join(map(str, row)) + "\n")
    print("ok", reel, sum(len(d[3]["selection"]) for d in done), "pictures scored")
main()
