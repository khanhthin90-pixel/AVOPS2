#!/usr/bin/env python3
"""Verify that public GitHub Pages serves the exact files produced by a build."""
from __future__ import annotations
import argparse
import hashlib
import json
import os
import re
import sys
import time
from pathlib import PurePosixPath
from urllib.error import HTTPError, URLError
from urllib.parse import quote, urlencode, urljoin, urlsplit, urlunsplit
from urllib.request import Request, urlopen

MANIFEST_NAME = "avops2-pages-build.json"
REQUIRED_FILES = {"index.html", "downloads.html", "sitemap.xml", "robots.txt"}
MAX_MANIFEST_BYTES = 2 * 1024 * 1024
MAX_FILE_BYTES = 64 * 1024 * 1024


class VerificationError(RuntimeError):
    pass


def validate_site_path(value: object) -> str:
    if not isinstance(value, str) or not value or value.startswith("/") or "\\" in value:
        raise VerificationError(f"Invalid path in live manifest: {value!r}")
    parts = value.split("/")
    if any(part in {"", ".", ".."} for part in parts) or ":" in parts[0]:
        raise VerificationError(f"Unsafe or URL-like path in live manifest: {value!r}")
    return PurePosixPath(*parts).as_posix()


def validate_manifest(payload: bytes, expected_sha: str = "") -> tuple[str, list[dict]]:
    try:
        manifest = json.loads(payload.decode("utf-8"))
    except (UnicodeError, json.JSONDecodeError) as exc:
        raise VerificationError(f"Live build manifest is not valid UTF-8 JSON: {exc}") from exc
    if not isinstance(manifest, dict) or manifest.get("schema_version") != 1:
        raise VerificationError("Live build manifest has an unsupported schema.")
    source_sha = str(manifest.get("source_commit") or "").lower()
    if not re.fullmatch(r"[0-9a-f]{40}", source_sha):
        raise VerificationError("Live build manifest does not contain a full source commit SHA.")
    if expected_sha and source_sha != expected_sha.lower():
        raise VerificationError(f"Pages is serving commit {source_sha}; expected {expected_sha.lower()}.")

    files = manifest.get("files")
    if not isinstance(files, list) or not files:
        raise VerificationError("Live build manifest contains no file checksums.")
    normalized, seen = [], set()
    for item in files:
        if not isinstance(item, dict):
            raise VerificationError("Live build manifest contains a malformed file entry.")
        path = validate_site_path(item.get("path"))
        if path in seen:
            raise VerificationError(f"Duplicate path in live build manifest: {path}")
        seen.add(path)
        digest = str(item.get("sha256") or "").lower()
        size = item.get("size_bytes")
        if not re.fullmatch(r"[0-9a-f]{64}", digest):
            raise VerificationError(f"Invalid SHA-256 value for {path}.")
        if not isinstance(size, int) or isinstance(size, bool) or size < 0:
            raise VerificationError(f"Invalid file size for {path}.")
        normalized.append({"path": path, "sha256": digest, "size_bytes": size})
    missing = sorted(REQUIRED_FILES - seen)
    if missing:
        raise VerificationError("Manifest omits required files: " + ", ".join(missing))
    if not any(p.startswith("games/") and p.endswith(".html") for p in seen):
        raise VerificationError("Manifest does not list any game reports.")
    if manifest.get("file_count") != len(normalized):
        raise VerificationError("Manifest file_count does not match its file list.")
    return source_sha, normalized


def add_probe(url: str, probe: str) -> str:
    parsed = urlsplit(url)
    extra = urlencode({"avops2_live_probe": probe})
    query = f"{parsed.query}&{extra}" if parsed.query else extra
    return urlunsplit((parsed.scheme, parsed.netloc, parsed.path, query, ""))


def fetch_bytes(url: str, timeout: int, limit: int) -> bytes:
    request = Request(url, headers={
        "User-Agent": "AVOPS2-Pages-Live-Verifier/1.0",
        "Accept": "*/*",
        "Cache-Control": "no-cache, no-store, max-age=0",
        "Pragma": "no-cache",
    })
    try:
        with urlopen(request, timeout=timeout) as response:
            if getattr(response, "status", 200) != 200:
                raise VerificationError(f"Unexpected HTTP status for {url}: {response.status}")
            data = response.read(limit + 1)
    except HTTPError as exc:
        raise VerificationError(f"HTTP {exc.code} for {url}") from exc
    except (URLError, TimeoutError, OSError) as exc:
        raise VerificationError(f"Request failed for {url}: {exc}") from exc
    if len(data) > limit:
        raise VerificationError(f"Response exceeded {limit} bytes: {url}")
    return data


def make_url(base_url: str, path: str, probe: str) -> str:
    return add_probe(urljoin(base_url.rstrip("/") + "/", quote(path, safe="/-._~")), probe)


def verify_once(base_url: str, expected_sha: str, timeout: int, attempt: int) -> tuple[str, int, list[str]]:
    probe = f"{expected_sha or 'latest'}-{attempt}-{time.time_ns()}"
    raw = fetch_bytes(make_url(base_url, MANIFEST_NAME, probe), timeout, MAX_MANIFEST_BYTES)
    source_sha, files = validate_manifest(raw, expected_sha)
    failures, verified = [], 0

    # Check the actual site root URL as well as the explicit index.html asset.
    index_entry = next(item for item in files if item["path"] == "index.html")
    try:
        root_body = fetch_bytes(add_probe(base_url.rstrip("/") + "/", probe), timeout, MAX_FILE_BYTES)
        root_sha = hashlib.sha256(root_body).hexdigest()
        if len(root_body) != index_entry["size_bytes"] or root_sha != index_entry["sha256"]:
            failures.append("homepage /: live content does not match the index.html build checksum")
        else:
            verified += 1
    except VerificationError as exc:
        failures.append(f"homepage /: {exc}")

    for item in files:
        path = item["path"]
        try:
            body = fetch_bytes(make_url(base_url, path, probe), timeout, MAX_FILE_BYTES)
            actual_sha = hashlib.sha256(body).hexdigest()
            if len(body) != item["size_bytes"]:
                failures.append(f"{path}: size mismatch (live {len(body)}, expected {item['size_bytes']})")
            elif actual_sha != item["sha256"]:
                failures.append(f"{path}: SHA-256 mismatch (live {actual_sha}, expected {item['sha256']})")
            else:
                verified += 1
        except VerificationError as exc:
            failures.append(f"{path}: {exc}")
    return source_sha, verified, failures


def write_summary(expected_sha: str, actual_sha: str, checked: int, attempts: int, failures: list[str]) -> None:
    lines = [
        "## AVOPS2 Pages Live Verification",
        "",
        f"- Result: **{'FAILED' if failures else 'PASSED'}**",
        f"- Expected source commit: {expected_sha or 'latest published manifest'}",
        f"- Live source commit: {actual_sha or 'unavailable'}",
        f"- Public files verified: **{checked}**",
        f"- Attempts: **{attempts}**",
        "- Base URL: https://khanhthin90-pixel.github.io/AVOPS2/",
        "",
    ]
    if failures:
        lines += ["### Final verification errors", ""] + [f"- {item}" for item in failures[:30]]
    else:
        lines.append("The public Pages files match the deployed build manifest.")
    summary_path = os.environ.get("GITHUB_STEP_SUMMARY")
    output = "\n".join(lines) + "\n"
    if summary_path:
        with open(summary_path, "a", encoding="utf-8") as stream:
            stream.write(output)
    else:
        print(output)


def self_test() -> None:
    good = {
        "schema_version": 1, "source_commit": "b" * 40, "file_count": 5,
        "files": [{"path": p, "sha256": "c" * 64, "size_bytes": 1} for p in
                  ["index.html", "downloads.html", "sitemap.xml", "robots.txt", "games/fifa-13.html"]],
    }
    sha, files = validate_manifest(json.dumps(good).encode(), "b" * 40)
    assert sha == "b" * 40 and len(files) == 5
    for payload, expected in [
        (json.dumps(good).encode(), "a" * 40),
        (json.dumps({**good, "files": [{**good["files"][0], "path": "../secret"}] + good["files"][1:]}).encode(), ""),
    ]:
        try:
            validate_manifest(payload, expected)
        except VerificationError:
            pass
        else:
            raise AssertionError("Invalid manifest was accepted.")
    assert make_url("https://example.test/AVOPS2/", "games/fifa-13.html", "probe").startswith(
        "https://example.test/AVOPS2/games/fifa-13.html?"
    )
    print("Pages live-verifier self-test passed (commit pinning, required routes, path safety, URL construction).")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base-url", default="https://khanhthin90-pixel.github.io/AVOPS2/")
    parser.add_argument("--expected-sha", default="")
    parser.add_argument("--attempts", type=int, default=40)
    parser.add_argument("--retry-delay", type=float, default=15.0)
    parser.add_argument("--timeout", type=int, default=20)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        self_test()
        return 0
    parsed = urlsplit(args.base_url)
    if parsed.scheme != "https" or not parsed.netloc or parsed.query or parsed.fragment:
        parser.error("--base-url must be HTTPS and must not contain a query string or fragment.")
    if args.expected_sha and not re.fullmatch(r"[0-9a-fA-F]{40}", args.expected_sha):
        parser.error("--expected-sha must be a full 40-character Git SHA.")
    if args.attempts < 1 or args.retry_delay < 0 or args.timeout < 1:
        parser.error("--attempts and --timeout must be positive; retry delay cannot be negative.")

    actual_sha, verified, failures = "", 0, []
    for attempt in range(1, args.attempts + 1):
        try:
            actual_sha, verified, failures = verify_once(args.base_url, args.expected_sha, args.timeout, attempt)
            if not failures:
                write_summary(args.expected_sha, actual_sha, verified, attempt, [])
                print(f"Pages live verification passed: commit {actual_sha}; {verified} files verified on attempt {attempt}.")
                return 0
        except VerificationError as exc:
            failures = [str(exc)]
        if attempt == 1 or attempt % 5 == 0 or attempt == args.attempts:
            print(f"Attempt {attempt}/{args.attempts} did not match live Pages: " + "; ".join(failures[:3]), flush=True)
        if attempt < args.attempts:
            time.sleep(args.retry_delay)
    write_summary(args.expected_sha, actual_sha, verified, args.attempts, failures)
    print("Pages live verification failed: " + "; ".join(failures[:10]), file=sys.stderr)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
