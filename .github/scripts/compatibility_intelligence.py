#!/usr/bin/env python3
"""Rule-based quality checks for AVOPS2 compatibility reports.
Reads report metadata and Issue Form fields as data; it never executes submissions
or certifies a game as compatible.
"""
from __future__ import annotations

import argparse
import html
import os
import re
import unicodedata
from collections import Counter, defaultdict
from dataclasses import dataclass
from difflib import SequenceMatcher
from html.parser import HTMLParser
from pathlib import Path

STATUS_ORDER = ("Playable", "In-game", "Menu", "Boot", "Nothing")
STATUS_ALIASES = {
    "playable": "Playable", "in-game": "In-game", "ingame": "In-game",
    "menu": "Menu", "boot": "Boot", "nothing": "Nothing",
}
SERIAL_RE = re.compile(r"^([A-Z]{4})[- _]?(\d{5})$", re.IGNORECASE)
HARDWARE_HINTS = re.compile(
    r"\b(windows|linux|macos|ubuntu|intel|amd|ryzen|core\s+i[3579]|"
    r"geforce|nvidia|radeon|arc|apple|snapdragon|adreno|mali|vulkan|"
    r"opengl|directx)\b", re.IGNORECASE
)


def plain(value: str) -> str:
    return re.sub(r"\s+", " ", html.unescape(value or "")).strip()


def normalize_title(value: str) -> str:
    raw = unicodedata.normalize("NFKD", value).encode("ascii", "ignore").decode().casefold()
    return re.sub(r"[^a-z0-9]+", "", raw)


def normalize_label(value: str) -> str:
    return re.sub(r"[^a-z0-9]+", "", value.casefold())


def canonical_serial(value: str) -> str | None:
    value = plain(value).upper()
    if not value or value.casefold() in {"not provided", "not available", "unknown", "n/a", "na"}:
        return None
    match = SERIAL_RE.fullmatch(value)
    if not match:
        return None
    prefix, digits = match.groups()
    # SCPH identifies a console/BIOS family, not a game disc serial.
    if prefix == "SCPH":
        return None
    return f"{prefix}-{digits}"


class ReportParser(HTMLParser):
    """Extract visible report metadata without interpreting embedded code."""
    def __init__(self) -> None:
        super().__init__(convert_charrefs=True)
        self.h1: list[str] = []
        self.status: list[str] = []
        self.description = ""
        self.in_h1 = False
        self.in_status = False
        self.cell_tag: str | None = None
        self.cell: list[str] = []
        self.pending_label = ""
        self.fields: dict[str, str] = {}

    def handle_starttag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        values = {k.casefold(): (v or "") for k, v in attrs}
        tag = tag.casefold()
        if tag == "meta" and values.get("name", "").casefold() == "description" and not self.description:
            self.description = values.get("content", "")
        if tag == "h1" and not self.h1:
            self.in_h1 = True
        if tag == "span" and "status" in values.get("class", "").casefold().split():
            self.in_status = True
        if tag in {"th", "td"}:
            self.cell_tag = tag
            self.cell = []

    def handle_data(self, data: str) -> None:
        if self.in_h1:
            self.h1.append(data)
        if self.in_status:
            self.status.append(data)
        if self.cell_tag:
            self.cell.append(data)

    def handle_endtag(self, tag: str) -> None:
        tag = tag.casefold()
        if tag == "h1":
            self.in_h1 = False
        if tag == "span" and self.in_status:
            self.in_status = False
        if tag in {"th", "td"} and self.cell_tag == tag:
            value = plain(" ".join(self.cell))
            if tag == "th":
                self.pending_label = normalize_label(value)
            elif self.pending_label:
                self.fields[self.pending_label] = value
                self.pending_label = ""
            self.cell_tag = None
            self.cell = []


@dataclass(frozen=True)
class CatalogEntry:
    path: str
    title: str
    normalized_title: str
    status: str
    serial: str | None
    description: str
    fields: dict[str, str]


def parse_report(path: Path, root: Path) -> CatalogEntry:
    parser = ReportParser()
    parser.feed(path.read_text(encoding="utf-8"))
    parser.close()
    title = plain(" ".join(parser.h1))
    if " — " in title:
        title = title.split(" — ", 1)[0].strip()
    raw_status = plain(" ".join(parser.status))
    status_key = re.sub(r"[^a-z]+", "-", raw_status.casefold()).strip("-")
    status = STATUS_ALIASES.get(status_key, "")
    fields = parser.fields
    serial = canonical_serial(fields.get("gameserialproductcode", ""))
    return CatalogEntry(
        path=path.relative_to(root).as_posix(), title=title,
        normalized_title=normalize_title(title), status=status,
        serial=serial, description=plain(parser.description), fields=fields,
    )


def load_catalog(root: Path) -> tuple[list[CatalogEntry], list[str]]:
    games_dir = root / "games"
    if not games_dir.is_dir():
        return [], [f"Game report directory is missing: {games_dir}"]
    entries: list[CatalogEntry] = []
    errors: list[str] = []
    for path in sorted(games_dir.rglob("*.html"), key=lambda p: p.as_posix().casefold()):
        try:
            entry = parse_report(path, root)
        except (OSError, UnicodeError, ValueError) as exc:
            errors.append(f"Could not parse {path.relative_to(root).as_posix()}: {exc}")
            continue
        missing = []
        if not entry.title:
            missing.append("H1 game title")
        if not entry.status:
            missing.append("recognised compatibility status")
        if not entry.description:
            missing.append("meta description")
        if missing:
            errors.append(f"{entry.path}: missing " + ", ".join(missing))
        else:
            entries.append(entry)
    if not entries and not errors:
        errors.append("No HTML game reports were found in games/.")
    return entries, errors


def audit_catalog(root: Path) -> dict:
    entries, errors = load_catalog(root)
    title_groups: dict[str, list[CatalogEntry]] = defaultdict(list)
    serial_groups: dict[str, list[CatalogEntry]] = defaultdict(list)
    for item in entries:
        if item.normalized_title:
            title_groups[item.normalized_title].append(item)
        if item.serial:
            serial_groups[item.serial].append(item)
    title_warnings: list[str] = []
    for group in title_groups.values():
        if len(group) > 1:
            serial_values = [item.serial for item in group]
            known_serials = [value for value in serial_values if value]
            if all(serial_values) and len(set(known_serials)) == len(group):
                # Different disc serials identify separate regional/revision variants.
                continue
            if len(known_serials) != len(set(known_serials)) or not known_serials:
                errors.append("Duplicate normalized game title without distinct serials: " + ", ".join(x.path for x in group))
            else:
                title_warnings.append(
                    "Same title appears in multiple reports but at least one report has no structured serial: "
                    + ", ".join(x.path for x in group)
                    + ". Check whether these are distinct regional editions."
                )
    for serial, group in serial_groups.items():
        if len(group) > 1:
            errors.append(f"Duplicate game serial {serial}: " + ", ".join(f"{x.title} ({x.path})" for x in group))

    counts = Counter(x.status for x in entries)
    missing_serial = sum(not x.serial for x in entries)
    missing_environment = sum(not x.fields.get("testenvironment") for x in entries)
    missing_build = sum(not x.fields.get("avops2versionbuild") for x in entries)
    missing_bios = sum(not x.fields.get("ps2biosmodelversion") for x in entries)
    warnings = list(title_warnings)
    if missing_serial:
        warnings.append(f"{missing_serial} existing report(s) have no structured game serial/product code.")
    if missing_environment:
        warnings.append(f"{missing_environment} existing report(s) have no structured test-environment field.")
    if missing_build:
        warnings.append(f"{missing_build} existing report(s) have no structured AVOPS2 build field.")
    if missing_bios:
        warnings.append(f"{missing_bios} existing report(s) have no structured BIOS model/version field.")
    return {
        "entries": entries, "errors": errors, "warnings": warnings, "counts": counts,
        "missing_serial": missing_serial, "missing_environment": missing_environment,
        "missing_build": missing_build, "missing_bios": missing_bios,
    }


def analyze_submission(
    root: Path, *, game_title: str, serial: str, status: str, summary: str,
    environment: str, avops2_version: str, bios: str, test_steps: str = "",
) -> dict:
    audit = audit_catalog(root)
    entries: list[CatalogEntry] = audit["entries"]
    blocking: list[str] = []
    warnings: list[str] = []
    title_key = normalize_title(game_title)
    serial_key = canonical_serial(serial)

    ascii_title = unicodedata.normalize("NFKD", game_title).encode("ascii", "ignore").decode().casefold()
    base_slug = re.sub(r"[^a-z0-9]+", "-", ascii_title).strip("-")[:64].rstrip("-")
    report_slug = base_slug

    for item in entries:
        if serial_key and item.serial == serial_key:
            blocking.append(
                f"Game serial {serial_key} is already assigned to {item.title} ({item.path}). "
                "Check the region/version or update the existing report."
            )
        elif item.normalized_title == title_key:
            if serial_key and item.serial and serial_key != item.serial:
                report_slug = f"{base_slug}-{serial_key.casefold()}"
                warnings.append(
                    f"The title already exists as {item.title} with serial {item.serial}. "
                    f"This submission has a different serial ({serial_key}), so it will use a separate regional/version page."
                )
            elif serial_key and not item.serial:
                report_slug = f"{base_slug}-{serial_key.casefold()}"
                warnings.append(
                    f"An older report for {item.title} has no structured serial ({item.path}). "
                    f"This submission uses {serial_key} and will get a separate page; a maintainer should confirm it is a distinct edition."
                )
            else:
                blocking.append(
                    f"A report for {item.title} already exists at {item.path}. "
                    "The title/serial does not identify a separate edition; update or review that report instead."
                )
        elif title_key and item.normalized_title:
            ratio = SequenceMatcher(None, title_key, item.normalized_title).ratio()
            length_ratio = min(len(title_key), len(item.normalized_title)) / max(len(title_key), len(item.normalized_title))
            if ratio >= 0.93 and length_ratio >= 0.88:
                warnings.append(
                    f"The title is very similar to {item.title} ({item.path}, {ratio:.0%} text similarity). "
                    "Check that this is not a spelling/duplicate variant."
                )

    expected_path = root / "games" / f"{report_slug}.html"
    if expected_path.exists():
        blocking.append(f"The destination {expected_path.relative_to(root).as_posix()} already exists. Check the existing report.")

    if serial and not serial_key:
        warnings.append(
            "The serial does not match the common PS2 disc product-code pattern (four letters plus five digits). "
            "It is kept as submitted; verify it against the disc label or game log."
        )
    if not serial:
        warnings.append("No game serial/product code was supplied. Duplicate detection is less reliable.")

    summary_text = plain(summary)
    combined = f"{summary_text} {plain(test_steps)}".casefold()
    if len(summary_text) < 45:
        warnings.append("The result summary is very short. Add the last screen reached and the main graphics, audio, input or performance issues.")
    if not HARDWARE_HINTS.search(environment):
        warnings.append("The test environment does not clearly identify an operating system, CPU/GPU or graphics backend. Add known details; do not guess.")
    if not avops2_version:
        warnings.append("The AVOPS2 build/version is missing.")
    if not bios:
        warnings.append("The BIOS model/version is missing. Do not attach the BIOS file.")

    negative_boot = any(term in combined for term in (
        "black screen", "does not boot", "doesn't boot", "won't boot", "wont boot",
        "fails to boot", "crashes immediately", "hangs at title", "stuck at title",
        "cannot reach the menu",
    ))
    if status in {"Playable", "In-game"} and negative_boot:
        warnings.append(f"The selected status is {status}, but the summary mentions a boot/title-screen failure. Check the highest stage actually reached.")
    if status == "Playable" and not any(term in combined for term in (
        "complete playthrough", "completed the game", "finished the game",
        "reached the ending", "end credits", "full playthrough", "beat the game",
    )):
        warnings.append("Playable is the strongest status. No completed playthrough/ending is mentioned; verify the claim before approval.")
    if status == "Nothing" and any(term in combined for term in ("title screen", "main menu", "gameplay", "in-game")):
        warnings.append("The summary mentions a menu or gameplay while the selected status is Nothing. Check for a status mismatch.")
    if audit["errors"]:
        warnings.append(f"The existing catalogue has {len(audit['errors'])} structural/duplicate issue(s). Review the audit before merging.")

    status_counts = ", ".join(f"{name}: {audit['counts'].get(name, 0)}" for name in STATUS_ORDER)
    return {
        "blocking": list(dict.fromkeys(blocking)),
        "warnings": list(dict.fromkeys(warnings)),
        "catalog_errors": audit["errors"],
        "catalog_summary": f"Current catalogue: {len(entries)} reports. {status_counts}.",
        "report_slug": report_slug,
    }


def write_step_summary(audit: dict) -> None:
    entries, counts = audit["entries"], audit["counts"]
    lines = [
        "## AVOPS2 Compatibility Intelligence", "",
        f"- Reports scanned: **{len(entries)}**",
        "- Status counts: " + ", ".join(f"**{name}: {counts.get(name, 0)}**" for name in STATUS_ORDER),
        f"- Reports missing structured game serial: **{audit['missing_serial']}**",
        f"- Reports missing structured test environment: **{audit['missing_environment']}**",
        f"- Reports missing structured AVOPS2 build: **{audit['missing_build']}**",
        f"- Reports missing structured BIOS model/version: **{audit['missing_bios']}**", "",
    ]
    if audit["errors"]:
        lines += ["### Errors", ""] + [f"- {item}" for item in audit["errors"]] + [""]
    if audit["warnings"]:
        lines += ["### Historical-data warnings", ""] + [f"- {item}" for item in audit["warnings"]] + [""]
    if not audit["errors"] and not audit["warnings"]:
        lines.append("No issues found.")
    summary_file = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary_file:
        with open(summary_file, "a", encoding="utf-8") as stream:
            stream.write("\n".join(lines) + "\n")
    else:
        print("\n".join(lines))
    for item in audit["errors"]:
        print(f"::error::{item}")
    for item in audit["warnings"]:
        print(f"::warning::{item}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--audit", action="store_true", help="Audit the existing games/ catalogue.")
    parser.add_argument("--root", type=Path, default=Path("."), help="Repository root.")
    args = parser.parse_args()
    if not args.audit:
        parser.error("select --audit")
    audit = audit_catalog(args.root.resolve())
    write_step_summary(audit)
    return 1 if audit["errors"] else 0


if __name__ == "__main__":
    raise SystemExit(main())
