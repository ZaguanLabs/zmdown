# Code-block and structured-output profiling, December 2026

On a 2,048-line ASCII code block with internal tabs, rendering to a Zsh scalar
fell from 1.263 ms to 0.450 ms. The same document's standalone plain render
fell from 1.097 ms to 0.323 ms. On the repository README, a structured render
with source ranges fell from 0.296 ms to 0.259 ms. The comparison starts at
zmdown 0.1.1, commit `7db25d9`. [Raw batch timings](performance-2026-12.json)

## Where the time went

In the baseline Callgrind profile for plain rendering of the original code
fixture, building glyphs took 24.4% of instructions, emitting glyphs took
18.1%, finding rows took 11.6%, and computing grapheme clusters took 10.4%.
An ASCII code block has one content style, preserves spaces, and can wrap
at any printable byte once tabs have expanded.

The renderer now checks every code-body callback and byte before selecting
that layout. It admits printable ASCII, LF, and tab. It sizes the byte buffer
with the four-cell tab stops and enforces the existing expanded glyph limit.
It then emits slices of each physical line through the usual prefix, style,
and output functions. Structured code metadata retains the original callback
tabs and newlines. Code containing Unicode, controls, invalid bytes, or a NUL
callback takes the full sanitization and grapheme path.

For structured prose, assembling keys and storing pairs accounted for 18%
of baseline instructions before counting their library calls. The renderer
now writes the key prefix and field name straight into the result arena.
Code metadata also writes into its final value slot. The C result retains
its original ownership, key order, and bounds.

| Callgrind workload | Baseline instructions | Candidate instructions |
| --- | ---: | ---: |
| Original code fixture, plain | 28,804,002 | 10,970,066 |
| Code with internal tabs, plain | 30,676,952 | 8,751,393 |
| Same code with a final Unicode line, plain | 59,781,690 | 61,031,074 |
| Styled prose, structured | 43,978,523 | 41,034,318 |

Each profile includes driver startup, a warmup render, and a measured render.

## Elapsed time

Each entry is the median of 14 warmed batch averages in milliseconds per call.
The core timings include freeing the result. Builtin timings include Zsh
dispatch and replacing the previous destination in a loaded shell. Width is
80 with the default width and cluster-style policies.

| Input and destination | Baseline ms | Candidate ms | Baseline / candidate |
| --- | ---: | ---: | ---: |
| Original code fixture, core plain | 0.824 | 0.431 | 1.91× |
| Internal tabs, core plain | 1.097 | 0.323 | 3.40× |
| Internal tabs, core ANSI | 1.107 | 0.337 | 3.29× |
| Internal tabs, core spans with ranges | 2.201 | 1.101 | 2.00× |
| Internal tabs, Zsh scalar | 1.263 | 0.450 | 2.81× |
| Internal tabs, Zsh association | 6.540 | 4.953 | 1.32× |
| Internal tabs, Zsh association with ranges | 5.995 | 4.979 | 1.20× |
| Tabbed code with a final Unicode line, core plain | 1.893 | 1.964 | 0.96× |
| Styled prose, core plain | 0.839 | 0.840 | 1.00× |
| Styled prose, core spans | 1.702 | 1.543 | 1.10× |
| Table, core spans | 1.512 | 1.356 | 1.12× |
| Repository README, core plain | 0.151 | 0.142 | 1.07× |
| Repository README, core spans with ranges | 0.296 | 0.259 | 1.14× |

Across the 128 generated cases, 105 had lower candidate medians. The largest
increase was 5.0% on mixed code in ANSI mode with summed widths. The late
Unicode line forces a second pass over the ASCII prefix. The 128-column
plain table took 5.965 ms versus 5.782 ms. Small timing differences vary
across runs. The individual samples include both improvements and slowdowns.

## Memory and module size

| Massif workload | Baseline peak requested bytes | Candidate peak requested bytes | Reduction |
| --- | ---: | ---: | ---: |
| Internal tabs, core plain | 7,417,117 | 4,992,221 | 32.7% |
| Internal tabs, core spans | 8,122,422 | 6,762,549 | 16.7% |
| One 1 MiB ASCII code line, core plain | 49,361,790 | 8,467,327 | 82.8% |

Both totals include the driver's fixed 4 MiB input allocation. The long-line
case previously allocated a geometrically grown array of 20-byte glyphs. The
new temporary body uses one byte per expanded character. These figures measure
live requested heap. On this ABI, GNU `size` reported a 176-byte increase in
the module's text column. Both shared objects occupied 264,840 bytes on disk.

## Next experiments

- **Mixed-language code.** Try selecting the byte layout per physical line.
  This would let an ASCII line take the cheap path when the next line contains
  Unicode. Carry the block-wide glyph budget across lines and compare exact
  failures, tab stops, spans, and code metadata against the present renderer.
  `code-mixed` provides a repeatable case.
- **Structured output in Zsh.** In a separate profile of three native prose
  renders with source ranges, libc's `_int_malloc` took 18.6% of candidate
  instructions, Zsh hashing took 7.2%, and metafication took 4.5%. A useful
  feature experiment is row-only output for callers that consume line text and
  cell counts. Measure how many hash entries those callers could skip, and
  benchmark their full Zsh loop before extending the public API.

## Reproduce

The machine was a Ryzen 9 5950X on x86-64 Mageia with GCC 15.2.0, private
matching Zsh 5.9.2, and `LC_ALL=C.UTF-8`. Core builds used `-O2 -g` and the
module used `-O2`. Timing processes ran on CPU 2 in baseline, candidate,
candidate, baseline order. Each process ran one warmup batch and seven timed
batches. A batch contains 2,000 calls for the tiny input, three for the wide
table, and ten for the other generated inputs. README timings used 100 calls
per batch on the bytes from `git show 7db25d9:README.md`. The string-input
Zsh benchmarks read the fixture before timing and shell command substitution
strips trailing newlines. File timings use a warm filesystem cache.

Build and test with the project's configured matching source tree. Substitute
an available CPU for 2 on other hosts.

```sh
make test
make sanitize SANITIZER_CC=clang
taskset -c 2 make bench
taskset -c 2 python3 scripts/benchmark.py --workload code-tabs --workload code-mixed \
  --module-dir .build/modules --output .build/bench/code-results.json
```

For a reference build in a fresh directory, use the current benchmark driver
with both sets of sources. Driver mode 3 exercises structured source ranges.

```sh
ref=.build/profile-reference
mkdir -p "$ref"
git archive 7db25d9 | tar -x -C "$ref"
ZSH_BUILD_ROOT="$PWD/.build/sources/zsh-5.9.2" make -C "$ref" test
cc -std=c11 -O2 -g -I"$ref/src" -I"$ref/vendor/md4c" \
  tests/benchmark.c "$ref/src/render.c" "$ref/src/grapheme.c" \
  "$ref/vendor/md4c/md4c.c" "$ref/vendor/md4c/entity.c" -o "$ref/render-bench"
taskset -c 2 python3 scripts/benchmark.py --binary "$ref/render-bench" \
  --shell "$ref/.build/zsh/Src/zsh" --module-dir "$ref/.build/modules" \
  --output .build/bench/baseline.json
LC_ALL=C.UTF-8 python3 tests/differential.py --source-ranges "$ref/.build/conformance.so"
```

To inspect instruction or heap costs, use the same binary and input on each
side. The arguments after the input path select mode, width, width policy,
cluster styles, iterations, and samples.

```sh
LC_ALL=C.UTF-8 valgrind --tool=callgrind --callgrind-out-file=.build/bench/code.cg \
  .build/bench/render-bench .build/bench/code-tabs.md 0 80 0 0 1 1
callgrind_annotate --auto=no .build/bench/code.cg
LC_ALL=C.UTF-8 valgrind --tool=massif --massif-out-file=.build/bench/code.massif \
  .build/bench/render-bench .build/bench/code-tabs.md 2 80 0 0 1 1
```

For the large allocation case, fence a single line of 1,048,576 ASCII `x` bytes
with three backticks, LF line endings and a final LF. Cold startup, terminal
repainting, per-call tail latency, and other hardware remain unmeasured.

## Correctness checks

- `make test` passed on private matching Zsh 5.8 and 5.9.2. Each run covered
  42 builtin tests, three build diagnostics, 652 CommonMark parser examples,
  5,216 terminal renders, 20,864 structured layouts, 652 source-map checks,
  766 grapheme cases and exhaustive Unicode property comparisons.
- 261,258 differential checks against `7db25d9` matched scalar bytes, ordered
  structured pairs, source ranges, statuses, and error messages on the compared
  inputs. These include 250 generated code blocks with tabs, wraps, CRLFs,
  Unicode and invalid bytes. New exact assertions also cover the two
  intentional corrections below.
- Clang ASan/UBSan with leak detection passed 4,000 deterministic malformed
  inputs and 99 Unicode table widths across four policy combinations, plus
  the existing large-input checks. A tabbed code body at exactly 2,097,152
  expanded glyphs succeeded and one additional byte failed atomically in
  scalar and mapped structured output.
- A NUL in verbatim Markdown previously produced a replacement character
  followed by a second escaped NUL. The parser now consumes the byte once.
  A named input file that opens on descriptor zero is now closed on return,
  preserving a caller's closed stdin. The builtin tests exercise both cases.
