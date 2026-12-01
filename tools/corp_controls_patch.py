# Corporation (PC DOS, 1991) modern controls patch, RenacidaMods.
# Makes a patched copy of the player's own CORP.EXE; the original is never changed and no game data is included.
#   python corp_controls_patch.py <path to CORP.EXE> [output, default CORPX.EXE next to it]
#
# What it changes (addresses are Ghidra's, code segment 2cad = load segment + 1cad):
#   - W walks forward (was O), S walks back (was the ID card key), G takes out the ID card. Arrows, Z, X, K still work.
#   - A and D sidestep: the game's own walk code (2cad:35e2) is run with the facing angle turned a quarter
#     circle (128 of its 512 steps), so walls and objects still block you.
#   - Holding the right mouse button in the 3D view turns you with the mouse and keeps the cursor in the middle of
#     the view. RMB still closes panels as before (the game only reads it on other screens).
#   - The cursor keeps the mouse movement the game used to drop (it divided by 4 and threw away the rest).
#   - Keys for icons: E use (manipulate, as M), R look (as L), Q next item you carry, F jump (or stand up),
#     C crouch, hold T to repair (spanner), G takes out the ID card. L and M still work.
# New code goes in a block added after the game's image, at the bottom of the stack area the game sets up
# (SS:0200 up; the stack grows down from SS:3B25, so it would need to be over 14 KB deep to reach it).
import hashlib, os, struct, sys

ORIGINAL_MD5 = '1329848639f2af9e7b67134352fe7cd7'
HDR = 0x400                 # header size in the file
CODE = 0x1cad0              # image offset of the game's code segment (load + 1cad)
NEWSEG = 0x2b45             # paragraph of the new block (image end), relative to the load segment


class Asm:
    """Tiny 8086 byte assembler: raw bytes plus labels and 16-bit relative or absolute label fixups."""
    def __init__(self):
        self.b = bytearray(); self.labels = {}; self.fix = []
    def __call__(self, *parts):
        for p in parts:
            if isinstance(p, str):
                if p.endswith(':'): self.labels[p[:-1]] = len(self.b)
                elif p.startswith('rel8 '): self.fix.append((len(self.b), p[5:], 'rel8')); self.b.append(0)
                elif p.startswith('rel16 '): self.fix.append((len(self.b), p[6:], 'rel16')); self.b += b'\0\0'
                elif p.startswith('abs16 '): self.fix.append((len(self.b), p[6:], 'abs16')); self.b += b'\0\0'
                else: self.b += bytes.fromhex(p)
            else: self.b += bytes(p)
    def done(self):
        for at, lab, kind in self.fix:
            t = self.labels[lab]
            if kind == 'rel8':
                r = t - (at + 1); assert -128 <= r < 128, lab; self.b[at] = r & 0xff
            elif kind == 'rel16': struct.pack_into('<h', self.b, at, t - (at + 2))
            else: struct.pack_into('<H', self.b, at, t)
        return bytes(self.b)


def w(v): return struct.pack('<H', v & 0xffff)


def build_block():
    a = Asm()
    # data: game code segment (relocated by DOS), cursor x/y and turn leftovers, sidestep direction
    a('gamecs:', w(0x1cad), 'accx:', w(0), 'accy:', w(0), 'acct:', w(0), 'sdir:', w(0))
    # callg: near-call the game routine at offset AX in its code segment; it returns through the RETF at 2cad:3395
    a('callg:', '5b 0e 53', 'bb', w(0x3395), '53', '2e ff 36', 'abs16 gamecs', '50 cb')
    # movex (far, from 2cad:338e, once a frame, not in Ctrl cursor mode): walk back, then sidestep
    a('movex:',
      'a0 76 09', '0a 06 a7 09', '0a 06 7c 09',            # S, Down or K held?
      '74', 'rel8 strafe',
      'b8', w(0x359c), 'e8', 'rel16 callg',               # speed up (sets "moving")
      'b8', w(0x35cc), 'e8', 'rel16 callg',               # step back
      'strafe:',
      'b8', w(-0x80), '80 3e 75 09 00', '75', 'rel8 go',   # A: a quarter turn left
      'b8', w(0x80), '80 3e 77 09 00', '74', 'rel8 mdone', # D: a quarter turn right
      'go:', '2e a3', 'abs16 sdir',
      'b8', w(0x359c), 'e8', 'rel16 callg',
      'c7 06 2e 2a', w(0x3396),                           # slowing down repeats the last step: ours
      'e8', 'rel16 coastn',
      'mdone:', 'cb')
    # coastf (far, from the stub at 2cad:3396 the game calls while slowing down)
    a('coastf:', 'e8', 'rel16 coastn', 'cb')
    a('coastn:', '2e a1', 'abs16 sdir', '01 06 2c 2a',      # facing += sdir
      'b8', w(0x35e2), 'e8', 'rel16 callg',               # the game's forward step, with collisions
      '2e a1', 'abs16 sdir', '29 06 2c 2a', 'c3')         # facing back
    # mouse (far, replaces "mov ax,0Bh / int 33h" at 2cad:22ee): returns CX, DX for the cursor code
    a('mouse:', '53', 'b8 0b 00 cd 33',
      '8b dc', '36 81 7f 06', w(0x00cc), '75', 'rel8 cursor',   # only from the main loop (call at 2cad:00c9)
      '80 3e e6 b2 00', '75', 'rel8 cursor',                    # and no panel open
      '51 52', 'b8 03 00 cd 33', '5a 59', 'f6 c3 02', '74', 'rel8 cursor',  # right button held?
      '2e 03 0e', 'abs16 acct', '8b c1 25 03 00', '2e a3', 'abs16 acct', '2b c8',
      'd1 f9 d1 f9', '01 0e 2c 2a', '81 26 2c 2a ff 01',       # facing += mickeys / 4
      'c7 06 79 42 a0 00 c7 06 7b 42 66 00',                    # cursor to the middle of the view
      'b8 05 00 bb 01 00 cd 33',                                # forget RMB presses, so panels don't close at once
      '33 c9 33 d2', '2e 89 0e', 'abs16 accx', '2e 89 0e', 'abs16 accy',
      '5b cb',
      'cursor:',
      '2e 03 0e', 'abs16 accx', '8b c1 25 03 00', '2e a3', 'abs16 accx', '2b c8',
      '2e 03 16', 'abs16 accy', '8b c2 25 03 00', '2e a3', 'abs16 accy', '2b d0',
      '5b cb')
    # keys (far, replaces "mov word [b964],0" at the start of the icon/key routine 2cad:2486, once a frame):
    # Q, F and C press the far-right arrow (next item), the right-hand top icon (jump) and the left-hand top
    # icon (crouch), using the game's own handlers from its icon table at DS:09e0; holding R holds the spanner
    # (the game's handler at 2cad:a3fd only sets [b964] for this frame). Only in the 3D view, as for the icons.
    # E and R stand in for M (manipulate) and L (look): they set the game's own key bytes, which it reads
    # straight after this, so they behave exactly like M and L.
    a('keys:', 'c7 06 64 b9 00 00',
      '80 3e 69 09 00', '74', 'rel8 kr',                     # E: as M
      'c6 06 69 09 00', 'c6 06 89 09 01',
      'kr:', '80 3e 6a 09 00', '74', 'rel8 kgate',           # R: as L
      'c6 06 6a 09 00', 'c6 06 7d 09 01',
      'kgate:',
      '83 3e b7 37 00', '75', 'rel8 kout',
      '80 3e e6 b2 00', '75', 'rel8 kout',
      '50 53 51 52 56 57 55',
      '80 3e 6b 09 00', '74', 'rel8 kq',                     # T held: repair
      'c7 06 64 b9 ff ff',
      'kq:', '80 3e 67 09 00', '74', 'rel8 kf',               # Q: next item you carry
      'c6 06 67 09 00', 'b8', w(0xb696), 'e8', 'rel16 callg',
      'kf:', '80 3e 78 09 00', '74', 'rel8 kc',               # F: jump
      'c6 06 78 09 00', 'b8', w(0x0981), 'e8', 'rel16 callg',
      'kc:', '80 3e 85 09 00', '74', 'rel8 kend',             # C: crouch
      'c6 06 85 09 00', 'b8', w(0x095d), 'e8', 'rel16 callg',
      'kend:', '5d 5f 5e 5a 59 5b 58',
      'kout:', 'cb')
    return a.done(), a.labels


def changes(lab):
    """The byte changes inside the game's code segment: (offset, old bytes as hex, new bytes). Far calls into the
    new block carry its paragraph (NEWSEG) before relocation, as in the file."""
    far = lambda l: b'\x9a' + w(lab[l]) + w(NEWSEG)
    return [
        (0x21d0, 'a0 6f 09', bytes.fromhex('a0 68 09')),                       # forward: O -> W
        (0x21e1, 'a0 7c 09', bytes.fromhex('a0 76 09')),                       # back (cursor mode check): K -> S
        (0x2232, 'a0 76 09', bytes.fromhex('a0 79 09')),                       # ID card: S -> G
        (0x223c, 'c6 06 76 09 00', bytes.fromhex('c6 06 79 09 00')),
        (0x22ee, 'b8 0b 00 cd 33', far('mouse')),
        (0x338e, 'e8 50 ee 74 09 90 90 90 e8 03 02 e8 30 02',
         far('movex') + bytes.fromhex('eb 07 cb') + far('coastf') + b'\xc3'),
        (0x2486, 'c7 06 64 b9 00 00', far('keys') + b'\x90'),
    ]


def relocations(lab):
    """Words that need the load segment added (offset, paragraph of the segment they are in)."""
    return [(0x22ee + 3, 0x1cad), (0x338e + 3, 0x1cad), (0x3396 + 3, 0x1cad), (0x2486 + 3, 0x1cad),
            (lab['gamecs'], NEWSEG)]


def patch(src, dst):
    exe = bytearray(open(src, 'rb').read())
    md5 = hashlib.md5(exe).hexdigest()
    if md5 != ORIGINAL_MD5:
        sys.exit(f'{src} is not the known CORP.EXE (MD5 {md5}); nothing written.')
    block, lab = build_block()

    for code_off, old, new in changes(lab):
        o = HDR + CODE + code_off
        old = bytes.fromhex(old)
        assert exe[o:o + len(old)] == old, hex(code_off)
        assert len(new) == len(old)
        exe[o:o + len(new)] = new

    size_img = len(exe) - HDR
    assert size_img == NEWSEG * 16
    exe += block
    # header: file size, and relocations for the far calls and gamecs
    n = struct.unpack_from('<H', exe, 6)[0]
    relo = struct.unpack_from('<H', exe, 0x18)[0]
    new_rel = relocations(lab)
    end = relo + 4 * (n + len(new_rel))
    assert end <= HDR and not any(exe[relo + 4 * n:end])
    for i, (off, seg) in enumerate(new_rel):
        struct.pack_into('<HH', exe, relo + 4 * (n + i), off, seg)
    struct.pack_into('<H', exe, 6, n + len(new_rel))
    struct.pack_into('<HH', exe, 2, len(exe) % 512, (len(exe) + 511) // 512)
    open(dst, 'wb').write(exe)
    print(f'wrote {dst} ({len(exe)} bytes, {len(block)} bytes of new code)')


if __name__ == '__main__':
    if len(sys.argv) < 2: sys.exit(__doc__ or 'usage: corp_controls_patch.py CORP.EXE [CORPX.EXE]')
    src = sys.argv[1]
    dst = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(os.path.abspath(src)), 'CORPX.EXE')
    patch(src, dst)
