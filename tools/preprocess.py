#!/usr/bin/env python3
"""Reference corpus preprocessor implementing RULES.md v0.2 Section 6.

Normalizes paragraphs to Unicode 16.0.0 NFC, collapses Unicode White_Space runs
to single U+0020 spaces, trims leading/trailing spaces, segments into 1-512
code-point lines, and optionally filters near-duplicates via 12-code-point
casefolded shingles at Jaccard >= 0.80.
"""

import argparse
import hashlib
import re
import sys
import unicodedata
from pathlib import Path

# Match any run of Unicode White_Space characters (same set as Python \s).
_WS_RE = re.compile(r"\s+")


def normalize_paragraph(text: str) -> str:
    """Normalize one paragraph to NFC, collapse whitespace to U+0020, and strip."""
    nfc = unicodedata.normalize("NFC", text)
    collapsed = _WS_RE.sub(" ", nfc).strip(" ")
    return collapsed


def segment_paragraph(para: str, max_cp: int = 512) -> list[str]:
    """Split a normalized non-empty paragraph into segments of 1..512 code points.

    While more than 512 code points remain, cut immediately after the last
    U+0020 among the first 512 code points, or after code point 512 if there
    is no such space. Keep the space in the preceding segment.
    """
    if not para:
        return []
    segments: list[str] = []
    pos = 0
    n = len(para)
    while n - pos > max_cp:
        window = para[pos : pos + max_cp]
        cut = window.rfind(" ")
        if cut >= 0:
            end = pos + cut + 1
        else:
            end = pos + max_cp
        segments.append(para[pos:end])
        pos = end
    if pos < n:
        segments.append(para[pos:])
    return segments


def shingles(segment: str, k: int = 12) -> frozenset[str]:
    """Return overlapping k-code-point substrings of the full-casefolded segment."""
    folded = segment.casefold()
    if len(folded) < k:
        return frozenset((folded,))
    return frozenset(folded[i : i + k] for i in range(len(folded) - k + 1))


def jaccard(a: frozenset[str], b: frozenset[str]) -> float:
    if not a and not b:
        return 1.0
    inter = len(a & b)
    if inter == 0:
        return 0.0
    return inter / (len(a) + len(b) - inter)


def filter_duplicates(
    candidates: list[str],
    reference_segments: list[str] | None = None,
    threshold: float = 0.80,
) -> list[str]:
    """Drop candidates with Jaccard >= threshold against reference or accepted segments."""
    inverted: dict[str, list[int]] = {}
    sets: list[frozenset[str]] = []

    def index_set(s: frozenset[str]) -> None:
        idx = len(sets)
        sets.append(s)
        for sh in s:
            inverted.setdefault(sh, []).append(idx)

    if reference_segments:
        for seg in reference_segments:
            index_set(shingles(seg))

    kept: list[str] = []
    for seg in candidates:
        s = shingles(seg)
        # Count shared shingles via inverted index before computing exact Jaccard
        counts: dict[int, int] = {}
        for sh in s:
            for idx in inverted.get(sh, ()):
                counts[idx] = counts.get(idx, 0) + 1
        dup = False
        s_len = len(s)
        for idx, inter in counts.items():
            union = s_len + len(sets[idx]) - inter
            if inter / union >= threshold:
                dup = True
                break
        if not dup:
            kept.append(seg)
            index_set(s)
    return kept


def process_text(raw: str) -> list[str]:
    """Convert raw text (blank-line or newline separated paragraphs) into segments."""
    segments: list[str] = []
    for line in raw.splitlines():
        norm = normalize_paragraph(line)
        if norm:
            segments.extend(segment_paragraph(norm))
    return segments


def main() -> int:
    parser = argparse.ArgumentParser(description="Preprocess text per RULES.md v0.2 Section 6.")
    parser.add_argument("input", type=Path, help="Input UTF-8 text file")
    parser.add_argument("output", type=Path, help="Output UTF-8 LF-delimited segments file")
    parser.add_argument("--dedup", action="store_true", help="Apply 12-cp Jaccard >= 0.80 deduplication")
    parser.add_argument("--exclude-from", type=Path, action="append", default=[],
                        help="Reference segment file(s) to exclude duplicates against")
    args = parser.parse_args()

    if unicodedata.unidata_version != "16.0.0":
        print(
            f"Warning: Python unicodedata is {unicodedata.unidata_version}; "
            "RULES.md v0.2 specifies Unicode 16.0.0.",
            file=sys.stderr,
        )

    raw = args.input.read_text(encoding="utf-8")
    segs = process_text(raw)
    if args.dedup or args.exclude_from:
        refs: list[str] = []
        for p in args.exclude_from:
            refs.extend(line for line in p.read_text(encoding="utf-8").splitlines() if line)
        segs = filter_duplicates(segs, refs)

    payload = "".join(s + "\n" for s in segs).encode("utf-8")
    args.output.write_bytes(payload)
    digest = hashlib.sha256(payload).hexdigest()
    total_cp = sum(len(s) for s in segs)
    print(f"Wrote {len(segs)} segments ({total_cp} code points), sha256={digest}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
