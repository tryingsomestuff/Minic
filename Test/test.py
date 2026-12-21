import subprocess
import os
import sys
import pytest
import re
import shutil

DIR = os.path.dirname(os.path.realpath(__file__))
EXE = DIR + '/../Tourney/minic_dev_linux_x64'
MPI_EXE = DIR + '/../Dist/Minic3/minic_dev_linux_x64_mpi'

def run_program(input, *args):
    print("Running {} with args: {}".format(EXE, args))
    return subprocess.run(
        [EXE] + list(*args),
        input=input,
        capture_output=True,
    )

# TODO : TBprobe, KPKprobe eval/evalHCE 

@pytest.mark.parametrize("input,args,want", [
    pytest.param(
        b"", 
        ["-perft_test"], 
        {
           "returncode": 0,
           "stdout": "",
           "stderr": "",
        }, 
        id="perft_test"),
    pytest.param(
        b"", 
        ["-see_test"], 
        {
           "returncode": 0,
           "stdout": "",
           "stderr": "",
        }, 
        id="see_test"),
    pytest.param(
        b"",
        ["-gameinfo_test"],
        {
           "returncode": 0,
           "stdout": "",
           "stderr": "",
        },
        id="gameinfo_test"),
    pytest.param(
        b"",
        ["-pawnhistory_test"],
        {
           "returncode": 0,
           "stdout": "",
           "stderr": "",
        },
        id="pawnhistory_test"),
    pytest.param(
        b"uci\nisready\ngo depth 10\nwait\nquit\n", 
        ["-uci"], 
        {
           "returncode": 0,
           "stdout": "",
           "stderr": "",
        }, 
        id="uci_test"),
    pytest.param(
        b"", 
        ["-spsa"], 
        {
           "returncode": 0,
           "stdout": "",
           "stderr": "",
        }, 
        id="spsa_test"),
    pytest.param(
        b"", 
        ["-timeTest", "1000", "0", "20", "0"], 
        {
           "returncode": 0,
           "stdout": "",
           "stderr": "",
        }, 
        id="time_test"),
    # time management safety: the simulated clock must never run out (random games, see Tools/timeman/tc_sweep.py)
    *[pytest.param(b"", ["-timeTest", *args.split(), "-NNUEFile", "none"], {"returncode": 0, "stdout": "", "stderr": ""}, id=tid)
      for tid, args in [
         ("time_sudden_inc_test",      "60000 600 -1 0"),
         ("time_sudden_noinc_test",    "60000 0 -1 0 auto 0 target 100"),
         ("time_burst_test",           "180000 2000 -1 0 auto 0 burst"),
         ("time_xboard_burst_test",    "300000 0 40 0 xboard 0 burst"),
         ("time_movestogo_vary_test",  "900000 0 40 0 uci 0 vary"),
         ("time_fixed_test",           "1000 0 -1 0 fixed"),
         ("time_ponder_test",          "15000 100 -1 0 auto 1"),
         ("time_lag_test",             "60000 500 -1 100 auto 0 vary 300 -moveOverHead 150"),
      ]],
    pytest.param(
        b"", 
        ["-qsearch", "start"], 
        {
           "returncode": 0,
           "stdout": "",
           "stderr": "",
        }, 
        id="qsearch_test"),
    pytest.param(
        b"", 
        ["-eval", "start"], 
        {
           "returncode": 0,
           "stdout": "",
           "stderr": "",
        }, 
        id="eval_test"),
    pytest.param(
        b"", 
        ["-gen", "start"], 
        {
           "returncode": 0,
           "stdout": "",
           "stderr": "",
        }, 
        id="gen_test"),
    pytest.param(
        b"", 
        ["-see", "start", "e2e4", "0"], 
        {
           "returncode": 0,
           "stdout": "",
           "stderr": "",
        }, 
        id="see_cli_test"),
    pytest.param(
        b"", 
        ["-kpk", "8/8/8/8/8/8/4k1P1/6K1 w - - 0 1"], 
        {
           "returncode": 0,
           "stdout": "",
           "stderr": "",
        }, 
        id="kpk_test")
])
def test_program(input, args, want):
    completed_process = run_program(input, args)
    got = {
        "returncode": completed_process.returncode,
        "stdout": completed_process.stdout,
        "stderr": completed_process.stderr,
    }
    print(got["stdout"].decode('utf-8'))
    #print(got["stderr"].decode('utf-8'))
    assert got["returncode"] == want["returncode"]

# XBoard search or analysis ended by the GUI (exit, usermove, force): the engine must not play the
# interrupted search's move, and a "go" sent right after must search the GUI position (one move, for the expected side).
@pytest.mark.parametrize("input,ranks", [
    pytest.param(b"xboard\nprotover 2\nnew\nforce\nsd 6\nanalyze\nexit\ngo\nwait\nquit\n", "12", id="xboard_analysis_exit_test"),
    pytest.param(b"xboard\nprotover 2\nnew\nforce\nsd 6\nanalyze\nusermove e2e4\nexit\ngo\nwait\nquit\n", "78", id="xboard_analysis_usermove_test"),
    pytest.param(b"xboard\nprotover 2\nnew\nsd 30\ngo\nforce\nusermove e2e4\nsd 6\ngo\nwait\nquit\n", "78", id="xboard_force_test"),
])
def test_xboard_single_move(input, ranks):
    completed_process = run_program(input, ["-xboard"])
    out = completed_process.stdout.decode('utf-8')
    print(out)
    moves = [l.split()[1] for l in out.splitlines() if l.startswith("move ")]
    assert completed_process.returncode == 0
    assert "Bad move" not in out
    assert len(moves) == 1 and moves[0][1] in ranks

# The engine always answers with a legal move when one exists (even when stopped before its first
# iteration), and with the result when none exists in XBoard.
@pytest.mark.parametrize("input,args,pattern", [
    pytest.param(b"uci\nposition startpos\ngo infinite\nstop\nwait\nquit\n", ["-uci"], r"^bestmove [a-h][1-8][a-h][1-8]", id="uci_early_stop_test"),
    pytest.param(b"uci\nsetoption name Level value 55\nposition startpos\ngo infinite\nstop\nwait\nquit\n", ["-uci"], r"^bestmove [a-h][1-8][a-h][1-8]", id="uci_level_early_stop_test"),
    pytest.param(b"uci\nsetoption name Level value 55\nsetoption name RandomPly value 4\nposition startpos\ngo depth 6\nwait\nquit\n", ["-uci"], r"^bestmove [a-h][1-8][a-h][1-8]", id="uci_level_random_ply_test"),
    pytest.param(b"xboard\nprotover 2\nnew\ngo\n?\nwait\nquit\n", ["-xboard"], r"^move [a-h][1-8][a-h][1-8]", id="xboard_move_now_test"),
    pytest.param(b"xboard\nprotover 2\nnew\nforce\nsetboard 7k/6Q1/6K1/8/8/8/8/8 b - - 0 1\ngo\nwait\nquit\n", ["-xboard"], r"^1-0 \{White mates\}", id="xboard_mated_test"),
    pytest.param(b"xboard\nprotover 2\nnew\nforce\nsetboard 7k/5Q2/6K1/8/8/8/8/8 b - - 0 1\ngo\nwait\nquit\n", ["-xboard"], r"^1/2-1/2 \{Stalemate\}", id="xboard_stalemate_test"),
])
def test_protocol_answer(input, args, pattern):
    completed_process = run_program(input, args)
    out = completed_process.stdout.decode('utf-8')
    print(out)
    assert completed_process.returncode == 0
    assert re.search(pattern, out, re.MULTILINE)

# A GUI answering instantly sends the next "go" while the search that just sent its bestmove is still
# finishing: that "go" must still be searched, else the engine never answers (stalled connection).
def test_uci_go_right_after_bestmove():
    import queue, threading
    p = subprocess.Popen([EXE, "-uci"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
    lines = queue.Queue()
    threading.Thread(target=lambda: [lines.put(l) for l in p.stdout], daemon=True).start()
    cmd = "position fen 8/8/4B3/8/8/4N3/5K2/7k w - - 21 67\ngo depth 1\n"
    try:
        p.stdin.write("uci\n" + cmd)
        p.stdin.flush()
        for _ in range(20000):
            while True:
                l = lines.get(timeout=5)
                assert "already in progress" not in l
                if l.startswith("bestmove"): break
            p.stdin.write(cmd)
            p.stdin.flush()
    finally:
        p.kill()

# Optional, needs an MPI build (MPI=1 make) and mpirun: with 2 processes, the engine must answer a timed game and
# exit on quit during a search (see Tools/mpi/mpitest.py for the other scenarios).
@pytest.mark.skipif(not (os.path.exists(MPI_EXE) and shutil.which("mpirun")), reason="no MPI build or no mpirun")
def test_mpi():
    completed = subprocess.run([sys.executable, DIR + '/../Tools/mpi/mpitest.py', '--exe', MPI_EXE, '--np', '2', '--plies', '20', 'game', 'quit'],
                               capture_output=True, text=True)
    print(completed.stdout)
    assert completed.returncode == 0
