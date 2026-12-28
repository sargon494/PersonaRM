"""One headless personarm_ctr run driven step by step (its --console): no process start and no state per step."""
import math
import struct
import subprocess


class Game:
    def __init__(self, exe, image, native, save_dir, state=None, log=None, extra=()):
        """log: a file every input line goes to with its frame (an --input-script of the same walk)."""
        args = [exe, 'run', image, '--native', native, '--mute', '--fixed-clock', '--console', '--save-dir', save_dir, *extra]
        self.p = subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                  encoding='utf-8', errors='replace')
        self.log = open(log, 'a') if log else None
        self.frame = self.interpreted = 0
        self.tail = []
        self._answer()
        if state:
            self.load(state)

    def _answer(self):
        for line in self.p.stdout:
            if not line.startswith('@'):
                self.tail = self.tail[-20:] + [line]
                continue
            line = line[1:].strip()
            if line.startswith('frame ') and 'interpreted' in line:
                self.frame, self.interpreted = int(line.split()[1]), int(line.split()[3])
            return line
        raise RuntimeError('the run ended:\n' + ''.join(self.tail))

    def _do(self, command):
        self.p.stdin.write(command + '\n')
        self.p.stdin.flush()
        return self._answer()

    def _ok(self, command):
        got = self._do(command)
        if got != 'ok':
            raise RuntimeError('%s: %s' % (command, got))

    def run(self, n, draw=False):
        self._do('%s %d' % ('runall' if draw else 'run', n))

    def press(self, what, held=5, after=0):
        """what as in an input script ("A", "circle 0 1", "touch 160 120"); after: frames to run from the press on."""
        line = '%d %s %d' % (self.frame, what, held)
        self._ok('input ' + line)
        if self.log:
            self.log.write(line + '\n')
            self.log.flush()
        if after:
            self.run(after)

    def shot(self, path):
        self._ok('shot ' + path)

    def save(self, path):
        self._ok('state ' + path)

    def load(self, path):
        got = self._do('load ' + path)
        if not got.startswith('frame '):
            raise RuntimeError(got)
        self.frame = int(got.split()[1])

    def mem(self, address, size):
        got = self._do('mem %x %d' % (address, size))
        return None if got == 'unmapped' else bytes.fromhex(got)

    def word(self, address, fmt='<I'):
        got = self.mem(address, struct.calcsize(fmt))
        return struct.unpack(fmt, got)[0] if got else None

    def poke(self, address, size, value):
        self._ok('poke %x %d %x' % (address, size, value))

    def field(self):
        """As smt4_tour.field, from the running game."""
        obj = self.word(0x447E28)
        state = self.mem(obj + 0x24, 16) if obj else None
        eye_x, _, eye_z, x, _, z = struct.unpack('<6f', self.mem(0x49F164, 24))
        return {'fstate': struct.unpack_from('<I', state)[0] if state else None,
                'map': list(struct.unpack_from('<2I', state, 8)) if state else None, 'pos': [x, z], 'eye': [eye_x, eye_z]}

    def walk(self, tx, tz, n):
        """Holds the circle pad toward x, z for n frames (camera-relative: up is from the camera toward the player)."""
        st = self.field()
        (x, z), (ex, ez) = st['pos'], st['eye']
        fx, fz, dx, dz = x - ex, z - ez, tx - x, tz - z
        scale = (math.hypot(fx, fz) or 1) * (math.hypot(dx, dz) or 1)
        cx, cy = (dz * fx - dx * fz) / scale, (dx * fx + dz * fz) / scale
        m = max(abs(cx), abs(cy)) or 1
        self.press('circle %.3f %.3f' % (cx / m, cy / m), n, n)

    def quit(self):
        self.p.stdin.write('quit\n')
        self.p.stdin.close()
        out = self.p.stdout.read()
        self.p.wait()
        return out
