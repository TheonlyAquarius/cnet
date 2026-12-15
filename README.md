# cnet

`cnet` (`0.2.0-dev`) is a fast C++20 command-line explorer, custom relation builder, and structural analogy engine for [ConceptNet](https://conceptnet.io/).

It compiles ConceptNet's `.csv.gz` assertions dump into a compact memory-mapped binary index (`cnet.idx`) for millisecond offline graph traversals, custom multi-hop relations, labeled subgraph pattern matching, and pair/relation structural analogy queries.

## Dataset Requirement (Read First)

This repository contains **source code only** — it does **not** bundle the ConceptNet dataset.

- **To try `cnet` immediately without downloading anything:** `cnet graph` and `cnet rel` can query the public API with `--remote` (or traverse your own edge files with `--custom-only --edges ...`).
- **For fast offline queries and all `analogy` / `info` commands:** you need a local `cnet.idx` index built once from the official ConceptNet 5.7 assertions dump (~500 MB `.csv.gz` download; ~230 MB compiled English `cnet.idx`).

See [Installing the ConceptNet Index](#installing-the-conceptnet-index) below for one-command setup, or how to point `cnet` at a dump/index you already downloaded.

## Build & Install

### Dependencies

A C++20 compiler (`g++` or `clang++`), `cmake` (>= 3.16), `pkg-config`, `simdjson`, `libcurl`, and `zlib`.

**Ubuntu / Debian / WSL:**

```bash
sudo apt update
sudo apt install build-essential cmake pkg-config libsimdjson-dev libcurl4-openssl-dev zlib1g-dev
```

**macOS (Homebrew):**

```bash
brew install cmake pkg-config simdjson curl zlib
```

**Fedora:**

```bash
sudo dnf install gcc-c++ cmake pkgconf-pkg-config simdjson-devel libcurl-devel zlib-devel
```

### Compile & Install

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc 2>/dev/null || sysctl -n hw.ncpu)"

# Install for your user (~/.local/bin/cnet — no sudo required):
cmake --install build --prefix ~/.local

# Or install system-wide (/usr/local/bin/cnet):
# sudo cmake --install build
```

> Make sure `~/.local/bin` is on your `PATH` if you use `--prefix ~/.local`.

Optional CMake build flags:
- `-DCNET_ENABLE_REMOTE=OFF` — build without `libcurl` (offline local-index CLI only).
- `-DCNET_STATIC_DEPS=ON` — prefer static `zlib`/`simdjson` and `-static-libgcc -static-libstdc++` for more portable binaries.
- `-DBUILD_TESTING=OFF` — skip building `cnet-local-test`.

## Installing the ConceptNet Index

### Option A: Download and install in the standard user location (Recommended)

`~/.local/share/cnet/cnet.idx` follows the XDG Base Directory Specification, requires no `sudo`, works across Linux, WSL, and macOS, and is auto-discovered by `cnet`:

```bash
mkdir -p ~/.local/share/cnet
curl -fL -o ~/.local/share/cnet/conceptnet-assertions-5.7.0.csv.gz \
  https://s3.amazonaws.com/conceptnet/downloads/2019/edges/conceptnet-assertions-5.7.0.csv.gz

cnet index ~/.local/share/cnet/conceptnet-assertions-5.7.0.csv.gz \
  -o ~/.local/share/cnet/cnet.idx --lang en

# Verify the index is auto-discovered:
cnet info
```

You can delete the `.csv.gz` dump afterward if you want to reclaim disk space, or pass `--lang all` (or `--lang en,es,fr`) to include additional languages.

### Option B: Install system-wide (shared multi-user Linux / macOS)

```bash
sudo mkdir -p /usr/local/share/cnet
sudo cnet index /path/to/conceptnet-assertions-5.7.0.csv.gz \
  -o /usr/local/share/cnet/cnet.idx --lang en
```

### Option C: Already have the dump or `cnet.idx` somewhere else?

If you already downloaded the ConceptNet dump or store `cnet.idx` on another drive (for example on an external volume or a Windows drive in WSL):

```bash
# Build cnet.idx from an existing dump:
cnet index /path/to/conceptnet-assertions-5.7.0.csv.gz -o /path/to/cnet.idx

# Point cnet to an existing index for one command:
cnet --db /path/to/cnet.idx info

# Or set CNET_DB in your shell profile (~/.bashrc, ~/.zshrc):
export CNET_DB="/path/to/cnet.idx"
```

### Auto-discovery search order

When `--db` is not passed, `cnet` checks in order:

1. `$CNET_DB` (environment variable)
2. `./cnet.idx` (current working directory)
3. `$XDG_DATA_HOME/cnet/cnet.idx` (if `XDG_DATA_HOME` is set)
4. `$HOME/.local/share/cnet/cnet.idx`
5. `/usr/local/share/cnet/cnet.idx`
6. `/usr/share/cnet/cnet.idx`

## Usage Examples

### Try without a local index (`--remote`)

```bash
cnet --remote dog -d 1 -l 5
cnet --remote rel CapableOf -l 10 --match bird
```

### Explore concepts and custom relations (local index)

```bash
# Inspect index stats or a single concept
cnet info
cnet info dog

# Terminal graph view (shorthand for 'cnet graph')
cnet dog
cnet dog -d 2 -l 4 -r IsA,CapableOf
cnet dog --path "IsA -> CapableOf"

# Define a custom composite 2-hop relation on the fly
cnet dog -D "siblings=out:IsA>in:IsA"

# Export to Graphviz DOT, Mermaid, JSON, or TSV
cnet dog -f dot -o dog.dot
cnet dog -f mermaid
cnet rel CapableOf -l 15 --match animal
```

### Structural analogy & pattern matching

```bash
# Rank candidate analogous pairs
cnet analogy brain:computer -f json -l 10

# Directly compare two pairs with per-channel evidence
cnet analogy eye:camera --compare map:territory
cnet analogy /c/en/eye/n/wn/body:/c/en/camera/n/wn/artifact --compare brain:computer

# Injective labeled subgraph pattern matching
cnet analogy --pattern "X -IsA-> Y; Y -IsA-> Z" -w 1 -f json

# Compare a custom composed relation against indexed relations
cnet analogy chain -D "chain=out:IsA>out:IsA>out:IsA" -f json
```

Run `cnet --help` or `cnet <command> --help` (`graph`, `rel`, `analogy`, `index`, `info`) for all options.

## Testing

The regression test suite builds a synthetic ConceptNet v1 fixture in a temporary directory and checks exact brute-force oracle agreement (no external download required):

```bash
ctest --test-dir build --output-on-failure
```

To build and run **only** the offline analogy test harness without `simdjson`, `libcurl`, or `zlib`:

```bash
cmake -S . -B build-offline -DCNET_OFFLINE_TEST_ONLY=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-offline -j2
ctest --test-dir build-offline --output-on-failure
```

You can also run the regression script directly against a real `cnet.idx` index:

```bash
python3 tests/regression.py ./build/cnet-local-test --index ~/.local/share/cnet/cnet.idx
```

## Status & Known Limitations

`cnet 0.2.0-dev` is experimental:
- Structural analogy scoring uses provisional, uncalibrated weights and bounded candidate/neighborhood caps (`--candidate-budget`, `--edge-cap`).
- The memory-mapped index reader assumes a trusted `cnet.idx` generated by `cnet index`.

See [docs/STRUCTURAL_NOTES.md](docs/STRUCTURAL_NOTES.md) for detailed algorithmic boundaries, evaluation notes, and planned benchmark gates.

## License

[MIT](LICENSE)
