#!/usr/bin/env python3
"""Write a checksum manifest into the generated AVOPS2 GitHub Pages artifact."""
from __future__ import annotations
import argparse
import hashlib
import json
import os
import re
import sys
from datetime import datetime, timezone
from pathlib import Path
from tempfile import TemporaryDirectory

MANIFEST_NAME = "avops2-pages-build.json"
TRACKED_SUFFIXES = {".html", ".css", ".js", ".xml", ".txt", ".json", ".svg", ".png", ".jpg", ".jpeg", ".webp", ".gif", ".ico", ".avif", ".woff", ".woff2", ".ttf", ".otf", ".webmanifest"}
REQUIRED_FILES = {"index.html", "downloads.html", "sitemap.xml", "robots.txt"}


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def build_manifest(site: Path, commit: str, repository: str, workflow_run_id: str = "") -> dict:
    site = site.resolve()
    if not site.is_dir():
        raise ValueError(f"Generated site directory does not exist: {site}")
    if not re.fullmatch(r"[0-9a-fA-F]{40}", commit):
        raise ValueError("Source commit must be a full 40-character Git SHA.")
    missing = sorted(name for name in REQUIRED_FILES if not (site / name).is_file())
    if missing:
        raise ValueError("Generated site is missing required files: " + ", ".join(missing))
    games = site / "games"
    if not games.is_dir() or not any(games.rglob("*.html")):
        raise ValueError("Generated site does not contain any games/*.html reports.")

    files = []
    for path in sorted(site.rglob("*"), key=lambda item: item.as_posix().casefold()):
        if not path.is_file() or path.name == MANIFEST_NAME:
            continue
        if path.suffix.casefold() not in TRACKED_SUFFIXES:
            continue
        relative = path.relative_to(site).as_posix()
        if relative.startswith("../") or "\\" in relative:
            raise ValueError(f"Unsafe generated site path: {relative}")
        files.append({
            "path": relative,
            "sha256": sha256_file(path),
            "size_bytes": path.stat().st_size,
        })
    indexed = {item["path"] for item in files}
    missing = sorted(REQUIRED_FILES - indexed)
    if missing:
        raise ValueError("Required files were not included in manifest: " + ", ".join(missing))
    return {
        "schema_version": 1,
        "repository": repository,
        "source_commit": commit.lower(),
        "workflow_run_id": str(workflow_run_id),
        "generated_at": datetime.now(timezone.utc).replace(microsecond=0).isoformat().replace("+00:00", "Z"),
        "file_count": len(files),
        "files": files,
    }


def write_manifest(site: Path, manifest: dict) -> Path:
    target = site / MANIFEST_NAME
    target.parent.mkdir(parents=True, exist_ok=True)
    temporary = target.with_suffix(target.suffix + ".tmp")
    temporary.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    temporary.replace(target)
    return target


def self_test() -> None:
    with TemporaryDirectory(prefix="avops2-pages-manifest-") as temp:
        root = Path(temp)
        samples = {
            "index.html": b"home",
            "downloads.html": b"downloads",
            "sitemap.xml": b"<urlset/>",
            "robots.txt": b"User-agent: *\n",
            "games/fifa-13.html": b"<h1>FIFA 13</h1>",
            "assets/site.css": b"body{}",
            "assets/logo.svg": b"<svg/>",
            "releases/releases.json": b'{"schema_version":1}',
        }
        for name, data in samples.items():
            target = root / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
        result = build_manifest(root, "a" * 40, "khanhthin90-pixel/AVOPS2", "123")
        manifest_path = write_manifest(root, result)
        loaded = json.loads(manifest_path.read_text(encoding="utf-8"))
        entries = {item["path"]: item for item in loaded["files"]}
        assert loaded["source_commit"] == "a" * 40
        assert loaded["file_count"] == len(entries)
        assert entries["games/fifa-13.html"]["sha256"] == hashlib.sha256(samples["games/fifa-13.html"]).hexdigest()
        assert MANIFEST_NAME not in entries and "assets/site.css" in entries and "assets/logo.svg" in entries
        print(f"Manifest self-test passed ({len(entries)} tracked files).")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--site", type=Path, default=Path("_site"))
    parser.add_argument("--commit", default=os.environ.get("GITHUB_SHA", ""))
    parser.add_argument("--repository", default=os.environ.get("GITHUB_REPOSITORY", "khanhthin90-pixel/AVOPS2"))
    parser.add_argument("--workflow-run-id", default=os.environ.get("GITHUB_RUN_ID", ""))
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        self_test()
        return 0
    try:
        manifest = build_manifest(args.site, args.commit, args.repository, args.workflow_run_id)
        output = write_manifest(args.site.resolve(), manifest)
    except (OSError, UnicodeError, ValueError) as exc:
        print(f"Pages manifest generation failed: {exc}", file=sys.stderr)
        return 1
    print(f"Wrote {output}")
    print(f"Source commit: {manifest['source_commit']}")
    print(f"Tracked public files: {manifest['file_count']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
