#!/usr/bin/env python3
"""AVOPS2 release package validation, SHA-256 manifests and release-note helpers."""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import tempfile
import zipfile
from pathlib import Path, PurePosixPath


CHECKSUM_PREFIX = "AVOPS2-"
CHECKSUM_SUFFIX = "-SHA256SUMS.txt"
FORBIDDEN_SUFFIXES = {".iso", ".cue", ".chd", ".cso", ".elf", ".rom"}
MAX_UNCOMPRESSED_BYTES = 4 * 1024 * 1024 * 1024
MAX_COMPRESSION_RATIO = 1000


class ReleaseValidationError(Exception):
    pass


def validate_tag(tag: str) -> None:
    if not re.fullmatch(r"v[0-9][0-9A-Za-z._+-]*", tag or ""):
        raise ReleaseValidationError(
            f"Release tag {tag!r} is invalid. Use a tag beginning with v and a numeric version, such as v0.1 or v1.2.3."
        )


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def is_checksum_asset(name: str) -> bool:
    folded = name.casefold()
    return folded.startswith(CHECKSUM_PREFIX.casefold()) and folded.endswith(CHECKSUM_SUFFIX.casefold())


def validate_zip(path: Path) -> dict:
    if not path.is_file() or path.stat().st_size <= 0:
        raise ReleaseValidationError(f"ZIP asset is missing or empty: {path.name}")

    try:
        with zipfile.ZipFile(path, "r") as archive:
            entries = archive.infolist()
            files = [entry for entry in entries if not entry.is_dir()]
            if not files:
                raise ReleaseValidationError(f"{path.name} contains no files.")
            if len({entry.filename.casefold() for entry in entries}) != len(entries):
                raise ReleaseValidationError(f"{path.name} contains duplicate paths.")

            total_uncompressed = 0
            found_executable = False
            for entry in files:
                raw_name = entry.filename.replace("\\", "/")
                pure = PurePosixPath(raw_name)
                if pure.is_absolute() or ".." in pure.parts or re.match(r"^[A-Za-z]:", raw_name):
                    raise ReleaseValidationError(f"{path.name} contains an unsafe archive path: {entry.filename}")
                if entry.flag_bits & 0x1:
                    raise ReleaseValidationError(f"{path.name} contains an encrypted file: {entry.filename}")
                unix_mode = (entry.external_attr >> 16) & 0xFFFF
                if unix_mode and (unix_mode & 0o170000) == 0o120000:
                    raise ReleaseValidationError(f"{path.name} contains a symbolic link: {entry.filename}")

                suffix = Path(entry.filename).suffix.casefold()
                base_name = Path(entry.filename).name.casefold()
                if suffix in FORBIDDEN_SUFFIXES:
                    raise ReleaseValidationError(
                        f"{path.name} contains prohibited game/disc data: {entry.filename}"
                    )
                if suffix == ".bin" and (
                    base_name.startswith("scph") or "bios" in base_name or "ps2rom" in base_name
                ):
                    raise ReleaseValidationError(
                        f"{path.name} appears to contain a BIOS/ROM file: {entry.filename}"
                    )

                if entry.file_size <= 0:
                    raise ReleaseValidationError(f"{path.name} contains an empty file: {entry.filename}")
                total_uncompressed += entry.file_size
                if total_uncompressed > MAX_UNCOMPRESSED_BYTES:
                    raise ReleaseValidationError(f"{path.name} expands beyond the 4 GiB safety limit.")
                if entry.compress_size == 0 or entry.file_size / max(entry.compress_size, 1) > MAX_COMPRESSION_RATIO:
                    raise ReleaseValidationError(f"{path.name} contains a suspicious compression ratio: {entry.filename}")
                if Path(entry.filename).name.casefold() == "avops2.exe":
                    found_executable = True

            if not found_executable:
                raise ReleaseValidationError(f"{path.name} does not contain AVOPS2.exe.")
            damaged = archive.testzip()
            if damaged:
                raise ReleaseValidationError(f"{path.name} has a CRC/integrity error in {damaged}.")
            return {
                "file_count": len(files),
                "uncompressed_bytes": total_uncompressed,
                "contains_avops2_exe": True,
            }
    except zipfile.BadZipFile as exc:
        raise ReleaseValidationError(f"{path.name} is not a valid ZIP archive: {exc}") from exc
    except OSError as exc:
        raise ReleaseValidationError(f"Could not inspect {path.name}: {exc}") from exc


def validate_assets(assets_dir: Path, tag: str, checksum_output: Path, json_output: Path) -> dict:
    validate_tag(tag)
    if not assets_dir.is_dir():
        raise ReleaseValidationError(f"Release asset directory does not exist: {assets_dir}")

    assets = sorted(
        (path for path in assets_dir.iterdir() if path.is_file() and not is_checksum_asset(path.name)),
        key=lambda item: item.name.casefold(),
    )
    if not assets:
        raise ReleaseValidationError("The GitHub Release has no downloadable assets.")

    zip_assets = [path for path in assets if path.suffix.casefold() == ".zip"]
    if not zip_assets:
        raise ReleaseValidationError("No .zip release package was attached. Upload the AVOPS2 Windows ZIP before publishing.")
    for path in assets:
        if path.stat().st_size <= 0:
            raise ReleaseValidationError(f"Release asset is empty: {path.name}")

    zip_results = {path.name: validate_zip(path) for path in zip_assets}
    checksums: dict[str, str] = {}
    for path in assets:
        if "\n" in path.name or "\r" in path.name:
            raise ReleaseValidationError(f"Release asset name contains a line break: {path.name!r}")
        checksums[path.name] = sha256_file(path)

    checksum_output.parent.mkdir(parents=True, exist_ok=True)
    lines = [
        f"{digest}  {name}"
        for name, digest in sorted(checksums.items(), key=lambda item: item[0].casefold())
    ]
    checksum_output.write_text("\n".join(lines) + "\n", encoding="utf-8")
    json_output.parent.mkdir(parents=True, exist_ok=True)
    json_output.write_text(json.dumps(checksums, indent=2, sort_keys=True) + "\n", encoding="utf-8")

    return {
        "asset_count": len(assets),
        "zip_count": len(zip_assets),
        "zip_validation": zip_results,
        "checksums": checksums,
    }


def compose_notes(existing_body: str, generated_notes: str) -> str:
    start = "<!-- AVOPS2_AUTO_NOTES_START -->"
    end = "<!-- AVOPS2_AUTO_NOTES_END -->"
    body = existing_body or ""
    if start in body and end in body:
        before, remainder = body.split(start, 1)
        _, after = remainder.split(end, 1)
        body = before.rstrip() + ("\n\n" + after.lstrip() if after.strip() else "")
    notes = generated_notes.strip()
    if not notes:
        raise ReleaseValidationError("GitHub generated empty release notes.")
    block = f"{start}\n## Changes in this release\n\n{notes}\n{end}"
    return (body.rstrip() + "\n\n" + block + "\n").lstrip()


def run_self_test() -> None:
    with tempfile.TemporaryDirectory(prefix="avops2-release-test-") as temporary:
        root = Path(temporary)
        assets = root / "assets"
        assets.mkdir()
        valid_zip = assets / "AVOPS2-test.zip"
        with zipfile.ZipFile(valid_zip, "w", compression=zipfile.ZIP_DEFLATED) as archive:
            archive.writestr("AVOPS2.exe", b"MZ\x00AVOPS2 test executable")
            archive.writestr("Qt6Core.dll", b"test runtime library")
        output = root / "AVOPS2-test-SHA256SUMS.txt"
        json_output = root / "checksums.json"
        result = validate_assets(assets, "v0.1-test", output, json_output)
        assert result["zip_count"] == 1 and result["asset_count"] == 1
        assert "AVOPS2-test.zip" in output.read_text(encoding="utf-8")

        empty_zip = assets / "empty.zip"
        with zipfile.ZipFile(empty_zip, "w"):
            pass
        try:
            validate_zip(empty_zip)
        except ReleaseValidationError:
            pass
        else:
            raise AssertionError("Empty ZIP was not rejected.")

        forbidden_zip = assets / "forbidden.zip"
        with zipfile.ZipFile(forbidden_zip, "w") as archive:
            archive.writestr("AVOPS2.exe", b"MZ")
            archive.writestr("disc.iso", b"not a real disc image")
        try:
            validate_zip(forbidden_zip)
        except ReleaseValidationError:
            pass
        else:
            raise AssertionError("A ZIP containing an ISO was not rejected.")

        assert "Changes in this release" in compose_notes("Maintainer notes", "Generated commit notes")
        assert "Generated commit notes" in compose_notes(
            compose_notes("Maintainer notes", "Old generated notes"), "Generated commit notes"
        )
    print("Release Automation self-tests: all passed.")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    subparsers = parser.add_subparsers(dest="command", required=True)
    subparsers.add_parser("self-test", help="Run local tests with generated temporary ZIP fixtures.")

    validate = subparsers.add_parser("validate-assets", help="Validate downloaded Release assets and create SHA-256 files.")
    validate.add_argument("--assets-dir", required=True, type=Path)
    validate.add_argument("--tag", required=True)
    validate.add_argument("--checksum-output", required=True, type=Path)
    validate.add_argument("--json-output", required=True, type=Path)

    notes = subparsers.add_parser("compose-notes", help="Keep maintainer notes and append a managed generated-notes section.")
    notes.add_argument("--existing-body-file", required=True, type=Path)
    notes.add_argument("--generated-notes-file", required=True, type=Path)
    notes.add_argument("--output", required=True, type=Path)

    args = parser.parse_args()
    try:
        if args.command == "self-test":
            run_self_test()
        elif args.command == "validate-assets":
            result = validate_assets(args.assets_dir, args.tag, args.checksum_output, args.json_output)
            print(json.dumps(result, indent=2))
        elif args.command == "compose-notes":
            existing = args.existing_body_file.read_text(encoding="utf-8") if args.existing_body_file.exists() else ""
            generated = args.generated_notes_file.read_text(encoding="utf-8")
            result = compose_notes(existing, generated)
            args.output.parent.mkdir(parents=True, exist_ok=True)
            args.output.write_text(result, encoding="utf-8")
            print(f"Composed release notes: {args.output}")
        return 0
    except (OSError, ReleaseValidationError, zipfile.BadZipFile) as exc:
        print(f"RELEASE_VALIDATION_FAILED: {exc}", file=__import__("sys").stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
