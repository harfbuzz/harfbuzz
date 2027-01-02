# Unsafe-to-concat notes

How to use the `HB_GLYPH_FLAG_UNSAFE_TO_CONCAT` flag, in both the default and the overlap mode, is described in the user manual, in the chapter [Reusing shaping results](usermanual-reusing-shaping-results.xml). This document has some background for working on HarfBuzz.

## How many boundaries are clear

Share of the cluster boundaries inside a line that are clear, for text in `perf/texts`:

| Font | Text | Default | Overlap |
|---|---|---:|---:|
| Roboto | English | 0.1% | 93.2% |
| Noto Sans Devanagari | Hindi | 1.9% | 76.8% |
| Amiri | Persian | 0.0% | 62.8% |
| Noto Sans Arabic | Persian | 1.9% | 47.1% |
| Gulzar | Persian | 0.1% | 7.5% |

HarfBuzz doesn't promise to find all boundaries that would be safe. In overlap mode, these still get flagged as in default mode:

- Marks that could attach to a glyph but found none.
- What the shapers for specific scripts flag, other than letters that could join but don't.
- Runs in Arabic and other joining scripts that are shaped against the direction of the script.
- `kern` tables with state machines or cross-stream kerning, and Apple Advanced Typography tables such as `morx` and `kerx`.

## Relation to DirectWrite

Overlap mode makes the promise that [Sergey Malkin described for DirectWrite](https://github.com/harfbuzz/harfbuzz/issues/1463#issuecomment-505592189), in points 4 and 5. DirectWrite sets [`canBreakShapingAfter`](https://learn.microsoft.com/en-us/windows/win32/api/dwrite/ns-dwrite-dwrite_shaping_text_properties) on the UTF-16 code unit *before* a usable boundary. HarfBuzz leaves the flag clear on the cluster *after* it, in logical order, for right-to-left text too.

Read the DirectWrite bit after calling `GetGlyphPlacements`, as kerning can clear it. The two don't always agree on which boundaries are usable.

## Trying it out

    hb-shape --unsafe-to-concat --unsafe-to-concat-mode=1 --show-flags FONT TEXT

This shows the flags of each glyph after a `#`, as a sum: 1 for unsafe to break, 2 for unsafe to concat. With `--verify` added, `hb-shape` also cuts the text at all clear boundaries, tries some edits next to them, and reports an error if the glyphs differ from those of shaping the whole text.
