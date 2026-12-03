#!/bin/sh
# Claude Code SessionStart hook: the rules that matter most, and where things stand.
cd "${CLAUDE_PROJECT_DIR:-.}" || exit 0
cat <<'EOF'
AGENTS.md is binding. In short:
- Research, never guess: every fact cited as path:line in a reference clone, unknowns flagged.
- Reference sources live in REFS_DIR (tools/local.conf), pinned in docs/SOURCES.md; read the
  local clones, never edit them; tools/fetch-refs.sh clones what is missing.
- Fresh design: no earlier port's code. Reused code keeps its licence and authors.
- Nothing from your machine in a tracked file (tools/check.sh). Agents never push.
- Never report a test as passing without running it. Touch only the RenkuOS disk.
EOF
if [ -f tools/local.conf ]; then
	echo "tools/local.conf: present"
else
	echo "tools/local.conf: MISSING - ask the user for the ssh hosts and write it from tools/local.conf.example"
fi
[ -f tools/private-words ] || echo "tools/private-words: missing - ask the user for the words tools/check.sh must catch"
echo "Plan: docs/PLAN.md. Branch: $(git branch --show-current 2>/dev/null); last commit: $(git log -1 --format='%h %s' 2>/dev/null)"
