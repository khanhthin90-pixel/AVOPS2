#!/usr/bin/env python3
"""Generate the AVOPS2 Download History page from the reviewed release catalog."""
from __future__ import annotations

import argparse
import html
import json
import re
import xml.etree.ElementTree as ET
from datetime import datetime
from pathlib import Path
from urllib.parse import urlsplit

BASE_URL = "https://khanhthin90-pixel.github.io/AVOPS2/"
SITEMAP_NS = "http://www.sitemaps.org/schemas/sitemap/0.9"


def esc(value: object) -> str:
    return html.escape(str(value or ""), quote=True)


def format_size(value: object) -> str:
    try:
        size = int(value)
    except (TypeError, ValueError):
        return "Size unavailable"
    units = ("B", "KB", "MB", "GB")
    number = float(size)
    for unit in units:
        if number < 1024 or unit == units[-1]:
            return f"{number:.1f} {unit}" if unit != "B" else f"{int(number)} B"
        number /= 1024
    return f"{number:.1f} GB"


def format_date(value: str) -> str:
    if not value:
        return "Date unavailable"
    try:
        parsed = datetime.fromisoformat(value.replace("Z", "+00:00"))
        return parsed.strftime("%Y-%m-%d %H:%M UTC")
    except ValueError:
        return value


def safe_release_url(value: str, fallback: str) -> str:
    parsed = urlsplit(value or "")
    if parsed.scheme == "https" and parsed.netloc == "github.com":
        return value
    return fallback


def render_asset(asset: dict) -> str:
    name = str(asset.get("name") or "Unnamed asset")
    url = safe_release_url(str(asset.get("browser_download_url") or ""), "#")
    size = format_size(asset.get("size"))
    downloads = asset.get("download_count")
    download_text = f"{int(downloads):,} downloads" if isinstance(downloads, (int, float)) else "Download count unavailable"
    digest = str(asset.get("sha256") or "")
    checksum = (
        f'<div class="hash"><span>SHA-256</span><code>{esc(digest)}</code></div>'
        if re.fullmatch(r"[0-9a-f]{64}", digest)
        else '<div class="hash muted">SHA-256 is recorded in the release checksum manifest.</div>'
    )
    return (
        '<li class="asset">'
        f'<div class="asset-main"><a href="{esc(url)}">{esc(name)} ↗</a>'
        f'<span class="muted">{esc(size)} · {esc(download_text)}</span></div>'
        f"{checksum}</li>"
    )


def render_release(release: dict, index: int) -> str:
    tag = str(release.get("tag_name") or "Unknown version")
    name = str(release.get("name") or tag)
    url = safe_release_url(str(release.get("html_url") or ""), "#")
    prerelease = bool(release.get("prerelease"))
    published = format_date(str(release.get("published_at") or ""))
    assets = [
        asset for asset in (release.get("assets") or [])
        if isinstance(asset, dict)
        and not str(asset.get("name") or "").casefold().endswith("-sha256sums.txt")
    ]
    asset_html = "\n".join(render_asset(asset) for asset in assets) or '<li class="muted">No downloadable assets are listed for this release.</li>'
    body = str(release.get("body") or "").strip()
    notes = (
        f'<details class="notes"><summary>Release notes</summary><pre>{esc(body)}</pre></details>'
        if body else '<p class="muted">No release notes were provided.</p>'
    )
    latest = '<span class="pill">Latest</span>' if index == 0 else ""
    channel = '<span class="pill prerelease">Pre-release</span>' if prerelease else '<span class="pill stable">Published</span>'
    return f"""
<article class="release">
  <div class="release-head">
    <div><div class="eyebrow">AVOPS2 RELEASE · {esc(published)}</div><h2>{esc(name)} {latest}</h2><p class="tag">{esc(tag)} · {channel}</p></div>
    <a class="release-link" href="{esc(url)}">GitHub Release ↗</a>
  </div>
  <ul class="assets">{asset_html}</ul>
  {notes}
</article>
"""


def render_page(releases: list[dict], generated_at: str) -> str:
    if releases:
        latest = releases[0]
        latest_summary = (
            f'<p class="lead">Latest published version: <strong>{esc(latest.get("tag_name"))}</strong>. '
            f'<a href="{esc(safe_release_url(str(latest.get("html_url") or ""), "#"))}">Open the latest GitHub Release ↗</a></p>'
        )
        release_cards = "\n".join(render_release(item, index) for index, item in enumerate(releases))
    else:
        latest_summary = '<p class="lead">No public AVOPS2 releases have been published yet.</p>'
        release_cards = (
            '<section class="empty"><h2>No downloads yet</h2>'
            '<p>When a maintainer publishes an AVOPS2 GitHub Release with a validated Windows ZIP, its version, download links and SHA-256 checksums will appear here.</p>'
            '<a href="https://github.com/khanhthin90-pixel/AVOPS2/releases">View GitHub Releases ↗</a></section>'
        )
    return f"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>AVOPS2 Downloads and Release History</title>
<meta name="description" content="Official AVOPS2 release downloads, version history, release notes and SHA-256 checksums.">
<meta name="robots" content="index, follow">
<link rel="canonical" href="{BASE_URL}downloads.html">
<style>
:root{{color-scheme:dark;--bg:#080b13;--panel:#101725;--text:#f4f7ff;--muted:#9baac0;--line:#26344a;--accent:#78e6d0;--blue:#8daeff}}
*{{box-sizing:border-box}}body{{margin:0;background:radial-gradient(850px 460px at 90% -8%,#203d69 0%,transparent 62%),var(--bg);color:var(--text);font:16px/1.7 system-ui,-apple-system,"Segoe UI",sans-serif}}
.wrap{{width:min(980px,calc(100% - 36px));margin:auto}}header{{padding:20px 0;border-bottom:1px solid var(--line)}}
a{{color:var(--accent);text-decoration:none}}a:hover{{text-decoration:underline}}
.hero{{padding:52px 0 24px}}.eyebrow{{color:var(--accent);font-weight:750;letter-spacing:.13em;text-transform:uppercase;font-size:.78rem}}
h1{{font-size:clamp(2.2rem,6vw,3.8rem);line-height:1.08;letter-spacing:-.05em;margin:12px 0}}h2{{font-size:1.4rem;line-height:1.2;margin:0 0 8px}}
.lead,.muted{{color:var(--muted)}}.release,.empty{{background:linear-gradient(145deg,#141e2e,#0e1522);border:1px solid #2b3a50;border-radius:16px;padding:22px;margin:18px 0}}
.release-head{{display:flex;align-items:flex-start;justify-content:space-between;gap:18px;flex-wrap:wrap}}.tag{{color:var(--muted);margin:4px 0 16px}}
.pill{{display:inline-block;border:1px solid #32664a;background:#142c22;color:#8ce6b4;padding:2px 9px;border-radius:8px;font-size:.72rem;vertical-align:middle}}
.prerelease{{border-color:#805f2f;background:#382d18;color:#ffd58a}}.release-link{{white-space:nowrap;border:1px solid #344761;border-radius:9px;padding:7px 11px}}
.assets{{list-style:none;margin:0;padding:0}}.asset{{border-top:1px solid var(--line);padding:14px 0}}.asset-main{{display:flex;justify-content:space-between;gap:12px;flex-wrap:wrap}}.asset-main a{{font-weight:800}}
.hash{{display:grid;grid-template-columns:80px minmax(0,1fr);gap:10px;margin-top:8px;color:var(--muted);font-size:.82rem}}code{{overflow-wrap:anywhere;color:#cfe4ff;font-size:.82rem}}
.notes{{margin-top:12px;border-top:1px solid var(--line);padding-top:12px}}summary{{cursor:pointer;color:var(--accent);font-weight:700}}pre{{white-space:pre-wrap;overflow-wrap:anywhere;background:#08101b;border:1px solid var(--line);padding:14px;border-radius:10px;color:#c3d0df;font: .88rem/1.6 ui-monospace,Consolas,monospace}}
.empty{{text-align:center;padding:36px}}footer{{border-top:1px solid var(--line);margin-top:36px;padding:22px 0;color:var(--muted);font-size:.9rem}}
@media(max-width:600px){{.wrap{{width:calc(100% - 28px)}}.release{{padding:16px}}.hash{{grid-template-columns:1fr;gap:2px}}}}
</style>
</head>
<body>
<header><div class="wrap"><a href="./">AVOPS2 HOME</a> / Downloads and release history</div></header>
<main class="wrap">
<div class="hero"><div class="eyebrow">OFFICIAL DOWNLOAD RECORD</div><h1>Downloads &amp; Release History</h1>{latest_summary}
<p class="muted">Generated from published GitHub Releases. SHA-256 values are provided for checking downloaded files; they do not certify that a program is safe or bug-free.</p></div>
{release_cards}
</main>
<footer><div class="wrap">AVOPS2 is experimental software. Read the release notes and verify the SHA-256 checksum before using a downloaded package. <span class="muted">Catalog updated {esc(format_date(generated_at))}.</span></div></footer>
</body>
</html>
"""


def update_homepage(site_root: Path, releases: list[dict]) -> None:
    homepage = site_root / "index.html"
    if not homepage.is_file():
        raise ValueError("Generated website is missing index.html.")
    source = homepage.read_text(encoding="utf-8")
    if 'id="latest-release-link"' not in source:
        raise ValueError('Homepage is missing the id="latest-release-link" download button.')
    if releases:
        latest = releases[0]
        tag = str(latest.get("tag_name") or "Latest release")
        label = f"Download History · Latest {tag}"
        version = json.dumps(tag, ensure_ascii=False)
        source = re.sub(
            r'("softwareVersion"\s*:\s*)"[^"]*"',
            lambda match: match.group(1) + version,
            source,
            count=1,
        )
    else:
        label = "Download History"
    source = re.sub(
        r'(<a\b[^>]*\bid="latest-release-link"[^>]*>).*?(</a>)',
        lambda match: match.group(1) + esc(label) + match.group(2),
        source,
        count=1,
        flags=re.IGNORECASE | re.DOTALL,
    )
    homepage.write_text(source, encoding="utf-8")


def update_sitemap(site_root: Path) -> None:
    sitemap = site_root / "sitemap.xml"
    if not sitemap.is_file():
        raise ValueError("Generated website is missing sitemap.xml.")
    ET.register_namespace("", SITEMAP_NS)
    tree = ET.parse(sitemap)
    root = tree.getroot()
    if not root.tag.endswith("urlset"):
        raise ValueError("Generated sitemap does not have a urlset root.")
    target_url = BASE_URL + "downloads.html"
    existing = {
        (node.text or "").strip()
        for node in root.iter()
        if node.tag.endswith("loc")
    }
    if target_url not in existing:
        url = ET.SubElement(root, f"{{{SITEMAP_NS}}}url")
        loc = ET.SubElement(url, f"{{{SITEMAP_NS}}}loc")
        loc.text = target_url
    tree.write(sitemap, encoding="utf-8", xml_declaration=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path("."), help="Repository root.")
    parser.add_argument("--site", type=Path, default=Path("_site"), help="Generated site directory.")
    args = parser.parse_args()

    root = args.root.resolve()
    site = args.site.resolve()
    catalog_path = root / "releases" / "releases.json"
    try:
        catalog = json.loads(catalog_path.read_text(encoding="utf-8"))
        if catalog.get("schema_version") != 1 or not isinstance(catalog.get("releases"), list):
            raise ValueError("Release catalog has an unsupported schema.")
        releases = [item for item in catalog["releases"] if isinstance(item, dict)]
        releases.sort(key=lambda item: str(item.get("published_at") or ""), reverse=True)
        if not site.is_dir():
            raise ValueError(f"Generated site directory does not exist: {site}")
        (site / "downloads.html").write_text(
            render_page(releases, str(catalog.get("updated_at") or "")), encoding="utf-8"
        )
        update_homepage(site, releases)
        update_sitemap(site)
    except (OSError, UnicodeError, json.JSONDecodeError, ET.ParseError, ValueError) as exc:
        raise SystemExit(f"Release history generation failed: {exc}") from exc

    print(f"Generated downloads.html for {len(releases)} published release(s).")
    print("Updated latest-version link and sitemap in the temporary website artifact.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
