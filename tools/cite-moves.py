#!/usr/bin/env python3
# Copyright 2026, rations.
# Distributed under the terms of the MIT License.
"""Find the citations of a branch-pinned clone that a pin move breaks.

  python3 -I tools/cite-moves.py CLONE OLD NEW FILE... [--apply] [--all] [--clone-name NAME]
      [--means NAME=PATH]...

For every `path:line` or `path:first-last` in FILE... that names a file changed between the
commits OLD and NEW of the git clone CLONE, it prints where the cited lines are at NEW:
  moved     the lines are unchanged and now start elsewhere
  CHANGED   a cited line was changed or deleted: read it again by hand
  same      unchanged and in the same place (only with --all)
A citation may give the file by its path, by a path tail, or by its bare name after an earlier
full path in the same FILE; a bare `:line` after a file in the same paragraph counts as that
file's. A name that only matches several files, or a path prefixed with another clone's name,
is reported as AMBIGUOUS or skipped; --means NAME=PATH (repeatable) says which file a bare
NAME means where no full path came before it. --apply rewrites the "moved" citations in place; the
CHANGED ones are left for a person (AGENTS.md section 1).
"""
import os
import re
import subprocess
import sys

TOKEN = re.compile(r"(?<![\w.+/-])((?:[\w.+-]+/)*)([\w+-]+\.(?:cpp|c|h|S|rst|md|jam|rdef|py|sh))"
                   r"(?::(\d+)(?:[-–](\d+))?)?")
BARE = re.compile(r"(?<![\w.:/])`?:(\d+)(?:[-–](\d+))?")


def git(clone, *args):
	return subprocess.run(["git", "-C", clone, *args], check=True, capture_output=True,
		text=True).stdout


def hunks(clone, old, new, path):
	"""(old_start, old_count, new_start, new_count) of each change to path."""
	out = []
	for line in git(clone, "diff", "-U0", old, new, "--", path).splitlines():
		m = re.match(r"@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@", line)
		if m:
			out.append((int(m[1]), int(m[2] or 1), int(m[3]), int(m[4] or 1)))
	return out


def map_line(hs, line):
	"""The line at NEW, or None when the line itself was changed."""
	shift = 0
	for os_, oc, ns, nc in hs:
		if oc == 0:
			# pure insertion after old line os_
			if os_ < line:
				shift += nc
			continue
		if os_ <= line < os_ + oc:
			return None
		if os_ + oc <= line:
			shift += nc - oc
	return line + shift


def main(argv):
	apply = "--apply" in argv
	show_all = "--all" in argv
	name = "renkuos-source"
	if "--clone-name" in argv:
		name = argv[argv.index("--clone-name") + 1]
	means = dict(argv[i + 1].split("=", 1) for i, a in enumerate(argv) if a == "--means")
	args = [a for i, a in enumerate(argv) if not a.startswith("--")
		and (i == 0 or argv[i - 1] not in ("--clone-name", "--means"))]
	clone, old, new, files = args[0], args[1], args[2], args[3:]
	changed = git(clone, "diff", "--name-only", old, new).split()
	tree = git(clone, "ls-tree", "-r", "--name-only", new).split()
	by_base = {}
	for p in tree:
		by_base.setdefault(os.path.basename(p), []).append(p)
	cache = {}
	counts = {"moved": 0, "CHANGED": 0, "AMBIGUOUS": 0, "same": 0}

	def resolve(prefix, base, last_full):
		"""The clone path a token names, '' when it names something else."""
		if prefix:
			p = prefix + base
			if p.startswith(name + "/"):
				p = p[len(name) + 1:]
			elif "/" in prefix and p not in tree:
				matches = [t for t in tree if t.endswith("/" + p)]
				return matches[0] if len(matches) == 1 else ""
			return p if p in tree else ""
		if base in last_full:
			return last_full[base]
		if base in means:
			return means[base]
		cands = by_base.get(base, [])
		if len(cands) == 1:
			return cands[0]
		return "?" + base if any(c in changed for c in cands) else ""

	def check(path, first, last):
		if path not in cache:
			cache[path] = hunks(clone, old, new, path)
		hs = cache[path]
		a = map_line(hs, first)
		b = map_line(hs, last) if last else None
		inner = [map_line(hs, l) for l in range(first, (last or first) + 1)]
		if a is None or None in inner or (last and b is None):
			return "CHANGED", None
		if (b if last else a) - a != (last or first) - first:
			return "CHANGED", None
		return ("same" if a == first else "moved"), (a, b)

	status = 0
	for f in files:
		with open(f, encoding="utf-8") as fh:
			lines = fh.read().split("\n")
		last_full = {}
		current = ""
		out_lines = []
		for no, text in enumerate(lines, 1):
			if not text.strip():
				current = ""
			edits = []
			spans = []
			for m in TOKEN.finditer(text):
				prefix, base = m[1], m[2]
				path = resolve(prefix, base, last_full)
				if prefix:
					last_full[base] = path
				current = path
				spans.append((m.start(), m.end()))
				if m[3] and path:
					edits.append((m.start(3), m.end(4) if m[4] else m.end(3), path,
						int(m[3]), int(m[4]) if m[4] else None))
			for m in BARE.finditer(text):
				if any(s <= m.start() < e for s, e in spans) or not current:
					continue
				edits.append((m.start(1), m.end(2) if m[2] else m.end(1), current,
					int(m[1]), int(m[2]) if m[2] else None))
			new_text = text
			for s, e, path, first, last in sorted(edits, reverse=True):
				cited = f"{first}-{last}" if last else f"{first}"
				if path.startswith("?"):
					counts["AMBIGUOUS"] += 1
					print(f"{f}:{no}: AMBIGUOUS {path[1:]}:{cited} (a name several files share)")
					continue
				if path not in changed:
					continue
				kind, where = check(path, first, last)
				counts[kind] += 1
				if kind == "CHANGED":
					print(f"{f}:{no}: CHANGED {path}:{cited}")
					status = 1
				elif kind == "moved" or show_all:
					now = f"{where[0]}-{where[1]}" if last else f"{where[0]}"
					print(f"{f}:{no}: {kind} {path}:{cited} -> {now}")
					if apply and kind == "moved":
						new_text = new_text[:s] + now.replace("-", text[s:e][len(str(first))]
							if last else "-") + new_text[e:]
			out_lines.append(new_text)
		if apply:
			with open(f, "w", encoding="utf-8") as fh:
				fh.write("\n".join(out_lines))
	print(", ".join(f"{k} {v}" for k, v in counts.items()), file=sys.stderr)
	return status


if __name__ == "__main__":
	sys.exit(main(sys.argv[1:]))
