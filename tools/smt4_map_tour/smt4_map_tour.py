#!/usr/bin/env python3
"""SMT IV map tour: from one game save in a field, warp to every field area of the game on Native, capture frames
with the software renderer and with the GPU renderer, flag suspicious frames and write an index.html.

Developer tool (not shipped). See docs/SMT4_MAP_TOUR.md.

    python tools/smt4_map_tour/smt4_map_tour.py --exe <build>/personarm_ctr.exe --image <SMT IV (USA).3ds> \
        --native <smt4.dll> --save <save dir whose first slot is in a field> --out <folder outside the repo> \
        [--areas 10:1,1:1-14] [--pass both|sw|gpu] [--chain 20] [--resolution 3]

Needs Pillow. The warp uses the runtime's developer hook PRM_CTR_POKE (src/ctr/runtime/kernel.cpp): it writes the
area into the field object and sets its state to the game's own map change. Writes <out>/<pass>/<area>.png (full
frames), <out>/thumbs/*.jpg, <out>/results.json and <out>/index.html.
"""
import argparse
import html
import json
import os
import re
import shutil
import subprocess
import sys

try:
    from PIL import Image, ImageChops, ImageStat
except ImportError:  # pragma: no cover
    sys.exit("smt4_map_tour needs Pillow (pip install pillow)")

# The field object (USA v1.0): the word at FIELD_PTR points to it; +0x24 its state (0x15 walking, 0x54 the map
# change: unload, then load map +0x2C sub +0x30), docs/SMT4_MAP_TOUR.md.
FIELD_PTR = 0x447E28
LOAD_SCRIPT = ['650 A', '900 A', '1100 A', '1250 A', '1400 A']  # title: Load Game, slot 1, confirm
FIRST_WARP = 1700   # the field is up from ~1500
SPACING = 240       # frames per area
SHOTS = (230,)      # frames after the warp that are captured (the area has faded in)
DRAWN = 20          # frames drawn before a capture (PRM_CTR_DRAW)
WORLD = [(41, 1), (42, 1), (43, 1)]  # the overworld maps (map/L001..L003, ids 0x29..0x2B in the loader)


def areas_from_image(exe, image):
    out = subprocess.run([exe, 'ls', image], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL).stdout.decode('utf-8', 'replace')
    found = {(int(m), int(s)) for m, s in re.findall(r'/map/m(\d{3})/m\1_(\d{2})\.bam', out)}
    return sorted(found) + WORLD


def parse_areas(spec):
    """'10:1,1:1-14' -> [(10,1),(1,1),...,(1,14)]"""
    out = []
    for part in filter(None, (p.strip() for p in spec.split(','))):
        m, s = part.split(':')
        a, _, b = s.partition('-')
        out += [(int(m), k) for k in range(int(a), int(b or a) + 1)]
    return out


def name(area):
    return 'm%03d_%02d' % area


def poke(areas):
    p = []
    for i, (m, s) in enumerate(areas):
        f = FIRST_WARP + i * SPACING
        p += ['*%X+2C:4=%X@%d' % (FIELD_PTR, m, f), '*%X+30:4=%X@%d' % (FIELD_PTR, s, f), '*%X+24:4=54@%d' % (FIELD_PTR, f)]
    return ';'.join(p)


def run_chain(o, pss, areas, work):
    """One run from the save through `areas`; returns (exit code, stdout, number of areas fully captured)."""
    if os.path.isdir(work):
        shutil.rmtree(work)
    os.makedirs(os.path.join(work, 'save'))
    shutil.copytree(o.save, os.path.join(work, 'save'), dirs_exist_ok=True)
    script = os.path.join(work, 'input.txt')
    open(script, 'w').write('\n'.join(LOAD_SCRIPT) + '\n')
    frames = FIRST_WARP + len(areas) * SPACING
    args = [o.exe, 'run', o.image, '--native', o.native, '--mute', '--fixed-clock', '--frames', str(frames),
            '--input-script', script, '--save-dir', os.path.join(work, 'save')]
    args += ['--renderer', 'software'] if pss == 'sw' else ['--renderer', 'gpu', '--resolution', str(o.resolution)]
    for i, a in enumerate(areas):
        for k, d in enumerate(SHOTS):
            args += ['--dump-frame', str(FIRST_WARP + i * SPACING + d), os.path.join(work, '%s_%d.png' % (name(a), k))]
    # only the frames just before each capture are drawn (the software renderer is slow)
    draw = ';'.join('%d-%d' % (FIRST_WARP + i * SPACING + SHOTS[-1] - DRAWN, FIRST_WARP + i * SPACING + SHOTS[-1]) for i in range(len(areas)))
    env = dict(os.environ, PRM_CTR_POKE=poke(areas), PRM_CTR_DRAW=draw)
    try:
        p = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env, timeout=120 + frames // 8)
        code, text = p.returncode, p.stdout.decode('utf-8', 'replace')
    except subprocess.TimeoutExpired as e:
        code, text = 'timeout', (e.stdout or b'').decode('utf-8', 'replace')
    done = 0
    while done < len(areas) and all(os.path.exists(os.path.join(work, '%s_%d.png' % (name(areas[done]), k))) for k in range(len(SHOTS))):
        done += 1
    return code, text, done


def top(path):
    return Image.open(path).convert('RGB').crop((0, 0, 400, 240))


def luma(img):
    return img.convert('L')


def image_flags(img, prev):
    flags = []
    st = ImageStat.Stat(luma(img))
    if st.mean[0] < 8:
        flags.append('black')
    elif st.stddev[0] < 6:
        flags.append('one colour')
    if prev is not None and ImageStat.Stat(ImageChops.difference(luma(img), luma(prev))).mean[0] < 1:
        flags.append('same as the previous area (warp not taken?)')
    return flags


def compare(sw, gpu):
    """Mean luma difference of the two renderers' frames, 4x smaller (small offsets and filtering cancel out)."""
    a, b = (luma(i).resize((100, 60), Image.BILINEAR) for i in (sw, gpu))
    return ImageStat.Stat(ImageChops.difference(a, b)).mean[0]


def run_pass(o, pss, areas, results):
    dest = os.path.join(o.out, pss)
    os.makedirs(dest, exist_ok=True)
    i = 0
    while i < len(areas):
        chain = areas[i:i + o.chain]
        work = os.path.join(o.out, 'work')
        code, text, done = run_chain(o, pss, chain, work)
        summary = [l for l in text.splitlines() if re.match(r'(gpu:|time:|stopped|\d+ frames)', l)]
        print('[%s] %s..%s: exit %s, %d/%d areas' % (pss, name(chain[0]), name(chain[-1]), code, done, len(chain)), flush=True)
        for a in chain[:done]:
            for k in range(len(SHOTS)):
                shutil.move(os.path.join(work, '%s_%d.png' % (name(a), k)), os.path.join(dest, '%s_%d.png' % (name(a), k)))
            r = results.setdefault(name(a), {'area': list(a), 'flags': []})
            r.setdefault('runs', {})[pss] = summary
        if done < len(chain):  # the area being warped to when the run ended
            bad = chain[done]
            r = results.setdefault(name(bad), {'area': list(bad), 'flags': []})
            stop = next((l for l in text.splitlines() if l.startswith('stopped')), '')
            r['flags'].append('%s: %s %s' % (pss, 'hang (timeout)' if code == 'timeout' else 'crash (exit %s)' % code, stop))
            r.setdefault('runs', {})[pss] = summary
            done += 1
        if code != 0:  # the whole output of a run that failed
            open(os.path.join(o.out, 'run_%s_%s.txt' % (pss, name(chain[0]))), 'w', encoding='utf-8').write(text)
        with open(os.path.join(o.out, 'log_%s.txt' % pss), 'a', encoding='utf-8') as f:
            f.write('== %s..%s exit %s\n%s\n' % (name(chain[0]), name(chain[-1]), code, '\n'.join(summary)))
        i += done


def analyse(o, areas, results):
    os.makedirs(os.path.join(o.out, 'thumbs'), exist_ok=True)
    prev = {}
    for a in areas:
        r = results.setdefault(name(a), {'area': list(a), 'flags': []})
        r['flags'] = [f for f in r['flags'] if 'crash' in f or 'hang' in f]
        imgs = {}
        for pss in ('sw', 'gpu'):
            p = os.path.join(o.out, pss, '%s_0.png' % name(a))
            if not os.path.exists(p):
                continue
            imgs[pss] = top(p)
            r['flags'] += ['%s: %s' % (pss, f) for f in image_flags(imgs[pss], prev.get(pss))]
            imgs[pss].resize((200, 120), Image.BILINEAR).save(os.path.join(o.out, 'thumbs', '%s_%s.jpg' % (name(a), pss)), quality=70)
            prev[pss] = imgs[pss]
        if len(imgs) == 2:
            r['renderer_diff'] = round(compare(imgs['sw'], imgs['gpu']), 1)
            if r['renderer_diff'] > o.diff:
                r['flags'].append('GPU differs from software (%.1f)' % r['renderer_diff'])


def write_index(o, areas, results):
    rows = []
    for a in areas:
        r = results.get(name(a), {'flags': []})
        cells = ''.join('<td>%s</td>' % ('<a href="%s/%s_0.png"><img src="thumbs/%s_%s.jpg"></a>' % (p, name(a), name(a), p)
                                          if os.path.exists(os.path.join(o.out, 'thumbs', '%s_%s.jpg' % (name(a), p))) else 'none')
                        for p in ('sw', 'gpu'))
        flags = '<br>'.join(html.escape(f) for f in r['flags']) or 'ok'
        rows.append('<tr class="%s"><td>%s</td>%s<td>%s</td></tr>' % ('bad' if r['flags'] else 'ok', name(a), cells, flags))
    bad = sum(1 for a in areas if results.get(name(a), {}).get('flags'))
    with open(os.path.join(o.out, 'index.html'), 'w', encoding='utf-8') as f:
        f.write('<!doctype html><meta charset="utf-8"><title>SMT IV map tour</title><style>body{font:13px sans-serif}'
                'td{vertical-align:top;padding:2px 6px}tr.bad td:last-child{color:#b00}</style>'
                '<h1>SMT IV map tour</h1><p>%d areas, %d flagged. Software | GPU %dx.</p><table>%s</table>'
                % (len(areas), bad, o.resolution, ''.join(rows)))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--exe', required=True)
    ap.add_argument('--image', required=True)
    ap.add_argument('--native', required=True)
    ap.add_argument('--save', required=True, help='a --save-dir whose first game slot loads into a field')
    ap.add_argument('--out', required=True)
    ap.add_argument('--areas', help='map:sub ranges, e.g. 10:1-10,1:1 (default: every area in the image)')
    ap.add_argument('--pass', dest='passes', default='both', choices=('both', 'sw', 'gpu'))
    ap.add_argument('--chain', type=int, default=20, help='areas per game run')
    ap.add_argument('--resolution', type=int, default=3, help="the GPU pass's internal resolution")
    ap.add_argument('--diff', type=float, default=20, help='renderer difference that flags an area')
    ap.add_argument('--report-only', action='store_true', help='redo the flags and index.html from earlier passes')
    o = ap.parse_args()
    areas = parse_areas(o.areas) if o.areas else areas_from_image(o.exe, o.image)
    os.makedirs(o.out, exist_ok=True)
    rpath = os.path.join(o.out, 'results.json')
    results = json.load(open(rpath)) if os.path.exists(rpath) else {}
    if not o.report_only:
        for pss in (('sw', 'gpu') if o.passes == 'both' else (o.passes,)):
            for r in results.values():  # a new pass replaces its old crash flags
                r['flags'] = [f for f in r['flags'] if not f.startswith(pss + ':')]
            run_pass(o, pss, areas, results)
            json.dump(results, open(rpath, 'w'), indent=1)
    analyse(o, areas, results)
    json.dump(results, open(rpath, 'w'), indent=1)
    write_index(o, areas, results)
    bad = [n for n, r in results.items() if r['flags']]
    print('%d areas, %d flagged -> %s' % (len(areas), len(bad), os.path.join(o.out, 'index.html')))


if __name__ == '__main__':
    main()
