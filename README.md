# The English Grammar Contest

**Lowest bits per Unicode code point (BPC) wins within each size division. No prize, just glory.**

- **Website:** https://murbard.github.io/english-grammar-contest/
- **Public Training Set (`v0.2`):** https://github.com/murbard/english-grammar-contest/releases/tag/v0.2 (`train.txt.gz`, 5,170,501 segments, 627,051,602 code points)
- **Secret Validation Commitment:** [`COMMITMENT.md`](COMMITMENT.md) (`sha256: cc0f3fc697fb25890adba5655706c7ad8581419a827fa725de5fdaab5121f685`)

This repository contains the complete, audited C++17 reference judge and interpreter for the **GFC v1** binary grammar format ([`RULES.md`](RULES.md) v0.2), the static contest website ([`docs/`](docs/index.html), ready for GitHub Pages), the corpus preprocessor ([`tools/preprocess.py`](tools/preprocess.py)), and the **Glide** 1 MiB Open-division sample grammar ([`examples/glide.gfc`](examples/glide.gfc)).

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
| [`examples/glide.gfc`](examples/glide.gfc) | Sample 1 MiB Open-division grammar (146,739 ground rules, 26,869 reachable states) |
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
./gfc validate examples/glide.gfc --division open
./gfc score examples/glide.gfc data/sample_train.txt
```

Expected output:

```text
VALID 1048576 bytes, 146739 ground rules (146739 reachable), 26869 states (26869 reachable)
500 segments, 59996 code points, 1.418126 BPC, peak items/cp 1584.191011, peak contributions/cp 3696.046122, unparsed 0, over budget 0
```

To run with the exact 4 GiB Linux cgroup v2 memory cap (swap disabled):

```sh
./tools/run_judge.sh examples/glide.gfc data/sample_train.txt open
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

## Public training set & secret validation set

- **Public training set:** A 500-segment sample is included in [`data/sample_train.txt`](data/sample_train.txt). Upload the full normalized public training split as a **GitHub Release asset** (not committed directly to Git or Git LFS).
- **Secret validation set:** Kept completely outside this repository. Only its SHA-256 commitment is published in [`COMMITMENT.md`](COMMITMENT.md) before submissions open; the full file is released after judging closes so anyone can reproduce every ranking.

## Publishing the website on GitHub Pages

1. Push the contents of this directory to a public GitHub repository.
2. Go to **Settings → Pages → Build and deployment**.
3. Select **Deploy from a branch**, choose `main` and folder `/docs`.
