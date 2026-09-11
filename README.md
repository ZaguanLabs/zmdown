# zmdown

Render Markdown directly in Zsh scripts with a standalone compiled module.
Load it once, then use the `zmdown` builtin with files, stdin, or strings.

```zsh
zmodload zmdown

zmdown README.md
print -r -- '# Hello **world**' | zmdown
zmdown --text "$message"

# Assign directly, without command substitution or losing trailing newlines.
local rendered
zmdown -v rendered --text "$message"
print -rn -- "$rendered"

# Native lines, semantic spans, widths, and complete code-block contents.
local -A document
zmdown --spans document --width 60 --text "$message"
print -r -- "$document[line,1,text]"
```

**Status: working development version, 0.1.0-dev.** The C module includes its
pinned MD4C parser and its own terminal renderer. Rendering needs no external
commands, shared Markdown library, curses session, or application framework.
The project is independent of other Zsh modules.

## Build and try

Development requirements: Zsh, a C11 compiler, GNU Make, and standard Unix build
tools. Tests also use Python 3 and a UTF-8 locale. Obtain the public Zsh sources
for a reproducible isolated build:

```sh
mkdir -p .build/downloads .build/sources
curl -fL https://www.zsh.org/pub/zsh-5.9.2.tar.xz \
  -o .build/downloads/zsh-5.9.2.tar.xz
printf '%s  %s\n' \
  36fa734374b44783582cec09bcd67822e2f992c779ec1624ab5596df078d2f81 \
  .build/downloads/zsh-5.9.2.tar.xz | sha256sum -c -
tar -xJf .build/downloads/zsh-5.9.2.tar.xz -C .build/sources
make test
```

The checksum comes from the publisher's [SHA256SUM](https://www.zsh.org/pub/SHA256SUM).
Alternatively set `ZSH_BUILD_ROOT` to an extracted release or configured in-tree
Zsh build. The build makes a private copy in `.build/zsh` and stages the module
in `.build/modules`. It does not install or modify the supplied sources.

Start the matching test shell:

```sh
.build/zsh/Src/zsh -df
```

Then, from the project root:

```zsh
module_path=("$PWD/.build/modules" $module_path)
zmodload zmdown
zmdown examples/demo.md
source examples/help.zsh
```

To use the module in an existing installation, build against the sources and
configuration matching that shell's ABI, place the module in a directory on
its `module_path`, and call `zmodload zmdown`. A matching version number alone
does not guarantee ABI compatibility. The default build/tests use their own
matching shell. Linux with private Zsh 5.8 and 5.9.2 builds is tested.
See [matching builds and Zsh 5.8 configuration](docs/building.md) for isolated
build caches, compiler compatibility flags, and build diagnostics.

## API

```text
zmdown [options] [FILE|-]
zmdown [options] --text MARKDOWN
```

With no input argument, read stdin through EOF. One input document is accepted
per call. `--` ends option processing for filenames beginning with a dash.

| Option | Behavior |
| --- | --- |
| `--text MARKDOWN` | Render the quoted string. |
| `-v NAME`, `--variable NAME` | Assign to an ordinary writable scalar without printing. Function-local variables work. |
| `--spans NAME` | Atomically replace a declared writable association with schema 1 lines, spans, widths, and block metadata. No stdout or ANSI. |
| `--features` | Print feature/schema tokens for capability detection. |
| `-w N`, `--width N` | Width in terminal cells, 1–4096. Defaults to stdout's terminal width, or 80. |
| `-c MODE`, `--color MODE` | `auto`, `always`, or `never`. |
| `--plain` | Disable ANSI styling, keeping the formatted document. |
| `--dialect NAME` | `gfm` (default) or `commonmark`. |
| `--links MODE` | `show` (default) or `hide` destinations. |
| `--help`, `--version` | Print help or version information. |

Auto color enables styling on a terminal, except when `TERM=dumb` or a nonempty
`NO_COLOR` is set. Pipes and variable assignment default to plain output. Use
`--color always` for ANSI output in a variable or an ANSI-capable pager:

```zsh
zmdown --color always README.md | less -R
zmdown --width 60 --color always -v rendered --text "$message"
```

Exit status is **0** for success, **1** for input/render/output failures, and
**2** for invalid arguments or an invalid output variable. Diagnostics go to
stderr. Rendering completes before output or assignment starts; parse/layout
failures leave the destination variable unchanged. A write failure can leave
partial stdout output. Empty input produces an empty string; nonempty rendered
documents end in a newline.

The [structured API reference](docs/structured-output.md) documents all keys,
style bit flags, code metadata, cell measurement, and limits, with examples.
`zmdown --features` advertises `spans=1` for this schema.

Scalar output variables must be simple names (`[A-Za-z_][A-Za-z0-9_]*`). Special,
readonly, array, numeric, tied, case-converting, and justification-formatted
parameters are rejected. The builtin never evaluates Markdown as shell code.

## Markdown support

- CommonMark parsing: ATX/Setext headings, paragraphs, nested lists and quotes,
  thematic breaks, escapes/entities, emphasis/strong emphasis, inline/indented/
  fenced code, links and reference links, image descriptions, hard/soft breaks.
- GFM extensions: pipe tables, alignment, strikethrough, task lists, and
  permissive autolinks. This is the selected extension set, not a claim to
  implement every behavior on GitHub's website.
- Styled word wrapping, hanging list indents, and width-aware tables. Tables
  switch to stacked header/value output when a readable grid cannot fit.
- Code whitespace is preserved, with tabs expanded to four-cell stops and long
  lines wrapped. Raw HTML is displayed as literal text.
- Terminal controls and invalid UTF-8 are made visible or replaced. ANSI output
  contains only renderer-generated SGR styles. No remote resources are fetched.

## Current limits

The renderer reads the complete document before producing output. There is no
incremental streaming interface, persistent document handle, or pager. These
are ordinary builtin calls with per-call state.

Code blocks have distinct styling but no built-in syntax highlighting.
Structured output exposes their language, identity within a result, and full
sanitized parsed contents before wrapping for an application's highlighter.
Links show their destinations as text, without OSC 8 hyperlinks. Images use alt
text and their destination; image protocols, rendered mathematics, Mermaid,
footnotes, and additional Markdown extensions are not implemented.

Use a UTF-8 locale. Wrapping preserves Unicode 17 extended grapheme clusters,
including combining marks, emoji modifiers, flags, and ZWJ sequences. Cluster
width is the maximum locale `wcwidth` of its scalars, with specified emoji
clusters using two cells. A cluster that cannot fit causes atomic rendering
failure. Ambiguous widths and terminal-specific shaping can still differ;
see the [exact measurement policy](docs/structured-output.md#graphemes-and-cell-measurement).
Widths smaller than a structural prefix cause that prefix to be omitted.

Resource limits: 4 MiB input, 32 MiB copied node strings/output buffer, 100,000
nodes, nesting depth 128, 256 table columns, 50,000 cells, and 2,097,152 glyphs
per inline buffer. Structured output additionally caps rows at 100,000, spans
at 200,000, key/value pairs at 500,000, and combined key/value strings at 32 MiB.
These bound native allocations and fail with a diagnostic.

## Verification and internals

`make test` runs 31 actual builtin tests, including PTY behavior and native
structured parameters, three build-diagnostic tests, and the 652-example CommonMark 0.31.2 corpus. Parser conformance compares normalized HTML
through MD4C's test-only HTML renderer; code whitespace stays significant.
The terminal renderer separately runs those inputs at four widths with and
without color, checking cell budgets, UTF-8, and terminal-control handling.
Another 2,608 layouts verify that ordered spans reconstruct plain rows exactly.
All 766 Unicode 17 grapheme-boundary corpus cases pass; tests also check emoji
widths, cross-style combining clusters, code metadata, and atomic failures.
The Unicode data hashes and generated table reproducibility are verified.
These checks do not compare screenshots or guarantee identical font shaping
across terminals.

`make sanitize` runs deterministic malformed-input and Unicode table stress
tests with AddressSanitizer and UndefinedBehaviorSanitizer: 4,000 deterministic
inputs and 99 Unicode table widths in both scalar and structured modes. If the default
compiler lacks sanitizer runtimes, use `make sanitize SANITIZER_CC=clang` with
an available Clang toolchain.

`src/zmdown.c` implements the shell boundary; `src/render.c` implements a
per-call document tree, text normalization, cell layout, tables, and both ANSI
and structured output. `src/grapheme.c` implements grapheme segmentation using
pinned Unicode data.
The renderer can be tested independently of Zsh. The module does not call back
into shell functions or own an event loop.

See [MD4C provenance](vendor/md4c/README.md),
[Unicode data provenance](vendor/unicode/README.md), and
[CommonMark fixture attribution](tests/fixtures/README.md).
