#!/usr/bin/env python3
"""Lines a sync with upstream lost (FORK.md, Procedures > Sync with upstream).

A resolved conflict compiles, and may still lack a line that one side moved
out of the hunk: the 0.5.12 sync lost the encoder's bitrate that way. For each
file that differs, this lists upstream's lines that the working tree no longer
has anywhere in that file, and the lines the fork had added before the sync
that it no longer has. Every one must be a replacement you meant.

    python3 scripts/fork/merge_losses.py <fork commit before the sync> [--upstream-ref upstream/dev]
"""
import argparse
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SKIP = ("third_party/", "FORK.md", "README.md", "AGENTS.md", "go.sum")


def git(*args):
    return subprocess.run(["git", *args], cwd=ROOT, check=True, capture_output=True, text=True).stdout


def lost(diff_args, sign):
    """Lines marked with sign in the diff that the file in the tree lacks."""
    for name in git("diff", "--name-only", *diff_args).splitlines():
        if name.startswith(SKIP) or name.endswith(".pb.go"):
            continue
        path = ROOT / name
        if not path.exists():
            print(f"== {name}: gone")
            continue
        have = {line.strip() for line in path.read_text(errors="replace").splitlines()}
        lines = [
            line[1:]
            for line in git("diff", "-U0", *diff_args, "--", name).splitlines()
            if line.startswith(sign) and not line.startswith(sign * 3)
        ]
        missing = [line for line in lines if len(line.strip()) > 2 and line.strip() not in have]
        if missing:
            print(f"== {name}")
            print("\n".join(f"   {line}" for line in missing))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("before", help="the fork's commit before the sync")
    parser.add_argument("--upstream-ref", default="upstream/dev")
    args = parser.parse_args()
    base = git("merge-base", args.before, args.upstream_ref).strip()
    print("# upstream's lines that the tree lacks")
    lost([args.upstream_ref], "-")
    print("\n# the fork's lines that the tree lacks")
    lost([base, args.before], "+")


if __name__ == "__main__":
    main()
