#!/usr/bin/env python3
"""SMT IV story tour: write a walking script by steering Flynn on the area's collision map, in closed loop.

Developer tool (not shipped). See docs/CTR_RUNTIME.md, "The story tour and known issues on the way".

    python tools/smt4_tour/nav.py --exe <build>/personarm_ctr.exe --image <SMT IV (USA).3ds> --native <smt4.dll> \
        --romfs <extracted romfs> --work <folder outside the repo> --state <a state in the field> --frame <its frame> \
        x,z [x,z ...] [--talk] [--seg 40] [--max 80]

From the state, each round runs --seg frames headless (muted, --fixed-clock, only the last frames drawn) holding the
circle pad toward a point 14 cells down the shortest path on the area's floor (map/mNNN/aNNN_SS.col: floors are the
polygons facing up, walls the vertical ones over 80 units tall), then saves a state and reads the guest's memory (the
player's position, the camera, the field's state: smt4_tour.field). Off the field (an event, a dialogue: the field's
state is not 0x15; a battle: no field object) it presses A every 20 frames, or with --talk Talks in a battle. Every
input goes to <work>/nav.txt with its frame; since runs with --fixed-clock repeat, those lines played from the same
start (after the start's own script) walk the same way: that is how the tour's walking steps are made. Stops at the
last point, when the map changes, or after --max rounds toward one point. The game image stays outside the repo;
`personarm_ctr extract <image> <dir> --romfs` gives the romfs. Needs numpy and Pillow.
"""
import argparse
import heapq
import math
import os
import struct
import subprocess
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from smt4_tour import field  # noqa: E402

CELL = 25.0  # world units per grid cell; Flynn walks about 9.5 a frame


class Grid:
    """The walkable cells of an area: floor, at least two cells from a wall."""

    def __init__(self, col):
        b = open(col, 'rb').read()
        sec = [struct.unpack_from('<II', b, 0x10 + 8 * i) for i in range(6)]  # 'MAP4', then (offset, count) x 6
        V = [struct.unpack_from('<4f', b, sec[0][0] + 16 * i) for i in range(sec[0][1])]  # vertices
        N = [struct.unpack_from('<4f', b, sec[1][0] + 16 * i) for i in range(sec[1][1])]  # normals
        polys = []  # four vertex indices (-1: a triangle), normal index, flags
        for o, n in sec[2:]:
            polys += [struct.unpack_from('<4i2I', b, o + 24 * i) for i in range(n)]
        xs, zs = [v[0] for v in V], [v[2] for v in V]
        self.x0, self.z0 = min(xs) - 50, min(zs) - 50
        self.W, self.H = int((max(xs) + 50 - self.x0) / CELL) + 1, int((max(zs) + 50 - self.z0) / CELL) + 1
        floor, wall = Image.new('L', (self.W, self.H)), Image.new('L', (self.W, self.H))
        for q in polys:
            vs = [v for v in q[:4] if v >= 0]
            pts = [((V[v][0] - self.x0) / CELL, (V[v][2] - self.z0) / CELL) for v in vs]
            ys = [V[v][1] for v in vs]
            if N[q[4]][1] > 0.35:  # stairs and ramps too
                ImageDraw.Draw(floor).polygon(pts, fill=255)
            elif abs(N[q[4]][1]) < 0.3 and max(ys) - min(ys) > 80:  # not a step's riser
                ImageDraw.Draw(wall).line(pts + [pts[0]], fill=255)
        wall = wall.filter(ImageFilter.MaxFilter(5))
        self.ok = (np.array(floor) > 0) & (np.array(wall) == 0)

    def cell(self, x, z):
        r, c = int((z - self.z0) / CELL), int((x - self.x0) / CELL)
        near = [(abs(rr - r) + abs(cc - c), rr, cc) for rr in range(max(0, r - 12), min(self.H, r + 13))
                for cc in range(max(0, c - 12), min(self.W, c + 13)) if self.ok[rr, cc]]
        return min(near)[1:] if near else (r, c)

    def distances(self, x, z):
        """Path length (cells) from every walkable cell to (x, z); inf where it cannot be reached."""
        goal = self.cell(x, z)
        dist = np.full(self.ok.shape, np.inf)
        dist[goal] = 0
        todo = [(0.0, goal)]
        while todo:
            d, (r, c) = heapq.heappop(todo)
            if d > dist[r, c]:
                continue
            for dr in (-1, 0, 1):
                for dc in (-1, 0, 1):
                    rr, cc, nd = r + dr, c + dc, d + math.hypot(dr, dc)
                    if 0 <= rr < self.H and 0 <= cc < self.W and self.ok[rr, cc] and nd < dist[rr, cc]:
                        dist[rr, cc] = nd
                        heapq.heappush(todo, (nd, (rr, cc)))
        return dist

    def ahead(self, dist, x, z, steps):
        r, c = self.cell(x, z)
        for _ in range(steps):
            nxt = min((dist[rr, cc], rr, cc) for rr in range(max(0, r - 1), min(self.H, r + 2))
                      for cc in range(max(0, c - 1), min(self.W, c + 2)))
            if nxt[1:] == (r, c):
                break
            r, c = nxt[1:]
        return self.x0 + (c + .5) * CELL, self.z0 + (r + .5) * CELL


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    for a in ('exe', 'image', 'native', 'romfs', 'work', 'state'):
        ap.add_argument('--' + a, required=True)
    ap.add_argument('--frame', type=int, required=True, help="the state's frame")
    ap.add_argument('points', nargs='+', help='x,z to walk to, in turn')
    ap.add_argument('--talk', action='store_true', help='in a battle, Talk (RIGHT RIGHT A) and A through the talk')
    ap.add_argument('--seg', type=int, default=40, help='frames a round')
    ap.add_argument('--max', type=int, default=80, help='rounds toward one point')
    ap.add_argument('--near', type=int, default=120, help='arrived within this distance')
    ap.add_argument('--area', help='map,sub when the state is in a battle')
    ap.add_argument('--direct', action='store_true', help='steer straight at each point (stairs and bridges the floor map misses)')
    o = ap.parse_args()
    os.makedirs(os.path.join(o.work, 'save'), exist_ok=True)
    script = open(os.path.join(o.work, 'nav.txt'), 'a')
    states = []

    def run(state, frame, n, lines):
        """Plays lines from a state for n frames; returns the new state and what memory says then."""
        out, dump = os.path.join(o.work, 'f%d.state' % (frame + n)), os.path.join(o.work, 'mem.bin')
        open(os.path.join(o.work, 'round.txt'), 'w').write(''.join(lines))
        env = dict(os.environ, PRM_CTR_DUMPMEM='%d=%s' % (frame + n, dump), PRM_CTR_DRAW='%d-%d' % (frame + n - 3, frame + n))
        p = subprocess.run([o.exe, 'run', o.image, '--native', o.native, '--mute', '--fixed-clock', '--frames', str(frame + n + 1),
                            '--input-script', os.path.join(o.work, 'round.txt'), '--save-dir', os.path.join(o.work, 'save'),
                            '--load-state', state, '--save-state', str(frame + n), out,
                            '--dump-frame', str(frame + n), os.path.join(o.work, 'f%05d.png' % (frame + n))],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
        text = p.stdout.decode('utf-8', 'replace')
        if p.returncode or 'stopped' in text:
            sys.exit('run failed at frame %d:\n%s' % (frame, text[-1500:]))
        script.writelines(lines)
        script.flush()
        states.append(out)
        if len(states) > 1 and len(states) % 8:  # keep every 8th state, to start again from
            os.remove(states[-2])
        return out, field(dump)

    state, frame = o.state, o.frame
    state, st = run(state, frame, 1, [])
    frame += 1
    area = tuple(st['map']) if st['map'] else tuple(map(int, o.area.split(',')))
    mdir = 'L%03d' % (area[0] - 40) if area[0] > 40 else 'm%03d' % area[0]  # 41..43: the overworld
    grid = Grid(os.path.join(o.romfs, 'map', mdir, 'a%03d_%02d.col' % (area[0] % 40 if area[0] > 40 else area[0], area[1])))
    print('frame %d: %s' % (frame, st), flush=True)
    stuck = 0
    for point in o.points:
        tx, tz = map(float, point.split(','))
        dist = grid.distances(tx, tz)
        for _ in range(o.max):
            if st['fstate'] == 0x15 and tuple(st['map']) != area:  # a battle's way out reads other maps for a moment
                print('frame %d: now in %s, done' % (frame, st['map']))
                return
            if st['fstate'] != 0x15:  # an event or a battle
                lines = ['%d A\n' % f for f in range(frame + 5, frame + 60, 20)]
                if st['fstate'] is None and o.talk:
                    lines = ['%d %s\n' % (frame + d, b) for d, b in ((5, 'RIGHT'), (15, 'RIGHT'), (25, 'A'), (40, 'A'), (55, 'A'))]
                state, st = run(state, frame, 60, lines)
                frame += 60
                print('frame %d: field state %s' % (frame, st['fstate']), flush=True)
                continue
            x, z = st['pos']
            if math.hypot(tx - x, tz - z) < o.near:
                break
            wx, wz = grid.ahead(dist, x, z, 14) if stuck < 2 and not o.direct else (tx, tz)
            # the circle pad is camera-relative: up is from the camera toward the player
            fx, fz = x - st['eye'][0], z - st['eye'][1]
            fl = math.hypot(fx, fz) or 1
            dx, dz = wx - x, wz - z
            dl = math.hypot(dx, dz) or 1
            cy, cx = (dx * fx + dz * fz) / fl / dl, (dz * fx - dx * fz) / fl / dl
            if stuck >= 3:
                cx, cy = -cy, cx  # against a wall: sidestep
            m = max(abs(cx), abs(cy)) or 1
            state, st2 = run(state, frame, o.seg, ['%d circle %.3f %.3f %d\n' % (frame, cx / m, cy / m, o.seg)])
            frame += o.seg
            moved = math.hypot(st2['pos'][0] - x, st2['pos'][1] - z)
            stuck = stuck + 1 if moved < 60 else 0
            print('frame %d: %d,%d -> %d,%d (toward %d,%d)' % (frame, x, z, *st2['pos'], tx, tz), flush=True)
            st = st2
        else:
            print('frame %d: did not reach %s' % (frame, point))
            break
    print('frame %d: last state %s' % (frame, state))


if __name__ == '__main__':
    main()
