#!/usr/bin/env python3
"""Run the production attachment-clear code against a recording Gallium context."""
import os
from pathlib import Path
import subprocess
import tempfile

tests = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory() as scratch:
    executable = Path(scratch) / "clear-plan"
    subprocess.run([os.getenv("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-I", str(tests.parent / "air"),
                    str(tests / "air-clear-plan.c"), "-o", str(executable)], check=True)
    subprocess.run([executable], check=True)
