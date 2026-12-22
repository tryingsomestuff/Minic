#!/usr/bin/env python3
"""Drive an MPI build of Minic like a GUI and detect stalls and hangs.

Each scenario starts `mpirun -np N <exe>` and talks to rank 0 through its stdin/stdout.
A scenario fails when an expected answer does not come within the timeout, or when the
process does not exit after "quit".

  Tools/mpi/mpitest.py --np 2                  # every scenario, 2 ranks
  Tools/mpi/mpitest.py --np 3 --runs 5 game    # 5 timed games with 3 ranks
"""
import argparse
import os
import queue
import random
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.realpath(__file__))))
DEFAULT_EXE = os.path.join(ROOT, "Dist", "Minic3", "minic_dev_linux_x64_mpi")


class Stall(Exception):
   pass


class Engine:
   def __init__(self, args, protocol):
      cmd = [args.mpirun, *args.mpirun_args.split(), "-np", str(args.np), args.exe, "-" + protocol, *args.engine_args.split()]
      self.timeout = args.timeout
      self.startup_timeout = args.startup_timeout
      self.err = tempfile.TemporaryFile(mode="w+")
      self.p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.err, text=True, errors="replace", bufsize=1,
                                start_new_session=True)
      self.lines = queue.Queue()
      self.log = []
      threading.Thread(target=self._read, daemon=True).start()

   def _read(self):
      for line in self.p.stdout:
         self.lines.put(line.rstrip("\n"))
      self.lines.put(None)

   def send(self, *commands):
      for c in commands:
         self.p.stdin.write(c + "\n")
      self.p.stdin.flush()

   def expect(self, prefix, timeout=None):
      deadline = time.time() + (timeout or self.timeout)
      while True:
         try:
            line = self.lines.get(timeout=max(0.0, deadline - time.time()))
         except queue.Empty:
            raise Stall(f"no '{prefix}' within {timeout or self.timeout}s")
         if line is None:
            raise Stall(f"engine output closed while waiting for '{prefix}'")
         self.log.append(line)
         if "already in progress" in line or "Bad move" in line:
            raise Stall(f"unexpected answer: {line}")
         if line.startswith(prefix):
            return line

   def quit(self):
      """Sends quit and returns True if the whole job exits in time."""
      try:
         self.send("quit")
      except BrokenPipeError:
         pass
      try:
         self.p.wait(timeout=self.timeout)
         return True
      except subprocess.TimeoutExpired:
         return False

   def drain(self):
      """Moves the output not read yet into the log."""
      while True:
         try:
            line = self.lines.get_nowait()
         except queue.Empty:
            return
         if line is not None:
            self.log.append(line)

   def stderr(self):
      self.err.seek(0)
      return self.err.read().splitlines()

   def kill(self):
      if self.p.poll() is None:
         try:
            os.killpg(self.p.pid, signal.SIGKILL)
         except ProcessLookupError:
            pass
         self.p.wait()


def uci_start(e):
   e.send("uci")
   e.expect("uciok", e.startup_timeout)
   e.send("isready")
   e.expect("readyok")


def play_uci_game(e, plies, clock_ms):
   e.send("ucinewgame", "isready")
   e.expect("readyok")
   moves = []
   clocks = [clock_ms, clock_ms]
   for ply in range(plies):
      e.send("position startpos" + (" moves " + " ".join(moves) if moves else ""), f"go wtime {clocks[0]} btime {clocks[1]}")
      start = time.time()
      move = e.expect("bestmove").split()[1]
      clocks[ply % 2] = max(10, clocks[ply % 2] - int(1000 * (time.time() - start)))
      if move in ("0000", "(none)"):
         break
      moves.append(move)
   return len(moves)


def scenario_game(e, args):
   uci_start(e)
   n = play_uci_game(e, args.plies, args.clock)
   return f"{n} plies"


def scenario_depth(e, args):
   uci_start(e)
   e.send("position startpos", "go depth 10")
   e.expect("bestmove")
   return "depth 10"


def scenario_stop(e, args):
   uci_start(e)
   for _ in range(5):
      e.send("position startpos", "go infinite")
      time.sleep(random.uniform(0.05, 1.0))
      e.send("stop")
      e.expect("bestmove")
   return "5 stops"


def scenario_quit(e, args):
   uci_start(e)
   e.send("position startpos", "go infinite")
   time.sleep(random.uniform(0.2, 1.0))
   return "quit during a search"


def scenario_threads(e, args):
   uci_start(e)
   e.send("setoption name Threads value 2", "isready")
   e.expect("readyok")
   n = play_uci_game(e, min(args.plies, 10), args.clock)
   e.send("setoption name Threads value 1", "isready")
   e.expect("readyok")
   n += play_uci_game(e, min(args.plies, 10), args.clock)
   return f"{n} plies across Threads changes"


def scenario_xboard(e, args):
   e.send("xboard", "protover 2")
   e.expect("feature done=1", e.startup_timeout)
   e.send("new", "sd 8")
   # the engine plays both sides: each "go" makes it play the side to move
   for _ in range(min(args.plies, 20)):
      e.send("go")
      e.expect("move ")
   e.send("force", "new", "sd 30", "go")
   time.sleep(0.3)
   e.send("?")
   e.expect("move ")
   return "xboard game and move now"


SCENARIOS = {
   "depth": ("uci", scenario_depth),
   "stop": ("uci", scenario_stop),
   "game": ("uci", scenario_game),
   "quit": ("uci", scenario_quit),
   "threads": ("uci", scenario_threads),
   "xboard": ("xboard", scenario_xboard),
}


def main():
   parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
   parser.add_argument("scenarios", nargs="*", default=list(SCENARIOS), help="among " + ", ".join(SCENARIOS))
   parser.add_argument("--exe", default=DEFAULT_EXE)
   parser.add_argument("--np", type=int, default=2, help="number of MPI processes")
   parser.add_argument("--runs", type=int, default=1, help="runs of each scenario")
   parser.add_argument("--plies", type=int, default=40, help="plies of a game scenario")
   parser.add_argument("--clock", type=int, default=10000, help="initial clock (ms) of the game scenarios")
   parser.add_argument("--timeout", type=float, default=10.0, help="seconds to wait for an answer or an exit")
   parser.add_argument("--startup-timeout", type=float, default=60.0, help="seconds to wait for the first answer (MPI start)")
   parser.add_argument("--mpirun", default="mpirun")
   parser.add_argument("--tcp", action="store_true",
                       help="OpenMPI: TCP on loopback instead of shared memory, closer to several nodes")
   parser.add_argument("--mpirun-args", default="--oversubscribe" if shutil.which("ompi_info") else "",
                       help="extra mpirun arguments (default --oversubscribe with OpenMPI)")
   parser.add_argument("--engine-args", default="", help="extra engine arguments, for example '-minOutputLevel 0'")
   parser.add_argument("--log", action="store_true", help="print the engine output of failed runs")
   parser.add_argument("--log-lines", type=int, default=30, help="lines of output and error printed by --log")
   parser.add_argument("--dump", help="append the whole output of every run to this file")
   args = parser.parse_args()
   if args.tcp:
      args.mpirun_args += " --mca pml ob1 --mca btl self,tcp --mca btl_tcp_if_include lo"

   if not os.path.exists(args.exe):
      sys.exit(f"{args.exe} not found, build it with MPI=1 make")
   unknown = [s for s in args.scenarios if s not in SCENARIOS]
   if unknown:
      sys.exit(f"unknown scenario(s): {', '.join(unknown)}")

   failures = 0
   for name in args.scenarios:
      protocol, run = SCENARIOS[name]
      for r in range(args.runs):
         e = Engine(args, protocol)
         start = time.time()
         try:
            detail = run(e, args)
            ok = e.quit()
            status = "PASS" if ok else "FAIL"
            if not ok:
               detail += ", no exit after quit"
         except Stall as s:
            status, detail = "FAIL", str(s)
         finally:
            e.kill()
         failures += status == "FAIL"
         if args.dump:
            e.drain()
            with open(args.dump, "a") as f:
               f.write(f"### {status} {name} np={args.np} run={r + 1}\n" + "\n".join(e.log) + "\n")
         print(f"{status} {name} np={args.np} run={r + 1} ({time.time() - start:.1f}s): {detail}", flush=True)
         if status == "FAIL" and args.log:
            e.drain()
            print("\n".join("   | " + l for l in e.log[-args.log_lines:]))
            print("\n".join("   ! " + l for l in e.stderr()[-args.log_lines:]))
   sys.exit(1 if failures else 0)


if __name__ == "__main__":
   main()
