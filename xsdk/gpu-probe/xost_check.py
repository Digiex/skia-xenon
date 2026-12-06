#!/usr/bin/env python3
"""Runs each .spv in a folder through xost's compiler at xsdk's register split, as vulkan4xenon would on the console,
and prints which it takes and why it refuses the rest. Usage: xost_check.py <folder>."""
import collections
import os
import sys
from pathlib import Path

ROOT = Path.home() / "xsdk"
sys.path.insert(0, str(ROOT / "xenos-toolchain"))
import xsc.native as native  # noqa: E402
from xasm.program import XSDK_REGISTERS  # noqa: E402

ok, refused = 0, collections.Counter()
for spv in sorted(Path(sys.argv[1]).glob("*.spv")):
    try:
        native.compile_spirv(spv.read_bytes(), XSDK_REGISTERS.pixel, XSDK_REGISTERS.vertex, optimize=True)
        ok += 1
        print(f"{spv.name}: ok")
    except native.CompileError as error:
        reason = f"{native.STATUS_NAMES[error.status]}: {error}"
        refused[reason.split(' at ')[0][:160]] += 1
        print(f"{spv.name}: REFUSED {reason}")
print(f"\n{ok} compiled, {sum(refused.values())} refused")
for reason, n in refused.most_common():
    print(f"  {n:3}  {reason}")
