#!/usr/bin/env python3
"""Validate the generated AVOPS2 static website before it is published.

The checker parses HTML and XML as data only. It never executes JavaScript,
downloads content, or follows external URLs. External-link checks are handled
separately by the pinned Lychee GitHub Action on trusted main/scheduled runs.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import xml.etree.ElementTree as ET
from dataclasses import dataclass, field
from html.parser import HTMLParser
from pathlib import Path
from urllib.parse import unquote, urlsplit

SITE_HOST = "khanhthin90-pixel.github.io"
SITE_BASE_PATH = "/AVOPS2"


@dataclass
class Issue:
    severity: str
    path: str
    message: str


@dataclass
class LinkReference:
    tag: str
    attribute: str
    value: str
    line: int


@dataclass
class PageInfo:
    path: Path
    title: str = ""
    language: str = ""
    descriptions: list[str] = field(default_factory=list)
    h1_text: list[str] = field(default_factory=list)
    ids: set[str] = field(default_factory=set)
    duplicate_ids: set[str] = field(default_factory=set)
    anchors: set[str] = field(default_factory=set)
    links: list[LinkReference] = field(default_factory=list)
    json_ld: list[str] = field(default_factory=list)
    missing_alt: int = 0
    blank_targets_without_rel: int = 0


class StaticHTMLParser(HTMLParser):
    def __init__(self, path: Path) -> None:
        super().__init__(convert_charrefs=True)
        self.info = PageInfo(path=path)
        self._in_title = False
        self._in_h1 = False
        self._in_json_ld = False
        self._json_parts: list[str] = []

    def handle_starttag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        self._start(tag, attrs)

    def handle_startendtag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        self._start(tag, attrs)
        self._end(tag)

    def _start(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        tag = tag.casefold()
        values = {key.casefold(): (value or "") for key, value in attrs}

        if tag == "html":
            self.info.language = values.get("lang", "").strip()
        elif tag == "title":
            self._in_title = True
        elif tag == "h1":
            self._in_h1 = True
            self.info.h1_text.append("")
        elif tag == "meta" and values.get("name", "").casefold() == "description":
            self.info.descriptions.append(values.get("content", "").strip())
        elif tag == "script" and values.get("type", "").casefold() == "application/ld+json":
            self._in_json_ld = True
            self._json_parts = []

        element_id = values.get("id", "").strip()
        if element_id:
            if element_id in self.info.ids:
                self.info.duplicate_ids.add(element_id)
            self.info.ids.add(element_id)

        if tag == "a":
            name = values.get("name", "").strip()
            if name:
                self.info.anchors.add(name)

        for attribute in ("href", "src", "poster"):
            value = values.get(attribute, "").strip()
            if value:
                self.info.links.append(LinkReference(tag, attribute, value, self.getpos()[0]))

        srcset = values.get("srcset", "").strip()
        if srcset:
            for candidate in srcset.split(","):
                item = candidate.strip().split()
                if item:
                    self.info.links.append(LinkReference(tag, "srcset", item[0], self.getpos()[0]))

        if tag == "img" and "alt" not in values:
            self.info.missing_alt += 1

        if values.get("target", "").casefold() == "_blank":
            rel = {part.casefold() for part in values.get("rel", "").split()}
            if not {"noopener", "noreferrer"}.issubset(rel):
                self.info.blank_targets_without_rel += 1

    def handle_data(self, data: str) -> None:
        if self._in_title:
            self.info.title += data
        if self._in_h1 and self.info.h1_text:
            self.info.h1_text[-1] += data
        if self._in_json_ld:
            self._json_parts.append(data)

    def handle_endtag(self, tag: str) -> None:
        self._end(tag)

    def _end(self, tag: str) -> None:
        tag = tag.casefold()
        if tag == "title":
            self._in_title = False
        elif tag == "h1":
            self._in_h1 = False
        elif tag == "script" and self._in_json_ld:
            payload = "".join(self._json_parts).strip()
            if payload:
                self.info.json_ld.append(payload)
            self._in_json_ld = False
            self._json_parts = []


def inside(root: Path, candidate: Path) -> bool:
    try:
        candidate.relative_to(root)
        return True
    except ValueError:
        return False


def local_target(root: Path, source: Path, raw_url: str) -> tuple[Path | None, str]:
    """Resolve a site-local URL to a file path and fragment, without network access."""
    raw_url = raw_url.strip()
    if not raw_url:
        return None, ""
    parsed = urlsplit(raw_url)
    if parsed.scheme.casefold() in {"mailto", "tel", "javascript", "data", "blob"}:
        return None, ""
    if parsed.scheme and parsed.scheme.casefold() not in {"http", "https", "file"}:
        return None, ""
    if parsed.netloc:
        if (parsed.hostname or "").casefold() != SITE_HOST:
            return None, ""
        path_text = unquote(parsed.path)
        if path_text == SITE_BASE_PATH:
            path_text = "/"
        elif path_text.startswith(SITE_BASE_PATH + "/"):
            path_text = path_text[len(SITE_BASE_PATH):]
        else:
            return None, ""
        target = root / path_text.lstrip("/")
    else:
        path_text = unquote(parsed.path)
        if not path_text:
            target = source
        elif path_text.startswith("/"):
            if path_text == SITE_BASE_PATH:
                path_text = "/"
            elif path_text.startswith(SITE_BASE_PATH + "/"):
                path_text = path_text[len(SITE_BASE_PATH):]
            target = root / path_text.lstrip("/")
        else:
            target = source.parent / path_text

    try:
        target = target.resolve()
        root_resolved = root.resolve()
    except OSError:
        return None, unquote(parsed.fragment)

    if not inside(root_resolved, target):
        return None, unquote(parsed.fragment)

    if target.is_dir():
        target = target / "index.html"
    elif not target.exists() and not target.suffix:
        html_candidate = target.with_suffix(".html")
        index_candidate = target / "index.html"
        if html_candidate.is_file():
            target = html_candidate
        elif index_candidate.is_file():
            target = index_candidate

    return target, unquote(parsed.fragment)


def relative_name(root: Path, path: Path) -> str:
    try:
        return path.relative_to(root).as_posix()
    except ValueError:
        return str(path)


def add_issue(issues: list[Issue], severity: str, root: Path, path: Path, message: str) -> None:
    issues.append(Issue(severity, relative_name(root, path), message))


def parse_page(path: Path) -> PageInfo:
    parser = StaticHTMLParser(path)
    parser.feed(path.read_text(encoding="utf-8"))
    parser.close()
    return parser.info


def check_site(site_root: Path) -> tuple[list[Issue], int]:
    root = site_root.resolve()
    issues: list[Issue] = []
    if not root.is_dir():
        return [Issue("error", str(site_root), "Generated site directory does not exist.")], 0

    html_files = sorted(root.rglob("*.html"), key=lambda item: item.as_posix().casefold())
    if not html_files:
        return [Issue("error", ".", "No HTML pages were found in the generated site.")], 0

    pages: dict[Path, PageInfo] = {}
    for path in html_files:
        try:
            info = parse_page(path)
            source = path.read_text(encoding="utf-8")
        except (OSError, UnicodeError, ValueError) as exc:
            add_issue(issues, "error", root, path, f"Could not parse HTML as UTF-8: {exc}")
            continue

        if not re.search(r"<!doctype\s+html", source[:512], re.IGNORECASE):
            add_issue(issues, "error", root, path, "Missing HTML5 doctype.")
        if not info.language:
            add_issue(issues, "error", root, path, "The html element is missing its lang attribute.")
        if not info.title.strip():
            add_issue(issues, "error", root, path, "Missing or empty title.")
        if not info.descriptions or not any(item for item in info.descriptions):
            add_issue(issues, "error", root, path, "Missing meta description or its content is empty.")
        elif len(info.descriptions) > 1:
            add_issue(issues, "warning", root, path, "More than one meta description was found.")
        if not info.h1_text or not any(item.strip() for item in info.h1_text):
            add_issue(issues, "error", root, path, "No visible H1 heading was found.")
        elif len(info.h1_text) > 1:
            add_issue(issues, "warning", root, path, f"Found {len(info.h1_text)} H1 headings; check the page heading hierarchy.")
        for duplicate in sorted(info.duplicate_ids):
            add_issue(issues, "error", root, path, f"Duplicate HTML id: {duplicate}")
        if info.missing_alt:
            add_issue(issues, "error", root, path, f"{info.missing_alt} image(s) are missing an alt attribute.")
        if info.blank_targets_without_rel:
            add_issue(issues, "error", root, path, f"{info.blank_targets_without_rel} link(s) use target=_blank without both rel=noopener and rel=noreferrer.")
        for payload in info.json_ld:
            try:
                json.loads(payload)
            except json.JSONDecodeError as exc:
                add_issue(issues, "error", root, path, f"Invalid JSON-LD structured data: {exc.msg} at character {exc.pos}.")

        pages[path.resolve()] = info

    homepage_path = (root / "index.html").resolve()
    if not homepage_path.is_file():
        add_issue(issues, "error", root, root, "The generated site is missing its root index.html.")
    elif homepage_path not in pages:
        add_issue(issues, "error", root, root / "index.html", "The generated homepage could not be parsed.")

    for source_path, info in list(pages.items()):
        for reference in info.links:
            target, fragment = local_target(root, source_path, reference.value)
            if target is None:
                continue
            if not target.is_file():
                add_issue(issues, "error", root, source_path, f"Broken local {reference.tag} {reference.attribute} on line {reference.line}: {reference.value}")
                continue
            if fragment and target.suffix.casefold() in {".html", ".htm"}:
                target_info = pages.get(target.resolve())
                if target_info is None:
                    try:
                        target_info = parse_page(target)
                        pages[target.resolve()] = target_info
                    except (OSError, UnicodeError, ValueError):
                        target_info = None
                if target_info and fragment not in target_info.ids and fragment not in target_info.anchors:
                    add_issue(issues, "error", root, source_path, f"Broken local anchor on line {reference.line}: {reference.value}")

    games_dir = root / "games"
    game_pages = sorted(games_dir.rglob("*.html")) if games_dir.is_dir() else []
    homepage = pages.get(homepage_path)
    if homepage:
        linked_games: set[Path] = set()
        for reference in homepage.links:
            target, _ = local_target(root, root / "index.html", reference.value)
            if target and target.suffix.casefold() in {".html", ".htm"}:
                try:
                    rel = target.resolve().relative_to(root)
                except ValueError:
                    continue
                if rel.parts and rel.parts[0].casefold() == "games":
                    linked_games.add(target.resolve())
        for game in game_pages:
            if game.resolve() not in linked_games:
                add_issue(issues, "error", root, game, "Game report is not linked from the generated homepage.")

    sitemap = root / "sitemap.xml"
    sitemap_urls: list[str] = []
    if not sitemap.is_file():
        add_issue(issues, "error", root, root, "Missing sitemap.xml.")
    else:
        try:
            tree = ET.parse(sitemap)
            sitemap_root = tree.getroot()
            if not sitemap_root.tag.casefold().endswith("urlset"):
                add_issue(issues, "error", root, sitemap, "The sitemap root element must be urlset.")
            for element in sitemap_root.iter():
                if element.tag.casefold().endswith("loc") and element.text:
                    sitemap_urls.append(element.text.strip())
            if not sitemap_urls:
                add_issue(issues, "error", root, sitemap, "The sitemap contains no loc URLs.")
        except (ET.ParseError, OSError, UnicodeError) as exc:
            add_issue(issues, "error", root, sitemap, f"Invalid sitemap XML: {exc}")

    sitemap_paths: set[Path] = set()
    for url in sitemap_urls:
        target, _ = local_target(root, root / "index.html", url)
        if target is None:
            add_issue(issues, "warning", root, sitemap, f"Sitemap URL is not on the AVOPS2 Pages host: {url}")
        elif not target.is_file():
            add_issue(issues, "error", root, sitemap, f"Sitemap URL does not resolve to a generated file: {url}")
        else:
            sitemap_paths.add(target.resolve())

    if sitemap.is_file():
        for game in game_pages:
            if game.resolve() not in sitemap_paths:
                add_issue(issues, "error", root, sitemap, f"Game report is missing from sitemap.xml: {relative_name(root, game)}")
        if homepage_path not in sitemap_paths:
            add_issue(issues, "error", root, sitemap, "The homepage is missing from sitemap.xml.")

    robots = root / "robots.txt"
    if not robots.is_file():
        add_issue(issues, "error", root, root, "Missing robots.txt.")
    else:
        robots_text = robots.read_text(encoding="utf-8", errors="replace")
        sitemap_lines = [
            line.split(":", 1)[1].strip()
            for line in robots_text.splitlines()
            if line.casefold().startswith("sitemap:")
        ]
        if not sitemap_lines:
            add_issue(issues, "error", root, robots, "robots.txt does not declare a Sitemap URL.")
        for url in sitemap_lines:
            target, _ = local_target(root, root / "index.html", url)
            if target is None or target.resolve() != sitemap.resolve():
                add_issue(issues, "error", root, robots, f"robots.txt points to an unexpected sitemap URL: {url}")

    css_files = sorted(root.rglob("*.css"), key=lambda item: item.as_posix().casefold())
    css_pattern = re.compile(r"url\(\s*(['\"]?)(.*?)\1\s*\)|@import\s+(['\"])(.*?)\3", re.IGNORECASE)
    for css in css_files:
        try:
            css_text = css.read_text(encoding="utf-8")
        except (OSError, UnicodeError) as exc:
            add_issue(issues, "error", root, css, f"Could not read CSS as UTF-8: {exc}")
            continue
        for match in css_pattern.finditer(css_text):
            value = (match.group(2) or match.group(4) or "").strip()
            target, _ = local_target(root, css, value)
            if target is not None and not target.is_file():
                add_issue(issues, "error", root, css, f"Broken local CSS asset reference: {value}")

    return issues, len(html_files)


def write_summary(issues: list[Issue], page_count: int) -> None:
    errors = [item for item in issues if item.severity == "error"]
    warnings = [item for item in issues if item.severity == "warning"]
    lines = [
        "## AVOPS2 Website Quality Guard",
        "",
        f"- HTML pages scanned: **{page_count}**",
        f"- Errors: **{len(errors)}**",
        f"- Warnings: **{len(warnings)}**",
        "- Checks: doctype, lang/title/description/H1, duplicate IDs, JSON-LD, image alt, safe new-tab links, local files/anchors, homepage game links, sitemap and robots.txt.",
        "",
    ]
    for severity, title in (("error", "Errors"), ("warning", "Warnings")):
        selected = [item for item in issues if item.severity == severity]
        if selected:
            lines += [f"### {title}", ""]
            lines.extend(f"- {item.path}: {item.message}" for item in selected)
            lines.append("")
    if not issues:
        lines.append("All local website quality checks passed.")
    summary_path = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary_path:
        with open(summary_path, "a", encoding="utf-8") as stream:
            stream.write("\n".join(lines) + "\n")
    else:
        print("\n".join(lines))
    for item in issues:
        safe = item.message.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")
        command = "error" if item.severity == "error" else "warning"
        print(f"::{command} file={item.path}::{safe}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--site", type=Path, default=Path("_site"), help="Generated static-site directory.")
    args = parser.parse_args()
    issues, page_count = check_site(args.site)
    write_summary(issues, page_count)
    return 1 if any(item.severity == "error" for item in issues) else 0


if __name__ == "__main__":
    raise SystemExit(main())
