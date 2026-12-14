# Secret Validation Set Commitment

The hidden evaluation file (`hidden_eval.txt`) has been frozen offline using
the exact 74-character clean-prose ASCII alphabet shared with the public
training set (` !"'(),-.0123456789:;?A-Za-z`), serialized with LF-delimited
segments of 1–512 characters per [`RULES.md`](RULES.md) Section 6, and verified
to have zero matches against the full public ASCII training set (`v0.2`
release) at 12-character casefolded Jaccard `>= 0.80`.

Neither the text nor the source provenance of the hidden validation set is
disclosed while benchmark `v0.2` is active, so the rolling leaderboard stays
uncontaminated. If benchmark `v0.2` is ever retired, the exact hidden file
and its manifest will be published so anyone can verify the SHA-256 digest
below and reproduce every score.

```text
status:        FROZEN (74-char clean-prose ASCII)
file:          hidden_eval.txt
sha256:        2ebdf8e87f75bd0b9a5b866e7c3cb34770364eb126188d90ed5b65e7912ff379
bytes:         1,278,499
segments:      8,273
characters:    1,270,226
works:         16
authors:       16 (disjoint from public training set)
genres:        4 (at least 3 works per genre)
alphabet:       !"'(),-.0123456789:;?ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz
```

## Public Training Set (`v0.2` Release)

```text
alphabet:      74-char clean-prose ASCII (same as hidden_eval.txt)
file:          train.txt.gz
sha256 (gz):   9c638345394da096d476aba3c3e29f2324ff63972fc34918b0082cc643c9d92b
sha256 (raw):  1a598841ba5ba637f59978e9135ecc2fc7cf63c391618e15544edeb744885136
segments:      5,170,501
characters:    627,051,602
```
