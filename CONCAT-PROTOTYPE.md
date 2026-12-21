# Unsafe-to-concat overlap mode

Enable `HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT` to produce the existing
glyph flag. The buffer mode selects its meaning.

```c
hb_buffer_set_flags (buffer, HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT);
hb_buffer_set_unsafe_to_concat_mode (
    buffer, HB_BUFFER_UNSAFE_TO_CONCAT_MODE_OVERLAP);
```

`DEFAULT` preserves the existing contract. The mode survives
`hb_buffer_clear_contents`, is copied by `hb_buffer_create_similar`, and resets
with `hb_buffer_reset`. Changing the mode does not reinterpret existing
contents. Retain the mode with cached runs.

Let `|` denote a cluster boundary clear of `UNSAFE_TO_CONCAT` and `[X]` the
shaped result of `X`. Overlap mode allows the following splice.

```
[A | M | B] and [A' | M]  =>  [A' M B] = [A' | M] + [B]
```

`M` is unchanged, nonempty text containing glyphs. Font, shaping properties,
features, and mode must agree. The mirror operation reuses a prefix. A failed
check requires extending the overlap and reshaping again. Clear boundaries do
not authorize arbitrary concatenation without overlap.

## DirectWrite comparison

This splice follows [Sergey Malkin's guarantees 4 and 5 for DirectWrite][dwrite-overlap].
At a usable boundary, DirectWrite sets [`canBreakShapingAfter`][dwrite-bit]
on the preceding UTF-16 code unit. HarfBuzz leaves `UNSAFE_TO_CONCAT` clear
on the following cluster in logical order, including for right-to-left text.

Read the DirectWrite bit after `GetGlyphPlacements`. For example, kerning
`To` in Roboto clears the bit after `T` that was set by `GetGlyphs`. The
engines can also make different choices. For the explicit zero adjustment
on `Tx` in `unsafe-to-concat-overlap.ttf`, DirectWrite clears the bit after
`T` while HarfBuzz allows a cut there.

The table groups interior character positions by which engines allowed
a cut. Each nonempty line of the listed files in `perf/texts` was shaped
as one run. Only runs with identical glyph IDs, horizontal advances and
cluster maps were compared. Positions inside a HarfBuzz cluster count as
unavailable to HarfBuzz.

| Input | Comparable runs | Both | HarfBuzz only | DirectWrite only | Neither |
|---|---:|---:|---:|---:|---:|
| Roboto, `en-words.txt` | 12,391 / 12,391 | 67,504 | 0 | 0 | 7,780 |
| Amiri, `fa-words.txt` | 9,979 / 10,000 | 0 | 192 | 0 | 41,622 |
| Amiri, `fa-thelittleprince.txt` | 768 / 771 | 14 | 1,377 | 13,769 | 57,629 |
| Noto Sans Devanagari, `hi-words.txt` | 8,655 / 10,000 | 0 | 14,057 | 0 | 22,708 |

The English results agree at every position. Isolated Persian words hide
an important difference in prose. Every cut reported only by DirectWrite
in the Persian prose sample followed whitespace. In the Hindi sample,
DirectWrite reported no interior cuts.

These measurements used native DWrite 10.0.26100.2605 and TextShaping
10.0.26100.2454 under Wine, with default features. The runs used Latin
(`en-US`), Arabic (`fa-IR`, right-to-left) and Devanagari (`hi-IN`).
Roboto 2.138 and Amiri 0.111 are in `perf/fonts`. Noto Sans Devanagari 2.000 is in
`test/subset/data/fonts`.

[dwrite-overlap]: https://github.com/harfbuzz/harfbuzz/issues/1463#issuecomment-505592189
[dwrite-bit]: https://learn.microsoft.com/en-us/windows/win32/api/dwrite/ns-dwrite-dwrite_shaping_text_properties

## Implementation

- Successful matches retain existing break/concat marking.
- Failed OpenType ligature/contextual lookups mark the matched/skipped span,
  excluding the mismatched glyph, and use interior cluster marking.
- Existing second-glyph digest and contextual-rule fast paths remain enabled.
- Matcher mode checks occur on failure, not on each successful comparison.
- A zero adjustment leaves adjacent glyphs clear in overlap mode. If the
  lookup skips glyphs between the pair, they still need marking because
  changing the second glyph can enable kerning across them. Lookups that
  advance past the second glyph keep their existing protection.
- Script-specific, mark/cursive attachment, legacy kern, and AAT marking remain
  conservative. This prototype does not claim optimal boundary density.
- No new glyph mask bits, per-glyph allocations, or second marking pass.

`hb-shape --unsafe-to-concat --unsafe-to-concat-mode=1 --show-flags` exercises
this mode. Mode 0 uses the existing semantics.

## Validation

In overlap mode, `--verify` performs two checks for monotone clusters.
First it splits the run at every clear concat boundary, shapes the pieces
independently and compares the reassembled glyphs, clusters and positions
with the original run. This also covers a run with only one clear cut.

Then it changes a character beside an unchanged segment, reshapes through
that segment and compares each permitted splice with full reshaping.
It tries edits on both sides, with a limit of 16 probes per run. Both
checks preserve context at the original run edges and remove it at cuts.

The synthetic font and its fontTools generator are in
`test/shape/data/in-house/fonts/unsafe-to-concat-overlap.*`. Shape regressions
cover kerning, class kerning, no-op pairs, partial/missing ligature input,
fast-path rejection, contextual and reverse substitutions, and skipped marks.
`test-buffer-concat` checks 4,802 strings/directions using that font, verifies
splices, and compares ordinary and overlap shaping while ignoring glyph flags.

All 326 configured Meson tests passed with experimental APIs enabled.
Rerunning the enabled shaping corpus in overlap mode with `--verify` passed
7,332 in-house, 541 AOTS and 874 text-rendering cases. This run compared
glyphs, positions and clusters with existing expectations, ignoring expected
flag values. The `HB_TINY` amalgamation also compiled.

## Measuring flag generation

The standalone benchmark accepts either the prototype library or an unmodified
library without the new setter. Compile on macOS with:

```sh
c++ -O2 -std=c++11 -Isrc perf/benchmark-concat.cc -o build/benchmark-concat
build/benchmark-concat build/src/libharfbuzz.0.dylib \
  perf/fonts/Roboto-Regular.ttf perf/texts/en-thelittleprince.txt overlap 1000
```

On Linux, add `-ldl` and use the `.so` path. Available modes are `none`,
`default`, and `overlap`. Output is input bytes, microseconds per shape, clear
cluster starts, and total cluster starts. Input is truncated at a UTF-8 boundary
to at most 4,096 bytes. Timings include buffer population and shaping, after
warming the font/buffer caches. They do not measure incremental edit repair.

## Preliminary measurements

Apple Silicon (aarch64), Apple Clang 21, Meson release builds (`-O3`).
Baseline is unmodified `ed51d202c`. Medians of seven randomized runs, each
with 20 warmup shapes and 200 timed shapes. These are flag-generation
measurements, not an edit-repair benchmark.

| Font / sample | Baseline default, µs | Prototype default, µs | Overlap, µs | Clear starts, default → overlap |
|---|---:|---:|---:|---:|
| Roboto Latin | 288.0 | 294.9 | 275.8 | 1.1% → 94.1% |
| Amiri Persian | 1116.2 | 1163.7 | 1137.3 | 0.1% → 2.1% |
| Noto Sans Devanagari | 444.0 | 448.5 | 444.0 | 5.9% → 85.2% |

The prototype default mode measured 1–4% slower than baseline. That deserves
profiling. With concat production disabled, differences
were roughly −3% to +1%. Overlap generation was about 1–6% faster than
prototype default, while enabling substantially more splice boundaries in
the Latin and Devanagari samples. Amiri still has sparse boundaries because
the prototype retains conservative script and attachment marking.
