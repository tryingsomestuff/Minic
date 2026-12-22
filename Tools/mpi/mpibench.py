#!/usr/bin/env python3
"""Time to depth of Minic with processes (MPI) and threads, on the benchBig positions.

For each configuration "PxT" (P processes of T threads each), every position is searched with
"ucinewgame" then "go depth D". It reports the total time to depth, the total nodes and the
speed, and the speedups against the first configuration. Time to depth measures how much a
configuration actually gains; speed alone does not (redundant work is fast too).

  Tools/mpi/mpibench.py --depth 16 1x1 1x2 2x1 1x4 4x1
"""
import argparse
import math
import os
import queue
import re
import shutil
import subprocess
import sys
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.realpath(__file__))))
DEFAULT_EXE = os.path.join(ROOT, "Dist", "Minic3", "minic_dev_linux_x64_mpi")


def bench_positions():
   """The positions of benchBig() in Source/cli.cpp."""
   source = open(os.path.join(ROOT, "Source", "cli.cpp")).read()
   block = source[source.index("bool benchBig("):]
   block = block[:block.index("};")]
   return re.findall(r'"([^"]+)"', block)


class Engine:
   def __init__(self, args, processes, threads):
      cmd = [args.mpirun, *args.mpirun_args.split(), "-np", str(processes), args.exe, "-uci", *args.engine_args.split()]
      self.p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, errors="replace",
                                bufsize=1)
      self.lines = queue.Queue()
      threading.Thread(target=lambda: [self.lines.put(l.rstrip("\n")) for l in self.p.stdout], daemon=True).start()
      self.send("uci")
      self.expect("uciok", 120)
      self.send(f"setoption name Threads value {threads}", f"setoption name Hash value {args.hash}")

   def send(self, *commands):
      for c in commands:
         self.p.stdin.write(c + "\n")
      self.p.stdin.flush()

   def expect(self, prefix, timeout):
      """Returns the line starting with prefix and the lines read before it."""
      before = []
      deadline = time.time() + timeout
      while True:
         line = self.lines.get(timeout=max(0.0, deadline - time.time()))
         if line.startswith(prefix):
            return line, before
         before.append(line)

   def search(self, fen, depth, timeout):
      self.send("ucinewgame", "isready")
      self.expect("readyok", timeout)
      self.send("position fen " + fen)
      start = time.time()
      self.send(f"go depth {depth}")
      _, before = self.expect("bestmove", timeout)
      elapsed = time.time() - start
      nodes = 0
      for line in reversed(before):
         m = re.search(r"\bnodes (\d+)", line)
         if line.startswith("info") and m:
            nodes = int(m.group(1))
            break
      return elapsed, nodes

   def quit(self):
      self.send("quit")
      try:
         self.p.wait(timeout=30)
      except subprocess.TimeoutExpired:
         self.p.kill()


def main():
   parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
   parser.add_argument("configs", nargs="*", default=["1x1", "1x2", "2x1", "1x4", "4x1"], help="PxT: P processes of T threads")
   parser.add_argument("--exe", default=DEFAULT_EXE)
   parser.add_argument("--depth", type=int, default=16)
   parser.add_argument("--positions", type=int, default=0, help="use only the first N positions (0: all)")
   parser.add_argument("--runs", type=int, default=1, help="runs of every configuration (SMP is not deterministic)")
   parser.add_argument("--hash", type=int, default=64, help="Hash (MB) of each process")
   parser.add_argument("--timeout", type=float, default=600.0, help="seconds allowed for one search")
   parser.add_argument("--mpirun", default="mpirun")
   parser.add_argument("--tcp", action="store_true",
                       help="OpenMPI: TCP on loopback instead of shared memory, closer to several nodes")
   parser.add_argument("--mpirun-args", default="--oversubscribe" if shutil.which("ompi_info") else "")
   parser.add_argument("--engine-args", default="")
   args = parser.parse_args()
   if args.tcp:
      args.mpirun_args += " --mca pml ob1 --mca btl self,tcp --mca btl_tcp_if_include lo"

   if not os.path.exists(args.exe):
      sys.exit(f"{args.exe} not found, build it with MPI=1 make")
   fens = bench_positions()
   if args.positions:
      fens = fens[:args.positions]

   results = {}  # config -> list of (time, nodes) per position, summed over the runs
   for config in args.configs:
      processes, threads = map(int, config.split("x"))
      per_position = [[0.0, 0] for _ in fens]
      for _ in range(args.runs):
         e = Engine(args, processes, threads)
         for k, fen in enumerate(fens):
            elapsed, nodes = e.search(fen, args.depth, args.timeout)
            per_position[k][0] += elapsed
            per_position[k][1] += nodes
         e.quit()
      results[config] = per_position
      total_time = sum(t for t, _ in per_position)
      total_nodes = sum(n for _, n in per_position)
      print(f"{config:>5}: time {total_time:8.2f}s  nodes {total_nodes:13d}  nps {total_nodes / total_time / 1e6:6.2f}M", flush=True)

   base = args.configs[0]
   print(f"\nAgainst {base} ({len(fens)} positions, depth {args.depth}, {args.runs} run(s)):")
   print(f"{'config':>6} {'time to depth':>14} {'geo. mean':>10} {'nodes':>8} {'speed':>7}")
   for config in args.configs:
      b, r = results[base], results[config]
      tb, tr = sum(t for t, _ in b), sum(t for t, _ in r)
      nb, nr = sum(n for _, n in b), sum(n for _, n in r)
      geo = math.exp(sum(math.log(x[0] / y[0]) for x, y in zip(b, r)) / len(fens))
      print(f"{config:>6} {tb / tr:13.2f}x {geo:9.2f}x {nr / nb:7.2f}x {(nr / tr) / (nb / tb):6.2f}x")
   print("time to depth and its geometric mean over positions: >1 is faster than the base; nodes: work done;"
         " speed: nodes per second")


if __name__ == "__main__":
   main()
