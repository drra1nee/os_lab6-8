import os
import re
import signal
import subprocess
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONTROL = os.path.join(ROOT, "control.exe")


def run_script(name, input_path, verbose=False):
    print(f"=== {name} ===")
    cmd = [CONTROL] + (["-v"] if verbose else [])
    with open(input_path, "r", encoding="utf-8") as f:
        data = f.read()
    proc = subprocess.run(
        cmd,
        input=data,
        text=True,
        capture_output=True,
        cwd=ROOT,
        timeout=30,
    )
    print(proc.stdout.rstrip())
    if proc.stderr.strip():
        print("--- stderr ---")
        print(proc.stderr.rstrip())
    assert proc.returncode == 0, f"{name} exited with {proc.returncode}"
    return proc.stdout


def test_kill_fault_tolerance():
    print("=== Test 4: Fault tolerance (kill -9 / TerminateProcess) ===")
    proc = subprocess.Popen(
        [CONTROL, "-v"],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        cwd=ROOT,
        bufsize=1,
    )

    def send(cmd_line):
        print(f"> {cmd_line}")
        proc.stdin.write(cmd_line + "\n")
        proc.stdin.flush()

    def recv():
        line = proc.stdout.readline()
        print(line.rstrip())
        return line.strip()

    pids = {}
    for nid in [10, 20, 30, 40, 50]:
        send(f"create {nid}")
        out = recv()
        m = re.match(r"^Ok:\s*(\d+)$", out)
        assert m, f"Unexpected create output: {out}"
        pids[nid] = int(m.group(1))

    for nid in [20, 30, 40, 50]:
        send(f"exec {nid} Val {nid * 10}")
        assert recv() == f"Ok:{nid}"

    print(f"[TEST] Killing worker id=20 (PID={pids[20]}) via TerminateProcess (os.kill SIGTERM) ...")
    os.kill(pids[20], signal.SIGTERM)
    time.sleep(0.2)

    for nid, expected in [(10, "Ok: 1"), (30, "Ok: 1"), (50, "Ok: 1"), (20, "Ok: 0"), (40, "Ok: 0")]:
        send(f"ping {nid}")
        out = recv()
        assert out == expected, f"ping {nid}: got {out!r}, expected {expected!r}"

    send("exec 30 Val")
    assert recv() == "Ok:30: 300"
    send("exec 50 Val")
    assert recv() == "Ok:50: 500"

    send("exec 20 Val")
    assert recv() == "Error:20: Node is unavailable"

    send("exit")
    proc.stdin.close()
    proc.wait(timeout=10)
    try:
        os.kill(pids[40], signal.SIGTERM)
    except OSError:
        pass
    err = proc.stderr.read()
    if err.strip():
        print("--- stderr (excerpt) ---")
        print("\n".join(err.strip().splitlines()[:12]))
    assert proc.returncode == 0
    print("[OK] Fault tolerance test passed!")


if __name__ == "__main__":
    out1 = run_script("Test 1: Basic Topology 4 + Dictionary + Ping", os.path.join(ROOT, "tests", "test_basic.txt"))
    assert "Ok:10: 'MyVar' not found" in out1
    assert "Ok:10: 5" in out1
    assert "Ok:10: 7" in out1
    assert "Ok:40: 400" in out1
    assert "Ok:50: -500" in out1
    assert "Error: Not found" in out1

    out2 = run_script("Test 2: Remove internal/root nodes preserving network", os.path.join(ROOT, "tests", "test_remove.txt"))
    assert "Ok:20: 200" in out2
    assert "Ok:30: 300" in out2
    assert "Ok:40: 400" in out2
    assert "Ok:50: 500" in out2

    out3 = run_script("Test 3: Edge cases and error handling", os.path.join(ROOT, "tests", "test_errors.txt"))
    assert "Error: Already exists" in out3
    assert "Error: Not found" in out3
    assert "Error:99: Not found" in out3
    assert "Error:10: Invalid key" in out3
    assert "Error:10: Invalid value" in out3

    test_kill_fault_tolerance()
    print("\nALL TESTS PASSED!")
