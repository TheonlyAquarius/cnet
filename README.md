# cnet 0.2.0-dev — structural foundations

This is an experimental source reconstruction and upgrade of the 18 C++ source/header files supplied in the user's text export. It retains index format v1 and the original indexer/remote/graph/rel modules. The supplied binary index is not duplicated in this package. Automatic operator discovery is deliberately not implemented.

## Build on Ubuntu / WSL

```bash
sudo apt update
sudo apt install build-essential cmake pkg-config libsimdjson-dev libcurl4-openssl-dev zlib1g-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j2
./build/cnet --db /path/to/cnet.idx analogy brain:computer -f json
```

Full CLI dependency resolution and linking were not possible in the test environment because simdjson development files were absent. The offline harness links the actual local analogy, structure, database, common and rules source files, not a Python imitation. To reproduce the tested build without simdjson/curl/zlib:

```bash
cmake -S . -B build-offline -DCNET_OFFLINE_TEST_ONLY=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-offline -j2
python3 tests/regression.py ./build-offline/cnet-local-test --index /path/to/cnet.idx --report reproduced-report.json
```

The independent synthetic fixture writer uses the v1 on-disk format. The optional `--baseline /path/to/original-offline-harness` argument reproduces the original collision comparison. `test-report.json` and `test-run.log` record the executed results. The original baseline was compiled from unmodified supplied source with a small local CLI harness that used the original `AnalogyOptions` defaults. No changes to the user's actual WSL filesystem or index were made.

## Examples (full CLI)

```bash
./build/cnet --db /path/to/cnet.idx analogy brain:computer -f json -l 10
./build/cnet --db /path/to/cnet.idx analogy eye:camera --compare map:territory
./build/cnet --db /path/to/cnet.idx analogy /c/en/eye/n/wn/body:/c/en/camera/n/wn/artifact --compare brain:computer
./build/cnet --db /path/to/cnet.idx analogy --pattern 'X -IsA-> Y; Y -IsA-> Z' -w 1 -f json
./build/cnet --db /path/to/cnet.idx analogy chain -D 'chain=out:IsA>out:IsA>out:IsA' -f json
```

For the offline harness, substitute `./build-offline/cnet-local-test /path/to/cnet.idx <target> [options]`; it always returns JSON. For pattern mode use an empty target `''` before `--pattern`. The full CLI retains its original commands and supports new options `--compare X:Y`, `--candidate-budget N` and `--edge-cap N`.

## What changed

- Exact URI lookup by default in analogy mode. Pair expansion with `--include-senses` fails explicitly on ambiguous inputs and reports exact candidate URIs instead of merging unrelated senses. This is boundary handling, not automatic word-sense disambiguation. Legacy concept mode can still explicitly request pooled senses.
- Pair fingerprints retain directed direct edges, endpoint-specific relation counts, shared-neighbor paths, and the full incidence-label group of each distinct retained neighbor. Lexical neighbor identity is a separate channel. Witnesses are capped at four per feature. No graph embeddings or trained weights.
- Pair comparison returns separate weighted-multiset Jaccard values (log1p counts). Ranking is 0.15 direct + 0.25 roles + 0.25 bridges + 0.35 neighbor shapes. These weights are provisional, not learned or calibrated. Missing channels score zero. Lexical overlap is a secondary tie-breaker. Scores are not probabilities.
- Root-preserving incidence isomorphism checks equality of direct labels and the multiset of complete neighbor incidence signatures. Exact matches emit a deterministic bijection. This is exact only for the filtered root-incident projection: it omits edges between non-root neighbors and root self-loops; it does not establish semantic equivalence or whole-graph isomorphism. If either neighborhood cap was reached, exact status is null (unknown). Empty projections may be trivially isomorphic but have zero similarity/evidence.
- Candidate retrieval uses directed shared-neighbor motifs followed by direct anchors, scanning rare legs first. Search is deterministic and bounded (default 10,000 candidates, 96 retained edges per root per direction; work budget reported). Candidate pairs reusing either query base term are excluded. Direct comparisons bypass candidate retrieval. A bridge can support retrieval even if the exact pair has no direct relation. If neither exists the search returns no result with an explanation. Candidate ordering is still biased toward early postings and hubs; the first bridge may consume the entire budget. The extraction cap and retrieval cap are separate. Neither guarantees exhaustive coverage or latency bounds.
- Pattern solver now rejects missing literals, verifies edge thresholds throughout, handles loops/disconnected components, deduplicates solutions, preserves reused neighbor nodes in automatically extracted motifs, and signals budget/result-limit truncation. This is injective, non-induced, directed label matching, not a proof of semantic analogy. The work cap counts search steps, not every inner verification operation.
- Custom relation materialization supports 1–8 builtin steps with incoming/outgoing/both directions and union, deduplicates endpoints by maximum bottleneck path weight, computes actual reverse overlap and respects the minimum-weight threshold. Exceeding pair/work budgets aborts rather than silently returning partial statistics. Custom relation nesting and overlays are not implemented in relation-profile mode. These are graph compositions, not discovered rules or proof of semantic transitivity. Relation-profile labels describe overlap rather than claiming converse isomorphism. The existing relation-level cosine remains a coarse descriptive statistic.
- Legacy concept analogy uses exact seeds by default, rejects unknown filters, respects candidate minimum weight and sorts ties deterministically. Its shared-feature ranking remains heuristic and is not a structural correspondence engine.

## Validation and stage gates

Executed 25 checks, including brute-force oracle equality on small connected, disconnected and multi-label patterns; self-loops; missing anchors; sense ambiguity; exact incidence correspondence; direction-sensitive negatives; an adversarial same-histogram/different-neighbor-grouping example; custom relation union/direction/three-hop composition; and the original collision plus repeated searches on the supplied real index. The three new rankings differ, but this is only query-sensitivity, NOT semantic accuracy. All three real query neighborhoods were truncated; all three searches reached the candidate budget. No claim of generalization, optimal performance, semantic invariance or novelty is warranted. The index reader assumes a well-formed trusted index; adversarial binary-index safety was not audited. The full original source tree outside the touched local analogy path has not undergone a comprehensive audit.

Next milestone: freeze a held-out manually labeled benchmark with structurally matched positives, same-label hard negatives, same-degree/co-incidence adversaries, sense-confusable cases, no-edge pairs, and inversion/paraphrase cases. Evaluate candidate recall separately from ranking quality, compare with direct-signature and role-count-only baselines, and report coverage, abstention, tie rate, precision@k, MRR, latency and peak RSS. Suggested provisional advancement gate: 100% exact oracle agreement on generated small-graph tests, zero silent sense merges, 100% reproducibility for the same index/options, and a held-out improvement over both retrieval/ranking baselines (bootstrap confidence interval above zero), with candidate recall and resource limits declared in advance. Use independent train/dev/test splits by underlying concept families before tuning weights. These are proposed acceptance criteria, not achieved results. Validate inversions/paraphrases separately only after the structural baseline succeeds. Automated operator discovery is gated on all preceding empirical stages.
