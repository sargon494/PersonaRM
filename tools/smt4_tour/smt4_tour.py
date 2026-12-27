#!/usr/bin/env python3
"""SMT IV story tour: play the steps of tools/smt4_tour/steps.json headless on Native with scripted input, check
that each one reached its goal, and report per step: reached, fps, instructions interpreted, GPU features not
implemented, unimplemented calls, crashes and hangs.

Developer tool (not shipped). See docs/CTR_RUNTIME.md, "Known issues on the way".

    python tools/smt4_tour/smt4_tour.py --exe <build>/personarm_ctr.exe --image <SMT IV (USA).3ds> \
        --native <smt4.dll> --save <the owner's save dir, before the tutorial battle> --out <folder outside the repo> \
        [--steps load,battle1] [--renderer gpu|software] [--record]

Each step starts from an empty save (new game), from --save, or from the save another step ended with (steps run
in file order; a step whose start is missing is skipped). Goals are probes: the mean colour of a box of the frame
(400x480, top screen above the bottom one) at a frame number, within a tolerance; --record stores the colours a run
shows as the expected ones (check the frames by eye first). A probe without a box reads the guest's memory at its
frame instead: the field's state, map and sub, and the player's position (see field()). Needs Pillow. Saves and
frames stay in --out.
"""
import argparse
import json
import os
import re
import shutil
import struct
import subprocess
import sys

try:
    from PIL import Image, ImageStat
except ImportError:  # pragma: no cover
    sys.exit("smt4_tour needs Pillow (pip install pillow)")

HERE = os.path.dirname(os.path.abspath(__file__))


def run_step(o, step, start, work):
    if os.path.isdir(work):
        shutil.rmtree(work)
    os.makedirs(os.path.join(work, 'save'))
    if start:
        shutil.copytree(start, os.path.join(work, 'save'), dirs_exist_ok=True)
    args = [o.exe, 'run', o.image, '--native', o.native, '--mute', '--fixed-clock', '--frames', str(step['frames']),
            '--input-script', os.path.join(HERE, 'scripts', step['script']), '--save-dir', os.path.join(work, 'save'),
            '--renderer', o.renderer]
    shots = sorted({p['frame'] for p in step['probes'] if 'box' in p})
    for f in shots:
        args += ['--dump-frame', str(f), os.path.join(work, 'f%05d.png' % f)]
    # memory probes read a dump of the guest's memory at the start of their frame (PRM_CTR_DUMPMEM)
    env = dict(os.environ)
    mems = sorted({p['frame'] for p in step['probes'] if 'box' not in p})
    if mems:
        env['PRM_CTR_DUMPMEM'] = ';'.join('%d=%s' % (f, os.path.join(work, 'm%05d.bin' % f)) for f in mems)
    # only the frames just before each probe are drawn (PRM_CTR_DRAW, src/ctr/runtime/kernel.cpp), with --quick
    if o.quick:
        env['PRM_CTR_DRAW'] = ';'.join('%d-%d' % (f - 20, f) for f in shots) or '0-0'
    try:
        p = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env, timeout=120 + step['frames'] // 5)
        return p.returncode, p.stdout.decode('utf-8', 'replace')
    except subprocess.TimeoutExpired as e:
        return 'timeout', (e.stdout or b'').decode('utf-8', 'replace')


def field(path):
    """The field's state, map, sub, the player's x, z (the camera's target) and the camera's from a PRM_CTR_DUMPMEM file
    (USA; found by diffing dumps taken while walking)."""
    pages = {}
    with open(path, 'rb') as f:
        while True:
            head = f.read(4)
            if len(head) < 4:
                break
            pages[struct.unpack('<I', head)[0]] = f.read(4096)
    word = lambda a, fmt='<I': struct.unpack_from(fmt, pages[a & ~0xFFF], a & 0xFFF)[0] if a & ~0xFFF in pages else None
    obj = word(0x447E28)  # the field object: state +0x24 (0x15 walking), map +0x2C, sub +0x30; 0 in a battle
    return {'fstate': word(obj + 0x24) if obj else None, 'map': [word(obj + 0x2C), word(obj + 0x30)] if obj else None,
            'pos': [round(word(0x49F170, '<f')), round(word(0x49F178, '<f'))],
            'eye': [round(word(0x49F164, '<f')), round(word(0x49F16C, '<f'))]}  # the camera, behind the player


def mem_probe(path, p):
    """A memory probe: 'fstate', 'map' [map, sub] and 'near' [x, z, radius] as given; returns (got, ok)."""
    if not os.path.exists(path):
        return None, False
    got = field(path)
    ok = all(got[k] == p[k] for k in ('fstate', 'map') if k in p)
    if 'near' in p:
        x, z, r = p['near']
        ok = ok and (got['pos'][0] - x) ** 2 + (got['pos'][1] - z) ** 2 <= r * r
    return got, ok


def mean_rgb(path, box):
    return [round(v) for v in ImageStat.Stat(Image.open(path).convert('RGB').crop(tuple(box))).mean]


def summarise(code, text):
    g = lambda pat: (re.search(pat, text) or [None, None])[1]
    return {
        'exit': code,
        'crash': code == 'timeout' or code != 0,
        'fps': float(g(r'([\d.]+) frames per second') or 0),
        'interpreted': int(g(r'(\d+) instructions interpreted') or 0),
        'gpu_not_implemented': int(g(r'(\d+) not implemented') or 0),
        'not_drawn': g(r'not drawn yet: (\S+)') or '',
        'stopped': g(r'stopped[^:]*: ([^\n]*)') or '',
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--exe', required=True)
    ap.add_argument('--image', required=True)
    ap.add_argument('--native', required=True)
    ap.add_argument('--save', required=True, help="the owner's save dir (copied, never written)")
    ap.add_argument('--out', required=True)
    ap.add_argument('--steps', help='names to run (default all); a step needs its start save from an earlier run')
    ap.add_argument('--renderer', default='gpu', choices=('gpu', 'software'))
    ap.add_argument('--quick', action='store_true', help='draw only the probed frames (fps is then not the real speed)')
    ap.add_argument('--record', action='store_true', help='store the probed colours as the expected ones')
    o = ap.parse_args()
    spath = os.path.join(HERE, 'steps.json')
    steps = json.load(open(spath))
    only = set(o.steps.split(',')) if o.steps else None
    os.makedirs(o.out, exist_ok=True)
    report = []
    for step in steps:
        if only and step['name'] not in only:
            continue
        src = step.get('from')
        start = o.save if src == 'owner' else os.path.join(o.out, src, 'save') if src else None
        if start and not os.path.isdir(start):
            print('%-10s skipped: no save from %s' % (step['name'], src))
            continue
        work = os.path.join(o.out, step['name'])
        code, text = run_step(o, step, start, work)
        open(os.path.join(work, 'stdout.txt'), 'w', encoding='utf-8').write(text)
        r = dict(step=step['name'], **summarise(code, text))
        misses = []
        for p in step['probes']:
            if 'box' not in p:
                got, ok = mem_probe(os.path.join(work, 'm%05d.bin' % p['frame']), p)
                if not ok:
                    misses.append('%s f%d: %s' % (p.get('what', 'probe'), p['frame'], got))
                continue
            png = os.path.join(work, 'f%05d.png' % p['frame'])
            got = mean_rgb(png, p['box']) if os.path.exists(png) else None
            if o.record and got:
                p['rgb'] = got
            elif got is None or not p.get('rgb') or max(abs(a - b) for a, b in zip(got, p['rgb'])) > p.get('tol', 24):
                misses.append('%s f%d: %s, want %s' % (p.get('what', 'probe'), p['frame'], got, p.get('rgb')))
        r['reached'] = not misses and not r['crash']
        r['misses'] = misses
        report.append(r)
        print('%-10s reached %-3s fps %5.1f  interpreted %-9d gpu n/i %-8d %s%s%s' % (
            r['step'], 'yes' if r['reached'] else 'NO', r['fps'], r['interpreted'], r['gpu_not_implemented'],
            'CRASH(exit %s) ' % code if r['crash'] else '', ('stopped: ' + r['stopped'] + ' ') if r['stopped'] else '',
            '; '.join(misses)), flush=True)
    if o.record:
        json.dump(steps, open(spath, 'w'), indent=1)
    json.dump(report, open(os.path.join(o.out, 'report_%s.json' % o.renderer), 'w'), indent=1)
    sys.exit(0 if all(r['reached'] for r in report) else 1)


if __name__ == '__main__':
    main()
