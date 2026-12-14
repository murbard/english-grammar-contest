"""Comprehensive audit test suite for the GFC v1 reference engine and preprocessor."""

import json
import math
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
GFC_BIN = ROOT / "gfc"
sys.path.insert(0, str(ROOT / "tools"))
import preprocess  # noqa: E402


def leb128(n: int) -> bytes:
    assert 0 <= n <= 0xFFFFFFFF
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def encode_list(items: list[bytes]) -> bytes:
    return leb128(len(items)) + b"".join(items)


def encode_occ(cat: int, terms: list[tuple[bool, int]] = ()) -> bytes:
    out = bytearray(leb128(cat))
    for is_var, idx in terms:
        out.extend(leb128(2 * idx + (1 if is_var else 0)))
    return bytes(out)


def build_gfc(
    *,
    domains: list[int],
    categories: list[list[int]],
    weights: list[int],
    start: tuple[int, list[int]],
    schemas: list[bytes],
) -> bytes:
    out = bytearray(b"GFC\x01")
    out.extend(encode_list([leb128(d) for d in domains]))
    out.extend(encode_list([encode_list([leb128(t) for t in slots]) for slots in categories]))
    out.extend(encode_list([leb128(w) for w in weights]))
    out.extend(encode_occ(start[0], [(False, v) for v in start[1]]))
    out.extend(encode_list(schemas))
    return bytes(out)


def schema_term(
    vars_types: list[int],
    parent: bytes,
    transform: int,
    literal: str,
    guards: list[bytes],
    weight_idx: int,
) -> bytes:
    raw = literal.encode("utf-8")
    return (
        encode_list([leb128(t) for t in vars_types])
        + parent
        + leb128(0)
        + leb128(transform)
        + leb128(len(raw))
        + raw
        + encode_list(guards)
        + leb128(weight_idx)
    )


def schema_unary(
    vars_types: list[int],
    parent: bytes,
    child: bytes,
    guards: list[bytes],
    weight_idx: int,
) -> bytes:
    return (
        encode_list([leb128(t) for t in vars_types])
        + parent
        + leb128(1)
        + child
        + encode_list(guards)
        + leb128(weight_idx)
    )


def schema_binary(
    vars_types: list[int],
    parent: bytes,
    left: bytes,
    right: bytes,
    guards: list[bytes],
    weight_idx: int,
) -> bytes:
    return (
        encode_list([leb128(t) for t in vars_types])
        + parent
        + leb128(2)
        + left
        + right
        + encode_list(guards)
        + leb128(weight_idx)
    )


def guard_cmp(op: int, type_id: int, lhs: tuple[bool, int], rhs: tuple[bool, int]) -> bytes:
    return (
        leb128(op)
        + leb128(type_id)
        + leb128(2 * lhs[1] + (1 if lhs[0] else 0))
        + leb128(2 * rhs[1] + (1 if rhs[0] else 0))
    )


def guard_in(type_id: int, lhs: tuple[bool, int], values: list[int]) -> bytes:
    return (
        leb128(2)
        + leb128(type_id)
        + leb128(2 * lhs[1] + (1 if lhs[0] else 0))
        + encode_list([leb128(v) for v in values])
    )


def run_gfc(*args: str) -> subprocess.CompletedProcess:
    return subprocess.run([str(GFC_BIN), *args], capture_output=True, text=True)


class TestGfcReference(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def write_model(self, name: str, data: bytes) -> str:
        p = self.dir / name
        p.write_bytes(data)
        return str(p)

    def write_segs(self, name: str, lines: list[str]) -> str:
        p = self.dir / name
        p.write_bytes("".join(s + "\n" for s in lines).encode("utf-8"))
        return str(p)

    def test_rules_19_byte_example(self):
        # Exact 19-byte example from RULES.md Section 5
        example = bytes.fromhex("47 46 43 01  00  01 00  01 01  00  01  00 00 00 00 01 61 00 00")
        self.assertEqual(len(example), 19)
        m = self.write_model("ex19.gfc", example)
        r = run_gfc("validate", m, "--division", "tiny")
        self.assertEqual(r.returncode, 0, r.stderr)
        s = self.write_segs("a.txt", ["a"])
        r = run_gfc("score", m, s, "--exact")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("0.000000 BPC", r.stdout)

    def test_format_rejections(self):
        good = bytes.fromhex("47 46 43 01  00  01 00  01 01  00  01  00 00 00 00 01 61 00 00")
        # Bad header
        m = self.write_model("bad_hdr.gfc", b"GFC\x02" + good[4:])
        self.assertNotEqual(run_gfc("validate", m).returncode, 0)
        # Trailing byte
        m = self.write_model("trailing.gfc", good + b"\x00")
        self.assertNotEqual(run_gfc("validate", m).returncode, 0)
        # Non-shortest LEB128 (0x80 0x00 for 0)
        m = self.write_model("noncanon.gfc", b"GFC\x01\x80\x00" + good[5:])
        self.assertNotEqual(run_gfc("validate", m).returncode, 0)
        # Forbidden newline in terminal literal
        bad_nl = build_gfc(
            domains=[], categories=[[]], weights=[1], start=(0, []),
            schemas=[schema_term([], encode_occ(0), 0, "a\n", [], 0)],
        )
        m = self.write_model("nl.gfc", bad_nl)
        self.assertNotEqual(run_gfc("validate", m).returncode, 0)

    def test_transforms_unicode_16(self):
        # Test all 4 transforms: identity, lower (U+0130 -> i), title (éa -> Éa), upper (ß unchanged)
        data = build_gfc(
            domains=[], categories=[[]], weights=[1], start=(0, []),
            schemas=[
                schema_term([], encode_occ(0), 0, "Ab", [], 0),
                schema_term([], encode_occ(0), 1, "\u0130A", [], 0),  # -> "ia"
                schema_term([], encode_occ(0), 2, "éA", [], 0),      # -> "Éa"
                schema_term([], encode_occ(0), 3, "aß", [], 0),      # -> "Aß"
            ],
        )
        m = self.write_model("tr.gfc", data)
        self.assertEqual(run_gfc("validate", m).returncode, 0)
        s = self.write_segs("tr.txt", ["Ab", "ia", "Éa", "Aß"])
        r = run_gfc("score", m, s)
        self.assertEqual(r.returncode, 0, r.stderr)
        # Each 2-cp segment has prob 1/4 = 2 bits -> 1.000000 BPC
        self.assertIn("1.000000 BPC", r.stdout)

    def test_guards_eq_neq_in(self):
        # Domain size 3; S -> A[X] B[Y] with X != Y, X in {0, 2}, Y == 1 => only (X=0,Y=1) and (X=2,Y=1)
        data = build_gfc(
            domains=[3],
            categories=[[], [0], [0]],
            weights=[1],
            start=(0, []),
            schemas=[
                schema_binary(
                    [0, 0],
                    encode_occ(0),
                    encode_occ(1, [(True, 0)]),
                    encode_occ(2, [(True, 1)]),
                    [
                        guard_cmp(1, 0, (True, 0), (True, 1)),   # X != Y
                        guard_in(0, (True, 0), [0, 2]),          # X in {0, 2}
                        guard_cmp(0, 0, (True, 1), (False, 1)),  # Y == 1
                    ],
                    0,
                ),
                schema_term([], encode_occ(1, [(False, 0)]), 0, "x", [], 0),
                schema_term([], encode_occ(1, [(False, 2)]), 0, "z", [], 0),
                schema_term([], encode_occ(2, [(False, 1)]), 0, "y", [], 0),
            ],
        )
        m = self.write_model("guards.gfc", data)
        self.assertEqual(run_gfc("validate", m).returncode, 0)
        s = self.write_segs("g.txt", ["xy", "zy"])
        r = run_gfc("score", m, s)
        self.assertEqual(r.returncode, 0, r.stderr)
        # Each 2-cp segment has prob 1/2 = 1 bit -> 0.500000 BPC
        self.assertIn("0.500000 BPC", r.stdout)
        # "yy" must not parse
        s_bad = self.write_segs("g_bad.txt", ["yy"])
        self.assertNotEqual(run_gfc("score", m, s_bad).returncode, 0)

    def test_validation_cycles_and_contraction(self):
        # Unary cycle A -> B, B -> A (even with terminal exit) must be rejected
        unary_cyc = build_gfc(
            domains=[], categories=[[], []], weights=[1], start=(0, []),
            schemas=[
                schema_unary([], encode_occ(0), encode_occ(1), [], 0),
                schema_unary([], encode_occ(1), encode_occ(0), [], 0),
                schema_term([], encode_occ(0), 0, "a", [], 0),
            ],
        )
        m = self.write_model("ucyc.gfc", unary_cyc)
        self.assertNotEqual(run_gfc("validate", m).returncode, 0)

        # Critical branching process: S -> S S (p=0.5), S -> "a" (p=0.5) has infinite expected size -> must fail!
        critical = build_gfc(
            domains=[], categories=[[]], weights=[1], start=(0, []),
            schemas=[
                schema_binary([], encode_occ(0), encode_occ(0), encode_occ(0), [], 0),
                schema_term([], encode_occ(0), 0, "a", [], 0),
            ],
        )
        m = self.write_model("crit.gfc", critical)
        self.assertNotEqual(run_gfc("validate", m).returncode, 0)

        # Subcritical left-recursive grammar: S -> S A (w=1), S -> "a" (w=2), A -> "a" (w=1)
        # Expected expansions finite (p_branch = 1/3 < 1/2) -> must pass and parse "aaa"!
        left_rec = build_gfc(
            domains=[], categories=[[], []], weights=[1, 2], start=(0, []),
            schemas=[
                schema_binary([], encode_occ(0), encode_occ(0), encode_occ(1), [], 0),
                schema_term([], encode_occ(0), 0, "a", [], 1),
                schema_term([], encode_occ(1), 0, "a", [], 0),
            ],
        )
        m = self.write_model("lrec.gfc", left_rec)
        self.assertEqual(run_gfc("validate", m).returncode, 0)
        s = self.write_segs("aaa.txt", ["aaa"])
        r = run_gfc("score", m, s, "--exact")
        self.assertEqual(r.returncode, 0, r.stderr)
        # P("aaa") = (1/3)^2 * (2/3) = 2/27 -> -log2(2/27)/3 = 1.251629 BPC
        expected_bpc = -math.log2(2 / 27) / 3
        self.assertIn(f"{expected_bpc:.6f} BPC", r.stdout)

    def test_symbolic_operations(self):
        # Ambiguous grammar with unary chain matching the same category/span:
        # S (cat 0) -> U (cat 1, slot=0) [w=1] | "a" [w=1]
        # U (cat 1, slot=0) -> V (cat 1, slot=1) [w=1] | "a" [w=1]
        # V (cat 1, slot=1) -> "a" [w=1]
        # Total P("a") = 1/2 + 1/2*(1/2 + 1/2*1) = 1.0
        # Presence of category 1 at [0, 1] has probability 1/2 (NOT 3/4 — unary chain counts once!).
        data = build_gfc(
            domains=[2],
            categories=[[], [0]],
            weights=[1],
            start=(0, []),
            schemas=[
                schema_unary([], encode_occ(0), encode_occ(1, [(False, 0)]), [], 0),  # rule 0
                schema_term([], encode_occ(0), 0, "a", [], 0),                         # rule 1
                schema_unary([], encode_occ(1, [(False, 0)]), encode_occ(1, [(False, 1)]), [], 0),  # rule 2
                schema_term([], encode_occ(1, [(False, 0)]), 0, "a", [], 0),           # rule 3
                schema_term([], encode_occ(1, [(False, 1)]), 0, "a", [], 0),           # rule 4
            ],
        )
        m = self.write_model("sym.gfc", data)
        self.assertEqual(run_gfc("validate", m).returncode, 0)

        # Posterior of category 1 at [0, 1] must be 0.500000
        r = run_gfc("posterior", m, "a", "0", "1", "1")
        self.assertEqual(r.returncode, 0, r.stderr)
        post = json.loads(r.stdout)
        self.assertAlmostEqual(post["lo"], 0.5, places=6)
        self.assertAlmostEqual(post["hi"], 0.5, places=6)

        # Condition on category 1 slot 0 = 1 (state V) has prob 0.25 and non-empty forest
        r = run_gfc("condition", m, "a", "0", "1", "1", "0=1")
        self.assertEqual(r.returncode, 0, r.stderr)
        cond = json.loads(r.stdout)
        self.assertAlmostEqual(float(cond["prob_lo"]), 0.25, places=6)
        self.assertTrue(cond["forest"]["parsed"])

        # Parse: S->"a" has prob 0.5 (rule 1), S->U->"a" has prob 0.25 => best is rule 1
        r = run_gfc("parse", m, "a")
        self.assertEqual(r.returncode, 0, r.stderr)
        tree = json.loads(r.stdout)
        self.assertEqual(tree["rule_id"], 1)

        # Expected counts: rule 0 = 0.5, rule 1 = 0.5, rule 2 = 0.25, rule 3 = 0.25, rule 4 = 0.25
        r = run_gfc("expected-counts", m, "a")
        self.assertEqual(r.returncode, 0, r.stderr)
        ec = {int(k): float(v) for k, v in (line.split("\t") for line in r.stdout.splitlines())}
        self.assertAlmostEqual(ec[0], 0.5, places=6)
        self.assertAlmostEqual(ec[1], 0.5, places=6)
        self.assertAlmostEqual(ec[2], 0.25, places=6)
        self.assertAlmostEqual(ec[3], 0.25, places=6)
        self.assertAlmostEqual(ec[4], 0.25, places=6)

        # Forest & sample
        self.assertEqual(run_gfc("forest", m, "a").returncode, 0)
        r = run_gfc("sample", m, "--seed", "1", "--count", "5")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), ["a"] * 5)

    def test_relaxed_byte_bounded_limits(self):
        # >64 code-point literal (100 chars) and >4,096 outgoing rules from one state must pass
        long_lit = "a" * 100
        schemas = [schema_term([], encode_occ(0), 0, long_lit, [], 0)]
        schemas.extend(schema_term([], encode_occ(0), 0, f"w{i}", [], 0) for i in range(4100))
        data = build_gfc(domains=[], categories=[[]], weights=[1], start=(0, []), schemas=schemas)
        m = self.write_model("relaxed.gfc", data)
        r = run_gfc("validate", m, "--division", "large")
        self.assertEqual(r.returncode, 0, r.stderr)
        s = self.write_segs("long.txt", [long_lit])
        r = run_gfc("score", m, s)
        self.assertEqual(r.returncode, 0, r.stderr)


class TestPreprocess(unittest.TestCase):
    def test_normalize_and_segment(self):
        # NFC + whitespace collapse + strip
        self.assertEqual(preprocess.normalize_paragraph("  cafe\u0301\t\u00a0world  "), "café world")
        # 512-cp cut after last U+0020, keeping space in preceding segment
        para = ("word " * 120).strip()
        segs = preprocess.segment_paragraph(para, max_cp=512)
        self.assertTrue(all(1 <= len(s) <= 512 for s in segs))
        self.assertTrue(segs[0].endswith(" "))
        self.assertEqual("".join(segs), para)

    def test_dedup_jaccard(self):
        refs = ["The quick brown fox jumps over the lazy dog."]
        cands = [
            "the quick brown fox jumps over the lazy dog.",  # casefold identical -> drop
            "A completely different sentence about English grammar.",  # keep
        ]
        kept = preprocess.filter_duplicates(cands, refs, threshold=0.80)
        self.assertEqual(kept, [cands[1]])


if __name__ == "__main__":
    unittest.main()
