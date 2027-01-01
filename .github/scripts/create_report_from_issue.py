#!/usr/bin/env python3
"""Create a safe, reviewable HTML game report from an AVOPS2 GitHub Issue Form."""
from __future__ import annotations

import html
import os
import re
import unicodedata
from html.parser import HTMLParser
from pathlib import Path


STATUS_CLASSES = {
    "Playable": "playable",
    "In-game": "ingame",
    "Menu": "menu",
    "Boot": "boot",
    "Nothing": "nothing",
}
STATUS_LOOKUP = {key.casefold(): key for key in STATUS_CLASSES}
BLOCKED_TITLES = {
    "game", "a game", "the game", "unknown", "unknown game", "test",
    "help", "please help", "not a game", "game name", "game title",
    "enter game name", "your game", "avops2", "game report",
}


class ValidationError(Exception):
    pass


class FirstHeadingParser(HTMLParser):
    def __init__(self) -> None:
        super().__init__(convert_charrefs=True)
        self.in_h1 = False
        self.parts: list[str] = []
        self.done = False

    def handle_starttag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        if tag.lower() == "h1" and not self.done:
            self.in_h1 = True

    def handle_data(self, data: str) -> None:
        if self.in_h1:
            self.parts.append(data)

    def handle_endtag(self, tag: str) -> None:
        if tag.lower() == "h1" and self.in_h1:
            self.in_h1 = False
            self.done = True


def field(body: str, label: str) -> str:
    pattern = re.compile(
        rf"^###\s+{re.escape(label)}\s*\r?\n(.*?)(?=^###\s|\Z)",
        re.MULTILINE | re.DOTALL,
    )
    match = pattern.search(body)
    if not match:
        return ""
    value = match.group(1).strip()
    if value.casefold() in {"_no response_", "no response"}:
        return ""
    return value


def clean_one_line(value: str) -> str:
    return re.sub(r"\s+", " ", value).strip()


def normalise_title(value: str) -> str:
    raw = unicodedata.normalize("NFKD", value).encode("ascii", "ignore").decode()
    return re.sub(r"[^a-z0-9]+", "", raw.casefold())


def make_slug(value: str) -> str:
    ascii_value = unicodedata.normalize("NFKD", value).encode("ascii", "ignore").decode().lower()
    slug = re.sub(r"[^a-z0-9]+", "-", ascii_value).strip("-")[:64].rstrip("-")
    if not slug:
        raise ValidationError("Tên game không tạo được tên file hợp lệ. Hãy nhập tên game chính thức bằng chữ hoặc số.")
    return slug


def safe_text(value: str) -> str:
    return html.escape(value, quote=True)


def render_text(value: str) -> str:
    return safe_text(value).replace("\r\n", "\n").replace("\r", "\n").replace("\n", "<br>\n")


def render_code(value: str) -> str:
    return safe_text(value).replace("\r\n", "\n").replace("\r", "\n")


def set_output(name: str, value: str) -> None:
    output = os.environ.get("GITHUB_OUTPUT")
    if not output:
        return
    safe_value = str(value).replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")
    with open(output, "a", encoding="utf-8") as stream:
        stream.write(f"{name}={safe_value}\n")


def validate_and_generate() -> tuple[str, str]:
    issue_title = os.environ.get("ISSUE_TITLE", "")
    issue_body = os.environ.get("ISSUE_BODY", "")
    issue_url = os.environ.get("ISSUE_URL", "")
    issue_number = os.environ.get("ISSUE_NUMBER", "")

    if not issue_title.startswith("[AVOPS2 Game Report]"):
        raise ValidationError("Issue này không được tạo bằng biểu mẫu AVOPS2 Game Compatibility Report.")
    if not issue_number.isdigit():
        raise ValidationError("Không đọc được số Issue của GitHub.")

    game_title = clean_one_line(field(issue_body, "Game title"))
    serial = clean_one_line(field(issue_body, "Game serial / product code"))
    version = clean_one_line(field(issue_body, "AVOPS2 version / build"))
    bios = clean_one_line(field(issue_body, "PS2 BIOS model / version"))
    status_input = clean_one_line(field(issue_body, "Compatibility status"))
    environment = field(issue_body, "Test environment")
    summary = field(issue_body, "Test result summary")
    known_issues = field(issue_body, "Known issues")
    test_steps = field(issue_body, "Test steps")
    log_excerpt = field(issue_body, "Log excerpt")
    screenshots = field(issue_body, "Screenshots")
    confirmation = field(issue_body, "Confirmation")

    errors: list[str] = []
    if not game_title:
        errors.append("Game title is required.")
    else:
        title_key = re.sub(r"\s+", " ", game_title.casefold()).strip()
        if title_key in BLOCKED_TITLES or len(normalise_title(game_title)) < 2:
            errors.append("Game title looks like a placeholder, not a specific game name. Enter the official title shown on the disc or game screen.")
        if len(game_title) > 90:
            errors.append("Game title must be 90 characters or fewer.")
        if any(ord(ch) < 32 for ch in game_title):
            errors.append("Game title contains control characters.")
    if not version:
        errors.append("AVOPS2 version / build is required.")
    if not bios:
        errors.append("PS2 BIOS model / version is required. Enter the model/version only; do not upload BIOS files.")
    if not status_input or status_input.casefold() not in STATUS_LOOKUP:
        errors.append("Compatibility status must be one of: Playable, In-game, Menu, Boot, Nothing.")
    if not environment.strip():
        errors.append("Test environment is required.")
    if len(summary.strip()) < 12:
        errors.append("Test result summary must contain at least 12 characters.")
    if "i confirm this is a playstation game and these are my own test observations." not in confirmation.casefold():
        errors.append("Please confirm that this is a PlayStation game and the observations are your own.")
    if serial and (len(serial) > 32 or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9 ._-]*", serial)):
        errors.append("Game serial / product code contains unsupported characters.")

    if errors:
        raise ValidationError(" ".join(errors))

    status = STATUS_LOOKUP[status_input.casefold()]
    slug = make_slug(game_title)
    report_path = Path("games") / f"{slug}.html"
    games_dir = Path("games")

    if report_path.exists():
        raise ValidationError(f"A report file already exists at {report_path.as_posix()}. Please check the existing report instead of creating a duplicate.")

    target_title = normalise_title(game_title)
    if games_dir.is_dir():
        for existing in games_dir.rglob("*.html"):
            try:
                source = existing.read_text(encoding="utf-8")
            except (OSError, UnicodeError):
                continue
            parser = FirstHeadingParser()
            try:
                parser.feed(source)
                parser.close()
            except Exception:
                continue
            existing_title = clean_one_line(" ".join(parser.parts))
            if existing_title and normalise_title(existing_title) == target_title:
                raise ValidationError(f"This game already has a report: {existing.as_posix()}. Please update the existing report instead of submitting a duplicate.")
            if serial and serial.casefold() in source.casefold():
                raise ValidationError(f"The serial/product code {serial} already appears in {existing.as_posix()}. Please check whether this is a duplicate report.")

    description = clean_one_line(summary)
    if len(description) > 157:
        description = description[:154].rstrip() + "..."

    issue_href = issue_url if issue_url.startswith("https://github.com/khanhthin90-pixel/AVOPS2/issues/") else "https://github.com/khanhthin90-pixel/AVOPS2/issues"

    def section(heading: str, value: str, code: bool = False) -> str:
        if not value.strip():
            return ""
        content = f"<pre>{render_code(value)}</pre>" if code else f"<div class=\"panel\">{render_text(value)}</div>"
        return f"<section><h2>{safe_text(heading)}</h2>{content}</section>"

    details = [
        ("Game serial / product code", serial or "Not provided"),
        ("AVOPS2 version / build", version),
        ("PS2 BIOS model / version", bios),
        ("Test environment", environment),
    ]
    detail_rows = "\n".join(
        f"<tr><th>{safe_text(label)}</th><td>{render_text(value)}</td></tr>"
        for label, value in details
    )

    page = f"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>{safe_text(game_title)} — AVOPS2 Compatibility Report</title>
<meta name="description" content="{safe_text(description)}">
<meta name="robots" content="index, follow">
<style>
:root{{color-scheme:dark;--bg:#080b13;--panel:#101725;--text:#f4f7ff;--muted:#9baac0;--line:#26344a;--accent:#78e6d0;--blue:#8daeff}}
*{{box-sizing:border-box}}
body{{margin:0;background:radial-gradient(850px 460px at 90% -8%,#203d69 0%,transparent 62%),radial-gradient(650px 380px at -12% 24%,#123b43 0%,transparent 60%),var(--bg);color:var(--text);font:16px/1.7 system-ui,-apple-system,"Segoe UI",sans-serif}}
.wrap{{width:min(980px,calc(100% - 36px));margin:auto}}
header{{padding:20px 0;border-bottom:1px solid var(--line)}}
a{{color:var(--accent);text-decoration:none}}a:hover{{text-decoration:underline}}
.hero{{padding:56px 0 28px}}.eyebrow{{color:var(--accent);font-weight:750;letter-spacing:.15em;text-transform:uppercase;font-size:.8rem}}
h1{{font-size:clamp(2rem,6vw,3.8rem);line-height:1.08;letter-spacing:-.05em;margin:12px 0}}
h2{{font-size:1.3rem;margin:30px 0 10px;color:var(--accent)}}
p,li,td{{color:#c3d0df}}.panel,pre{{background:linear-gradient(145deg,#141e2e,#0e1522);border:1px solid #2b3a50;border-radius:14px;padding:18px;margin:12px 0;white-space:pre-wrap;overflow-wrap:anywhere}}
.status{{display:inline-block;border:1px solid #365b83;background:#172b43;color:#8abaff;border-radius:8px;padding:4px 10px;font-size:.82rem;font-weight:800}}
.status.playable{{color:#8ce6b4;border-color:#32664a;background:#142c22}}
.status.menu{{color:#ffd58a;border-color:#805f2f;background:#382d18}}
.status.boot,.status.nothing{{color:#ffaaa8;border-color:#753a3a;background:#301b20}}
table{{width:100%;border-collapse:collapse;background:#101725;border:1px solid var(--line);border-radius:12px;overflow:hidden}}
th,td{{text-align:left;vertical-align:top;padding:11px 13px;border-bottom:1px solid var(--line)}}
th{{width:230px;color:#a9bdd5}}footer{{border-top:1px solid var(--line);margin-top:40px;padding:22px 0;color:var(--muted);font-size:.9rem}}
@media(max-width:600px){{.wrap{{width:calc(100% - 28px)}}th{{width:38%}}}}
</style>
</head>
<body>
<header><div class="wrap"><a href="../">AVOPS2 HOME</a> / Community game report</div></header>
<main class="wrap">
<div class="hero">
<div class="eyebrow">COMMUNITY SUBMISSION · REVIEWED THROUGH GITHUB</div>
<h1>{safe_text(game_title)}</h1>
<span class="status {STATUS_CLASSES[status]}">{safe_text(status)}</span>
<div class="panel">{render_text(summary)}</div>
</div>
<section><h2>Test details</h2><table>{detail_rows}</table></section>
{section("Test steps", test_steps)}
{section("Known issues", known_issues)}
{section("Log excerpt", log_excerpt, code=True)}
{section("Screenshots and attachments", screenshots)}
<section><h2>Source and verification</h2>
<div class="panel">Community-submitted test information. Results can vary by AVOPS2 build, BIOS and hardware. The original Issue contains the submitter's attachments and discussion.<br><a href="{safe_text(issue_href)}" rel="nofollow noopener noreferrer">Open original GitHub report</a></div>
</section>
<a href="../">← Back to AVOPS2 compatibility list</a>
</main>
<footer><div class="wrap">AVOPS2 experimental compatibility record. A status does not imply a complete-game playthrough unless explicitly verified.</div></footer>
</body>
</html>
"""

    report_path.parent.mkdir(parents=True, exist_ok=True)
    report_path.write_text(page, encoding="utf-8")
    return report_path.as_posix(), game_title


def main() -> int:
    try:
        path, title = validate_and_generate()
    except ValidationError as exc:
        message = clean_one_line(str(exc))
        set_output("valid", "false")
        set_output("error", message)
        print(f"REPORT_VALIDATION_FAILED: {message}")
        return 0
    set_output("valid", "true")
    set_output("report_path", path)
    set_output("game_title", title)
    print(f"Generated {path} for {title}.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
