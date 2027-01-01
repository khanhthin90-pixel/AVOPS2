#!/usr/bin/env python3
"""Generate the AVOPS2 compatibility table for the GitHub Pages artifact.

The tracked index.html is intentionally left unchanged. This script edits only
the temporary site directory created by the GitHub Actions runner.
"""
from __future__ import annotations

import argparse
import html
import re
import shutil
from collections import Counter
from dataclasses import dataclass
from html.parser import HTMLParser
from pathlib import Path, PurePosixPath
from urllib.parse import quote, unquote, urlsplit


STATUS_ORDER = ("Playable", "In-game", "Menu", "Boot", "Nothing")
STATUS_CLASSES = {
    "Playable": "playable",
    "In-game": "ingame",
    "Menu": "menu",
    "Boot": "boot",
    "Nothing": "nothing",
}
STATUS_ALIASES = {
    "playable": "Playable",
    "in-game": "In-game",
    "ingame": "In-game",
    "menu": "Menu",
    "boot": "Boot",
    "nothing": "Nothing",
}


class ReportMetadataParser(HTMLParser):
    """Read the public metadata already present in each HTML report."""

    def __init__(self) -> None:
        super().__init__(convert_charrefs=True)
        self.title_parts: list[str] = []
        self.status_parts: list[str] = []
        self.description = ""
        self.in_h1 = False
        self.in_status = False
        self.found_h1 = False
        self.found_status = False

    def handle_starttag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        values = {key.lower(): (value or "") for key, value in attrs}

        if tag.lower() == "meta" and values.get("name", "").lower() == "description":
            if not self.description:
                self.description = values.get("content", "").strip()

        if tag.lower() == "h1" and not self.found_h1:
            self.found_h1 = True
            self.in_h1 = True

        if tag.lower() == "span" and not self.found_status:
            if "status" in values.get("class", "").lower().split():
                self.found_status = True
                self.in_status = True

    def handle_data(self, data: str) -> None:
        if self.in_h1:
            self.title_parts.append(data)
        if self.in_status:
            self.status_parts.append(data)

    def handle_endtag(self, tag: str) -> None:
        if tag.lower() == "h1":
            self.in_h1 = False
        elif tag.lower() == "span" and self.in_status:
            self.in_status = False


@dataclass(frozen=True)
class Report:
    path: str
    title: str
    status: str
    description: str


def read_report(root: Path, path: Path) -> Report:
    parser = ReportMetadataParser()
    try:
        parser.feed(path.read_text(encoding="utf-8"))
        parser.close()
    except (OSError, UnicodeError) as exc:
        raise ValueError(f"Cannot read report {path}: {exc}") from exc

    title = re.sub(r"\s+", " ", " ".join(parser.title_parts)).strip()
    if " — " in title:
        title = title.split(" — ", 1)[0].strip()

    raw_status = re.sub(r"\s+", " ", " ".join(parser.status_parts)).strip()
    status_key = re.sub(r"[^a-z]+", "-", raw_status.casefold()).strip("-")
    status = STATUS_ALIASES.get(status_key)
    description = re.sub(r"\s+", " ", parser.description).strip()

    missing = []
    if not title:
        missing.append("an H1 game title")
    if not status:
        missing.append("a recognised status span (Playable, In-game, Menu, Boot, or Nothing)")
    if not description:
        missing.append('a <meta name="description" content="...">')
    if missing:
        raise ValueError(
            f"{path.relative_to(root).as_posix()}: missing " + ", ".join(missing)
        )

    return Report(path.relative_to(root).as_posix(), title, status, description)


def existing_report_order(index_html: str) -> list[str]:
    """Keep the manually curated order already on the home page."""
    tbody = re.search(r"<tbody\b[^>]*>(.*?)</tbody>", index_html, re.IGNORECASE | re.DOTALL)
    if not tbody:
        raise ValueError("Could not find the compatibility table <tbody> in index.html")

    ordered: list[str] = []
    pattern = re.compile(r"""href\s*=\s*["']([^"']+)["']""", re.IGNORECASE)
    for match in pattern.finditer(tbody.group(1)):
        url = urlsplit(match.group(1))
        path = unquote(url.path)
        if path.startswith("games/") and path.lower().endswith(".html") and path not in ordered:
            ordered.append(path)
    return ordered


def render_row(number: int, report: Report) -> str:
    href = "/".join(
        html.escape(part, quote=True)
        for part in PurePosixPath(report.path).parts
    )
    title = html.escape(report.title)
    description = html.escape(report.description)
    status_class = STATUS_CLASSES[report.status]
    return (
        f'          <tr data-status="{report.status}">'
        f"<td>{number}</td>"
        f'<td><a class="game-open" href="{href}">{title} ↗</a></td>'
        f'<td><span class="compat-status {status_class}">{report.status}</span></td>'
        f"<td>{description}</td>"
        "</tr>"
    )


def update_index(index_html: str, reports: list[Report]) -> str:
    report_map = {report.path: report for report in reports}
    counts = Counter(report.status for report in reports)

    old_order = existing_report_order(index_html)
    ordered_paths = [path for path in old_order if path in report_map]
    already_ordered = set(ordered_paths)
    new_reports = sorted(
        (report for report in reports if report.path not in already_ordered),
        key=lambda report: (report.title.casefold(), report.path.casefold()),
    )
    ordered_paths.extend(report.path for report in new_reports)
    ordered_reports = [report_map[path] for path in ordered_paths]

    if not ordered_reports:
        raise ValueError("No HTML game reports were found in games/")

    rows = "\n".join(
        render_row(index, report)
        for index, report in enumerate(ordered_reports, start=1)
    )
    tbody_pattern = re.compile(
        r"(<tbody\b[^>]*>).*?(</tbody>)",
        re.IGNORECASE | re.DOTALL,
    )
    updated, replacements = tbody_pattern.subn(
        lambda match: match.group(1) + "\n" + rows + "\n        " + match.group(2),
        index_html,
        count=1,
    )
    if replacements != 1:
        raise ValueError("Could not replace the compatibility table body")

    count_values = {"All": len(ordered_reports)}
    count_values.update({status: counts.get(status, 0) for status in STATUS_ORDER})
    count_pattern = re.compile(
        r'(<span\b(?=[^>]*\bclass=["\']compat-count["\'])'
        r'(?=[^>]*\bdata-count=["\']([^"\']+)["\'])[^>]*>).*?(</span>)',
        re.IGNORECASE | re.DOTALL,
    )
    seen: set[str] = set()

    def replace_count(match: re.Match[str]) -> str:
        label = match.group(2)
        key = next((item for item in count_values if item.casefold() == label.casefold()), None)
        if key is None:
            return match.group(0)
        seen.add(key)
        return match.group(1) + str(count_values[key]) + match.group(3)

    updated = count_pattern.sub(replace_count, updated)
    missing_counts = set(count_values) - seen
    if missing_counts:
        raise ValueError(
            "index.html is missing compatibility count labels: "
            + ", ".join(sorted(missing_counts))
        )
    return updated



def render_sitemap(reports: list[Report]) -> str:
    """Generate a complete GitHub Pages sitemap from the reports in this build."""
    base_url = "https://khanhthin90-pixel.github.io/AVOPS2/"
    urls = [base_url]
    urls.extend(base_url + quote(report.path, safe="/-._~") for report in reports)
    lines = [
        '<?xml version="1.0" encoding="UTF-8"?>',
        '<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">',
    ]
    for url in urls:
        lines.extend(["  <url>", f"    <loc>{html.escape(url, quote=True)}</loc>", "  </url>"])
    lines.append("</urlset>")
    return "\n".join(lines) + "\n"



def ignore_for_website(directory: str, names: list[str]) -> set[str]:
    ignored_dirs = {
        ".git", ".github", "_site", "__pycache__", "src", "tests",
        "include", "third_party", "vendor", "build", "dist",
    }
    ignored_files = {"CMakeLists.txt", ".gitignore", ".gitattributes"}
    ignored_suffixes = (
        ".cpp", ".cxx", ".cc", ".c", ".hpp", ".hxx", ".h",
        ".obj", ".o", ".dll", ".exe", ".pdb", ".ilk", ".lib",
        ".bat", ".ps1", ".sln", ".vcxproj", ".cmake",
    )
    ignored = {name for name in names if name in ignored_dirs or name in ignored_files}
    for name in names:
        candidate = Path(directory) / name
        if candidate.is_file() and name.lower().endswith(ignored_suffixes):
            ignored.add(name)
    return ignored


def main() -> int:
    argument_parser = argparse.ArgumentParser()
    argument_parser.add_argument("--root", type=Path, default=Path("."))
    argument_parser.add_argument("--output", type=Path, default=Path("_site"))
    args = argument_parser.parse_args()

    root = args.root.resolve()
    output = args.output.resolve()
    if not (root / "index.html").is_file():
        raise SystemExit(f"Website root does not contain index.html: {root}")
    if output == root or output in root.parents:
        raise SystemExit("Output directory must not be the repository root or its parent")

    games_dir = root / "games"
    if not games_dir.is_dir():
        raise SystemExit(f"Game report directory does not exist: {games_dir}")

    report_files = sorted(
        games_dir.rglob("*.html"),
        key=lambda item: item.as_posix().casefold(),
    )
    if not report_files:
        raise SystemExit("No HTML game reports were found in games/")

    try:
        reports = [read_report(root, path) for path in report_files]
        index_html = (root / "index.html").read_text(encoding="utf-8")
        generated_index = update_index(index_html, reports)
    except (OSError, UnicodeError, ValueError) as exc:
        raise SystemExit(f"Compatibility website validation failed: {exc}") from exc

    if output.exists():
        shutil.rmtree(output)
    shutil.copytree(root, output, ignore=ignore_for_website)
    (output / "index.html").write_text(generated_index, encoding="utf-8")
    (output / "sitemap.xml").write_text(render_sitemap(reports), encoding="utf-8")
    (output / ".nojekyll").touch()

    for report in reports:
        if not (output / report.path).is_file():
            raise SystemExit(f"Report was not included in the Pages artifact: {report.path}")

    counts = Counter(report.status for report in reports)
    print(f"Generated compatibility index for {len(reports)} game reports.")
    for status in STATUS_ORDER:
        print(f"  {status}: {counts.get(status, 0)}")
    print(f"Website artifact: {output}")
    print("The tracked index.html and emulator source files were not modified.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
