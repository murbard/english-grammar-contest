# The English Grammar Contest

**Lowest bits per ASCII character (BPC) wins within each size division. Permanent leaderboard, no deadline, no prize—just glory.**

- **Website:** https://murbard.github.io/english-grammar-contest/
- **Public Training Set (`v0.2`, 100% printable ASCII):** https://github.com/murbard/english-grammar-contest/releases/tag/v0.2 (`train.txt.gz`, 5,170,501 segments, 627,051,602 characters)
- **Secret Validation Commitment (`v0.2`, 74-char ASCII):** [`COMMITMENT.md`](COMMITMENT.md) (`sha256: 2ebdf8e87f75bd0b9a5b866e7c3cb34770364eb126188d90ed5b65e7912ff379`)

This repository contains the complete, audited C++17 reference judge and interpreter for the **GFC v1** binary grammar format ([`RULES.md`](RULES.md) v0.2), the static contest website ([`docs/`](docs/index.html), ready for GitHub Pages), the corpus preprocessor ([`tools/preprocess.py`](tools/preprocess.py)), and the **Glide** 1 MiB XL-division sample grammar ([`examples/glide.gfc`](examples/glide.gfc)).

## Repository layout

| Path | Description |
|---|---|
| [`RULES.md`](RULES.md) | Normative contest specification v0.2 and binary file format (`GFC\x01`) |
| [`COMMITMENT.md`](COMMITMENT.md) | SHA-256 commitment for the secret validation set (no source provenance leaked) |
| [`src/`](src/) | Clean, audited C++17 reference decoder, validator, exact bottom-up chart, certified MPFR scorer, and §9 symbolic operations |
| [`tools/preprocess.py`](tools/preprocess.py) | Reference §6 corpus normalizer (Unicode 16.0.0 NFC, 1–512 cp segmentation, 12-cp Jaccard dedup) |
| [`tools/run_judge.sh`](tools/run_judge.sh) | Linux cgroup v2 wrapper enforcing the 4 GiB memory cap with swap disabled |
| [`Dockerfile`](Dockerfile) | Reproducible Ubuntu 24.04 judge container |
| [`tests/test_gfc.py`](tests/test_gfc.py) | Comprehensive audit unit tests covering format, transforms, guards, cycles, contraction, and symbolic queries |
| [`examples/glide.gfc`](examples/glide.gfc) | Sample 1 MiB XL-division grammar (146,739 ground rules, 26,869 reachable states) |
| [`examples/GLIDE_STATES.tsv`](examples/GLIDE_STATES.tsv) | Optional human-readable state labels for inspecting Glide parses (never read by the judge) |
| [`data/sample_train.txt`](data/sample_train.txt) | 500-segment public training sample for immediate local testing |
| [`docs/`](docs/) | Static contest website (enable GitHub Pages on `/docs` to publish) |

## Quick start

### Requirements

- `g++` with C++17 support
- `libgmp-dev` and `libmpfr-dev`
- Python 3 (for running the test suite and `tools/preprocess.py`)

On Ubuntu / Debian:

```sh
sudo apt-get install g++ make libgmp-dev libmpfr-dev python3
```

### Build and test

```sh
make
make test
```

### Validate and score the Glide sample grammar

```sh
./gfc validate examples/glide.gfc --division xl
./gfc score examples/glide.gfc data/sample_train.txt
```

Expected output:

```text
VALID 1048576 bytes, 146739 ground rules (146739 reachable), 26869 states (26869 reachable)
500 segments, 59904 code points, 1.587866 BPC, peak items/cp 2415.847619, peak contributions/cp 5513.985714, unparsed 0, over budget 0
```

To run with the exact 4 GiB Linux cgroup v2 memory cap (swap disabled):

```sh
./tools/run_judge.sh examples/glide.gfc data/sample_train.txt xl
```

### Symbolic operations (Section 9)

Every valid `.gfc` grammar supports all seven symbolic queries out of the box:

```sh
# Highest-probability derivation (JSON) with optional human state labels
./gfc parse examples/glide.gfc "She saw an elephant." --labels examples/GLIDE_STATES.tsv

# Packed acyclic derivation forest (JSON)
./gfc forest examples/glide.gfc "She saw an elephant."

# Span presence posterior probability (start end category [slot=val ...])
./gfc posterior examples/glide.gfc "She saw an elephant." 0 20 53

# Conditional probability and posterior forest for a required span
./gfc condition examples/glide.gfc "She saw an elephant." 0 20 53

# Expected ground rule counts given a segment
./gfc expected-counts examples/glide.gfc "She saw an elephant."

# Unconditional samples drawn from the start state
./gfc sample examples/glide.gfc --seed 7 --count 5
```

## Submitting an entry

Open a **Pull Request** adding `submissions/<team>/<division>.gfc` (where `<division>` is `xs`, `s`, `m`, `l`, `xl`, or `xxl`; see [`submissions/README.md`](submissions/README.md)). We strongly encourage also including a 0-byte interpretable state-label table (`submissions/<team>/<division>_states.tsv`) so others can inspect your parses with `./gfc parse --labels`. GitHub Actions automatically validates your `.gfc` file and runs a sanity score on `data/sample_train.txt`; a maintainer then scores it offline on the frozen secret validation set and updates the leaderboard.

## Public training set & secret validation set

- **Public training set:** A 500-segment sample is included in [`data/sample_train.txt`](data/sample_train.txt). Upload the full normalized public training split as a **GitHub Release asset** (not committed directly to Git or Git LFS).
- **Secret validation set:** Kept completely outside this repository while benchmark `v0.2` is active so the rolling leaderboard stays uncontaminated. Its frozen SHA-256 commitment is published in [`COMMITMENT.md`](COMMITMENT.md).

## Publishing the website on GitHub Pages

1. Push the contents of this directory to a public GitHub repository.
2. Go to **Settings → Pages → Build and deployment**.
3. Select **Deploy from a branch**, choose `main` and folder `/docs`.
