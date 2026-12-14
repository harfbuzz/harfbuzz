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
 * and the rest of it would be read as markup. */

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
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

int
main (void)
{
  unsigned len;
  const char *data;

  /* A prefix of the characters an id is made of is kept as it is. */
  hb_blob_t *plain = render ("glyph-1_", "glyph-1_");
  data = hb_blob_get_data (plain, &len);
  assert (find (data, len, "<clipPath id=\"glyph-1_c0\">"));
  assert (find (data, len, "clip-path=\"url(#glyph-1_c0)\""));
  hb_blob_destroy (plain);

  hb_blob_t *blob = render ("x\" onload=\"alert(1)", "x__onload__alert_1_");
  data = hb_blob_get_data (blob, &len);
  assert (find (data, len, "<clipPath id=\"x__onload__alert_1_c0\">"));
  assert (find (data, len, "clip-path=\"url(#x__onload__alert_1_c0)\""));
  assert (!find (data, len, "onload="));
  assert (!find (data, len, "x\" "));
  hb_blob_destroy (blob);

  return 0;
}
