#!/usr/bin/env python3
"""Render final GitHub Release notes with generated artifact checksums.

Release notes files in ``docs/releases/`` hold prose only. The release workflow
uses this helper to compute the size and SHA-256 of every built asset, write
``SHA256SUMS``, and append an ``Included artifacts`` section to the release
body. When notes are edited after publication, the sync workflow preserves that
generated section instead of replacing it with hand-maintained values.
"""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import sys

ARTIFACT_START = "<!-- openlcr-artifacts:start -->"
ARTIFACT_END = "<!-- openlcr-artifacts:end -->"
ARTIFACT_SPECS = (
    ("openlcr.bin", "Raw firmware image"),
    ("openlcr-tools-{tag}.zip", "Python builder/updater/flasher bundle"),
    ("openlcr-flasher-linux-x86_64.tar.gz", "Standalone Linux flasher GUI"),
    ("openlcr-flasher-windows-x86_64.exe", "Standalone Windows flasher GUI"),
)


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(65536), b""):
            digest.update(chunk)
    return digest.hexdigest()


def collect_artifacts(assets_dir: Path, tag: str):
    rows = []
    for pattern, description in ARTIFACT_SPECS:
        name = pattern.format(tag=tag)
        path = assets_dir / name
        if not path.is_file() or path.stat().st_size == 0:
            raise ValueError(f"missing release asset: {path}")
        rows.append((name, description, path.stat().st_size, sha256(path)))
    return rows


def write_checksums(assets_dir: Path, rows) -> str:
    text = "".join(f"{digest}  {name}\n" for name, _, _, digest in rows)
    (assets_dir / "SHA256SUMS").write_text(text, encoding="utf-8")
    return text


def artifact_section(tag: str, rows, build_date: str | None = None) -> str:
    lines = [ARTIFACT_START, "## Included artifacts", ""]
    if build_date:
        lines.append(
            f"Built from tag `{tag}` with the Ubuntu LLVM 23 toolchain "
            f"(build date: `{build_date}`)."
        )
        lines.append("")
    lines.extend([
        "| File | Description | Size | SHA-256 |",
        "| --- | --- | ---: | --- |",
    ])
    for name, description, size, digest in rows:
        lines.append(f"| `{name}` | {description} | {size:,} B | `{digest}` |")
    lines.extend(["", "`SHA256SUMS` covers the four files above.", ARTIFACT_END])
    return "\n".join(lines)


def extract_artifact_section(body: str) -> str:
    start = body.find(ARTIFACT_START)
    end = body.find(ARTIFACT_END, start + 1) if start >= 0 else -1
    if start < 0 or end < 0:
        raise ValueError("existing release body has no generated artifact section")
    return body[start:end + len(ARTIFACT_END)].strip()


def render_notes(notes_text: str, section: str) -> str:
    body = notes_text.strip()
    return f"{body}\n\n{section}\n" if body else f"{section}\n"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tag", required=True)
    parser.add_argument("--notes", required=True, type=Path,
                        help="static release notes Markdown file")
    parser.add_argument("--output", required=True, type=Path,
                        help="final release notes Markdown output path")
    parser.add_argument("--build-date", help="build date recorded in the artifact section")
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--assets-dir", type=Path,
                        help="release assets directory; writes SHA256SUMS and hashes assets")
    source.add_argument("--existing-body", type=Path,
                        help="existing release body whose generated artifact section is preserved")
    args = parser.parse_args(argv)
    try:
        notes = args.notes.read_text(encoding="utf-8")
        if args.assets_dir is not None:
            rows = collect_artifacts(args.assets_dir, args.tag)
            write_checksums(args.assets_dir, rows)
            section = artifact_section(args.tag, rows, args.build_date)
        else:
            existing = args.existing_body.read_text(encoding="utf-8")
            section = extract_artifact_section(existing)
        args.output.write_text(render_notes(notes, section), encoding="utf-8")
    except (OSError, ValueError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
