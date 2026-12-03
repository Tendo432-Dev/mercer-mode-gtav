"""Play-test without anyone at the keyboard.

  python tools/labtest.py goto X Y Z            # put Mercer at a GTA spot (gta_goto.txt)
  python tools/labtest.py pad FILE|-            # run a lab pad script (prototype_labpad.txt), wait for it
  python tools/labtest.py shot NAME             # a 1/3 screenshot of GTA's window -> %LOCALAPPDATA%/umlab/NAME.png
  python tools/labtest.py logs SECONDS [REGEX]  # what both logs write in the next SECONDS (no time stamps)
  python tools/labtest.py go person|car|prop SECONDS [walk]   # steer (in Prototype, every frame) to the nearest
                                                # stand-in of the kind, sprinting unless 'walk'
  python tools/labtest.py go at X Y SECONDS [walk]       # ...or at a GTA spot, pushing on past it
  python tools/labtest.py run X Y [SECONDS]     # sprint at a GTA spot (x, y), steering once a second, then
                                                # keep pushing into whatever is there (a wall: he runs up it)

Pad script lines: <start ms> <length ms> <buttons> [<lx> <ly> [<rx> <ry>]]; buttons joined by '+'
(A B X Y LB RB LT RT LS RS UP DOWN LEFT RIGHT START BACK) or '-'. Nothing here touches the mouse
or the keyboard: Prototype reads the script as pad 0 while unfocused, and GTA only gets a file.
"""
import os
import re
import subprocess
import sys
import time

GTA = r"C:\Program Files (x86)\Steam\steamapps\common\Grand Theft Auto V"
PROTO = r"C:\Program Files (x86)\Steam\steamapps\common\Prototype"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def size(path):
    try:
        return os.path.getsize(path)
    except OSError:
        return 0


def tail_from(path, start):
    with open(path, "rb") as f:
        f.seek(start)
        return f.read().decode("utf-8", "replace").splitlines()


def write(path, text):
    with open(path, "w", newline="\n") as f:
        f.write(text)


def main(argv):
    if not argv:
        print(__doc__)
        return 2
    cmd = argv[0]
    if cmd == "goto":
        x, y, z = (float(v) for v in argv[1:4])
        write(os.path.join(GTA, "gta_goto.txt"), f"{x} {y} {z}\n")
        print(f"goto {x} {y} {z} written")
        return 0
    if cmd == "pad":
        text = sys.stdin.read() if argv[1] == "-" else open(argv[1]).read()
        end = 0
        for line in text.splitlines():
            parts = line.split()
            if len(parts) >= 3 and parts[0].isdigit():
                end = max(end, int(parts[0]) + int(parts[1]))
        log = os.path.join(PROTO, "prototype_headless.log")
        start = size(log)
        write(os.path.join(PROTO, "prototype_labpad.txt"), text)
        deadline = time.time() + end / 1000.0 + 5.0
        while time.time() < deadline:
            time.sleep(0.5)
            if any("[labpad] script over" in l for l in tail_from(log, start)):
                break
        said = [l for l in tail_from(log, start) if "[labpad] script" in l]
        print("\n".join(said) or "no [labpad] line: was the script picked up?")
        return 0
    if cmd == "shot":
        # Game pictures stay out of the repo, and out of %TEMP% (a temp cleanup deleted them all once).
        out = os.path.join(os.environ.get("LOCALAPPDATA", ROOT), "umlab", argv[1] + ".png")
        os.makedirs(os.path.dirname(out), exist_ok=True)
        subprocess.run(["um", "win", "shot", "--exe", "GTA5.exe", out, "--scale", "0.33"], check=False)
        return 0
    if cmd == "logs":
        seconds = float(argv[1])
        pattern = re.compile(argv[2]) if len(argv) > 2 else None
        # The logs carry no time stamps: take what is written while we wait.
        logs = {"gta": os.path.join(GTA, "gta_bridge.log"), "proto": os.path.join(PROTO, "prototype_headless.log")}
        starts = {k: size(p) for k, p in logs.items()}
        time.sleep(seconds)
        for k, p in logs.items():
            for l in tail_from(p, starts[k]):
                if pattern is None or pattern.search(l):
                    print(f"{k}: {l}")
        return 0
    if cmd == "go":
        return go(argv[1:])
    if cmd == "run":
        return run_at(float(argv[1]), float(argv[2]), float(argv[3]) if len(argv) > 3 else 12.0)
    print(__doc__)
    return 2


ALIGN = re.compile(r"\[align\] proto=.*?gta=\((-?[0-9.]+),(-?[0-9.]+),(-?[0-9.]+)\).*?campos=\((-?[0-9.]+),(-?[0-9.]+),(-?[0-9.]+)\)")


def where():
    """His GTA position and the camera's, from the newest [align] line."""
    path = os.path.join(GTA, "gta_bridge.log")
    with open(path, "rb") as f:
        f.seek(max(0, size(path) - 200000))
        lines = f.read().decode("utf-8", "replace").splitlines()
    for line in reversed(lines):
        m = ALIGN.search(line)
        if m:
            v = [float(x) for x in m.groups()]
            return v[0:3], v[3:6]
    return None, None


FOLLOW = re.compile(r"\[follow\] proto=\((-?[0-9.]+),(-?[0-9.]+),(-?[0-9.]+)\) -> gta=\((-?[0-9.]+),(-?[0-9.]+),(-?[0-9.]+)\)")


def gta_to_proto(gx, gy):
    """Prototype (x, z) of a GTA (x, y). The turn between the worlds is solved once a GTA session and
    held; a re-anchor (goto, a jump in Prototype) only moves it. So the turn is fitted to the newest
    stretch of [follow] pairs where he moved, and the offset taken from where he is now."""
    import itertools
    path = os.path.join(GTA, "gta_bridge.log")
    with open(path, "rb") as f:
        f.seek(max(0, size(path) - 8000000))
        lines = f.read().decode("utf-8", "replace").splitlines()
    segments, current = [], []
    for line in reversed(lines):
        if "ScriptMain starting" in line:
            break
        if "ANCHORED" in line:
            segments.append(current)
            current = []
            continue
        m = FOLLOW.search(line)
        if m:
            v = [float(x) for x in m.groups()]
            current.append((v[3], v[4], v[0], v[2]))
    segments.append(current)
    if not segments[0]:
        raise SystemExit("no [follow] line since the anchor yet: wait a moment")
    now = segments[0][0]

    def solve(pairs, k):
        A = [[0.0] * 3 for _ in range(3)]
        r = [0.0] * 3
        for gx_, gy_, px, pz in pairs:
            row = (gx_, gy_, 1.0)
            t = px if k == 0 else pz
            for i, j in itertools.product(range(3), range(3)):
                A[i][j] += row[i] * row[j]
            for i in range(3):
                r[i] += row[i] * t
        M = [A[i] + [r[i]] for i in range(3)]
        for i in range(3):
            piv = max(range(i, 3), key=lambda q: abs(M[q][i]))
            M[i], M[piv] = M[piv], M[i]
            if abs(M[i][i]) < 1e-6:
                return None
            for q in range(3):
                if q != i:
                    f_ = M[q][i] / M[i][i]
                    M[q] = [a - f_ * b for a, b in zip(M[q], M[i])]
        return [M[i][3] / M[i][i] for i in range(3)]

    for pairs in segments:
        xs = [p[0] for p in pairs]
        ys = [p[1] for p in pairs]
        if len(pairs) < 3 or max(xs) - min(xs) + max(ys) - min(ys) < 4.0:
            continue
        cx, cz = solve(pairs, 0), solve(pairs, 1)
        if cx is None or cz is None:
            continue
        # The turn of that stretch, the offset of now.
        px = now[2] + cx[0] * (gx - now[0]) + cx[1] * (gy - now[1])
        pz = now[3] + cz[0] * (gx - now[0]) + cz[1] * (gy - now[1])
        return px, pz
    raise SystemExit("he has not moved enough this GTA session to fit the turn: move him a little first")


def go(args):
    ms = 0
    if args[0] == "at":
        px, pz = gta_to_proto(float(args[1]), float(args[2]))
        ms = int(float(args[3]) * 1000)
        line = f"at {px:.2f} {pz:.2f} {ms}"
        rest = args[4:]
    else:
        ms = int(float(args[1]) * 1000)
        line = f"{args[0]} {ms}"
        rest = args[2:]
    log = os.path.join(PROTO, "prototype_headless.log")
    start = size(log)
    write(os.path.join(PROTO, "prototype_labgo.txt"), line + "\n")
    if "walk" not in rest:
        write(os.path.join(PROTO, "prototype_labpad.txt"), f"0 {ms} RT\n")
    time.sleep(ms / 1000.0 + 1.5)
    said = [l for l in tail_from(log, start) if "[labgo]" in l]
    print(line)
    print("\n".join(said[:2] + said[-2:]))
    return 0


def run_at(tx, ty, seconds):
    import math
    pad = os.path.join(PROTO, "prototype_labpad.txt")
    end = time.time() + seconds
    reached = False
    sx, sy = 0.0, 1.0
    while time.time() < end:
        me, cam = where()
        if me is None:
            print("no [align] line")
            return 1
        fx, fy = me[0] - cam[0], me[1] - cam[1]  # the camera looks from behind him: forward
        fl = math.hypot(fx, fy) or 1.0
        fx, fy = fx / fl, fy / fl
        dx, dy = tx - me[0], ty - me[1]
        dist = math.hypot(dx, dy)
        if dist < 2.5:
            reached = True  # at the wall (or past the spot): keep the last direction
        if not reached:
            dx, dy = dx / (dist or 1.0), dy / (dist or 1.0)
            # right = (fy, -fx) in GTA; Prototype's world is GTA's mirrored (T_align's det is -1), so
            # the stick's x is the other way round.
            sx, sy = -(dx * fy - dy * fx), dx * fx + dy * fy
        print(f"at ({me[0]:.1f}, {me[1]:.1f}, {me[2]:.1f}) {dist:.1f} m from the spot; stick ({sx:.2f}, {sy:.2f})")
        write(pad, f"0 1300 RT {sx:.3f} {sy:.3f}\n")
        time.sleep(1.05)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
