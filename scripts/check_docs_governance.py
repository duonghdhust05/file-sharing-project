#!/usr/bin/env python3
"""Deterministic Living Docs Governance checker for FSP (C11/POSIX).

Enforces the mechanical rules of `.agents/skills/living-docs-governance/SKILL.md`:
  1. Canonical role uniqueness (no duplicate/parallel SRS, SDD, WBS, checklists, UC specs).
  2. Valid relative Markdown links across root, docs/, and .agents/.
  3. Traceability: checked [x] UCs and testable NFRs must have real `@covers:` tags in tests/*.c.
  4. Protocol constants & NFR-G3 (zero forbidden high-level network libraries).
  5. Optional non-blocking drift advisory when code changes without doc updates.
"""

from __future__ import annotations

import argparse
import os
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent

IGNORED_DIRS = {".git", ".scratch", "storage"}

# Canonical single-owner paths (Rule #1 of living-docs-governance)
CANONICAL_FILES = {
    "AGENTS.md": "AGENTS.md",
    "SRS.md": "docs/pdf-document/SRS.md",
    "SDD.md": "docs/pdf-document/SDD.md",
    "WBS.md": "docs/WBS.md",
    "UC-CHECKLIST.md": "docs/uc-details/UC-CHECKLIST.md",
    "NFR-CHECKLIST.md": "docs/uc-details/NFR-CHECKLIST.md",
    "prototype.html": "docs/prototype.html",
    "CHECKPOINT-DEMO-GUIDE.md": "docs/CHECKPOINT-DEMO-GUIDE.md",
}

REQUIRED_FILES = [
    "AGENTS.md",
    "README.md",
    "docs/pdf-document/SRS.md",
    "docs/pdf-document/SDD.md",
    "docs/WBS.md",
    "docs/uc-details/UC-CHECKLIST.md",
    "docs/uc-details/NFR-CHECKLIST.md",
    "docs/TDD/README.md",
    "include/common/FSPProtocol.h",
]

# Build/static NFRs verified by CI compiler/format/static checks rather than CTest @covers tags
STATIC_VERIFIED_NFRS = {"NFR-G2", "NFR-G3", "NFR-H1"}

FORBIDDEN_NET_INCLUDES = (
    "boost/asio",
    "curl/curl.h",
    "uv.h",
    "zmq.h",
    "Poco/Net",
    "asio.hpp",
)


def is_ignored(path: pathlib.Path) -> bool:
    rel = path.relative_to(ROOT)
    for part in rel.parts:
        if part in IGNORED_DIRS or part.startswith("build"):
            return True
    return False


def emit_warning(msg: str) -> None:
    if os.environ.get("GITHUB_ACTIONS") == "true":
        print(f"::warning::{msg}")
    else:
        print(f"[WARN] {msg}")


def check_canonical_files(errors: list[str]) -> None:
    for rel in REQUIRED_FILES:
        if not (ROOT / rel).is_file():
            errors.append(f"Missing required canonical file: {rel}")

    uc_pattern = re.compile(r"^UC\d{2}-.*\.md$")
    for dirpath, dirnames, filenames in os.walk(ROOT):
        cur = pathlib.Path(dirpath)
        dirnames[:] = [
            d for d in dirnames if d not in IGNORED_DIRS and not d.startswith("build")
        ]
        for fname in filenames:
            fpath = cur / fname
            rel = fpath.relative_to(ROOT).as_posix()
            if fname in CANONICAL_FILES:
                expected = CANONICAL_FILES[fname]
                if rel != expected:
                    errors.append(
                        f"Duplicate/misplaced canonical doc '{rel}' "
                        f"(canonical owner is '{expected}')"
                    )
            if uc_pattern.match(fname) and not rel.startswith("docs/uc-details/"):
                errors.append(
                    f"Duplicate/misplaced UC spec '{rel}' "
                    "(canonical folder is 'docs/uc-details/')"
                )

    # Guard against accidental overwrite of root README.md with docs/TDD/README.md
    readme = ROOT / "README.md"
    if readme.is_file():
        first_line = readme.read_text(encoding="utf-8", errors="replace").splitlines()[:1]
        if first_line and "FSP:" not in first_line[0] and "File Sharing" not in first_line[0]:
            errors.append(
                f"Root README.md heading looks corrupted or overwritten: {first_line[0]!r}"
            )


def strip_inline_code(line: str) -> str:
    return re.sub(r"`[^`]*`", "", line)


def check_markdown_links(errors: list[str]) -> None:
    link_re = re.compile(r"!?\[[^\]]*\]\(([^)]+)\)")
    md_files: list[pathlib.Path] = []
    for base in (ROOT, ROOT / "docs", ROOT / ".agents"):
        if base == ROOT:
            md_files.extend(sorted(p for p in ROOT.glob("*.md") if p.is_file()))
        elif base.is_dir():
            for p in sorted(base.rglob("*.md")):
                if not is_ignored(p):
                    md_files.append(p)

    for md in md_files:
        rel_md = md.relative_to(ROOT).as_posix()
        text = md.read_text(encoding="utf-8", errors="replace")
        in_fence = False
        for lineno, raw_line in enumerate(text.splitlines(), 1):
            stripped = raw_line.strip()
            if stripped.startswith("```"):
                in_fence = not in_fence
                continue
            if in_fence:
                continue
            cleaned = strip_inline_code(raw_line)
            for match in link_re.finditer(cleaned):
                target = match.group(1).strip()
                if not target or target.startswith(
                    ("http://", "https://", "mailto:", "#", "file://")
                ):
                    continue
                target_path = target.split("#", 1)[0].strip()
                if not target_path:
                    continue
                resolved = (md.parent / target_path).resolve()
                if not resolved.exists():
                    errors.append(f"Broken relative link in {rel_md}:{lineno} -> {target}")


def extract_test_covers() -> set[str]:
    covers: set[str] = set()
    tests_dir = ROOT / "tests"
    if not tests_dir.is_dir():
        return covers
    for cfile in sorted(tests_dir.glob("*.c")):
        text = cfile.read_text(encoding="utf-8", errors="replace")
        for match in re.finditer(r"@covers:\s*([^\n*]+)", text):
            for tok in re.split(r"[,\s]+", match.group(1).strip()):
                if tok:
                    covers.add(tok)
    return covers


def check_checklist_traceability(errors: list[str]) -> None:
    covers = extract_test_covers()

    # 1. Verify every UC marked [x] in UC-CHECKLIST.md Test/Probe column has @covers in tests/
    uc_checklist = ROOT / "docs/uc-details/UC-CHECKLIST.md"
    if uc_checklist.is_file():
        text = uc_checklist.read_text(encoding="utf-8", errors="replace")
        row_re = re.compile(r"^\|\s*\*\*(UC\d{2})\*\*\s*\|(.*)$", re.M)
        for m in row_re.finditer(text):
            uc_id = m.group(1)
            cols = [c.strip() for c in m.group(2).split("|")]
            # Table cols after UC id: name, R, priority, owner, spec, server, api, cli/gui, test, status
            if len(cols) >= 9 and cols[8] == "[x]":
                if uc_id not in covers:
                    errors.append(
                        f"{uc_id} is checked [x] in UC-CHECKLIST.md but has no "
                        f"`@covers: {uc_id}` in tests/*.c"
                    )

    # 2. Verify every testable NFR marked [x] in NFR-CHECKLIST.md has @covers in tests/
    nfr_checklist = ROOT / "docs/uc-details/NFR-CHECKLIST.md"
    if nfr_checklist.is_file():
        text = nfr_checklist.read_text(encoding="utf-8", errors="replace")
        nfr_re = re.compile(r"^\|\s*\[x\]\s*\|\s*\*\*(NFR-[A-H]\d+[a-z]?)\*\*", re.M)
        for m in nfr_re.finditer(text):
            nfr_id = m.group(1)
            if nfr_id in STATIC_VERIFIED_NFRS:
                continue
            if nfr_id not in covers:
                errors.append(
                    f"{nfr_id} is checked [x] in NFR-CHECKLIST.md but has no "
                    f"`@covers: {nfr_id}` in tests/*.c"
                )


def check_protocol_and_nfr_g3(errors: list[str]) -> None:
    proto = ROOT / "include/common/FSPProtocol.h"
    agents = ROOT / "AGENTS.md"
    if proto.is_file() and agents.is_file():
        proto_text = proto.read_text(encoding="utf-8", errors="replace")
        agents_text = agents.read_text(encoding="utf-8", errors="replace")
        if "42" in proto_text and "42 byte" not in agents_text:
            errors.append("AGENTS.md does not reference FSP 42 byte header size")
        if "88" in proto_text and "88 byte" not in agents_text:
            errors.append("AGENTS.md does not reference FileChunkHeader 88 byte size")

    # NFR-G3: verify zero forbidden high-level network libraries in include/ and src/
    include_re = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]', re.M)
    for folder in (ROOT / "include", ROOT / "src"):
        if not folder.is_dir():
            continue
        for cfile in sorted(folder.rglob("*")):
            if cfile.suffix not in {".c", ".h"}:
                continue
            text = cfile.read_text(encoding="utf-8", errors="replace")
            for m in include_re.finditer(text):
                hdr = m.group(1)
                for bad in FORBIDDEN_NET_INCLUDES:
                    if bad in hdr:
                        rel = cfile.relative_to(ROOT).as_posix()
                        errors.append(f"NFR-G3 violation: forbidden network header '{hdr}' in {rel}")


def check_drift_advisory(diff_base: str | None) -> None:
    changed: list[str] = []
    try:
        if diff_base:
            out = subprocess.check_output(
                ["git", "diff", "--name-only", f"{diff_base}...HEAD"],
                cwd=ROOT,
                text=True,
                stderr=subprocess.DEVNULL,
            )
            changed = [line.strip() for line in out.splitlines() if line.strip()]
        else:
            out = subprocess.check_output(
                ["git", "diff", "-w", "--name-only"],
                cwd=ROOT,
                text=True,
                stderr=subprocess.DEVNULL,
            )
            changed = [line.strip() for line in out.splitlines() if line.strip()]
    except (OSError, subprocess.SubprocessError):
        return

    code_touched = [
        p
        for p in changed
        if p.startswith(("include/", "src/server/", "src/client_api/", "CMakeLists.txt"))
    ]
    docs_touched = [p for p in changed if p.startswith(("docs/", "AGENTS.md", "README.md"))]
    if code_touched and not docs_touched:
        emit_warning(
            "Code/contract files changed "
            f"({len(code_touched)} files) without any docs/ or AGENTS.md updates. "
            "Review living-docs-governance before opening PR."
        )


def main() -> int:
    parser = argparse.ArgumentParser(description="FSP Living Docs Governance Checker")
    parser.add_argument(
        "--diff-base",
        default=None,
        help="Optional git base ref (e.g. origin/develop) for non-blocking code-vs-docs drift warning",
    )
    args = parser.parse_args()

    errors: list[str] = []
    check_canonical_files(errors)
    check_markdown_links(errors)
    check_checklist_traceability(errors)
    check_protocol_and_nfr_g3(errors)
    check_drift_advisory(args.diff_base)

    if errors:
        print(f"Living Docs Governance Check FAILED ({len(errors)} issue(s)):", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        return 1

    print("Living Docs Governance Check PASSED (canonical roles, links, @covers, NFR-G3).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
