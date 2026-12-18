#!/usr/bin/env python3
"""Explore and visualize Minic time management with the engine's -timeTest simulation.

-timeTest replays the allocation of TimeMan::getNextMSecPerMove() over a random
game where the engine plays White (Black moves are free). Every scenario is run
on several random games, in parallel, and aggregated (median, min, max).

Time controls (TC) are written as:
  60+0.6        sudden death: base and increment in seconds (UCI wtime/winc, XBoard level 0)
  40/900        repeating control: 40 moves in 900 s (XBoard level 40, UCI movestogo with --mode uci)
  40/900+1      the same with a 1 s increment
  fixed:1000    fixed time per move in ms (UCI movetime, XBoard st)

Commands:
  run          simulate TCs, print statistics and draw one figure per TC plus a comparison figure
  sweep        safety and efficiency grid over common TCs, GUI lags and spend policies
  overhead     smallest MinMoveOverHead that never flags for a TC and a GUI lag
  consistency  check XBoard vs UCI allocations, fixed time, and the 20 ms "risky increment" switch

Spend policies (what the simulated search really uses, capped by the hard limit):
  target (the allocation), max (hard limit every move), burst (emergency every tenth move:
  min(3 x target, clock / 5)),
  vary (random factor in [0.5, 2]).

Examples:
  Tools/timeman/tc_sweep.py run 60+0.6 180+2 40/900 --games 30
  Tools/timeman/tc_sweep.py run 60+0.5 --lag 100 --overhead 150 --spend burst
  Tools/timeman/tc_sweep.py sweep --games 20 --out /tmp/tc
  Tools/timeman/tc_sweep.py overhead 60+0.5 --lag 100
  Tools/timeman/tc_sweep.py consistency

Requires numpy; matplotlib for the figures (PNG files written into --out).
"""

import argparse
import csv
import os
import re
import statistics
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass, field

import numpy as np

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
DEFAULT_ENGINES = [os.path.join(REPO, 'Dist', 'Minic3', 'minic_dev_linux_x64'), os.path.join(REPO, 'Tourney', 'minic_dev_linux_x64')]

# simulation row: move, to-go, remaining, target, max, spent ("-" when not applicable)
ROW = re.compile(r'^\s*(\d+)\s+(\S+)\s+(\S+)\s+(-?\d+)\s+(-?\d+)\s+(-?\d+)\s*$')
END = re.compile(r'^End of TC simulation: (\w+)')
LOGGED = re.compile(r'^(info string |# )?Info\S* .*?\d+:\d+:\d+-\d+: ')
UNSAFE = re.compile(r'hard limit \(max\) would flag on (\d+) moves')
MOVE, TOGO, REMAINING, TARGET, MAX, SPENT = range(6)


@dataclass(frozen=True)
class TC:
    text: str
    kind: str        # sudden, repeating, fixed
    base_ms: int     # whole control, or time per move for fixed
    inc_ms: int = 0
    moves: int = -1  # moves per control (repeating)

    @staticmethod
    def parse(text):
        if text.startswith('fixed:'):
            return TC(text, 'fixed', int(text.split(':', 1)[1]))
        m = re.fullmatch(r'(?:(\d+)/)?([\d.]+)(?:\+([\d.]+))?', text)
        if not m:
            raise argparse.ArgumentTypeError(f'bad time control {text!r}')
        moves = int(m.group(1)) if m.group(1) else -1
        base = round(float(m.group(2)) * 1000)
        inc = round(float(m.group(3)) * 1000) if m.group(3) else 0
        return TC(text, 'repeating' if moves > 0 else 'sudden', base, inc, moves)


@dataclass
class Game:
    rows: np.ndarray
    flagged: bool
    unsafe: int


@dataclass
class Scenario:
    tc: TC
    mode: str = 'xboard'
    lag: int = 0
    overhead: int = 50
    spend: str = 'target'
    ponder: bool = False
    max_moves: int = 300
    games: list = field(default_factory=list)

    def label(self):
        parts = [self.tc.text]
        if self.tc.kind == 'repeating' and self.mode == 'uci':
            parts.append('uci')
        if self.lag:
            parts.append(f'lag{self.lag}')
        if self.overhead != 50:
            parts.append(f'oh{self.overhead}')
        if self.spend != 'target':
            parts.append(self.spend)
        if self.ponder:
            parts.append('ponder')
        return ' '.join(parts)


def find_engine(path):
    for p in ([path] if path else DEFAULT_ENGINES):
        if p and os.path.isfile(p) and os.access(p, os.X_OK):
            return p
    sys.exit('engine not found, build it (NOPROFILE=1 make) or use --engine')


def simulate_once(engine, sc):
    tc = sc.tc
    mode = 'fixed' if tc.kind == 'fixed' else sc.mode
    # no network is needed to simulate allocations, skipping it makes the startup much faster
    cmd = [engine, '-timeTest', str(tc.base_ms), str(tc.inc_ms), str(tc.moves), str(sc.lag), mode, '1' if sc.ponder else '0',
           sc.spend, str(sc.max_moves), '-moveOverHead', str(sc.overhead), '-NNUEFile', 'none', '-minOutputLevel', '2']
    out = subprocess.run(cmd, capture_output=True, text=True, timeout=300).stdout
    rows, flagged, unsafe = [], True, 0
    for line in out.splitlines():
        # simulation lines are logged as "<protocol comment><level> <date>: <text>"
        if LOGGED.match(line):
            line = line.split(': ', 1)[1]
        m = ROW.match(line)
        if m:
            togo = int(m.group(2)) if m.group(2) != '-' else -1
            remaining = int(m.group(3)) if m.group(3) != '-' else -1
            rows.append((int(m.group(1)), togo, remaining, int(m.group(4)), int(m.group(5)), int(m.group(6))))
            continue
        m = END.match(line)
        if m:
            flagged = m.group(1) != 'success'
            u = UNSAFE.search(line)
            unsafe = int(u.group(1)) if u else 0
    if not rows:
        sys.exit(f'no simulation output, command was: {" ".join(cmd)}\n{out}')
    return Game(np.array(rows, dtype=np.int64), flagged, unsafe)


def run_scenarios(engine, scenarios, games, jobs):
    tasks = [sc for sc in scenarios for _ in range(games)]
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        results = list(pool.map(lambda sc: simulate_once(engine, sc), tasks))
    for sc, game in zip(tasks, results):
        sc.games.append(game)
    return scenarios


# ---------------------------------------------------------------------------- statistics

def per_move(sc, column):
    """Matrix games x moves of a column, NaN once a game is over."""
    n = max(len(g.rows) for g in sc.games)
    mat = np.full((len(sc.games), n), np.nan)
    for i, g in enumerate(sc.games):
        mat[i, :len(g.rows)] = g.rows[:, column]
    return mat


def left_at(sc, move):
    """Median clock before the given engine move, in % of the base time."""
    values = [g.rows[move - 1, REMAINING] for g in sc.games if len(g.rows) >= move]
    if sc.tc.kind == 'fixed' or not values:
        return None
    return 100.0 * statistics.median(values) / sc.tc.base_ms


def control_leftovers(sc):
    """Clock left when each control ends, before the next one is added."""
    if sc.tc.kind != 'repeating':
        return []
    return [int(r[REMAINING]) - sc.tc.base_ms - sc.tc.inc_ms for g in sc.games for r in g.rows if r[MOVE] > 1 and r[TOGO] == sc.tc.moves]


def max_jump(sc):
    """Largest ratio between two consecutive targets, ignoring the first move of a new control."""
    worst = 1.0
    for g in sc.games:
        t = g.rows[:, TARGET].astype(float)
        for i in range(1, len(t)):
            if sc.tc.kind == 'repeating' and g.rows[i, TOGO] == sc.tc.moves:
                continue
            lo, hi = sorted((t[i - 1], t[i]))
            if lo > 0:
                worst = max(worst, hi / lo)
    return worst


def first_and_count(sc, mask_fn):
    """Mean number of moves matching mask_fn per game, and the median engine move where it starts."""
    counts, firsts = [], []
    for g in sc.games:
        short = np.nonzero(mask_fn(g.rows))[0]
        counts.append(len(short))
        if len(short):
            firsts.append(int(g.rows[short[0], MOVE]))
    return statistics.mean(counts), (statistics.median(firsts) if firsts else None)


def summary(sc):
    leftovers = control_leftovers(sc)
    # a panic move is instant (spent 0), a time-trouble move is a real search with less than 20 ms
    nshort, first_short = first_and_count(sc, lambda r: (r[:, TARGET] < 20) & (r[:, SPENT] > 0))
    npanic, first_panic = first_and_count(sc, lambda r: r[:, SPENT] == 0)
    return {
        'scenario': sc.label(),
        'games': len(sc.games),
        'flag%': 100.0 * sum(g.flagged for g in sc.games) / len(sc.games),
        'unsafe max': statistics.mean(g.unsafe for g in sc.games),
        'lowest clock ms': None if sc.tc.kind == 'fixed' else int(min(g.rows[:, REMAINING].min() for g in sc.games)),
        'median length': statistics.median(len(g.rows) for g in sc.games),
        'move 1 ms': int(statistics.median(g.rows[0, TARGET] for g in sc.games)),
        'left@20 %': left_at(sc, 20),
        'left@40 %': left_at(sc, 40),
        'left@60 %': left_at(sc, 60),
        'control leftover ms': statistics.median(leftovers) if leftovers else None,
        'moves <20ms': nshort,
        'first <20ms': first_short,
        'panic moves': npanic,
        'first panic': first_panic,
        'max jump x': max_jump(sc),
    }


def print_table(rows):
    if not rows:
        return
    keys = list(rows[0].keys())

    def fmt(v):
        if v is None:
            return '-'
        return f'{v:.1f}' if isinstance(v, float) else str(v)

    widths = {k: max(len(k), *(len(fmt(r[k])) for r in rows)) for k in keys}
    print('  '.join(k.rjust(widths[k]) for k in keys))
    for r in rows:
        print('  '.join(fmt(r[k]).rjust(widths[k]) for k in keys))


def write_csv(rows, path):
    with open(path, 'w', newline='') as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        w.writeheader()
        w.writerows(rows)
    print(f'wrote {path}')


# ---------------------------------------------------------------------------- figures

def get_pyplot():
    try:
        import warnings
        warnings.filterwarnings('ignore', message='Unable to import Axes3D')
        import matplotlib
        matplotlib.use('Agg')
        import matplotlib.pyplot as plt
        return plt
    except ImportError:
        print('matplotlib not available, no figure')
        return None


def band(ax, x, mat, color, label):
    with np.errstate(all='ignore'):
        ax.plot(x, np.nanmedian(mat, axis=0), color=color, label=f'{label} (median)')
        ax.fill_between(x, np.nanmin(mat, axis=0), np.nanmax(mat, axis=0), color=color, alpha=0.2, label=f'{label} (min-max)')


def figure_scenario(plt, sc, out_dir):
    n = max(len(g.rows) for g in sc.games)
    x = np.arange(1, n + 1)
    fig, axes = plt.subplots(3, 1, figsize=(11, 11), sharex=True)
    fig.suptitle(f'Minic time management: {sc.label()}  ({len(sc.games)} random games, {sum(g.flagged for g in sc.games)} flagged)')

    ax = axes[0]
    if sc.tc.kind != 'fixed':
        band(ax, x, per_move(sc, REMAINING) / 1000, 'tab:blue', 'clock before the move')
        flags = [len(g.rows) for g in sc.games if g.flagged]
        ax.plot(flags, [0] * len(flags), 'rx', label='flag')
        ax.set_ylabel('engine clock (s)')
    else:
        ax.text(0.5, 0.5, 'fixed time per move: no clock', ha='center', transform=ax.transAxes)

    ax = axes[1]
    band(ax, x, per_move(sc, SPENT), 'tab:green', 'spent')
    with np.errstate(all='ignore'):
        ax.plot(x, np.nanmedian(per_move(sc, TARGET), axis=0), color='black', lw=1, label='target (median)')
        ax.plot(x, np.nanmedian(per_move(sc, MAX), axis=0), color='tab:red', ls='--', lw=1, label='hard limit max (median)')
    if sc.tc.inc_ms > 0:
        ax.axhline(sc.tc.inc_ms, color='gray', ls=':', label='increment')
    ax.set_ylabel('time per move (ms)')
    ax.set_yscale('log')

    ax = axes[2]
    if sc.tc.kind != 'fixed':
        clock = per_move(sc, REMAINING)
        with np.errstate(all='ignore'):
            share = 100.0 * per_move(sc, SPENT) / np.where(clock > 0, clock, np.nan)
        band(ax, x, share, 'tab:purple', 'share of the clock spent')
        ax.set_ylabel('spent / clock (%)')
    ax.set_xlabel('engine move')

    if sc.tc.kind == 'repeating':
        for a in axes:
            for k in range(sc.tc.moves, n + 1, sc.tc.moves):
                a.axvline(k + 0.5, color='gray', lw=0.5, ls=':')
    for a in axes:
        a.grid(alpha=0.3)
        if a.get_legend_handles_labels()[0]:
            a.legend(fontsize=8, loc='upper right')
    fig.tight_layout()
    path = os.path.join(out_dir, re.sub(r'[^\w.+-]+', '_', sc.label()) + '.png')
    fig.savefig(path, dpi=110)
    plt.close(fig)
    print(f'wrote {path}')


def figure_comparison(plt, scenarios, out_dir):
    timed = [sc for sc in scenarios if sc.tc.kind != 'fixed']
    if len(timed) < 2:
        return
    fig, axes = plt.subplots(1, 2, figsize=(13, 5))
    fig.suptitle('Minic time management: comparison (medians over random games)')
    for sc in timed:
        x = np.arange(1, max(len(g.rows) for g in sc.games) + 1)
        with np.errstate(all='ignore'):
            axes[0].plot(x, 100.0 * np.nanmedian(per_move(sc, REMAINING), axis=0) / sc.tc.base_ms, label=sc.label())
            axes[1].plot(x, 100.0 * np.nanmedian(per_move(sc, SPENT), axis=0) / sc.tc.base_ms, label=sc.label())
    axes[0].set_ylabel('clock (% of the base time)')
    axes[1].set_ylabel('spent per move (% of the base time)')
    axes[1].set_yscale('log')
    for a in axes:
        a.set_xlabel('engine move')
        a.grid(alpha=0.3)
        a.legend(fontsize=8)
    fig.tight_layout()
    path = os.path.join(out_dir, 'comparison.png')
    fig.savefig(path, dpi=110)
    plt.close(fig)
    print(f'wrote {path}')


# ---------------------------------------------------------------------------- commands

def cmd_run(args, engine):
    scenarios = [Scenario(tc, args.mode, args.lag, args.overhead, args.spend, args.ponder, args.moves) for tc in args.tc]
    run_scenarios(engine, scenarios, args.games, args.jobs)
    print_table([summary(sc) for sc in scenarios])
    plt = None if args.no_plot else get_pyplot()
    if plt:
        os.makedirs(args.out, exist_ok=True)
        for sc in scenarios:
            figure_scenario(plt, sc, args.out)
        figure_comparison(plt, scenarios, args.out)


SWEEP_TCS = ['15+0.1', '60+0', '60+0.6', '180+2', '300+0', '600+5', '40/60', '40/900', '40/7200+30']


def cmd_sweep(args, engine):
    scenarios = [Scenario(TC.parse(t), args.mode, lag, args.overhead, spend, False, args.moves)
                 for t in (args.tcs or SWEEP_TCS) for lag in args.lags for spend in args.spends]
    run_scenarios(engine, scenarios, args.games, args.jobs)
    rows = [summary(sc) for sc in scenarios]
    print_table(rows)
    os.makedirs(args.out, exist_ok=True)
    write_csv(rows, os.path.join(args.out, 'sweep.csv'))
    plt = get_pyplot()
    if plt:
        y = np.arange(len(rows))
        fig, axes = plt.subplots(1, 2, figsize=(14, max(4, 0.28 * len(rows))), sharey=True)
        axes[0].barh(y, [r['flag%'] for r in rows], color=['tab:red' if r['flag%'] else 'tab:green' for r in rows])
        axes[0].set_xlabel('flagged games (%)')
        axes[0].set_yticks(y, [r['scenario'] for r in rows], fontsize=8)
        axes[1].barh(y, [r['left@40 %'] or 0 for r in rows], color='tab:blue')
        axes[1].set_xlabel('clock left at engine move 40 (% of the base time, median)')
        for a in axes:
            a.grid(alpha=0.3, axis='x')
        axes[0].invert_yaxis()
        fig.suptitle('Minic time management sweep')
        fig.tight_layout()
        path = os.path.join(args.out, 'sweep.png')
        fig.savefig(path, dpi=110)
        plt.close(fig)
        print(f'wrote {path}')


def cmd_overhead(args, engine):
    rows, found = [], None
    for oh in args.candidates:
        sc = Scenario(args.tc, args.mode, args.lag, oh, args.spend, False, args.moves)
        run_scenarios(engine, [sc], args.games, args.jobs)
        s = summary(sc)
        rows.append({'MinMoveOverHead': oh, 'flag%': s['flag%'], 'unsafe max': s['unsafe max'],
                     'lowest clock ms': s['lowest clock ms'], 'left@40 %': s['left@40 %']})
        if found is None and s['flag%'] == 0 and s['unsafe max'] == 0:
            found = oh
    print_table(rows)
    print(f'smallest safe MinMoveOverHead for {args.tc.text} with a {args.lag} ms GUI lag: '
          f'{found if found is not None else "none of the candidates"}')


def cmd_consistency(args, engine):
    ok = True
    # XBoard "level N" and UCI "movestogo N" only depend on the clock and the move number: allocations must be identical,
    # with or without the pondering correction
    for text, ponder in [('40/60', False), ('40/900', False), ('40/900+1', False), ('20/300', False), ('40/900+1', True)]:
        tc = TC.parse(text)
        xb = Scenario(tc, 'xboard', ponder=ponder, max_moves=3 * tc.moves)
        uci = Scenario(tc, 'uci', ponder=ponder, max_moves=3 * tc.moves)
        run_scenarios(engine, [xb, uci], 1, args.jobs)
        a, b = xb.games[0].rows, uci.games[0].rows
        n = min(len(a), len(b))
        diff = int(np.abs(a[:n, TARGET] - b[:n, TARGET]).max()) if n else 0
        print(f'{text:10s}{" ponder" if ponder else "       "} XBoard vs UCI movestogo: max target difference {diff} ms over {n} moves  '
              f'{"OK" if diff == 0 else "MISMATCH"}')
        ok &= diff == 0
    # fixed time per move: target and hard limit are the requested time
    sc = Scenario(TC.parse('fixed:1000'), max_moves=20)
    run_scenarios(engine, [sc], 1, args.jobs)
    r = sc.games[0].rows
    fixed_ok = bool((r[:, TARGET] == 1000).all() and (r[:, MAX] == 1000).all())
    print(f'fixed:1000 target == max == 1000 on every move  {"OK" if fixed_ok else "MISMATCH"}')
    ok &= fixed_ok
    # increments below 20 ms are "risky" (ignored, horizon of 28 moves): show the switch around the threshold
    print('\nrisky increment threshold (sudden death, 10 s base):')
    scs = [Scenario(TC.parse(f'10+{inc / 1000}'), max_moves=80) for inc in (0, 10, 19, 20, 21, 30, 50)]
    run_scenarios(engine, scs, args.games, args.jobs)
    rows = []
    for sc in scs:
        s = summary(sc)
        rows.append({'increment ms': sc.tc.inc_ms, 'move 1 ms': s['move 1 ms'], 'left@20 %': s['left@20 %'],
                     'left@40 %': s['left@40 %'], 'lowest clock ms': s['lowest clock ms'], 'flag%': s['flag%']})
    print_table(rows)
    sys.exit(0 if ok else 1)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--engine', help='Minic executable (default: Dist/Minic3 build, then Tourney copy)')
    ap.add_argument('--jobs', type=int, default=os.cpu_count(), help='parallel simulations')
    sub = ap.add_subparsers(dest='cmd', required=True)

    def common(p, games=20):
        p.add_argument('--mode', choices=['xboard', 'uci'], default='xboard', help='protocol for repeating controls')
        p.add_argument('--lag', type=int, default=0, help='GUI lag per move (ms)')
        p.add_argument('--overhead', type=int, default=50, help='MinMoveOverHead (ms)')
        p.add_argument('--spend', choices=['target', 'max', 'burst', 'vary'], default='target', help='spend policy')
        p.add_argument('--games', type=int, default=games, help='random games per scenario')
        p.add_argument('--moves', type=int, default=300, help='maximum engine moves per game')

    p = sub.add_parser('run', help='simulate TCs, statistics and figures')
    p.add_argument('tc', nargs='+', type=TC.parse)
    common(p)
    p.add_argument('--ponder', action='store_true', help='apply the 1.5 pondering correction (no ponder hit simulated)')
    p.add_argument('--out', default='tc_sweep_out', help='output directory for the figures')
    p.add_argument('--no-plot', action='store_true')

    p = sub.add_parser('sweep', help='safety and efficiency grid')
    common(p)
    p.add_argument('--tcs', nargs='*', help=f'TCs (default: {" ".join(SWEEP_TCS)})')
    p.add_argument('--lags', type=int, nargs='*', default=[0, 50, 100])
    p.add_argument('--spends', nargs='*', default=['target', 'burst'], choices=['target', 'max', 'burst', 'vary'])
    p.add_argument('--out', default='tc_sweep_out')

    p = sub.add_parser('overhead', help='smallest safe MinMoveOverHead for a TC and a GUI lag')
    p.add_argument('tc', type=TC.parse)
    common(p)
    p.add_argument('--candidates', type=int, nargs='*', default=[10, 25, 50, 75, 100, 150, 200, 300, 400, 600, 1000])

    p = sub.add_parser('consistency', help='XBoard vs UCI, fixed time, risky increment switch')
    p.add_argument('--games', type=int, default=10)

    args = ap.parse_args()
    engine = find_engine(args.engine)
    {'run': cmd_run, 'sweep': cmd_sweep, 'overhead': cmd_overhead, 'consistency': cmd_consistency}[args.cmd](args, engine)


if __name__ == '__main__':
    main()
