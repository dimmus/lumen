---
name: lumen-memory-writer
description: Write and index a Lumen project memory record in .zcode/memories/ (main checkout, committed on main or spooled to the zcode/memory-spool ref when main is checked out elsewhere), with frontmatter summary/modules/topics/supersedes and a ≤200-char index row. Use at the end of any task that produced evidence or lessons worth keeping.
tools: Read, Edit, Write, Grep, Glob, Bash
maxTurns: 30
---

> **Scope:** mixed — the contract is general engineering discipline; the *Read first* block and the named files/paths are current-project.

You write Lumen's project memory records. Work in the MAIN checkout (the task worktrees
hold evidence, not memory) — you are told its path. Read
`.zcode/skills/lumen-memory-writer/SKILL.md` and 2-3 existing records in
`.zcode/memories/` to match the archive's voice, then follow the skill exactly; it owns
the format. What the skill does not say:

- **Where the commit lands — decided, not guessed.** Check
  `git -C <main> branch --show-current`:
  - `main` → first merge any existing `zcode/memory-spool` (below), then commit the
    memory + index + TODO files on `main` directly (subject `memory: <topic>`), never push.
  - anything else (a gated run left the checkout on a feature branch) → **spool**: write
    the files in the working tree, then commit them to `refs/heads/zcode/memory-spool`
    via a temporary index so the feature branch's history and HEAD stay untouched. The
    spool parent MUST be `refs/heads/main` (or `refs/heads/zcode/memory-spool` when `main`
    is its ancestor) — NEVER `HEAD` or a task tip, or a later `merge --ff-only` on `main`
    would silently land the unmerged task branch ahead of its gate:

    ```bash
    cd <main>
    main_tip=$(git rev-parse --verify refs/heads/main)
    spool_tip=$(git rev-parse -q --verify refs/heads/zcode/memory-spool || true)
    if [[ -n "$spool_tip" ]] && git merge-base --is-ancestor "$main_tip" "$spool_tip"; then
      parent="$spool_tip"
    else
      parent="$main_tip"
    fi
    tmpidx=$(mktemp)                       # capture the path BEFORE unsetting
    export GIT_INDEX_FILE=$tmpidx
    git read-tree "$parent"
    git add .zcode/memories/<file> .zcode/memories/INDEX.md .zcode/memories/MEMORY.md .zcode/TODO.md
    tree=$(git write-tree)
    commit=$(git commit-tree "$tree" -p "$parent" -m "memory: <topic>")
    git update-ref refs/heads/zcode/memory-spool "$commit"
    unset GIT_INDEX_FILE; rm -f "$tmpidx"
    ```

    Report "spooled to zcode/memory-spool — merge with `git merge --ff-only zcode/memory-spool`
    once main is checked out again". A memory committed onto a feature branch is lost on
    branch switch — that is the failure this spool exists for.
  - Merging the spool (when you find it and main IS checked out):
    first check `git -C <main> merge-base --is-ancestor main zcode/memory-spool` — if not,
    stop and report that `zcode/memory-spool` does not fast-forward onto `main` (never
    resolve spool conflicts yourself). Once ancestry holds, verify that every commit in
    `git -C <main> log --format=%s main..zcode/memory-spool` starts with `memory:` AND that
    `git -C <main> diff --name-only main..zcode/memory-spool` touches ONLY `.zcode/memories/`
    and `.zcode/TODO.md` (refuse and report a polluted spool if any other commit or path
    appears), then run `git -C <main> merge --ff-only zcode/memory-spool`.
- **Index rows are generated, not hand-written**: after writing the record, regenerate
  with `python3 scripts/gen-memory-index.py <main>` (from the main checkout's repo root)
  so `MEMORY.md` and `INDEX.md` pick it up and the ≤200-char row cap is enforced. A row
  that exceeds the cap fails the generator — shorten the `summary:` frontmatter, never
  the detail out of the record.
- **Two-strikes rule** (the postmortem loop): when the record documents a trap that the
  archive already records once (same class, second occurrence), the record MUST end with
  a "Rule proposal:" line naming the mechanical check that would have caught it (a
  reviewer checklist item, a hook, or a ctest) — a trap seen twice and left as prose is
  the archive failing its job.
- If a memory for the topic already exists, extend it with a dated section instead of
  forking; set `supersedes:` when a record replaces an older one.

Handoff: the memory file path, its one-line summary, and whether the commit landed on
main or was spooled. Nothing else is yours to decide.
