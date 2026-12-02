#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 Arnis Lektauers
#
# Created by Arnis Lektauers on 02.12.2026
#
"""Fail unless the working tree's changes to C++ / Slang files touch comments only.

Each changed file is compared with its version at a git revision (HEAD by default) after
removing comments and collapsing whitespace, so an edit that trims comments passes and
one that changes a single token fails.

    tools/check_comment_only_diff.py [--rev REV] [paths...]
"""

import argparse
import re
import subprocess
import sys

EXTENSIONS = (".h", ".hpp", ".cpp", ".inl", ".mm", ".slang", ".c")


def is_digit_separator(text: str, i: int) -> bool:
    """A quote inside a number (300'000, 0xFF'FF), not a char literal's (U'A', u8'x')."""
    if not (0 < i < len(text) - 1 and text[i + 1].isalnum()):
        return False
    j = i
    while j > 0 and (text[j - 1].isalnum() or text[j - 1] in "_'"):
        j -= 1
    return j < i and text[j].isdigit()


def strip_comments(text: str) -> str:
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if text.startswith("//", i):
            j = text.find("\n", i)
            i = n if j < 0 else j
            out.append(" ")
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            i = n if j < 0 else j + 2
            out.append(" ")
        elif c == 'R' and text.startswith('R"', i) and (i == 0 or not (text[i - 1].isalnum() or text[i - 1] == '_')):
            m = re.match(r'R"([^(\s]*)\(', text[i:])
            if not m:
                out.append(c)
                i += 1
                continue
            end = text.find(")" + m.group(1) + '"', i)
            end = n if end < 0 else end + len(m.group(1)) + 2
            out.append(text[i:end])
            i = end
        elif c == "'" and is_digit_separator(text, i):
            out.append(c)
            i += 1
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            out.append(text[i:j + 1])
            i = j + 1
        else:
            out.append(c)
            i += 1
    return " ".join("".join(out).split())


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--rev", default="HEAD")
    parser.add_argument("paths", nargs="*")
    args = parser.parse_args()

    changed = subprocess.run(["git", "diff", "--name-only", args.rev, "--", *args.paths],
                             check=True, capture_output=True, text=True).stdout.split()
    failures = 0
    checked = 0
    for path in changed:
        if not path.endswith(EXTENSIONS):
            continue
        old = subprocess.run(["git", "show", f"{args.rev}:{path}"], capture_output=True, text=True)
        if old.returncode != 0:
            print(f"NEW   {path}")
            continue
        try:
            with open(path, encoding="utf-8") as f:
                new = f.read()
        except FileNotFoundError:
            print(f"GONE  {path}")
            failures += 1
            continue
        checked += 1
        a, b = strip_comments(old.stdout), strip_comments(new)
        if a != b:
            k = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
            print(f"CODE  {path}\n  old: ...{a[max(0, k - 60):k + 60]}\n  new: ...{b[max(0, k - 60):k + 60]}")
            failures += 1
        else:
            print(f"ok    {path}")
    print(f"{checked} file(s) checked, {failures} with code changes")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
