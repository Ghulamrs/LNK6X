#!/usr/bin/env python3
"""The map bed, run on the Windows box: every link of tests/probes/links.txt and links744.txt (the
checked-in objects of tests/ref) and of tests/mapprobes/links.txt (four programs cl6x compiles
here: plain C, C++ with exception tables, a command file with several ranges and run/load
placement, and assembly with .asg names) made twice - by TI's lnk6x (8.2.2 from CCS 7.4, and 7.4.4
from CCS 5.5 for the -744 links) and by this linker (with --cgt=7.4.4 for those) - from one work
folder, with the same arguments, and the two maps diffed line for line. Only the banner's tool line
and its ">> Linked" date are left out: they name the tool and the moment.

    python tests/mapdiff.py [--lnk build\\lnk6x.exe] [--work build\\mapdiff] [--show] [name ...]

tests/mapprobes/known-order.txt names maps whose section blocks lnk6x lists in an order LNK6x does
not reproduce yet: one of those passes as KNOWN only when the two maps hold the same lines.

Exit: 0 every map matched or was known, 1 one differed or a link failed, 2 a link had to be skipped.
"""
import argparse, difflib, os, shutil, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
CGT822 = os.environ.get('CGT', r'C:\ti\ccsv7\tools\compiler\ti-cgt-c6000_8.2.2')
CGT744 = os.environ.get('CG744', r'C:\ti\ccsv5\tools\compiler\c6000_7.4.4')
MV = ['-mv6740', '--abi=eabi']


def links(path, suffix, extra):
    out = []
    for line in open(path):
        line = line.strip()
        if not line or line.startswith(';'):
            continue
        n, c, f, o = (line.split('|') + ['', '', '', ''])[:4]
        out.append((n + suffix, c, f.split(), [x + '.obj' for x in o.split()], extra))
    return out


def norm(path):
    lines = open(path, errors='replace').read().split('\n')
    return [l for i, l in enumerate(lines) if not (i == 1 or (i == 3 and l.startswith('>> Linked')))]


def run(cmd, log):
    with open(log, 'w') as f:
        return subprocess.call(cmd, stdout=f, stderr=subprocess.STDOUT)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--lnk', default=os.path.join(ROOT, 'build', 'lnk6x.exe'))
    ap.add_argument('--work', default=os.path.join(ROOT, 'build', 'mapdiff'))
    ap.add_argument('--show', action='store_true')
    ap.add_argument('names', nargs='*')
    a = ap.parse_args()
    ours = os.path.abspath(a.lnk)
    work = os.path.abspath(a.work)
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)

    # everything a link reads, in the one folder both linkers run from
    ref = os.path.join(HERE, 'ref')
    for f in os.listdir(ref):
        if f.endswith('.obj') or f.endswith('.lib'):
            shutil.copy(os.path.join(ref, f), work)
    for d in (os.path.join(HERE, 'cmd'), os.path.join(HERE, 'mapprobes')):
        for f in os.listdir(d):
            shutil.copy(os.path.join(d, f), work)

    # the probe programs, compiled by cl6x 8.2.2 - the objects both linkers then read
    cl = os.path.join(CGT822, 'bin', 'cl6x.exe')
    inc = '--include_path=' + os.path.join(CGT822, 'include')
    bad = 0
    os.chdir(work)
    for src, fl in (('m1-plain.c', []), ('m2-eh.cpp', ['--exceptions']), ('m3-place.c', []),
                    ('m4-asg.asm', []), ('m4-main.c', [])):
        obj = os.path.splitext(src)[0] + '.obj'
        if run([cl] + MV + fl + [inc, '-c', src, '--output_file=' + obj], obj + '.log') and not os.path.exists(obj):
            print('%-24s FAIL  cl6x: %s' % (obj, open(obj + '.log').read().strip()[:200]))
            bad += 1

    todo = (links(os.path.join(HERE, 'probes', 'links.txt'), '', []) +
            links(os.path.join(HERE, 'probes', 'links744.txt'), '-744', ['--cgt=7.4.4']) +
            links(os.path.join(HERE, 'mapprobes', 'links.txt'), '', []) +
            links(os.path.join(HERE, 'mapprobes', 'links.txt'), '-744', ['--cgt=7.4.4']))
    known = set(l.strip() for l in open(os.path.join(HERE, 'mapprobes', 'known-order.txt'))
                if l.strip() and not l.startswith(';'))
    passed = failed = skipped = knowns = 0
    for name, cmdf, flags, objs, extra in todo:
        if a.names and name not in a.names:
            continue
        if name.endswith('-744'):
            flags = [f.replace('rts6740_elf_eh.lib', 'rts6740_elf_eh-744.lib') for f in flags]
        missing = [o for o in objs if not os.path.exists(o)]
        missing += [f for f in flags if f.endswith('.lib') and not os.path.exists(f)]
        if missing:
            print('%-24s SKIP  missing: %s' % (name, ' '.join(missing)))
            skipped += 1
            continue
        ti = os.path.join(CGT744 if name.endswith('-744') else CGT822, 'bin', 'lnk6x.exe')
        common = MV + ['-i', '.', cmdf] + objs + flags
        run([ti] + common + ['-o', name + '.out', '-m', name + '.map'], name + '.ti.log')
        run([ours] + common + extra + ['-o', name + '.out', '-m', name + '.ours.map'], name + '.ours.log')
        # TI's map is renamed only now: its own -m names it as TI's linker wrote it
        if not os.path.exists(name + '.map'):
            print('%-24s SKIP  TI linked nothing: %s' % (name, open(name + '.ti.log').read().strip()[:150]))
            skipped += 1
            continue
        os.replace(name + '.map', name + '.ti.map')
        if not os.path.exists(name + '.ours.map'):
            print('%-24s FAIL  no map: %s' % (name, open(name + '.ours.log').read().strip()[:150]))
            failed += 1
            continue
        want, got = norm(name + '.ti.map'), norm(name + '.ours.map')
        d = list(difflib.unified_diff(want, got, name + '.ti.map', name + '.ours.map', lineterm='', n=1))
        if not d and name in known:
            print('%-24s FAIL  matches now - take it off tests/mapprobes/known-order.txt' % name)
            failed += 1
        elif not d:
            print('%-24s ok    %d lines' % (name, len(want)))
            passed += 1
        elif name in known and sorted(want) == sorted(got):
            print('%-24s KNOWN the same lines, the sections listed in another order' % name)
            knowns += 1
            open(name + '.map.diff', 'w').write('\n'.join(d) + '\n')
        else:
            n = sum(1 for l in d if l[:1] in '+-' and not l.startswith(('+++', '---')))
            print('%-24s DIFF  %d lines differ' % (name, n))
            failed += 1
            open(name + '.map.diff', 'w').write('\n'.join(d) + '\n')
            if a.show:
                print('\n'.join(d))
    print('---')
    print('mapdiff.py: %d matched, %d known, %d differed, %d skipped' % (passed, knowns, failed + bad, skipped))
    return 1 if failed or bad else (2 if skipped else 0)


if __name__ == '__main__':
    sys.exit(main())
