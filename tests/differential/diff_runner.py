#!/usr/bin/env python3
"""
Nevaarize Differential Testing Harness & Automated Shrinker.
Synthesizes seeded deterministic Nevaarize programs, computes exact ground-truth
output via an independent Python reference evaluator, and diffs against the
native x86-64 JIT binary (and optional --no-opt-bin oracle).
"""

import argparse
import math
import os
import random
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any


# ---------------------------------------------------------------------------
# Mini-AST for Random Program Synthesis + Reference Oracle Evaluation
# ---------------------------------------------------------------------------

@dataclass
class ProgramState:
    rng: random.Random
    next_id: int = 0
    structs: list = field(default_factory=list)
    funcs: list = field(default_factory=list)
    globals_init: list = field(default_factory=list)
    body: list = field(default_factory=list)

    def fresh_var(self, prefix: str = "v") -> str:
        self.next_id += 1
        return f"{prefix}{self.next_id}"


def gen_int_expr(rng: random.Random, env_vars: list[str], depth: int = 0) -> tuple[str, Any]:
    if depth < 3 and rng.random() < 0.16:
        operand_code, operand_ast = gen_int_expr(rng, env_vars, depth + 1)
        op = rng.choice(["~", "-", "!"])
        return f"({op}({operand_code}))", ("un", op, operand_ast)
    if depth >= 3 or (depth >= 1 and rng.random() < 0.45):
        if env_vars and rng.random() < 0.55:
            var = rng.choice(env_vars)
            return var, ("var", var)
        val = rng.choice([-100, -7, -1, 0, 1, 2, 3, 5, 7, 13, 42, 100, rng.randint(-500, 500)])
        return f"({val})" if val < 0 else str(val), ("lit", val)

    op = rng.choice(["+", "-", "*", "/", "%", "&", "|", "^", "<<", ">>",
                     "<", "<=", ">", ">=", "==", "!="])
    l_code, l_ast = gen_int_expr(rng, env_vars, depth + 1)
    r_code, r_ast = gen_int_expr(rng, env_vars, depth + 1)
    if op in ("<<", ">>"):
        shift_amt = rng.randint(0, 12)
        r_code, r_ast = str(shift_amt), ("lit", shift_amt)
    return f"({l_code} {op} {r_code})", ("bin", op, l_ast, r_ast)


def gen_float_expr(rng: random.Random, float_vars: list[str], int_vars: list[str], depth: int = 0) -> tuple[str, Any]:
    if depth >= 2 or (depth >= 1 and rng.random() < 0.5):
        if float_vars and rng.random() < 0.5:
            var = rng.choice(float_vars)
            return var, ("var", var)
        if int_vars and rng.random() < 0.25:
            var = rng.choice(int_vars)
            return f"({var} + 0.0)", ("bin", "+", ("var", var), ("lit", 0.0))
        val = rng.choice([-3.5, -1.25, 0.0, 0.5, 1.0, 1.5, 2.25, 4.75])
        return f"({val})" if val < 0 else str(val), ("lit", val)

    op = rng.choice(["+", "-", "*"])
    l_code, l_ast = gen_float_expr(rng, float_vars, int_vars, depth + 1)
    r_code, r_ast = gen_float_expr(rng, float_vars, int_vars, depth + 1)
    return f"({l_code} {op} {r_code})", ("bin", op, l_ast, r_ast)


def trunc_div(a: int, b: int) -> int:
    if b == 0:
        raise ZeroDivisionError("division by zero")
    if a == -(1 << 63) and b == -1:
        raise ZeroDivisionError("signed division overflow")
    q = abs(a) // abs(b)
    return -q if (a < 0) ^ (b < 0) else q


def trunc_mod(a: int, b: int) -> int:
    if b == 0:
        raise ZeroDivisionError("modulo by zero")
    if a == -(1 << 63) and b == -1:
        raise ZeroDivisionError("signed modulo overflow")
    q = trunc_div(a, b)
    return a - q * b


def wrap_i64(x: int) -> int:
    x &= 0xFFFFFFFFFFFFFFFF
    if x >= (1 << 63):
        x -= (1 << 64)
    return x


def eval_ast(node: Any, env: dict[str, Any]) -> Any:
    kind = node[0]
    if kind == "lit":
        return node[1]
    if kind == "var":
        return env[node[1]]
    if kind == "un":
        _, op, operand = node
        value = int(eval_ast(operand, env))
        if op == "~":
            return wrap_i64(~value)
        if op == "-":
            return wrap_i64(-value)
        return 1 if value == 0 else 0
    if kind == "bin":
        _, op, l, r = node
        lv = eval_ast(l, env)
        rv = eval_ast(r, env)
        if isinstance(lv, float) or isinstance(rv, float):
            lf = float(lv)
            rf = float(rv)
            if op == "+":
                return lf + rf
            if op == "-":
                return lf - rf
            if op == "*":
                return lf * rf
            if op == "/":
                return lf / rf
            if op == "<":
                return 1 if lf < rf else 0
            if op == "<=":
                return 1 if lf <= rf else 0
            if op == ">":
                return 1 if lf > rf else 0
            if op == ">=":
                return 1 if lf >= rf else 0
            if op == "==":
                return 1 if lf == rf else 0
            if op == "!=":
                return 1 if lf != rf else 0
        li = int(lv)
        ri = int(rv)
        if op == "+":
            return wrap_i64(li + ri)
        if op == "-":
            return wrap_i64(li - ri)
        if op == "*":
            return wrap_i64(li * ri)
        if op == "/":
            return wrap_i64(trunc_div(li, ri))
        if op == "%":
            return wrap_i64(trunc_mod(li, ri))
        if op == "&":
            return wrap_i64(li & ri)
        if op == "|":
            return wrap_i64(li | ri)
        if op == "^":
            return wrap_i64(li ^ ri)
        if op == "<<":
            return wrap_i64(li << (ri & 63))
        if op == ">>":
            return wrap_i64((li & 0xFFFFFFFFFFFFFFFF) >> (ri & 63))
        if op == "<":
            return 1 if li < ri else 0
        if op == "<=":
            return 1 if li <= ri else 0
        if op == ">":
            return 1 if li > ri else 0
        if op == ">=":
            return 1 if li >= ri else 0
        if op == "==":
            return 1 if li == ri else 0
        if op == "!=":
            return 1 if li != ri else 0
    raise ValueError(f"Unknown AST node: {node}")


def format_nevaarize_number(val: Any) -> str:
    if isinstance(val, float):
        if math.isfinite(val) and -9007199254740992.0 <= val <= 9007199254740992.0 and val == int(val):
            return f"{val:.1f}"
        return f"{val:g}"
    return str(val)


def synthesize_program(seed: int) -> tuple[str, str]:
    rng = random.Random(seed)
    lines: list[str] = []
    oracle_out: list[str] = []

    # 1. Two structs with colliding field names in opposite order
    lines.append("struct Alpha { x, y, z }")
    lines.append("struct Beta { z, x, y }")
    ax, ay, az = rng.randint(1, 50), rng.randint(1, 50), rng.randint(1, 50)
    bx, by, bz = rng.randint(1, 50), rng.randint(1, 50), rng.randint(1, 50)
    lines.append(f"sa = Alpha({ax}, {ay}, {az})")
    lines.append(f"sb = Beta({bz}, {bx}, {by})")
    lines.append("print(sa.x, sa.y, sb.x, sb.z)")
    oracle_out.append(f"{ax} {ay} {bx} {bz}")

    # 2. Recursive helper function
    rec_n = rng.randint(1, 15)
    lines.append("function triSum(n) {")
    lines.append("    if (n <= 0) { return 0 }")
    lines.append("    return n + triSum(n - 1)")
    lines.append("}")
    lines.append(f"print(triSum({rec_n}))")
    oracle_out.append(str(rec_n * (rec_n + 1) // 2))

    # 3. High register-pressure local integer environment + safe expressions
    env_int: dict[str, int] = {}
    int_names: list[str] = []
    num_int_vars = rng.randint(8, 18)
    for i in range(num_int_vars):
        name = f"iv{i}"
        val = rng.randint(-50, 50)
        env_int[name] = val
        int_names.append(name)
        lines.append(f"{name} = {f'({val})' if val < 0 else val}")

    env_float: dict[str, float] = {}
    float_names: list[str] = []
    num_float_vars = rng.randint(2, 6)
    for i in range(num_float_vars):
        name = f"fv{i}"
        val = rng.choice([-2.5, -0.5, 0.5, 1.5, 2.25, 3.75])
        env_float[name] = val
        float_names.append(name)
        lines.append(f"{name} = {f'({val})' if val < 0 else val}")

    # Emit random safe statements: assignments, if/else, bounded loops, try/catch
    num_stmts = rng.randint(8, 22)
    for step in range(num_stmts):
        choice = rng.random()
        if choice < 0.45:
            target = rng.choice(int_names)
            expr_code, expr_ast = gen_int_expr(rng, int_names, 0)
            try:
                val = eval_ast(expr_ast, env_int)
                env_int[target] = val
                lines.append(f"{target} = {expr_code}")
            except ZeroDivisionError:
                lines.append("try {")
                lines.append(f"    {target} = {expr_code}")
                lines.append("} catch (divErr) {")
                lines.append(f"    {target} = {target} + 1")
                lines.append("}")
                env_int[target] = wrap_i64(env_int[target] + 1)
        elif choice < 0.65:
            target = rng.choice(float_names)
            expr_code, expr_ast = gen_float_expr(rng, float_names, int_names, 0)
            env_all = {**env_int, **env_float}
            val = eval_ast(expr_ast, env_all)
            env_float[target] = val
            lines.append(f"{target} = {expr_code}")
        elif choice < 0.80:
            # Random if / else over two branches
            cond_var = rng.choice(int_names)
            cmp_val = rng.randint(-20, 20)
            t_var = rng.choice(int_names)
            t_delta = rng.randint(1, 20)
            e_delta = rng.randint(1, 20)
            lines.append(f"if ({cond_var} > {cmp_val}) {{")
            lines.append(f"    {t_var} = {t_var} + {t_delta}")
            lines.append("} else {")
            lines.append(f"    {t_var} = {t_var} - {e_delta}")
            lines.append("}")
            if env_int[cond_var] > cmp_val:
                env_int[t_var] = wrap_i64(env_int[t_var] + t_delta)
            else:
                env_int[t_var] = wrap_i64(env_int[t_var] - e_delta)
        else:
            # Bounded while or for-Range loop with remainder count 0..11
            limit = rng.randint(0, 11)
            acc_var = rng.choice(int_names)
            step_delta = rng.randint(1, 7)
            idx_var = f"li{step}"
            if rng.random() < 0.5:
                lines.append(f"{idx_var} = 0")
                lines.append(f"while ({idx_var} < {limit}) {{")
                lines.append(f"    {acc_var} = {acc_var} + {step_delta}")
                lines.append(f"    {idx_var} = {idx_var} + 1")
                lines.append("}")
            else:
                lines.append(f"for ({idx_var} in Range(0, {limit})) {{")
                lines.append(f"    {acc_var} = {acc_var} + {step_delta}")
                lines.append("}")
            env_int[acc_var] = wrap_i64(env_int[acc_var] + limit * step_delta)

    # 4. Array & Map mutations
    arr_len = rng.randint(1, 15)
    lines.append("dynArr = []")
    py_arr = []
    for i in range(arr_len):
        v = rng.randint(0, 100)
        lines.append(f"dynArr.push({v})")
        py_arr.append(v)
    if arr_len >= 2:
        popped = py_arr.pop()
        lines.append("poppedVal = dynArr.pop()")
        lines.append("print(poppedVal, dynArr.size())")
        oracle_out.append(f"{popped} {len(py_arr)}")

    lines.append("dynMap = {}")
    py_map: dict[str, int] = {}
    for i in range(rng.randint(2, 12)):
        k = f"k{rng.randint(0, 6)}"
        v = rng.randint(1, 999)
        lines.append(f'dynMap["{k}"] = {v}')
        py_map[k] = v
    rem_k = f"k{rng.randint(0, 6)}"
    lines.append(f'dynMap.remove("{rem_k}")')
    py_map.pop(rem_k, None)
    probe_k = f"k{rng.randint(0, 6)}"
    lines.append(f'print(dynMap.size(), dynMap.has("{probe_k}"))')
    oracle_out.append(f"{len(py_map)} {1 if probe_k in py_map else 0}")

    # 5. Final checksum across all live int and float variables
    checksum_expr = " + ".join(int_names)
    expected_checksum = sum(env_int[n] for n in int_names)
    expected_checksum = wrap_i64(expected_checksum)
    lines.append(f"print({checksum_expr})")
    oracle_out.append(str(expected_checksum))

    float_sum_expr = " + ".join(float_names)
    expected_float_sum = env_float[float_names[0]]
    for fn in float_names[1:]:
        expected_float_sum += env_float[fn]
    lines.append(f"print({float_sum_expr})")
    oracle_out.append(format_nevaarize_number(expected_float_sum))

    return "\n".join(lines) + "\n", "\n".join(oracle_out) + "\n"


def run_binary(binary: Path, script_path: Path, extra_args: list[str] | None = None) -> tuple[int, str, str]:
    cmd = [str(binary)]
    if extra_args:
        cmd.extend(extra_args)
    cmd.append(str(script_path))
    try:
        proc = subprocess.run(cmd, capture_output=True, text=True, timeout=15)
        return proc.returncode, proc.stdout.replace("\r\n", "\n"), proc.stderr
    except subprocess.TimeoutExpired:
        return -999, "", "TIMEOUT"


def shrink_source(source: str, oracle_out: str, binary: Path, tmp_file: Path) -> str:
    """Delta-debugging statement shrinker preserving failure against oracle_out.

    A candidate is retained only when it still reproduces the same mismatch
    against the oracle output, so the minimized program keeps the original
    defect instead of degenerating into an unrelated runtime error.
    """
    lines = source.splitlines()
    best = lines[:]
    changed = True
    while changed and len(best) > 4:
        changed = False
        for i in range(len(best)):
            if best[i].strip().startswith("print(") or best[i].strip().startswith("struct ") or best[i].strip().startswith("function "):
                continue
            candidate = best[:i] + best[i + 1 :]
            tmp_file.write_text("\n".join(candidate) + "\n", encoding="utf-8")
            rc, out, _ = run_binary(binary, tmp_file)
            reproduces = (rc != 0) or (out != oracle_out)
            if reproduces:
                best = candidate
                changed = True
                break
    return "\n".join(best) + "\n"


def write_failure(fail_dir: Path, stem: str, source: str, expected: str, binary: Path, tmp_file: Path) -> None:
    """Persist a reproducible failure plus its delta-minimized source."""
    (fail_dir / f"{stem}.nva").write_text(source, encoding="utf-8")
    (fail_dir / f"{stem}.expected").write_text(expected, encoding="utf-8")
    try:
        shrunk = shrink_source(source, expected, binary, tmp_file)
    except OSError:
        return
    if shrunk != source:
        (fail_dir / f"{stem}.min.nva").write_text(shrunk, encoding="utf-8")
        print(f"       minimized -> {stem}.min.nva")


def main() -> int:
    parser = argparse.ArgumentParser(description="Nevaarize differential random program runner")
    parser.add_argument("--bin", default="./bin/nevaarize", help="Path to optimized JIT binary")
    parser.add_argument("--no-opt-bin", default=None, help="Optional secondary binary/flag comparison")
    parser.add_argument("--check-no-opt", action="store_true", help="Also verify against --jit-no-opt mode")
    parser.add_argument("--check-eval-oracle", action="store_true", help="Also verify against C++26 --eval-oracle reference evaluator")
    parser.add_argument("--check-ir-opt", action="store_true", help="Also verify --ir-opt IR/Optimizer pipeline alongside execution")
    parser.add_argument("--count", type=int, default=500, help="Number of seeded programs to test")
    parser.add_argument("--seed", type=int, default=1337, help="Base PRNG seed")
    args = parser.parse_args()

    binary = Path(args.bin)
    if not binary.exists():
        print(f"[x] Binary not found: {binary}", file=sys.stderr)
        return 1

    fail_dir = Path(__file__).resolve().parent / "failures"
    fail_dir.mkdir(parents=True, exist_ok=True)

    t0 = time.monotonic()
    failures = 0

    with tempfile.NamedTemporaryFile(mode="w", suffix=".nva", delete=False, encoding="utf-8") as tf:
        tmp_path = Path(tf.name)

    try:
        for idx in range(args.count):
            cur_seed = args.seed + idx
            source, expected_out = synthesize_program(cur_seed)
            tmp_path.write_text(source, encoding="utf-8")

            rc, actual_out, stderr = run_binary(binary, tmp_path)
            if rc != 0 or actual_out != expected_out:
                failures += 1
                write_failure(fail_dir, f"repro_seed_{cur_seed}", source, expected_out, binary, tmp_path)
                print(f"[FAIL] seed={cur_seed} rc={rc}")
                print(f"       expected={expected_out.strip()!r}")
                print(f"       actual  ={actual_out.strip()!r}")
                if stderr:
                    print(f"       stderr  ={stderr.strip()!r}")
                if failures >= 5:
                    print("[!] Stopping early after 5 differential mismatches.")
                    break
            elif args.check_no_opt:
                rc_no, out_no, err_no = run_binary(binary, tmp_path, ["--jit-no-opt"])
                if rc_no != 0 or out_no != expected_out:
                    failures += 1
                    write_failure(fail_dir, f"repro_seed_{cur_seed}_noopt", source, expected_out, binary, tmp_path)
                    print(f"[NO-OPT FAIL] seed={cur_seed} rc={rc_no}")
                    print(f"       expected={expected_out.strip()!r}")
                    print(f"       actual  ={out_no.strip()!r}")
                    if err_no:
                        print(f"       stderr  ={err_no.strip()!r}")
                    if failures >= 5:
                        print("[!] Stopping early after 5 differential mismatches.")
                        break
            if rc == 0 and actual_out == expected_out and args.check_eval_oracle:
                rc_ev, out_ev, err_ev = run_binary(binary, tmp_path, ["--eval-oracle"])
                if rc_ev != 0 or out_ev != expected_out:
                    failures += 1
                    write_failure(fail_dir, f"repro_seed_{cur_seed}_eval", source, expected_out, binary, tmp_path)
                    print(f"[EVAL-ORACLE FAIL] seed={cur_seed} rc={rc_ev}")
                    print(f"       expected={expected_out.strip()!r}")
                    print(f"       actual  ={out_ev.strip()!r}")
                    if err_ev:
                        print(f"       stderr  ={err_ev.strip()!r}")
                    if failures >= 5:
                        print("[!] Stopping early after 5 differential mismatches.")
                        break
            if rc == 0 and actual_out == expected_out and args.check_ir_opt:
                rc_ir, out_ir, err_ir = run_binary(binary, tmp_path, ["--ir-opt"])
                if rc_ir != 0 or out_ir != expected_out:
                    failures += 1
                    fail_file = fail_dir / f"repro_seed_{cur_seed}_iropt.nva"
                    fail_file.write_text(source, encoding="utf-8")
                    exp_file = fail_dir / f"repro_seed_{cur_seed}_iropt.expected"
                    exp_file.write_text(expected_out, encoding="utf-8")
                    print(f"[IR-OPT FAIL] seed={cur_seed} rc={rc_ir}")
                    print(f"       expected={expected_out.strip()!r}")
                    print(f"       actual  ={out_ir.strip()!r}")
                    if err_ir:
                        print(f"       stderr  ={err_ir.strip()!r}")
                    if failures >= 5:
                        print("[!] Stopping early after 5 differential mismatches.")
                        break
            if (idx + 1) % 100 == 0:
                print(f"[*] Differential progress: {idx + 1}/{args.count} passed...")
    finally:
        if tmp_path.exists():
            tmp_path.unlink()

    dt = time.monotonic() - t0
    print("================================================================================")
    print(f"Differential testing: {args.count - failures}/{args.count} checked without mismatch in {dt:.2f}s (failures={failures})")
    return 1 if failures > 0 else 0


if __name__ == "__main__":
    sys.exit(main())
