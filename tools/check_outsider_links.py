#!/usr/bin/python3
"""Outsider-link check of Molt: every relative link in the documents resolves
and every `https://github.com/edgeweave-labs/...` link answers 200, so the
main line keeps no link to a repository that is not public. Needs the network;
`--offline` skips that part.
"""
import argparse
import re
import sys
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SKIP_DIRS = {"build", "build-host", "out", ".git", "__pycache__", "node_modules"}
ABS = re.compile(r"https://github\.com/edgeweave-labs/[A-Za-z0-9_.-]+(?:\.git|/[^)\s\"']*)?")
FENCE = re.compile(r"^\s*(```|~~~)")


def doc_files():
    for base in (".", "tests", "examples", "scripts"):
        d = ROOT / base
        if d.is_dir():
            yield from sorted(d.rglob("*.md"))


def anchor_ok(path, frag):
    text = path.read_text(encoding="utf-8")
    heads = set()
    for line in text.splitlines():
        m = re.match(r"#{1,6}\s+(.*)", line)
        if m:
            heads.add(re.sub(r"[^a-z0-9\s-]", "", re.sub(r"[`*_]", "", m.group(1).strip().lower())))
            heads.add(heads and list(heads)[-1].replace(" ", "-"))
    slug = re.sub(r"[^a-z0-9\s-]", "", frag.lower()).replace(" ", "-")
    return slug in heads


def relative_problems():
    out = []
    for p in doc_files():
        rel = p.relative_to(ROOT)
        if any(part in SKIP_DIRS for part in rel.parts):
            continue
        fence = False
        for n, line in enumerate(p.read_text(encoding="utf-8").splitlines(), 1):
            if FENCE.match(line):
                fence = not fence
                continue
            if fence:
                continue
            for m in re.finditer(r"\[[^\]]*\]\(([^)\s]+)\)", line):
                target = m.group(1)
                if re.match(r"https?://|mailto:|#", target):
                    continue
                path, _, frag = target.partition("#")
                t = (p.parent / path).resolve() if path else p
                if not str(t).startswith(str(ROOT)):
                    out.append("%s:%d: escapes the repository: %s" % (rel, n, target))
                elif not t.is_file():
                    out.append("%s:%d: no such file: %s" % (rel, n, target))
                elif frag and not anchor_ok(t, frag):
                    out.append("%s:%d: no such section: %s" % (rel, n, target))
    return out


def absolute_link_problems(timeout=20):
    urls = {}
    for p in doc_files():
        rel = p.relative_to(ROOT)
        if any(part in SKIP_DIRS for part in rel.parts):
            continue
        fence = False
        for n, line in enumerate(p.read_text(encoding="utf-8").splitlines(), 1):
            if FENCE.match(line):
                fence = not fence
                continue
            if fence:
                continue
            for m in ABS.finditer(re.sub(r"`[^`\n]*`", "", line)):
                urls.setdefault(m.group(0), []).append("%s:%d" % (rel, n))
    out = []
    for url, places in sorted(urls.items()):
        try:
            req = urllib.request.Request(url, headers={"User-Agent": "edgeweave-outsider-check"})
            with urllib.request.urlopen(req, timeout=timeout) as r:
                if r.status != 200:
                    out.append("%s: HTTP %s (%s)" % (url, r.status, ", ".join(places[:3])))
        except Exception as e:  # noqa: BLE001 - a dead link is the finding
            out.append("%s: %s (%s)" % (url, e, ", ".join(places[:3])))
    return out


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--offline", action="store_true", help="skip the network part (absolute links)")
    a = p.parse_args()
    problems = relative_problems()
    if not a.offline:
        problems += absolute_link_problems()
    for x in problems:
        print(x)
    if problems:
        print("check-outsider-links: %d problem(s)" % len(problems))
        return 1
    print("check-outsider-links: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
