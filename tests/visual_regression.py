#!/usr/bin/env python3
"""Run AVOPS2's headless PS2 BIOS checkpoints and compare an approved baseline."""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import subprocess
import sys
from pathlib import Path
from typing import Any

BIOS_SHA256 = "f609ed1ca62437519828cdd824b5ea79417fd756e71a4178443483e3781fedd2"


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def read_ppm(path: Path) -> tuple[int, int, bytes]:
    data = path.read_bytes()
    match = re.match(rb"\\AP6 ([0-9]+) ([0-9]+) 255\\n", data)
    if not match:
        raise ValueError(f"{path.name}: invalid P6 PPM header")
    width, height = int(match.group(1)), int(match.group(2))
    pixels = data[match.end():]
    expected = width * height * 3
    if width < 320 or height < 200 or len(pixels) != expected:
        raise ValueError(
            f"{path.name}: invalid image size {width}x{height}, "
            f"pixel bytes {len(pixels)}, expected {expected}"
        )
    return width, height, pixels


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--headless", required=True, type=Path)
    parser.add_argument("--bios", required=True, type=Path)
    parser.add_argument("--frames", type=int, default=600)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--baseline", type=Path, required=True)
    args = parser.parse_args()

    if not 120 <= args.frames <= 3600:
        parser.error("--frames must be between 120 and 3600")

    headless = args.headless.resolve()
    bios = args.bios.resolve()
    out = args.out.resolve()
    baseline_path = args.baseline.resolve()
    out.mkdir(parents=True, exist_ok=True)

    if not headless.is_file():
        raise SystemExit(f"headless executable not found: {headless}")
    if not bios.is_file():
        raise SystemExit(f"BIOS file not found: {bios}")

    actual_bios_sha = sha256_file(bios)
    if actual_bios_sha != BIOS_SHA256:
        raise SystemExit(
            "BIOS SHA-256 does not match the pinned PS2 BIOS used for this test. "
            f"Expected {BIOS_SHA256}; received {actual_bios_sha}."
        )

    checkpoints = sorted({frame for frame in (1, 60, 120, 240, 360, args.frames)
                          if frame <= args.frames})
    command = [
        str(headless), str(bios), str(args.frames),
        *(f"s{frame}" for frame in checkpoints),
    ]

    print("Running:", " ".join(command))
    try:
        result = subprocess.run(
            command,
            cwd=out,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            timeout=max(180, args.frames),
            check=False,
        )
        run_log = result.stdout
    except subprocess.TimeoutExpired as exc:
        captured = exc.stdout or ""
        if isinstance(captured, bytes):
            captured = captured.decode("utf-8", errors="replace")
        (out / "headless.log").write_text(captured, encoding="utf-8")
        raise SystemExit("headless BIOS run exceeded its timeout") from exc

    (out / "headless.log").write_text(run_log, encoding="utf-8")
    if result.returncode != 0:
        print(run_log)
        raise SystemExit(f"headless exited with code {result.returncode}")
    if f"== {args.frames} frames" not in run_log or "vram hash=" not in run_log:
        raise SystemExit("headless did not produce its expected completion summary")

    results: dict[str, dict[str, Any]] = {}
    dimensions: tuple[int, int] | None = None
    for frame in checkpoints:
        image_path = out / f"s{frame}.ppm"
        if not image_path.is_file():
            raise SystemExit(f"missing BIOS screenshot: {image_path.name}")
        width, height, pixels = read_ppm(image_path)
        if dimensions is None:
            dimensions = (width, height)
        elif dimensions != (width, height):
            raise SystemExit("BIOS screenshot dimensions changed between checkpoints")

        non_black = sum(
            1 for offset in range(0, len(pixels), 3)
            if pixels[offset] or pixels[offset + 1] or pixels[offset + 2]
        )
        results[str(frame)] = {
            "sha256": sha256_file(image_path),
            "width": width,
            "height": height,
            "non_black_pixels": non_black,
            "non_black_ratio": round(non_black / (width * height), 6),
        }

    final_stats = results[str(args.frames)]
    if final_stats["non_black_ratio"] < 0.005:
        raise SystemExit(
            "final BIOS frame is nearly black "
            f"({final_stats['non_black_ratio']:.3%} non-black pixels)"
        )

    report: dict[str, Any] = {
        "schema_version": 1,
        "bios_sha256": actual_bios_sha,
        "frame_count": args.frames,
        "checkpoints": results,
        "comparison": "capture-only",
    }

    if baseline_path.is_file():
        baseline = json.loads(baseline_path.read_text(encoding="utf-8"))
        if baseline.get("bios_sha256") != actual_bios_sha:
            raise SystemExit("baseline BIOS SHA-256 does not match the tested BIOS")
        if baseline.get("frame_count") != args.frames:
            raise SystemExit(
                "baseline frame_count differs; use the baseline's frame count "
                "or approve a new baseline"
            )

        mismatches = []
        expected_frames = baseline.get("checkpoints", {})
        for frame, current in results.items():
            expected = expected_frames.get(frame, {})
            if expected.get("sha256") != current["sha256"]:
                mismatches.append(frame)

        report["comparison"] = "failed" if mismatches else "matched"
        report["mismatched_frames"] = mismatches
        (out / "visual-report.json").write_text(
            json.dumps(report, indent=2) + "\\n", encoding="utf-8"
        )
        if mismatches:
            raise SystemExit(
                "BIOS visual regression: screenshot hashes changed at frames "
                + ", ".join(mismatches)
            )
        print("BIOS visual regression: all checkpoint hashes match.")
    else:
        candidate = {
            "schema_version": 1,
            "bios_sha256": actual_bios_sha,
            "frame_count": args.frames,
            "checkpoints": {
                frame: {"sha256": item["sha256"],
                        "width": item["width"], "height": item["height"]}
                for frame, item in results.items()
            },
        }
        (out / "visual-baseline-candidate.json").write_text(
            json.dumps(candidate, indent=2) + "\\n", encoding="utf-8"
        )
        report["comparison"] = "capture-only; baseline not approved yet"
        (out / "visual-report.json").write_text(
            json.dumps(report, indent=2) + "\\n", encoding="utf-8"
        )
        print(
            "No approved baseline exists yet. Screenshots and "
            "visual-baseline-candidate.json were written for review."
        )

    print(json.dumps(report, indent=2))
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, ValueError, json.JSONDecodeError) as error:
        print(f"visual regression error: {error}", file=sys.stderr)
        raise SystemExit(1)
