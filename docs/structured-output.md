# Structured Markdown API — schema 1

```zsh
zmodload zmdown
local -A document
zmdown --spans document --width 60 --text "$markdown" || return

local i j key text
local -i flags cells
for (( i=1; i<=document[line_count]; ++i )); do
  for (( j=1; j<=document[line,$i,span_count]; ++j )); do
    key=line,$i,span,$j
    text=$document[$key,text]
    flags=$document[$key,style]
    cells=$document[$key,cells]
    # Your application can map flags to its own palette and draw "$text".
    print -rn -- "$text"
  done
  print
done
```

Declare the destination with `local -A` or `typeset -A` before calling. The
module replaces its entire value on success. It writes nothing to stdout,
including with `--color always`; all text values are free of ANSI escapes.
`--spans` accepts the same input, width, dialect, and link options as scalar
rendering, and excludes `--variable`.

The destination must be a simple name referring to an ordinary writable
association. Missing, scalar, indexed-array, special, tied, readonly, and
formatting-attributed destinations are rejected with status 2. Rendering and
resource failures return 1. Publication validates again with signals queued
and swaps a fully constructed ordinary hash table. Failures preserve the old
association. Values never pass through shell evaluation or caller-provided
parameter callbacks. As with other native Zsh allocations, an unrecoverable
shell allocator failure can terminate the shell; it cannot return a status.

## Feature discovery

```zsh
local features
features=$(zmdown --features 2>/dev/null) || return 1
[[ " $features " == *' spans=1 '* ]] || return 1
```

The space-separated tokens currently are `spans=1`, `code-blocks=1`,
`graphemes=17.0.0`, and
`width-policy=unicode-17.0.0-egc-max-wcwidth-emoji2`. Older builds reject the
option. Consumers should check `document[schema]` too, ignore unknown keys,
and require a supported schema before interpreting entries. No JSON decoding
or additional module is involved.

## Association keys

Indices `N`, `M`, and `B` are decimal integers starting at 1. Associative-array
iteration order has no meaning; use the counts and numbered keys.

| Key | Value |
| --- | --- |
| `schema` | `1` |
| `width` | Requested maximum terminal cells per rendered row |
| `width_policy` | `unicode-17.0.0-egc-max-wcwidth-emoji2` |
| `line_count` | Number of rendered rows, including blank separator rows |
| `block_count` | Number of parsed blocks, including structural containers |
| `style,NAME` | Bit value for a semantic style, listed below |
| `line,N,text` | Complete plain row, without its terminating newline |
| `line,N,cells` | Row width according to the policy below |
| `line,N,block` | Owning block number, or 0 for a separator |
| `line,N,role` | `content`, `code-label`, or `spacer` |
| `line,N,span_count` | Ordered span count; zero for empty rows |
| `line,N,span,M,text` | Sanitized UTF-8 text in this span |
| `line,N,span,M,style` | Bitwise combination of semantic style flags |
| `line,N,span,M,cells` | Cell contribution of this span |
| `block,B,kind` | Block kind, listed below |
| `block,B,parent` | Parent block number; the document root has parent 0 |
| `block,B,level` | Heading level 1–6; present for headings |
| `block,B,fenced` | 1 for fenced code, 0 for indented code; present for code |
| `block,B,language` | Decoded, sanitized fence language, or empty; present for code |
| `block,B,text` | Complete sanitized code content before layout; present for code |

Concatenating a row's span texts reconstructs `line,N,text` exactly. Appending
one newline to every row reconstructs `--plain` output with the same options.
Empty input has zero rows. Span cell contributions sum to the row cell count.
Generated prefixes, table borders, and padding are included in the spans.
Adjacent text with identical styles is coalesced within each row.

| Style name | Bit | Meaning |
| --- | --- | --- |
| `strong` | 1 | Strong emphasis; also used for headings and table headers |
| `emphasis` | 2 | Emphasis |
| `code` | 4 | Inline or block code |
| `deletion` | 8 | Strikethrough |
| `heading` | 16 | Heading text |
| `muted` | 32 | Code language labels, raw HTML, generated link destinations/image labels |
| `link` | 64 | Link text |

For example, `***both***` has style 3 and headings have style 17. Use bitwise
checks, such as `(( flags & document[style,strong] ))`, rather than comparing
whole values. Colors remain the application's choice.

Block kinds are `document`, `paragraph`, `heading`, `code`, `html`, `rule`,
`quote`, `unordered-list`, `ordered-list`, `list-item`, `table`, `table-head`,
`table-body`, `table-row`, `table-heading`, and `table-cell`. Tight list text
belongs to its list item because the parser omits a paragraph container.
Table output rows belong to the table, including its stacked narrow layout.
Some container blocks have no directly owned rows. `code-label` rows and
wrapped code rows reference the same code block.

Block numbers identify blocks within a single result. They are not stable
source anchors, source byte offsets, or reusable document handles.

## Code contents

```zsh
local b language code
for (( b=1; b<=document[block_count]; ++b )); do
  [[ $document[block,$b,kind] == code ]] || continue
  language=$document[block,$b,language]
  code=$document[block,$b,text]
  # Feed "$code" to an application highlighter, using "$language" as metadata.
done
```

The text excludes fence delimiters and Markdown container indentation.
MD4C normalizes line endings to LF and may expand leading indentation tabs.
Remaining internal tabs and code whitespace survive in `block,B,text`;
layout separately expands tabs to four-cell stops and wraps the visible rows.
Invalid UTF-8 and terminal controls undergo the same sanitization as visible
text. The result is complete parsed code, not the original source bytes.
Language is the fence's first info-string word, with entities decoded, and is
empty for indented code or an unlabeled fence. It is data, never a command.
Syntax highlighting is outside this module.

## Graphemes and cell measurement

All output modes wrap at Unicode 17 extended grapheme boundaries, using
[UAX #29 revision 47](https://www.unicode.org/reports/tr29/tr29-47.html).
Combining sequences, skin-tone modifiers, regional-indicator flags, ZWJ emoji,
and Indic conjuncts remain together. A cluster that cannot fit causes the
whole render to fail before assignment or stdout output. Structural prefixes
are omitted when they would consume the entire width, as in scalar rendering.

The policy `unicode-17.0.0-egc-max-wcwidth-emoji2` assigns a cluster the maximum
of its scalars' locale-dependent `wcwidth` values (negative values become 1).
Clusters containing an Emoji_Presentation scalar, an extended pictograph with
VS16, or a keycap sequence use two cells. Standalone combining clusters can
have zero cells. This deterministic policy is not a promise about every
terminal: ambiguous characters follow the current locale, VS15 does not undo
a default emoji's two-cell width, and shaping/fonts can differ. Use a UTF-8
locale; the core does not change the process locale.

If a Markdown style boundary occurs inside a grapheme, both semantic styles
are preserved. The first scalar's span receives the cluster's entire width;
continuation spans contribute zero cells. They must be emitted together at
the same row position, not remeasured or independently wrapped. UTF-8 scalar
bytes are never split across spans.

## Bounds and C API

In addition to the renderer's shared limits, structured output permits at
most 100,000 rows, 200,000 spans, 500,000 key/value pairs, and 32 MiB of combined
key/value strings including terminators. Counts include generated metadata.
A smaller input can exceed these limits when laid out at a very narrow width.
There is no truncation or partial result. Zsh's parameter representation adds
allocation overhead beyond the bounded C strings and record arrays.

The independently testable C interface is `zmd_render_document()` in
`src/render.h`. It returns an owned `struct zmd_document` containing alternating
UTF-8 key/value strings and a count of pairs; release it using
`zmd_document_free()`. On failure the result pointer is NULL. No Zsh or terminal
library is needed by the C core.
