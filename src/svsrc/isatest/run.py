#!/usr/bin/env python3
"""Build handwritten Core and run the repository's RV64IMFD JSON tests."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent

def number(value):
    return int(value, 0) if isinstance(value, str) else int(value)

def simulate(case, args):
    instructions = [number(x) for x in case["instructions"]]
    initial = {number(k): number(v) for k, v in case.get("initial_memory", {}).items()}
    expected_memory = {number(k): number(v) for k, v in case.get("expected_memory", {}).items()}
    words = [number(case["expected_instret"]), args.max_cycles, args.memory_wait,
             len(instructions), len(initial), len(expected_memory), *instructions]
    for address, value in initial.items():
        words.extend((address, value))
    words.extend(expected_memory)
    result = subprocess.run([str(HERE / "obj_dir/VCore")],
                            input=" ".join(map(str, words)), text=True,
                            capture_output=True, check=True, timeout=30)
    state = json.loads(result.stdout)
    if "expected_error" in case:
        assert state["error"], "expected a core error"
        for key, expected in case["expected_error"].items():
            assert state["error_" + key] == number(expected), f"incorrect error {key}: {state}"
        return state
    if state["error"]:
        raise AssertionError(f"core error={state['error_code']} pc={state['error_pc']:#x} "
                             f"inst={state['error_inst']:#x} value={state['error_value']:#x}")
    assert state["instret"] == number(case["expected_instret"]), f"timeout/instret: {state['instret']}"
    for field, prefix, output in (("expected_registers", "x", "registers"),
                                   ("expected_float_registers", "f", "float_registers")):
        for key, expected in case.get(field, {}).items():
            index = int(key.removeprefix(prefix))
            assert state[output][index] == number(expected), f"{key}: got={state[output][index]:#018x} expected={number(expected):#018x}"
    for field in ("fflags", "frm"):
        assert state[field] == number(case.get("expected_" + field, 0)), f"{field}: got={state[field]}"
    for (address, expected), actual in zip(expected_memory.items(), state["memory"]):
        assert actual == expected, f"memory[{address:#x}]: got={actual:#x} expected={expected:#x}"
    return state

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tests", type=Path, default=ROOT / "isatest")
    parser.add_argument("--filter", default="*", help="JSON filename glob, e.g. 'f*.json'")
    parser.add_argument("--no-build", action="store_true")
    parser.add_argument("--memory-wait", type=int, default=0, help="extra wait cycles per data transaction")
    parser.add_argument("--max-cycles", type=int, default=20000)
    parser.add_argument("--vul-log", type=Path, help="also compare cycles/instret with vulsrc/Main.cpp output")
    args = parser.parse_args()
    if args.memory_wait < 0 or args.max_cycles <= 0:
        parser.error("invalid cycle limits")
    if args.vul_log and args.memory_wait:
        parser.error("VUL Main uses zero-wait memory; cycle comparison requires --memory-wait 0")
    if not args.no_build:
        subprocess.run(["make", "-C", str(HERE), "build"], check=True)
    paths = sorted(p for p in args.tests.glob(args.filter) if p.suffix == ".json")
    if not paths:
        parser.error("no JSON tests found")
    reference = {}
    if args.vul_log:
        reference = {name: (int(cycles), int(retired)) for name, cycles, retired in
                     re.findall(r"\[PASS\]\s+(\S+)\s+cycles=(\d+)\s+instret=(\d+)", args.vul_log.read_text())}
    for path in paths:
        case = json.loads(path.read_text())
        try:
            state = simulate(case, args)
            if args.vul_log:
                assert case["name"] in reference, "missing VUL reference"
                assert (state["cycles"], state["instret"]) == reference[case["name"]], f"VUL cycle mismatch: {reference[case['name']]}"
            print(f"[PASS] {case['name']:<20} cycles={state['cycles']} instret={state['instret']} "
                  f"branches={state['predictions']} misses={state['mispredictions']} hits={state['btb_hits']}")
        except (AssertionError, subprocess.SubprocessError, ValueError) as error:
            print(f"[FAIL] {path}: {error}", file=sys.stderr)
            if isinstance(error, subprocess.CalledProcessError):
                print(error.stderr, file=sys.stderr)
            return 1
    print(f"all RV64IMFD JSON tests passed: {len(paths)}/{len(paths)}")
    return 0

if __name__ == "__main__":
    sys.exit(main())
