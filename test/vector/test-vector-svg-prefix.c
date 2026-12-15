/*
 * Copyright © 2026  darshan mogar
 *
 *  This is part of HarfBuzz, a text shaping library.
 *
 * Permission is hereby granted, without written agreement and without
 * license or royalty fees, to use, copy, modify, and distribute this
 * software and its documentation for any purpose, provided that the
 * above copyright notice and the following two paragraphs appear in
 * all copies of this software.
 *
 * IN NO EVENT SHALL THE COPYRIGHT HOLDER BE LIABLE TO ANY PARTY FOR
 * DIRECT, INDIRECT, SPECIAL, INCIDENTAL, OR CONSEQUENTIAL DAMAGES
 * ARISING OUT OF THE USE OF THIS SOFTWARE AND ITS DOCUMENTATION, EVEN
 * IF THE COPYRIGHT HOLDER HAS BEEN ADVISED OF THE POSSIBILITY OF SUCH
 * DAMAGE.
 *
 * THE COPYRIGHT HOLDER SPECIFICALLY DISCLAIMS ANY WARRANTIES, INCLUDING,
 * BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND
 * FITNESS FOR A PARTICULAR PURPOSE.  THE SOFTWARE PROVIDED HEREUNDER IS
 * ON AN "AS IS" BASIS, AND THE COPYRIGHT HOLDER HAS NO OBLIGATION TO
 * PROVIDE MAINTENANCE, SUPPORT, UPDATES, ENHANCEMENTS, OR MODIFICATIONS.
 */

/* The SVG id prefix goes into id="..." and url(#...), where there is
 * no escaping, so a prefix holding a quote would close the attribute
 * and the rest of it would be read as markup.  The setter encodes the
 * prefix to the characters an XML name can hold, reversibly, so that
 * two prefixes that differ still name different ids. */

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include <hb.h>
#include <hb-vector.h>

static const char *
find (const char *data, unsigned len, const char *needle)
{
  unsigned n = (unsigned) strlen (needle);
  for (unsigned i = 0; i + n <= len; i++)
    if (!memcmp (data + i, needle, n))
      return data + i;
  return NULL;
}

/* Paints a color under a clip rectangle, which names the clip path by
 * the prefix in <defs> and refers to it from the body. */
static hb_blob_t *
render (const char *prefix, const char *stored)
{
  hb_vector_paint_t *paint = hb_vector_paint_create_or_fail (HB_VECTOR_FORMAT_SVG);
  assert (paint);
  hb_vector_extents_t extents = {0, 0, 100, 100};
  hb_vector_paint_set_extents (paint, &extents);
  hb_vector_paint_set_svg_prefix (paint, prefix);
  assert (!strcmp (hb_vector_paint_get_svg_prefix (paint), stored));

  hb_paint_funcs_t *funcs = hb_vector_paint_get_funcs (paint);
  hb_paint_push_clip_rectangle (funcs, paint, 20, 30, 80, 70);
  hb_paint_color (funcs, paint, 0, HB_COLOR (0, 0, 255, 255));
  hb_paint_pop_clip (funcs, paint);

  hb_blob_t *blob = hb_vector_paint_render (paint);
  assert (blob);
  hb_vector_paint_destroy (paint);
  return blob;
}

/* The clipPath is defined under the stored prefix and referred to by
 * the same string, so the definition and the reference still match. */
static void
check_ids (const char *prefix, const char *stored)
{
  char def[256], ref[256];
  assert (strlen (stored) < 200);
  snprintf (def, sizeof def, "<clipPath id=\"%sc0\">", stored);
  snprintf (ref, sizeof ref, "clip-path=\"url(#%sc0)\"", stored);

  unsigned len;
  hb_blob_t *blob = render (prefix, stored);
  const char *data = hb_blob_get_data (blob, &len);
  assert (find (data, len, def));
  assert (find (data, len, ref));
  hb_blob_destroy (blob);
}

static const char *
store (hb_vector_paint_t *paint, const char *prefix)
{
  hb_vector_paint_set_svg_prefix (paint, prefix);
  return hb_vector_paint_get_svg_prefix (paint);
}

int
main (void)
{
  unsigned len;
  const char *data;

  /* The characters an XML name can hold are kept; everything else,
   * `_` included, becomes `_` and two uppercase hex digits.  A `.`,
   * `-` or digit cannot start a name, so in the first position it is
   * encoded too. */
  check_ids ("glyph.1-", "glyph.1-");
  check_ids ("glyph:1-", "glyph:1-");
  check_ids ("glyph_1-", "glyph_5F1-");
  check_ids ("a b", "a_20b");
  check_ids ("a_20b", "a_5F20b");
  check_ids (".notdef", "_2Enotdef");
  check_ids ("123-", "_3123-");

  /* Encoding `_` as well keeps the encoding injective, so prefixes
   * that differ do not collapse onto one set of ids. */
  {
    hb_vector_paint_t *paint = hb_vector_paint_create_or_fail (HB_VECTOR_FORMAT_SVG);
    assert (paint);
    char a[64], b[64];
    snprintf (a, sizeof a, "%s", store (paint, "glyph.1-"));
    snprintf (b, sizeof b, "%s", store (paint, "glyph:1-"));
    assert (strcmp (a, b));
    snprintf (a, sizeof a, "%s", store (paint, "glyph_1-"));
    assert (strcmp (a, b));
    snprintf (b, sizeof b, "%s", store (paint, "glyph.1-"));
    assert (strcmp (a, b));
    /* `a_20b` and `a b` would be one string without the escape. */
    snprintf (a, sizeof a, "%s", store (paint, "a b"));
    snprintf (b, sizeof b, "%s", store (paint, "a_20b"));
    assert (strcmp (a, b));
    hb_vector_paint_destroy (paint);
  }

  /* A prefix that closes the attribute no longer reaches the output. */
  hb_blob_t *blob = render ("x\" onload=\"alert(1)",
			    "x_22_20onload_3D_22alert_281_29");
  data = hb_blob_get_data (blob, &len);
  assert (find (data, len, "<clipPath id=\"x_22_20onload_3D_22alert_281_29c0\">"));
  assert (find (data, len, "clip-path=\"url(#x_22_20onload_3D_22alert_281_29c0)\""));
  assert (!find (data, len, "onload="));
  assert (!find (data, len, "x\" "));
  hb_blob_destroy (blob);

  return 0;
}
