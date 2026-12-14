# Secret Validation Set Commitment

The hidden evaluation file (`hidden_eval.txt`) has been frozen offline as
**100% printable ASCII (`0x20`–`0x7E`)**, serialized with LF-delimited segments
of 1–512 characters per [`RULES.md`](RULES.md) Section 6, and verified to have
zero matches against the full public ASCII training set (`v0.2` release) at
12-character casefolded Jaccard `>= 0.80`.

Neither the text nor the source provenance of the hidden validation set is
disclosed while benchmark `v0.2` is active, so the rolling leaderboard stays
uncontaminated. If benchmark `v0.2` is ever retired, the exact hidden file
and its manifest will be published so anyone can verify the SHA-256 digest
below and reproduce every score.

```text
status:        FROZEN (100% printable ASCII, 0x20-0x7E)
file:          hidden_eval.txt
sha256:        81f0dd78b4831fe83236e9773689ee17d239b65403294ec8bd78fbca264f3599
bytes:         1,830,710
segments:      5,185
characters:    1,825,525
works:         15
authors:       15 (disjoint from public training set)
genres:        4 (at least 3 works per genre)
```

## Public Training Set (`v0.2` Release)

```text
alphabet:      100% printable ASCII (0x20-0x7E)
file:          train.txt.gz
sha256 (gz):   9c638345394da096d476aba3c3e29f2324ff63972fc34918b0082cc643c9d92b
sha256 (raw):  1a598841ba5ba637f59978e9135ecc2fc7cf63c391618e15544edeb744885136
segments:      5,170,501
characters:    627,051,602
```
