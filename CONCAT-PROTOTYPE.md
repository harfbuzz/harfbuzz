# Unsafe-to-concat overlap prototype

Branch: `prototype/concat-overlap`, based on `ed51d202c`.

The existing glyph bit is reused. `HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT`
continues to enable production, while the new buffer property chooses its
meaning:

```c
hb_buffer_set_flags (buffer, HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT);
hb_buffer_set_unsafe_to_concat_mode (
    buffer, HB_BUFFER_UNSAFE_TO_CONCAT_MODE_OVERLAP);
```

`DEFAULT` preserves the existing contract. The mode survives
`hb_buffer_clear_contents`, is copied by `hb_buffer_create_similar`, and resets
with `hb_buffer_reset`. Changing the mode does not reinterpret existing
contents; retain the mode with cached runs.

With `|` denoting a clear boundary, overlap mode is intended to guarantee:

```
[A | M | B] and [A' | M]  =>  [A' M B] = [A' | M] + [B]
```

`M` is unchanged, nonempty text containing glyphs. Font, shaping properties,
features, and mode must agree. The mirror operation reuses a prefix. A failed
check requires extending the overlap and reshaping again. Clear boundaries do
not authorize arbitrary concatenation without overlap.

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

`--verify` selects a separate overlap check instead of the existing unrelated
fragment-concatenation test. It changes a character outside an unchanged
segment, reshapes through that segment, and compares the splice with complete
reshaping, in both directions. It preserves the original context at the
run edges and clears context at the cut. It probes up to 16 eligible
mutations per run. These checks provide regression coverage.

The synthetic font and its fontTools generator are in
`test/shape/data/in-house/fonts/unsafe-to-concat-overlap.*`. Shape regressions
cover kerning, class kerning, no-op pairs, partial/missing ligature input,
fast-path rejection, contextual and reverse substitutions, and skipped marks.
`test-buffer-concat` checks 4,802 strings/directions using that font, verifies
splices, and compares ordinary and overlap shaping while ignoring glyph flags.

The enabled shaping corpus was also run with overlap mode and `--verify`,
comparing glyphs, positions, and clusters with existing expectations while
ignoring expected flag values. The ordinary full Meson suite and an HB_TINY
amalgamated compile were checked separately.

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

The prototype default mode measured 1–4% slower than baseline; that deserves
profiling before production. With concat production disabled, differences
were roughly −3% to +1%. Overlap generation was about 1–6% faster than
prototype default, while enabling substantially more splice boundaries in
the Latin and Devanagari samples. Amiri still has sparse boundaries: this
prototype deliberately retains conservative script and attachment marking.

Validation completed: all 255 tests in the configured Meson suite passed
(rendering libraries disabled), as did the enabled shaping corpus rerun in
overlap mode (7,215 in-house, 541 AOTS, 874 text-rendering cases). HB_TINY
amalgamation compiled. No new compiler warnings were observed.
