# Clean run of the whole proof: several solvers share one card (CUDA MPS). Openings that do not close in time are split
# into the replies still open after their best moves; solved positions of every finished run are reused by the next ones.
#   drive.py <out dir> <workers> <first limit, s>
import os
import re
import subprocess
import sys
import time

OUT_DIR = sys.argv[1]
WORKERS = int(sys.argv[2])
FIRST_LIMIT = int(sys.argv[3])
OPENINGS = ['000001000102', '000001010102', '000001000202', '000001040402', '000001000402', '000001030302', '000001000302', '000001020202']

os.makedirs(OUT_DIR, exist_ok=True)
start_time = time.time()
log_file = open(OUT_DIR + '/drive.log', 'a')


def say(*a):
    s = '%6.0f ' % (time.time() - start_time) + ' '.join(map(str, a))
    print(s, flush=True)
    log_file.write(s + '\n')
    log_file.flush()


# Key of the normal form of a position
def canon(stones):
    best = None
    for t in range(8):
        q = [((-x if t & 1 else x), (-y if t & 2 else y), c) for x, y, c in stones]
        if t & 4:
            q = [(y, x, c) for x, y, c in q]
        mx, my = min(a[0] for a in q), min(a[1] for a in q)
        k = ''.join('%02x%02x%02x' % (x - mx, y - my, c) for x, y, c in sorted((x, y, c) for x, y, c in q))
        if best is None or k < best:
            best = k
    return best


# Last root summary of a solver log: [(set of open replies, pn)] for the best moves, the most promising first
def split(log):
    m, cur = [], None
    for l in open(log, errors='replace'):
        if l.startswith('node 0 '):
            m = []
            cur = None
        elif re.match(r'  \(-?\d+,-?\d+\) kind=', l):
            cur = [int(re.search(r'pn=(\d+)', l)[1]), int(re.search(r'open=(\d+)', l)[1]), set()]
            m.append(cur)
        elif l.startswith('     open') and cur:
            cur[2].add(canon([(int(x), int(y), 1 if c == 'X' else 2) for c, x, y in re.findall(r' ([XO])(\d+),(\d+)', l)]))
        elif l.startswith('  node'):
            cur = None
    return sorted({frozenset(a[2]): a[0] for a in m if a[2] and a[1] <= 12}.items(), key=lambda z: (len(z[0]) * 40 + z[1]))


known_files = []  # dumps of solved positions, given to every new solver
solved = set()  # keys
tries = {}  # key -> number of runs
running = {}  # key -> (process, base of the file names, start time)
moves = {}  # opening -> result of split
retried_at = {}  # opening -> number of solved keys when it was last started again


def start(k, limit):
    n = tries.get(k, 0) + 1
    tries[k] = n
    b = '%s/%s.%d' % (OUT_DIR, k, n)

    # Weights of the move order that have not seen this opening
    w = 'weights/no_%s.bin' % k
    if not os.path.exists(w):
        w = 'weights/all5.bin'
    a = ['./solver', '-pw', w, '-pk', '8', '-l2', '15000', '-l3', '60000', '-la', '64', '-gt', '32768', '-sl', '32', '-tt', '27', '-t', str(limit), '-tr', '1', '-pn', str(8 if len(k) == 12 else 9), '-po', b + '.part', '-o', b + '.full']
    for f in known_files:
        a += ['-db', f]
    running[k] = (subprocess.Popen(a + [k], stdout=open(b + '.log', 'w'), stderr=subprocess.STDOUT, env=dict(os.environ, OMP_NUM_THREADS='8', OMP_WAIT_POLICY='passive')), b, time.time())


# Seconds for the next run of a key
def time_limit(k):
    return FIRST_LIMIT * (1 + tries.get(k, 0) // 2)


# Next job: (key, seconds) or None
def next_job():
    left = [k for k in OPENINGS if k not in solved]

    # Openings that have not been tried or have a move with all its replies solved
    for k in left:
        if k in running:
            continue
        if k not in moves:
            return k, FIRST_LIMIT
        if any(all(s in solved for s in m) for m, _ in moves[k]) and retried_at.get(k) != len(solved):
            retried_at[k] = len(solved)
            return k, 600

    # Open replies to the three best moves
    c = []
    for k in left:
        for r, (m, _) in enumerate(moves.get(k, [])[:3]):
            for s in m:
                if s not in solved and s not in running:
                    c.append((tries.get(s, 0) + r, len([x for x in m if x not in solved]), s))
    if c:
        s = min(c)[2]
        return s, time_limit(s)

    # Openings once more
    for k in left:
        if k not in running:
            return k, time_limit(k)


while any(k not in solved for k in OPENINGS):
    useful = set(OPENINGS) | {s for k in OPENINGS if k not in solved for m, _ in moves.get(k, []) for s in m}
    for k in list(running):
        p, b, t = running[k]
        r = p.poll()
        if r is None:
            if (k in solved) or k not in useful:
                p.kill()
                p.wait()
                del running[k]
                say(k, 'dropped, no longer needed')
            continue

        # The solver has finished
        del running[k]
        dt = time.time() - t
        txt = open(b + '.log', errors='replace').read()
        rep = re.findall(r'^t=.*', txt, re.M)
        last = rep[-1][:160] if rep else txt[-200:]
        if r:
            say(k, 'FAILED', r, last)
            time.sleep(3)
        if os.path.exists(b + '.full'):
            os.rename(b + '.full', b + '.txt')
            known_files.append(b + '.txt')
            solved.add(k)
            say(k, 'SOLVED in %.0f s' % dt)
        else:
            if os.path.exists(b + '.part'):
                os.rename(b + '.part', b + '.p.txt')
                known_files.append(b + '.p.txt')
            say(k, 'not yet, %.0f s,' % dt, re.sub(r'.*?(pn=\d+).*', r'\1', last))
            if k in OPENINGS:
                s = split(b + '.log')
                if s:
                    moves[k] = s
                    say('  ', k, 'moves:', [(len(m), p) for m, p in s[:4]])
                elif k not in moves:
                    moves[k] = []

    # Keep all the workers busy
    while len(running) < WORKERS:
        j = next_job()
        if not j:
            break
        start(*j)
        time.sleep(0.5)
    time.sleep(1)

for k in running:
    running[k][0].kill()
say('ALL SOLVED')
open(OUT_DIR + '/files', 'w').write('\n'.join(known_files) + '\n')
subprocess.run('sh tools/merge.sh %s/all.txt $(cat %s/files); REACHED=%s/f5.txt COUNT_ONLY=1 ./verify %s/all.txt 000001 | tail -1; ./verify %s/f5.txt 000001 | tail -3' % ((OUT_DIR,) * 5), shell=True, stdout=log_file, stderr=log_file)
say('checked')
