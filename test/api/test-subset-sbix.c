/*
 * Copyright © 2020  Google, Inc.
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
 *
 * Google Author(s): Calder Kitagawa
 */

#include "hb-test.h"
#include "hb-subset-test.h"

/* Unit tests for sbix subsetting */

static void
test_subset_sbix_noop (void)
{
  hb_face_t *face_XY = hb_test_open_font_file ("fonts/sbix.ttf");

  hb_set_t *codepoints = hb_set_create ();
  hb_face_t *face_XY_subset;
  hb_set_add (codepoints, 88);
  hb_set_add (codepoints, 89);
  face_XY_subset = hb_subset_test_create_subset (face_XY, hb_subset_test_create_input (codepoints));
  hb_set_destroy (codepoints);

  hb_subset_test_check (face_XY, face_XY_subset, HB_TAG ('s','b','i','x'));

  hb_face_destroy (face_XY_subset);
  hb_face_destroy (face_XY);
}

static void
test_subset_sbix_keep_one (void)
{
  hb_face_t *face_XY = hb_test_open_font_file ("fonts/sbix.ttf");
  hb_face_t *face_X = hb_test_open_font_file ("fonts/sbix_X.ttf");

  hb_set_t *codepoints = hb_set_create ();
  hb_face_t *face_X_subset;
  hb_set_add (codepoints, 88);
  face_X_subset = hb_subset_test_create_subset (face_XY, hb_subset_test_create_input (codepoints));
  hb_set_destroy (codepoints);

  hb_subset_test_check (face_X, face_X_subset, HB_TAG ('s','b','i','x'));

  hb_face_destroy (face_X_subset);
  hb_face_destroy (face_XY);
  hb_face_destroy (face_X);
}

static void
put_u32 (uint8_t *p, unsigned v)
{ p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

static void
test_subset_sbix_repeated_strikes (void)
{
  /* Many strike offsets that all point at one strike.  The strikes are merged
   * in the output, but only after each has been copied, so the glyph data
   * copied is the number of strikes kept times the size of the glyph. */
  enum { NUM_STRIKES = 1024, GLYPH_LENGTH = 4096,
	 STRIKE_OFFSET = 8 + 4 * NUM_STRIKES,
	 SBIX_LENGTH = STRIKE_OFFSET + 4 + 8 + GLYPH_LENGTH };
  static const char maxp_data[6] = { 0x00, 0x00, 0x50, 0x00, 0x00, 0x01 };
  uint8_t *sbix_data = calloc (SBIX_LENGTH, 1);
  uint8_t *strike = sbix_data + STRIKE_OFFSET;
  hb_face_t *face, *face_subset;
  hb_blob_t *blob;
  hb_set_t *glyphs;
  const uint8_t *data;
  unsigned length, num_strikes, i;

  put_u32 (sbix_data, 0x00010001); /* version, flags */
  put_u32 (sbix_data + 4, NUM_STRIKES);
  for (i = 0; i < NUM_STRIKES; i++)
    put_u32 (sbix_data + 8 + 4 * i, STRIKE_OFFSET);
  put_u32 (strike, 0x00800048); /* ppem, resolution */
  put_u32 (strike + 4, 12); /* glyph data offsets */
  put_u32 (strike + 8, 12 + GLYPH_LENGTH);
  put_u32 (strike + 12 + 4, HB_TAG ('p','n','g',' '));

  face = hb_face_builder_create ();
  blob = hb_blob_create (maxp_data, sizeof (maxp_data), HB_MEMORY_MODE_READONLY, NULL, NULL);
  g_assert_true (hb_face_builder_add_table (face, HB_TAG ('m','a','x','p'), blob));
  hb_blob_destroy (blob);
  blob = hb_blob_create ((const char *) sbix_data, SBIX_LENGTH, HB_MEMORY_MODE_READONLY, sbix_data, free);
  g_assert_true (hb_face_builder_add_table (face, HB_TAG ('s','b','i','x'), blob));
  hb_blob_destroy (blob);

  glyphs = hb_set_create ();
  hb_set_add (glyphs, 0);
  face_subset = hb_subset_test_create_subset (
      face, hb_subset_test_create_input_from_glyphs (glyphs));
  hb_set_destroy (glyphs);

  /* The subsetter copies at most HB_SUBSET_SBIX_MAX_COPY_FACTOR times the
   * source table, and drops the strikes that do not fit. */
  blob = hb_face_reference_table (face_subset, HB_TAG ('s','b','i','x'));
  data = (const uint8_t *) hb_blob_get_data (blob, &length);
  g_assert_cmpuint (length, >=, 8);
  num_strikes = (unsigned) data[4] << 24 | data[5] << 16 | data[6] << 8 | data[7];
  g_assert_cmpuint (num_strikes, >, 0);
  g_assert_cmpuint (num_strikes * GLYPH_LENGTH, <=, 64 * SBIX_LENGTH);
  hb_blob_destroy (blob);

  hb_face_destroy (face_subset);
  hb_face_destroy (face);
}

// TODO: add a test that doesn't use contiguous codepoints.
// TODO: add a test that keeps no codepoints.

int
main (int argc, char **argv)
{
  hb_test_init (&argc, &argv);

  hb_test_add (test_subset_sbix_noop);
  hb_test_add (test_subset_sbix_keep_one);
  hb_test_add (test_subset_sbix_repeated_strikes);

  return hb_test_run();
}
