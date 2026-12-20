import subprocess
import os
import sys
import pytest

DIR = os.path.dirname(os.path.realpath(__file__))
EXE = DIR + '/../Tourney/minic_dev_linux_x64'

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

# XBoard analysis ended by the GUI: the engine must not play the analysis move, and a "go"
# sent right after must search the GUI position (one move, for the expected side).
@pytest.mark.parametrize("input,ranks", [
    pytest.param(b"xboard\nprotover 2\nnew\nforce\nsd 6\nanalyze\nexit\ngo\nwait\nquit\n", "12", id="xboard_analysis_exit_test"),
    pytest.param(b"xboard\nprotover 2\nnew\nforce\nsd 6\nanalyze\nusermove e2e4\nexit\ngo\nwait\nquit\n", "78", id="xboard_analysis_usermove_test"),
])
def test_xboard_analysis(input, ranks):
    completed_process = run_program(input, ["-xboard"])
    out = completed_process.stdout.decode('utf-8')
    print(out)
    moves = [l.split()[1] for l in out.splitlines() if l.startswith("move ")]
    assert completed_process.returncode == 0
    assert "Bad move" not in out
    assert len(moves) == 1 and moves[0][1] in ranks
