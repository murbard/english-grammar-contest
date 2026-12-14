# Secret Validation Set Commitment

The hidden evaluation file (`hidden_eval.txt`) has been frozen offline,
serialized as UTF-8 without BOM with LF-delimited segments of 1–512 Unicode
code points, preprocessed with [`tools/preprocess.py`](tools/preprocess.py) per
[`RULES.md`](RULES.md) Section 6, and deduplicated against the full public
training set (`v0.2` release) at 12-code-point casefolded Jaccard `< 0.80`.

Neither the text nor the source provenance of the hidden validation set is
disclosed while benchmark `v0.2` is active, so the rolling leaderboard stays
uncontaminated. If benchmark `v0.2` is ever retired, the exact hidden file
and its manifest will be published so anyone can verify the SHA-256 digest
below and reproduce every score.

```text
status:        FROZEN
file:          hidden_eval.txt
sha256:        cc0f3fc697fb25890adba5655706c7ad8581419a827fa725de5fdaab5121f685
bytes:         1,837,561
segments:      5,179
code_points:   1,825,450
works:         15
authors:       15 (disjoint from public training set)
genres:        4 (at least 3 works per genre)
```

## Public Training Set (`v0.2` Release)

```text
file:          train.txt.gz
sha256 (gz):   8d357456b5bfdf954e2ed6181a6e9d7ca30fa837c4e830dc02bbd7aae62b1dea
sha256 (raw):  3665aff43e577b40b88d33b00234cc04791845150582652f125daaf9f73d856a
segments:      5,170,501
code_points:   627,051,602
```
