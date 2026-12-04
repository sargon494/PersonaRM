#!/usr/bin/env python3
"""Battle and menu tour: from one field save state, start event battles and open the main menu screens with
scripted input, and check each one automatically (reached, renders, no emulator exception, native = interpreter,
GPU 4x = software 4x).

Developer tool (not shipped). See docs/BATTLE_TOUR.md.

    python tools/battle_tour/battle_tour.py --exe build/Release/Release/personarm.exe --disc <disc1.cue> \
        --state <F0042 field.state> --out <folder outside the repo> --battles 1-60 --menus all [--jobs 12] \
        [--sdl build/Release/Release/personarm_sdl.exe]

Needs Pillow; reuses the GPU analysis of tools/map_tour/map_tour.py. EP disc 1 (JP or US) or Innocent Sin
(the battle overlay and the main menu sit where EP has them).
"""
import argparse
import concurrent.futures as cf
import functools
import hashlib
import html
import json
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'map_tour'))
import map_tour as mt  # noqa: E402  (run, luma, is_black, analyse_gpu, gpu_flags, SCALE, WINDOW)
from PIL import Image, ImageChops, ImageStat  # noqa: E402

BATTLE_FRAMES = 1800   # frames run after the state per battle (the command menu shows ~400 frames after the warp)
MENU_FRAMES = 1300     # per menu screen
EVERY = 30             # dump interval (frames)
GPU_AT = 450           # battle: frames after the state where the GPU pass starts (command menu up in most battles)
MENU_GPU_AT = 560      # menu: the screen is open
GPU_TAIL = 90          # frames of the GPU pass
STUCK_FROM = 300       # no frame may change from here to the end (with input pressed): stuck
CHANGE_LEVEL = 10      # mean luma difference: the menu screen is not the field picture
# Main menu (square in the field): 2 columns x 4 rows, cursor on the top left.
MENUS = {'magic': (0, 0), 'items': (0, 1), 'status': (0, 2), 'cards': (0, 3),
         'analyze': (1, 0), 'config': (1, 1), 'load': (1, 2), 'save': (1, 3)}
OVERLAY_SLOT = ('dest=0x800AB000', 'dest=0x800AF000')  # battle overlay read into slot B (JP, US)


def parse_ids(spec):
    return mt.parse_areas(spec) if spec else []


def battle_script(start):
    """Default tactics: circle every 60 frames (行動 = one turn with each member's default action; also advances
    dialogue and results), then down x4 + circle (逃走, run) near the end."""
    lines = ['%d circle' % (start + f) for f in range(300, 1500, 60)]
    lines += ['%d down' % (start + 1540 + 20 * i) for i in range(4)] + ['%d circle' % (start + 1640)]
    return lines


def menu_script(start, col, row):
    """Open the main menu, move to the entry, open it, open its first item, then cancel back to the field."""
    s = ['%d square' % (start + 20)]
    s += ['%d right' % (start + 220)] * col
    s += ['%d down' % (start + 260 + 30 * i) for i in range(row)]
    s += ['%d circle' % (start + 400), '%d circle' % (start + 700)]
    s += ['%d cross' % (start + f) for f in (900, 1000, 1100, 1200)]
    return s


def log_flags(text, code, stop, kind):
    """Harness log of the interpreter run -> flags (the checks that do not need pictures)."""
    flags = []
    if code == 'timeout':
        flags.append('HIGH hang (timeout)')
    elif code != 0:
        flags.append('HIGH crash (exit %s)' % code)
    n = text.count('unhandled CPU exception')
    if n:
        m = re.search(r'unhandled CPU exception code (\d+) at EPC (0x[0-9a-fA-F]+)', text)
        flags.append('HIGH emulator exception x%d (first: code %s at %s)' % (n, m.group(1), m.group(2)))
    m = re.search(r'unimplemented:([^\n]*)', text)
    if m and m.group(1).strip() != 'none':
        flags.append('HIGH BIOS unimplemented:' + m.group(1))
    last = re.findall(r'\[BOOT f=(\d+) ', text)
    if last and int(last[-1]) < stop and code == 0:
        flags.append('HIGH engine stopped at f%s' % last[-1])
    if kind == 'battle':
        if 'warp battle' not in text:
            flags.append('HIGH no warp (state not in the F0042 field?)')
        elif not any(s in text.split('warp battle', 1)[1] for s in OVERLAY_SLOT):
            flags.append('HIGH battle not reached (no battle overlay load)')
    return flags


def frame_hashes(folder):
    return {n: hashlib.sha1(open(os.path.join(folder, n), 'rb').read()).hexdigest()
            for n in sorted(os.listdir(folder)) if n.endswith('.png')} if os.path.isdir(folder) else {}


def native_flags(ram_i, ram_r, frames_i, frames_r, text_r, code_r):
    """Recompiled (native) run against the interpreter run: same RAM at the end and the same frames."""
    if code_r == 'timeout':
        return ['HIGH native run hang (timeout)']
    if 'no recompiled code' in text_r:
        return ['HIGH native run: no recompiled code (run personarm_native <disc> for this build)']
    if code_r != 0:
        return ['HIGH native run crash (exit %s)' % code_r]
    flags = []
    if text_r.count('unhandled CPU exception') != 0:
        flags.append('HIGH native run emulator exception x%d' % text_r.count('unhandled CPU exception'))
    if ram_i is None or ram_r is None or ram_i != ram_r:
        flags.append('HIGH native RAM differs from the interpreter at the end')
    diff = [n for n in frames_i if frames_r.get(n) != frames_i[n]]
    if diff or len(frames_r) != len(frames_i):
        flags.append('HIGH native frames differ from the interpreter (%d of %d, first %s)' % (
            len(diff), len(frames_i), diff[0] if diff else 'count'))
    return flags


def render_flags(frames, start, kind):
    """frames: [(frame number, PIL image)] of the interpreter run, in order."""
    after = [(f, im) for f, im in frames if f >= start + STUCK_FROM]
    if not frames:
        return ['HIGH no frames dumped']
    flags = []
    if all(mt.is_black(im) for f, im in frames if f > start + 100):
        flags.append('HIGH black: every frame after the start')
    elif len(after) > 2 and all(ImageChops.difference(after[0][1].convert('RGB'), im.convert('RGB')).getbbox() is None
                                for f, im in after[1:]):
        flags.append('HIGH stuck frame: no change from f%d to the end with input pressed' % after[0][0])
    if kind == 'menu':
        field = next((im for f, im in frames if f >= start), None)
        menu = next((im for f, im in frames if f >= start + 500), None)
        if field is not None and menu is not None and \
                ImageStat.Stat(ImageChops.difference(mt.luma(field), mt.luma(menu))).mean[0] < CHANGE_LEVEL:
            flags.append('HIGH menu did not open (f%d looks like the field)' % (start + 500))
    return flags


def gpu_pass(o, d, at, inputs):
    """personarm_sdl from the state saved at `at`: GPU 4x 120 Hz and software 4x 60 Hz, compared like the map tour."""
    gd = os.path.join(d, 'gpu')
    pg, ps, sd = (os.path.join(gd, x) for x in ('pg', 'ps', 'sd'))
    for x in (pg, ps, sd):
        os.makedirs(x, exist_ok=True)
        for n in os.listdir(x):
            os.remove(os.path.join(x, n))
    os.replace(os.path.join(d, 'gpu.state'), os.path.join(sd, o.serial + '.state0'))
    with open(os.path.join(gd, 'settings.json'), 'w', encoding='utf-8') as f:
        json.dump({'general': {'save_dir': sd, 'pause_on_focus_loss': False}}, f)
    with open(os.path.join(gd, 'input.txt'), 'w', encoding='utf-8') as f:
        f.write('\n'.join(inputs) + '\n')
    end = at + GPU_TAIL
    flags = []
    for tag, dump, extra in (('gpu', pg, ['--renderer', 'gpu', '--resolution-scale', str(mt.SCALE), '--interp', '120']),
                             ('sw', ps, ['--renderer', 'software', '--resolution-scale', str(mt.SCALE), '--interp', '60'])):
        last = end + (mt.WINDOW[1] if tag == 'sw' else 0)
        args = [o.disc, '--settings', os.path.join(gd, 'settings.json'), '--hidden', '--unthrottled', '--mute',
                '--no-recomp', '--load-state', '0', '--frames', str(last), '--dump-dir', dump, '--dump-from',
                str(at + 1), '--dump-to', str(last), '--input-script', os.path.join(gd, 'input.txt')] + extra
        code, text = mt.run(o.sdl, args, os.path.join(gd, tag + '.log'), o.timeout)
        if code == 'timeout':
            flags.append('HIGH GPU pass: hang (%s)' % tag)
        elif code != 0:
            flags.append('HIGH GPU pass: crash (%s exit %s)' % (tag, code))
        if 'loaded slot 0' not in text:
            flags.append('HIGH GPU pass: could not load the state (%s)' % tag)
        if '[gpu] present failed' in text:
            flags.append('HIGH GPU pass: present failed (fell back to software)')
    if flags:
        return flags, [], None, {}
    f2, crops, shot, metrics = mt.analyse_gpu(pg, ps, gd, at)
    if shot is not None:
        shot.resize((640, 480), Image.BOX).save(os.path.join(gd, 'shot.png'))
    if not o.keep_presents:
        for x in (pg, ps, sd):
            for n in os.listdir(x):
                os.remove(os.path.join(x, n))
    return f2, crops, 'gpu/shot.png' if shot is not None else None, metrics


def tour_case(o, case, start):
    kind, key = case
    name = 'b%03d' % key if kind == 'battle' else 'm_' + key
    d = os.path.join(o.out, name)
    os.makedirs(d, exist_ok=True)
    frames = BATTLE_FRAMES if kind == 'battle' else MENU_FRAMES
    stop = start + frames
    gpu_at = start + (GPU_AT if kind == 'battle' else MENU_GPU_AT)
    script = battle_script(start) if kind == 'battle' else menu_script(start, *MENUS[key])
    with open(os.path.join(d, 'input.txt'), 'w', encoding='utf-8') as f:
        f.write('\n'.join(script) + '\n')
    base = ['--boot', o.disc, '--load-state', o.state, '--max-frames', str(stop), '--every', str(EVERY),
            '--input-script', os.path.join(d, 'input.txt')] + (['--warp-battle', str(key)] if kind == 'battle' else []) +            (['--widescreen', o.widescreen] if o.widescreen else [])
    res = {'name': name, 'kind': kind, 'id': key, 'flags': []}
    runs = {}
    for tag, extra in (('interp', []), ('native', ['--recomp'])):
        fd = os.path.join(d, tag)
        os.makedirs(fd, exist_ok=True)
        for n in os.listdir(fd):
            os.remove(os.path.join(fd, n))
        ram = os.path.join(d, tag + '.ram')
        args = base + ['--dump-frames', fd, '--dump-ram', ram] + extra
        if tag == 'interp' and o.sdl:
            args += ['--save-state-at', str(gpu_at), os.path.join(d, 'gpu.state')]
        code, text = mt.run(o.exe, args, os.path.join(d, tag + '.log'), o.timeout)
        h = hashlib.sha1(open(ram, 'rb').read()).hexdigest() if os.path.isfile(ram) else None
        if os.path.isfile(ram):
            os.remove(ram)  # 2 MB of game RAM: only its hash is kept
        runs[tag] = (code, text, h, frame_hashes(fd))
    code, text, _, _ = runs['interp']
    res['flags'] += log_flags(text, code, stop, kind)
    ci, ti, hi, fi = runs['interp']
    cr, tr, hr, fr = runs['native']
    res['flags'] += native_flags(hi, hr, fi, fr, tr, cr)
    for n in os.listdir(os.path.join(d, 'native')):
        os.remove(os.path.join(d, 'native', n))  # identical frames (or flagged): only the interpreter's are kept
    fd = os.path.join(d, 'interp')
    pics = [(int(re.search(r'(\d+)', n).group(1)), Image.open(os.path.join(fd, n))) for n in sorted(fi)]
    res['flags'] += render_flags(pics, start, kind)
    # Sheet pictures: start of the screen, middle, last non-black.
    want = [start + (450 if kind == 'battle' else 500), start + (900 if kind == 'battle' else 760)]
    shots = [next(('interp/frame_%06d.png' % f for f, _ in pics if f >= w), None) for w in want]
    nb = [f for f, im in pics if not mt.is_black(im)]
    shots.append('interp/frame_%06d.png' % nb[-1] if nb else None)
    res['shots'] = shots
    if o.sdl:
        if os.path.isfile(os.path.join(d, 'gpu.state')):
            inputs = ['%d circle' % (gpu_at + 30)] if kind == 'battle' else ['%d down' % (gpu_at + 40), '%d up' % (gpu_at + 70)]
            gf, crops, shot, metrics = gpu_pass(o, d, gpu_at, inputs)
            res['flags'] += gf
            res['gpu'] = {'crops': crops, 'shot': shot, 'metrics': metrics}
        else:
            res['flags'].append('HIGH GPU pass: no state from the harness')
    with open(os.path.join(d, 'result.json'), 'w', encoding='utf-8') as f:
        json.dump(res, f)
    return res


def load_results(out):
    rs = []
    for n in sorted(os.listdir(out)):
        p = os.path.join(out, n, 'result.json')
        if os.path.isfile(p):
            with open(p, encoding='utf-8') as f:
                rs.append(json.load(f))
    return rs


def write_sheet(out, results, title):
    bad = sum(1 for r in results if any(not f.startswith('LOW') for f in r['flags']))
    rows = []
    gpu = any(r.get('gpu') for r in results)
    for r in results:
        cells = ''.join('<td>%s</td>' % ('<img src="%s/%s" width="240" height="180">' % (r['name'], s) if s else '-')
                        for s in r['shots'])
        if gpu:
            g = r.get('gpu') or {}
            cells += '<td>%s</td>' % ('<img src="%s/%s" width="240" height="180">' % (r['name'], g['shot']) if g.get('shot') else '-')
            cells += '<td>%s<br><small>%s</small></td>' % (
                ''.join('<div><img src="%s/gpu/%s" height="120"><br>%s</div>' % (r['name'], n, html.escape(w))
                        for n, w in g.get('crops', []) if any(mt.KIND_WORD[w.split()[0]] in f for f in r['flags'])),
                html.escape(' '.join('%s=%s' % kv for kv in sorted((g.get('metrics') or {}).items()))))
        sev = next((s.lower() for s in ('HIGH', 'MED', 'LOW') if any(f.startswith(s) for f in r['flags'])), 'ok')
        rows.append('<tr class="%s"><td>%s</td>%s<td>%s</td></tr>' % (
            sev, html.escape(r['name']), cells, '<br>'.join(html.escape(f) for f in r['flags']) or 'ok'))
    page = ('<!doctype html><meta charset="utf-8"><title>Battle tour</title><style>body{font:13px sans-serif;background:#111;color:#ddd}'
            'td{border-bottom:1px solid #333;padding:4px;vertical-align:top}tr.high td:last-child{color:#f66}tr.med td:last-child{color:#fb4}'
            'tr.low td:last-child{color:#999}img{image-rendering:pixelated}</style><h1>%s</h1>'
            '<p>%d cases (bNNN = event battle id, m_* = main menu screen), %d with HIGH/MED flags. Pictures: interpreter run '
            '(battle: f+450, f+900, last non-black; menu: f+500, f+760, last non-black).</p>'
            '<label><input type="checkbox" onchange="document.querySelectorAll(\'tr.ok,tr.low\').forEach(r=>r.hidden=this.checked)"> HIGH/MED only</label>'
            '<table><tr><th>case</th><th>early</th><th>middle</th><th>last</th>%s<th>flags</th></tr>%s</table>') % (
                html.escape(title), len(results), bad, '<th>GPU 4x 120 Hz</th><th>GPU crops</th>' if gpu else '', '\n'.join(rows))
    with open(os.path.join(out, 'index.html'), 'w', encoding='utf-8') as f:
        f.write(page)
    with open(os.path.join(out, 'summary.md'), 'w', encoding='utf-8') as f:
        f.write('\n'.join(['| case | flags |', '|---|---|'] +
                          ['| %s | %s |' % (r['name'], '; '.join(r['flags']) or 'ok') for r in results]) + '\n')
    return bad


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--exe', required=True)
    ap.add_argument('--disc', required=True)
    ap.add_argument('--state', required=True, help='save state in the F0042 field (docs/BATTLE_TOUR.md)')
    ap.add_argument('--out', required=True, help='output folder (keep it outside the repo)')
    ap.add_argument('--battles', default='1-60', help="event battle ids, e.g. '1-60,90' ('' for none)")
    ap.add_argument('--menus', default='all', help="'all', '' or a comma list of %s" % ','.join(MENUS))
    ap.add_argument('--jobs', type=int, default=max(1, (os.cpu_count() or 2) // 2))
    ap.add_argument('--timeout', type=float, default=300)
    ap.add_argument('--title', default='PersonaRM battle and menu tour')
    ap.add_argument('--sdl', help='personarm_sdl.exe: also compare GPU 4x 120 Hz with software 4x')
    ap.add_argument('--keep-presents', action='store_true')
    ap.add_argument('--widescreen', help="e.g. 16:9: the harness runs (interpreter and native) use it; the GPU pass stays 4:3")
    o = ap.parse_args()
    o.exe, o.disc, o.state, o.out = (os.path.abspath(p) for p in (o.exe, o.disc, o.state, o.out))
    o.sdl = os.path.abspath(o.sdl) if o.sdl else None
    os.makedirs(o.out, exist_ok=True)
    code, text = mt.run(o.exe, ['--boot', o.disc, '--load-state', o.state, '--max-frames', '0'], os.path.join(o.out, 'probe.log'), 120)
    m = re.search(r'loaded state .* at frame (\d+)', text)
    if not m:
        sys.exit('cannot load the state (see probe.log)')
    start = int(m.group(1))
    m = re.search(r'\] disc (\S+) entry', text)
    o.serial = m.group(1) if m else 'unknown'
    menus = list(MENUS) if o.menus == 'all' else [x for x in o.menus.split(',') if x]
    cases = [('battle', b) for b in parse_ids(o.battles)] + [('menu', k) for k in menus]
    with cf.ProcessPoolExecutor(o.jobs) as ex:
        for r in ex.map(functools.partial(tour_case, o, start=start), cases):
            print('%-10s %s' % (r['name'], '; '.join(r['flags']) or 'ok'), flush=True)
    every = load_results(o.out)
    print('%d cases in the sheet, %d flagged: %s' % (len(every), write_sheet(o.out, every, o.title), os.path.join(o.out, 'index.html')))


def self_test():
    log = '[BOOT f=10 cyc=1] warp battle 3\n[BOOT f=12 cyc=2] cd_read_start(lba=1, size=2, dest=0x800AB000)\n[BOOT f=100 cyc=3] STOP'
    assert log_flags(log, 0, 100, 'battle') == []
    assert log_flags(log.replace('0x800AB000', '0x80093000'), 0, 100, 'battle')[0].startswith('HIGH battle not reached')
    assert log_flags(log, 0, 200, 'battle')[0] == 'HIGH engine stopped at f100'
    exc = log + '\n[ERROR] [HLE] unhandled CPU exception code 4 at EPC 0x80012494\n' * 2
    assert log_flags(exc, 0, 100, 'battle') == ['HIGH emulator exception x2 (first: code 4 at 0x80012494)']
    assert log_flags(log, 'timeout', 100, 'battle')[0] == 'HIGH hang (timeout)'
    assert native_flags('a', 'a', {'f1': 'x'}, {'f1': 'x'}, '', 0) == []
    assert native_flags('a', 'b', {'f1': 'x'}, {'f1': 'x'}, '', 0) == ['HIGH native RAM differs from the interpreter at the end']
    assert native_flags('a', 'a', {'f1': 'x', 'f2': 'y'}, {'f1': 'x', 'f2': 'z'}, '', 0)== ['HIGH native frames differ from the interpreter (1 of 2, first f2)']
    grey, black = Image.new('RGB', (320, 240), (90, 90, 90)), Image.new('RGB', (320, 240), 0)
    moving = [(f, Image.new('RGB', (320, 240), (f % 200, 40, 40))) for f in range(0, 1800, 30)]
    assert render_flags(moving, 0, 'battle') == []
    assert render_flags([(f, black) for f in range(0, 1800, 30)], 0, 'battle')[0].startswith('HIGH black')
    assert render_flags(moving[:10] + [(f, grey) for f in range(300, 1800, 30)], 0, 'battle')[0].startswith('HIGH stuck')
    field = [(0, grey)] + [(f, Image.new('RGB', (320, 240), (20, 20, 150 + (f // 30) % 2))) for f in range(30, 1300, 30)]
    assert render_flags(field, 0, 'menu') == []
    same = [(f, Image.new('RGB', (320, 240), (90 + (f // 30) % 2, 90, 90))) for f in range(0, 1300, 30)]
    assert render_flags(same, 0, 'menu')[-1].startswith('HIGH menu did not open')
    assert menu_script(0, 1, 2) == ['20 square', '220 right', '260 down', '290 down', '400 circle', '700 circle',
                                    '900 cross', '1000 cross', '1100 cross', '1200 cross']
    assert battle_script(0)[0] == '300 circle' and battle_script(0)[-1] == '1640 circle'
    print('self-test ok')


if __name__ == '__main__':
    self_test() if sys.argv[1:] == ['--self-test'] else main()
