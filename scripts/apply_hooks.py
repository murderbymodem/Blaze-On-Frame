#!/usr/bin/env python3
"""Adds this project's hooks to the translated game code. Run it after every translation.

usage: apply_hooks.py <generated folder of the game>
"""
import glob
import os
import sys

HEADER = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'src', 'hooks.hpp')
MAIN = 'unit_*.cpp'                          # SLUS_200.80
GRIFFON = 'm_003FD700_E43FE2B5_unit_*.cpp'   # GRIFFON.BIN

# (files, address, call): the call runs just before the instruction at that address.
# With SKIP the function that starts there returns at once if the call says so.
SKIP = 'skip '
HOOKS = (
    # the view matrix was stored; s4 is the camera object
    (GRIFFON, '0042DD30', 'after_view_matrix(ps2::g_ram, ps2::kRamSize, c.r[20].w[0])'),
    # the cockpit is about to be drawn; a0 is its data
    (MAIN, '0022FB68', 'g_high_rate.cockpit(ps2::g_ram, c.r[4].w[0])'),
    # around the drawing of a view's marks on enemies; s0 is the view, s1 points at its lists
    (GRIFFON, '003FDBF0', 'before_marks(ps2::g_ram, c.r[16].w[0], c.r[17].w[0])'),
    (GRIFFON, '003FDC10', 'after_marks()'),
    # the mission loop, in the order it runs
    (GRIFFON, '003FD870', 'g_high_rate.loop_start(ps2::g_ram)'),
    (GRIFFON, '003FD88C', 'g_high_rate.draw_start()'),
    (GRIFFON, '003FDD20', 'g_high_rate.draw_end()'),
    (GRIFFON, '003FDEBC', 'g_high_rate.hide_pause()'),
    (GRIFFON, '003FDFCC', 'g_high_rate.show_pause()'),
    (GRIFFON, '003FE12C', 'g_high_rate.loop_end()'),
    # the sound effects' mixer: while the game is paused it stops them all
    (GRIFFON, '004090D8', SKIP + 'g_high_rate.extra()'),
    (MAIN, '0022FA70', 'g_high_rate.cockpit_start()'),
    # the blur while zooming
    (MAIN, '002127B8', SKIP + 'no_blur()'),
    # the loop that waits for the next refresh
    (MAIN, '00209F70', 'wait_for_refresh(ps2::g_ram, c.budget, [&](auto left) { c.budget = left; })'),
    # the game set the lens of a view (s0)
    (MAIN, '00211B14', 'after_lens(ps2::g_ram, c.r[16].w[0])'),
    # an object that is cut off at the edges got its matrices; a2 is the object
    (MAIN, '0020FDEC', 'g_high_rate.light_object(c.r[6].w[0])'),
    # a cloud of smoke or fire got its place in the view (a0); each kind has its own code
    (MAIN, '0022A66C', 'g_high_rate.place_cloud(c.r[4].w[0])'),
    (MAIN, '0022AB98', 'g_high_rate.place_cloud(c.r[4].w[0])'),
    (MAIN, '0022B2C8', 'g_high_rate.place_cloud(c.r[4].w[0])'),
    (MAIN, '0022B670', 'g_high_rate.place_cloud(c.r[4].w[0])'),
    (MAIN, '0022BAA0', 'g_high_rate.place_cloud(c.r[4].w[0])'),
    (MAIN, '0022BDA0', 'g_high_rate.place_cloud(c.r[4].w[0])'),
    # an object is about to be drawn; s2 is the draw list, s1 the offset of its entry
    (MAIN, '0020FD58', 'g_high_rate.draw_object(c.r[18].w[0], c.r[17].w[0])'),
)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    texts = {}
    for path in glob.glob(os.path.join(sys.argv[1], '*.cpp')):
        with open(path) as f:
            texts[path] = f.read()
    changed = set()
    include = '#include "%s"\n' % HEADER.replace('\\', '/')
    for files, address, call in HOOKS:
        label = '\nL_%s:\n' % address
        if call.startswith(SKIP):
            line = '    if (ggb::%s) { c.pc = c.r[31].w[0]; return; }\n' % call[len(SKIP):]
        else:
            line = '    ggb::%s;\n' % call
        paths = [p for p in glob.glob(os.path.join(sys.argv[1], files)) if label in texts[p]]
        if len(paths) != 1 or texts[paths[0]].count(label) != 1:
            sys.exit('hook point %s was not found exactly once: is this the USA release?' % address)
        path = paths[0]
        if label + line not in texts[path]:
            texts[path] = texts[path].replace(label, label + line)
            changed.add(path)
        if not texts[path].startswith(include):
            texts[path] = include + texts[path]
            changed.add(path)
    for path in changed:
        with open(path, 'w') as f:
            f.write(texts[path])
    print('%d hooks in place, %d files changed' % (len(HOOKS), len(changed)))


if __name__ == '__main__':
    main()
