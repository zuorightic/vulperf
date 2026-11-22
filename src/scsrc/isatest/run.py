#!/usr/bin/env python3
"""Load the repository's RV64IMFD JSON ISA tests and run them on the SystemC core.

The script mirrors svsrc/isatest/run.py: it assembles the same stdin word stream,
starts scsrc/isatest/obj_dir/core_isa for every case, checks the architectural
expectations of the case and prints one PASS line per test. With --compare-core
the Verilator build of the SystemVerilog core is run on the same stimulus and
the two JSON states are compared field by field.
"""
import argparse
import json
from pathlib import Path
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
BINARY = HERE / "obj_dir/core_isa"


def number(value):
    return int(value, 0) if isinstance(value, str) else int(value)


def input_words(case, args):
    instructions = [number(x) for x in case["instructions"]]
    initial = {number(k): number(v) for k, v in case.get("initial_memory", {}).items()}
    expected_memory = {number(k): number(v) for k, v in case.get("expected_memory", {}).items()}
    words = [number(case["expected_instret"]), args.max_cycles, args.memory_wait,
             len(instructions), len(initial), len(expected_memory), *instructions]
    for address, value in initial.items():
        words.extend((address, value))
    words.extend(expected_memory)
    return " ".join(map(str, words))


def start(binary, case, args):
    result = subprocess.run([str(binary)], input=input_words(case, args), text=True,
                            capture_output=True, timeout=300)
    if result.returncode != 0:
        raise subprocess.CalledProcessError(result.returncode, binary, result.stdout,
                                            result.stderr)
    lines = [line for line in result.stdout.splitlines() if line.startswith("{")]
    if not lines:
        raise ValueError(f"{binary}: no JSON result\n{result.stdout[-400:]}")
    return json.loads(lines[-1])


def simulate(case, args):
    """Run one case on the SystemC core, optionally cross-checked against a reference."""
    state = start(BINARY, case, args)
    reference = getattr(args, "compare_core", None)
    if reference:
        other = start(Path(reference), case, args)
        if other != state:
            differing = {key: (other.get(key), state.get(key)) for key in set(other) | set(state)
                         if other.get(key) != state.get(key)}
            raise AssertionError(f"SystemC/reference mismatch {differing}")
    if "expected_error" in case:
        assert state["error"], "expected a core error"
        for key, expected in case["expected_error"].items():
            assert state["error_" + key] == number(expected), f"incorrect error {key}: {state}"
        return state
    if state["error"]:
        raise AssertionError(f"core error={state['error_code']} pc={state['error_pc']:#x} "
                             f"inst={state['error_inst']:#x} value={state['error_value']:#x}")
    assert state["instret"] == number(case["expected_instret"]), f"timeout/instret: {state}"
    for field, prefix, output in (("expected_registers", "x", "registers"),
                                  ("expected_float_registers", "f", "float_registers")):
        for key, expected in case.get(field, {}).items():
            index = int(key.removeprefix(prefix))
            assert state[output][index] == number(expected), (
                f"{key}: got={state[output][index]:#018x} expected={number(expected):#018x}")
    for field in ("fflags", "frm"):
        assert state[field] == number(case.get("expected_" + field, 0)), f"{field}: {state[field]}"
    for (address, expected), actual in zip(case.get("expected_memory", {}).items(),
                                           state["memory"]):
        assert actual == number(expected), (
            f"memory[{address:#x}]: got={actual:#x} expected={number(expected):#x}")
    return state


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tests", type=Path, default=ROOT / "isatest")
    parser.add_argument("--filter", default="*", help="JSON filename glob, e.g. 'f*.json'")
    parser.add_argument("--no-build", action="store_true")
    parser.add_argument("--memory-wait", type=int, default=0,
                        help="extra wait cycles per data transaction")
    parser.add_argument("--max-cycles", type=int, default=20000)
    parser.add_argument("--compare-core", type=Path,
                        help="also run this reference driver and compare every JSON field")
    args = parser.parse_args()
    if args.memory_wait < 0 or args.max_cycles <= 0:
        parser.error("invalid cycle limits")
    if args.compare_core and not args.compare_core.exists():
        parser.error(f"reference driver {args.compare_core} not found")
    if not args.no_build:
        subprocess.run(["make", "-C", str(HERE), "build"], check=True)
    paths = sorted(p for p in args.tests.glob(args.filter) if p.suffix == ".json")
    if not paths:
        parser.error("no JSON tests found")
    for path in paths:
        case = json.loads(path.read_text())
        try:
            state = simulate(case, args)
            print(f"[PASS] {case['name']:<20} cycles={state['cycles']} instret={state['instret']} "
                  f"branches={state['predictions']} misses={state['mispredictions']} "
                  f"hits={state['btb_hits']}")
        except (AssertionError, subprocess.SubprocessError, ValueError) as error:
            print(f"[FAIL] {path}: {error}", file=sys.stderr)
            if isinstance(error, subprocess.CalledProcessError):
                print(error.stderr, file=sys.stderr)
            return 1
    extra = f", cross-checked against {args.compare_core}" if args.compare_core else ""
    print(f"all RV64IMFD JSON tests passed on SystemC: {len(paths)}/{len(paths)} "
          f"(memory wait={args.memory_wait}{extra})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
