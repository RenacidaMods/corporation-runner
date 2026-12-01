# Writes src/controls_data.h for the runner from the controls patch tool (corp_controls_patch.py), so the
# runner's built-in controls are the very same bytes as the patched CORPX.EXE.
#   python tools/gen_controls.py [folder holding corp_controls_patch.py]
import os, sys
tool_dir = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, tool_dir)
import corp_controls_patch as cp

block, lab = cp.build_block()
out = ['// Made by tools/gen_controls.py from corp_controls_patch.py. Do not edit by hand.',
       '// The modern controls: byte changes in the game code (checked against the bytes expected there first),',
       '// a block of our own 8086 code placed after the game image, and the words that need the load segment added.',
       '#define CTL_CODE_PARA 0x%04X   // the game code segment, as paragraphs from the load segment' % (cp.CODE >> 4),
       '#define CTL_BLOCK_PARA 0x%04X  // where the new block goes, as paragraphs from the load segment' % cp.NEWSEG,
       '#define CTL_ACCT_OFF %d        // in the block: the mouse turning left over from the last frame (0 to 3 quarter steps)' % lab['acct'],
       'static const uint8_t ctl_block[] = {']
for i in range(0, len(block), 20):
    out.append('  ' + ' '.join('0x%02X,' % x for x in block[i:i + 20]))
out.append('};')
out.append('static const struct { uint16_t off; uint8_t n; uint8_t old[16], new_[16]; } ctl_changes[] = {')
for off, old, new in cp.changes(lab):
    old = bytes.fromhex(old)
    assert len(old) == len(new) <= 16
    out.append('  { 0x%04X, %d, { %s }, { %s } },' % (off, len(old), ', '.join('0x%02X' % x for x in old), ', '.join('0x%02X' % x for x in new)))
out.append('};')
out.append('static const struct { uint16_t off, para; } ctl_relocs[] = {')
for off, para in cp.relocations(lab):
    out.append('  { 0x%04X, 0x%04X },' % (off, para))
out.append('};')
here = os.path.dirname(os.path.abspath(__file__))
open(os.path.join(here, '..', 'src', 'controls_data.h'), 'w', encoding='utf-8', newline='\n').write('\n'.join(out) + '\n')
print('controls_data.h written: block %d bytes, %d changes, %d relocations' % (len(block), len(cp.changes(lab)), len(cp.relocations(lab))))
