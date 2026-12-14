# English grammar contest rules v0.2

**Lowest bits per ASCII character (BPC) wins within each size division.** The
judge checks eligibility, computes the score and ranks submissions automatically.
There are no points for linguistic plausibility, feature names, readability,
tree shape or performance on downstream tasks.

This is a proposed contest specification. The reference judge and hidden
evaluation set have yet to be released. The repository's existing Python
model, adaptive cache and book split are research baselines. Their reported
scores are outside this competition.

## 1. Entry and size divisions

An entry consists of one grammar file and one selected division. One KiB
is 1,024 bytes. The limits include the header and every byte of model data.

| Division | Maximum bytes |
|---|---:|
| XS | 4,096 |
| S | 16,384 |
| M | 65,536 |
| L | 262,144 |
| XL | 1,048,576 |
| XXL | 4,194,304 |

Training tools and training compute are unrestricted. Only the grammar file
runs through the judge. Submitters supply no executable code, decoder,
external dictionary, model weights outside the file or custom scoring routine.
The evaluation process has no network access.

Authors may publish a separate table mapping numeric state IDs to names
and descriptions for interpreting parses. This table is outside the entry
and counts for zero bytes. The judge never reads it. Decoding, parsing and
scoring must work with the grammar file alone.

This is a permanent contest with a live leaderboard and no submission
deadline. There is no cash prize—only glory. Each team may submit or replace
its entry at most once per division per 24-hour period. Each eligible entry
is scored once on the hidden evaluation set and ranked on the public
leaderboard; only the aggregate BPC score (never per-segment losses or hidden
text) is returned.

## 2. Grammar language

Each submission defines a probabilistic context-free grammar with typed
features. A *schema* is a production containing constants and local variables.
A *ground rule* is the result of assigning a value to every variable in a
schema. A *state* is a category with one concrete value in each feature slot.
The judge compiles the schemas into ground rules before scoring.

| Object | Allowed count |
|---|---:|
| Start states | 1 |
| Categories | ≥ 1 |
| Feature types | ≥ 0 |
| Values per feature type | ≥ 1 |
| Distinct feature slots per category | ≥ 0 |
| Typed local variables per schema | ≥ 0 |
| Guards per schema | ≥ 0 |
| Production schemas in the file | ≥ 1 |
| Named weight entries in the file | ≥ 1 |
| Children per structural production | 1–2 |
| Code points per terminal literal, before and after transformation | ≥ 1 |
| Candidate variable assignments across all schemas, before guards | 1–67,108,864 |
| Ground rules across all schemas, after guards | 1–4,000,000 |
| Distinct ground states appearing in rules or the start state | 1–262,144 |
| Outgoing ground rules per reachable state | ≥ 1 |

Counts marked `≥ 0` or `≥ 1` have no separate cap beyond the division byte
limit and the expansion limits above. The wire format is unchanged.

There are exactly three production forms.

```text
A → B C
A → B
A → literal
```

Each category occurrence supplies exactly one term per declared slot, in
declaration order. A term is a constant of that slot's type or a local
variable of the same type. Each category declares a given type at most once.
The start state contains constants only.

All variables are scoped to one application of one schema. Repeated uses of
a variable unify. A common variable can carry information between a parent
and either child or between siblings. A guard compares two terms of the
same type for equality or inequality, or checks membership in an explicit
set of 1–256 distinct constants of that type. All guards must hold.

For example, with a number feature having values 0 and 1, the schema below
expands to two rules. Each rule gives the subject and verb phrase the same
number. The two occurrences of X on the right are bound together.

```text
S → NP[number=X] VP[number=X]
```

The number of candidate assignments for a schema is the product of its
variable domain sizes, counting each declared variable once. A schema with
zero variables contributes one candidate. The judge sums these products
before expansion using checked integer arithmetic. Every surviving assignment
creates one rule, including when two assignments give identical productions.
Rule identity is the pair of schema index and assignment tuple. Duplicate
rules contribute separately to probability and count separately toward limits.

A submission may use lookup tables by enumerating guarded schemas and may
share weights by index. Authoring macros must be expanded before serialization.
The file contains zero macro definitions, zero user functions and zero
additional instruction types.

## 3. Information flow and terminals

A production can inspect only its declared terms and guards. Its weight is
one reference to a constant weight entry. Symbols and values are opaque IDs.
The language provides no arithmetic on IDs, string predicates, hashing,
embeddings, arbitrary code, input-position tests or access to the chart.

The only state passed between productions is the state of a shared tree node.
There are zero mutable model cells and zero observations retained between
segments. No parameter updates, token caches or cross-segment discourse
variables are allowed. A topic, entity class or agreement feature may be
shared within a segment through ordinary grammar slots. The judge may
memoize computations when doing so leaves probabilities unchanged.

A terminal production emits one literal with one of four transformations.
Use Unicode 16.0.0 simple, locale-independent, single-code-point case mappings.
An absent mapping leaves a code point unchanged.

| ID | Transformation |
|---:|---|
| 0 | Identity |
| 1 | Lowercase every code point |
| 2 | Uppercase the first code point and lowercase the remainder |
| 3 | Uppercase every code point |

All contest corpora (public training and hidden evaluation) use the **74-character
clean-prose ASCII alphabet** (` !"'(),-.0123456789:;?A-Za-z`). The binary wire
format permits general UTF-8 scalar values (excluding U+000A and U+000D), though
any terminal containing characters outside this 74-character ASCII set can never
match a contest segment. Matching is exact after the selected transformation.
The judge supplies no tokenizer or automatic spaces. Concatenate terminal yields
in child order. The grammar generates every space, capital letter, punctuation
mark and spelling. There is no wildcard or free unknown-word token. Empty
productions are forbidden.

## 4. Probability and termination

A weight is an integer from 1 through 4,294,967,295. For each state A, sum
the weights of all outgoing ground rules, after applying guards. Divide each
rule's weight by this sum. Normalize separately for every ground state,
including the start state. A choice of start features must be encoded by
ordinary productions from the single start state.

The judge rejects an entry if any of the following checks fail.

1. Every declared reference resolves and type-checks. All counts in section 2
   include unreachable rules and states where applicable.
2. Starting with the start state, follow every child of every outgoing rule.
   Every state reached this way has at least one outgoing rule.
3. Mark the parents of terminal rules. Repeatedly mark any parent with a
   rule whose children are all marked. At most 65,536 marking rounds are
   needed. Every reachable state must be marked.
4. The graph of reachable unary rules has zero directed cycles, including
   self-loops.
5. The following strict contraction test succeeds. This requires
   termination with probability one and a bounded expected number of
   expansions from every reachable state.

For check 5, assign each reachable state A a positive rational potential
v(A). The judge tests feasibility of the following linear inequalities over
the rationals. No entrant-supplied certificate or uncharged parameter is
used. Let W(A) be the outgoing weight sum and w(r) the weight of rule r.

```text
v(A) ≥ 1
W(A) v(A) ≥ W(A) + Σ_{r with parent A} w(r) Σ_{B in children(r)} v(B)
```

A terminal contributes zero children. Count both occurrences in a rule
with two identical children. The expected total potential of the pending
states drops by at least one per expansion. Thus the expected number of
expansions is at most v(start), and the grammar terminates with probability
one. The judge may equivalently solve the equalities obtained by replacing
the second inequality with equality and check that the unique solution
has every component at least one. Singular systems fail this test.

## 5. Binary file format

The file uses the following field order. There is no padding, compression,
metadata, executable section or trailing data. All integers except the four
header bytes use shortest-form unsigned LEB128, at most five bytes per
integer and at most 4,294,967,295 in value. Each byte carries seven payload
bits, least significant group first, with bit 7 set on every byte except
the last. Lists begin with an element count unless their size is implied
explicitly below. IDs start at zero and follow declaration order. All
indices must be in range. Declaration order is part of the submitted model.
The judge does not search for a smaller equivalent grammar.

| Field in order | Encoding |
|---|---|
| Header | Four hexadecimal bytes `47 46 43 01` |
| Types | List of domain sizes. A domain of size d has values 0 through d−1. |
| Categories | List of slot lists. Each slot list contains type IDs. |
| Weights | List of positive integer weights. |
| Start | One category occurrence, with only constant terms. |
| Schemas | List of schema records in the format below. |

Each schema contains, in order, a list of local variable type IDs, a parent
occurrence, a rule kind, its payload, a list of guards and a weight index.

- A category occurrence is a category ID followed by exactly one term per
  slot, with no slot count. Constant k is encoded as 2k. Variable j is
  encoded as 2j + 1. Variable indices restart at zero for each schema.
- Kind 0 has a transform ID, a positive byte count, and that many bytes of
  strict UTF-8. Empty literals and U+000A/U+000D are forbidden.
- Kind 1 has one child occurrence. Kind 2 has two child occurrences in
  left-to-right order.
- Every guard starts with an operator ID, a type ID and a first term.
  Operators 0 and 1 mean equality and inequality and take one more term.
  Operator 2 means membership and takes a list of strictly increasing
  domain values encoded directly as integers.
- Any other kind, operator or transform ID is invalid.

For example, this 19-byte entry has one category with zero slots, one
weight of 1 and one terminal rule emitting lowercase `a` with probability 1.

```text
47 46 43 01  00  01 00  01 01  00  01  00 00 00 00 01 61 00 00
```

## 6. Corpus and evaluation

The organizers publish the training data, preprocessing code, judge version
and SHA-256 commitment to the hidden evaluation file before accepting entries.
The hidden file remains secret while benchmark v0.2 is active so the
leaderboard stays uncontaminated; if this benchmark version is ever retired,
the hidden file and its manifest will be published so anyone can verify the
commitment and reproduce every score.

- Assign each work to exactly one split. Author IDs in the hidden split
  must be absent from both public splits. Match IDs using the published
  author manifest, including all listed coauthors.
- The hidden set contains at least 12 works from at least 12 authors,
  covering at least three genre labels from the manifest, with at least
  three works in each represented genre.
- Normalize source paragraphs to Unicode 16.0.0 NFC. Replace each run of
  Unicode White_Space characters within a paragraph with one U+0020 and
  remove leading and trailing U+0020. Drop empty paragraphs.
- Divide each paragraph into segments of 1–512 code points. While more
  than 512 remain, cut immediately after the last U+0020 among the first
  512 code points, or after code point 512 if there is no such space.
  Keep the space in the preceding segment. Preserve the remaining suffix.
- For duplicate detection only, apply Unicode default full case folding
  to each segment. Compare sets of overlapping 12-code-point substrings.
  For a folded segment shorter than 12, use the entire folded segment as
  its only set member. Drop a hidden candidate if its Jaccard similarity
  with any public segment or previously accepted hidden segment is at
  least 0.80. Process candidates in manifest order and then reading order.
- Retain at least 1,000,000 hidden printable ASCII characters after filtering.
  Check the work, author and genre minima on the retained data. Project all
  segments to printable ASCII (`0x20`–`0x7E`) and serialize without a byte order
  mark, with one LF (`0x0A`) after every segment. These separator bytes are
  outside the scored text.

The same segments, order and boundaries apply to every entry. Each segment
starts an independent derivation from the start state. The judge never
conditions on segment length, book, author, genre or the existence of a
matching derivation. There are no per-book score adjustments.

## 7. Score and ranking

For each segment x, compute the sum of the probabilities of every complete
derivation with yield x. This includes every lexical segmentation, tree,
rule identity and latent assignment. A derivation's probability is the
product of its normalized ground rule probabilities. Use the inside
algorithm or an exactly equivalent computation. No beam search, sampling,
best-parse substitution or probability pruning is permitted.

```text
P(x) = sum over complete derivations d of x of product over rules r in d of P(r)
N    = sum over segments x of the number of Unicode code points in x
BPC  = −sum over segments x of log2 P(x) / N
```

A segment with zero probability gives the entry a score of +∞ and no
rank. The grammar pays for ending the derivation. Every emitted character
counts, including spaces. Use a single corpus total, without rounding
individual segment losses.

Rank by increasing BPC. Since N is shared, compare the products of segment
probabilities in descending order. These products are rational. The judge
may use certified intervals to separate unequal scores and exact rational
comparison when intervals overlap. Display BPC to six decimal places,
rounding to nearest with ties to even. Display rounding never decides rank.
Exactly equal likelihoods share a rank. No secondary quality criterion applies.

## 8. Resource accounting

| Limit | Maximum |
|---|---:|
| Judge process memory per entry | 4,294,967,296 bytes |
| Inference contributions per segment of length n | 250,000 × n |
| Evaluation workers per entry | 1 |
| Concurrent segments per entry | 1 |

A chart item is a distinct triple of ground state, start offset and exclusive
end offset with positive inside probability. Count it once even if later
evicted or recomputed. A contribution is one matching ground terminal rule
at one span, one unary ground rule at one span with a positive child, or
one binary ground rule at one span and split with two positive children.
Count each such contribution once, even if an implementation combines
multiple contributions in one operation. These counts refer to the complete
bottom-up chart over every span and every state reachable from the start,
including items that cannot participate in a complete parse of this segment.

The memory cap includes decoding, validation, grounding, termination checking,
scoring and rank comparison in the published single-worker judge. Use peak
memory charged to a fresh Linux cgroup v2 with swap disabled, one entry per
group. The organizers must publish the exact judge image and accounting
harness before opening submissions. Exceeding any resource limit makes the
entry ineligible. An infrastructure failure triggers a rerun on the same
judge version. Elapsed wall time is not a ranking criterion.

## 9. Symbolic access

The reference interpreter must expose the following operations for every
accepted grammar. They are implemented once by the organizers and receive
zero points in the ranking.

| Operation | Required result |
|---|---|
| Score | Marginal probability of one segment |
| Parse | One highest-probability derivation, with spans, rule IDs and variable bindings |
| Forest | All positive derivations of the segment in a packed acyclic graph |
| Posterior | Probability that a specified span has a node matching a category and supplied slot values |
| Expected counts | Expected number of uses of each ground rule given the segment |
| Sample | One unconditional derivation from the start state |
| Condition | Probability and posterior forest for one required span, category and supplied slot values |

For parse ties choose the lexicographically smallest preorder sequence of
ground rule IDs. A span query is a presence event, even if several nodes
on a unary chain match. Return zero probability and no conditional forest
when the requested event is impossible. Posterior queries on a zero-probability
segment are undefined. Sampling and exploratory queries are outside scoring.

The judge imposes no minimum feature entropy, tree depth, number of latent
categories in use or agreement with a human annotation. Right-recursive
grammars and anonymous features are eligible under the same rules as all
other entries. Symbolic access guarantees inspectable derivations. Whether
their features support useful reasoning is a separate research question.
