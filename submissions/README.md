# Submissions

To submit a grammar to the English Grammar Contest, open a **Pull Request** adding:

```text
submissions/<team>/<division>.gfc
```

where `<division>` is one of:

- `xs` (≤ 4,096 bytes / 4 KiB)
- `s` (≤ 16,384 bytes / 16 KiB)
- `m` (≤ 65,536 bytes / 64 KiB)
- `l` (≤ 262,144 bytes / 256 KiB)
- `xl` (≤ 1,048,576 bytes / 1 MiB)
- `xxl` (≤ 4,194,304 bytes / 4 MiB)

**Strongly encouraged (0 bytes toward your league cap):**
- `submissions/<team>/<division>_states.tsv` — tab-separated table mapping numeric reachable state IDs to human-readable labels and descriptions (see [`examples/GLIDE_STATES.tsv`](../examples/GLIDE_STATES.tsv) for the format). The judge never reads this file and it counts for **0 bytes**, but it makes your parse trees human-interpretable with `./gfc parse --labels` and is linked directly on the leaderboard.
- `submissions/<team>/README.md` — notes on how you built or trained your grammar.

Please specify in your PR description (or `README.md`) the **model / tool used** to create the grammar (for example: `Codex Astra 6.3`, custom trainer, human-authored, etc.) so it can be shown on the leaderboard.

## What happens when you open a PR

1. **Automated CI check:** GitHub Actions compiles `gfc`, validates your `.gfc` file against the rules for `<division>`, and runs a sanity score on `data/sample_train.txt`.
2. **Offline hidden scoring:** Once CI passes, a maintainer scores your `.gfc` file offline against the frozen secret validation set (`hidden_eval.txt`, SHA-256 committed in `COMMITMENT.md`) inside the 4 GiB cgroup v2 harness.
3. **Leaderboard update:** Your aggregate BPC score is added to the leaderboard and your PR is merged.

Each team may submit or replace its entry at most once per division per 24-hour period.
