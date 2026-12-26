/*
 * Copyright © 2019 Adobe Inc.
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
 * Adobe Author(s): Michiharu Ariza
 */

#include "hb-test.h"
#include "hb-subset-test.h"

/* Unit tests for gvar subsetting */

static void
test_subset_gvar_noop (void)
{
  hb_face_t *face_abc = hb_test_open_font_file("fonts/SourceSansVariable-Roman.abc.ttf");

  hb_set_t *codepoints = hb_set_create ();
  hb_face_t *face_abc_subset;
  hb_set_add (codepoints, 'a');
  hb_set_add (codepoints, 'b');
  hb_set_add (codepoints, 'c');
  face_abc_subset = hb_subset_test_create_subset (face_abc, hb_subset_test_create_input (codepoints));
  hb_set_destroy (codepoints);

  hb_subset_test_check (face_abc, face_abc_subset, HB_TAG ('g','v','a','r'));

  hb_face_destroy (face_abc_subset);
  hb_face_destroy (face_abc);
}

static void
test_subset_gvar (void)
{
  hb_face_t *face_abc = hb_test_open_font_file ("fonts/SourceSansVariable-Roman.abc.ttf");
  hb_face_t *face_ac = hb_test_open_font_file ("fonts/SourceSansVariable-Roman.ac.ttf");

  hb_set_t *codepoints = hb_set_create ();
  hb_face_t *face_abc_subset;
  hb_set_add (codepoints, 'a');
  hb_set_add (codepoints, 'c');
  face_abc_subset = hb_subset_test_create_subset (face_abc, hb_subset_test_create_input (codepoints));
  hb_set_destroy (codepoints);

  hb_subset_test_check (face_ac, face_abc_subset, HB_TAG ('g','v','a','r'));

  hb_face_destroy (face_abc_subset);
  hb_face_destroy (face_abc);
  hb_face_destroy (face_ac);
}

static void
test_subset_gvar_retaingids (void)
{
  hb_face_t *face_abc = hb_test_open_font_file ("fonts/SourceSansVariable-Roman.abc.ttf");
  hb_face_t *face_ac = hb_test_open_font_file ("fonts/SourceSansVariable-Roman.ac.retaingids.ttf");

  hb_set_t *codepoints = hb_set_create ();
  hb_face_t *face_abc_subset;
  hb_set_add (codepoints, 'a');
  hb_set_add (codepoints, 'c');
  hb_subset_input_t *input = hb_subset_test_create_input (codepoints);
  hb_subset_input_set_flags (input, HB_SUBSET_FLAGS_RETAIN_GIDS);
  face_abc_subset = hb_subset_test_create_subset (face_abc, input);
  hb_set_destroy (codepoints);

  hb_subset_test_check (face_ac, face_abc_subset, HB_TAG ('g','v','a','r'));

  hb_face_destroy (face_abc_subset);
  hb_face_destroy (face_abc);
  hb_face_destroy (face_ac);
}

static void
gvar_put_u16 (char *p, unsigned v)
{
  p[0] = (char) (v >> 8);
  p[1] = (char) v;
}

static void
gvar_put_u32 (char *p, uint32_t v)
{
  gvar_put_u16 (p, v >> 16);
  gvar_put_u16 (p + 2, v & 0xFFFFu);
}

/* Clones glyf-default-instance-bounds.ttf, which has three glyphs and a short-offset
 * gvar table holding 14 bytes of variation data for each of glyphs 1 and 2, and
 * rewrites the table's data array offset and its four glyph offsets. */
static hb_face_t *
create_gvar_offsets_face (uint32_t data_offset, const uint16_t offsets[4])
{
  hb_face_t *source = hb_test_open_font_file ("fonts/glyf-default-instance-bounds.ttf");
  hb_face_t *face = hb_face_builder_create ();

  unsigned count = hb_face_get_table_tags (source, 0, NULL, NULL);
  hb_tag_t *tags = g_new (hb_tag_t, count);
  unsigned total = count;
  g_assert_cmpuint (hb_face_get_table_tags (source, 0, &count, tags), ==, total);
  for (unsigned i = 0; i < count; i++)
  {
    if (tags[i] == HB_TAG ('g','v','a','r'))
      continue;
    hb_blob_t *blob = hb_face_reference_table (source, tags[i]);
    g_assert_true (hb_face_builder_add_table (face, tags[i], blob));
    hb_blob_destroy (blob);
  }
  g_free (tags);

  hb_blob_t *gvar = hb_face_reference_table (source, HB_TAG ('g','v','a','r'));
  unsigned length;
  const char *data = hb_blob_get_data (gvar, &length);
  g_assert_cmpuint (length, >=, 28);
  char *copy = g_malloc (length);
  memcpy (copy, data, length);
  hb_blob_destroy (gvar);
  hb_face_destroy (source);

  /* glyphCount is 3 and flags is 0, so the offsets are 16-bit and halved. */
  g_assert_cmpuint (((uint8_t) copy[12] << 8) | (uint8_t) copy[13], ==, 3);
  g_assert_cmpuint (((uint8_t) copy[14] << 8) | (uint8_t) copy[15], ==, 0);
  gvar_put_u32 (copy + 16, data_offset);
  for (unsigned i = 0; i < 4; i++)
    gvar_put_u16 (copy + 20 + 2 * i, offsets[i]);

  hb_blob_t *crafted = hb_blob_create_or_fail (copy, length, HB_MEMORY_MODE_WRITABLE,
					       copy, g_free);
  g_assert_nonnull (crafted);
  g_assert_true (hb_face_builder_add_table (face, HB_TAG ('g','v','a','r'), crafted));
  hb_blob_destroy (crafted);

  return face;
}

static hb_face_t *
subset_gvar_offsets_face (hb_face_t *face)
{
  hb_subset_input_t *input = hb_subset_input_create_or_fail ();
  hb_set_add_range (hb_subset_input_glyph_set (input), 0, 2);
  hb_subset_input_set_flags (input, HB_SUBSET_FLAGS_RETAIN_GIDS | HB_SUBSET_FLAGS_NOTDEF_OUTLINE);
  hb_face_t *subset = hb_subset_or_fail (face, input);
  g_assert_nonnull (subset);
  hb_subset_input_destroy (input);
  return subset;
}

static unsigned
gvar_table_length (hb_face_t *face)
{
  hb_blob_t *blob = hb_face_reference_table (face, HB_TAG ('g','v','a','r'));
  unsigned length = hb_blob_get_length (blob);
  hb_blob_destroy (blob);
  return length;
}

static const uint16_t gvar_valid_offsets[4] = {0, 0, 7, 14};
/* The same glyph data, addressed 64 bytes further on from a base offset of 2^32 - 32. */
static const uint16_t gvar_shifted_offsets[4] = {0, 32, 39, 46};

static void
test_subset_gvar_valid_data_offsets_control (void)
{
  hb_face_t *original = hb_test_open_font_file ("fonts/glyf-default-instance-bounds.ttf");
  hb_face_t *valid_face = create_gvar_offsets_face (0x20, gvar_valid_offsets);

  hb_face_t *original_subset = subset_gvar_offsets_face (original);
  hb_face_t *valid_subset = subset_gvar_offsets_face (valid_face);

  /* In-range offsets keep the glyph variation data, as in the unmodified font. */
  g_assert_true (gvar_table_length (valid_subset) != 0);
  hb_subset_test_check (original_subset, valid_subset, HB_TAG ('g','v','a','r'));

  hb_face_destroy (valid_subset);
  hb_face_destroy (original_subset);
  hb_face_destroy (valid_face);
  hb_face_destroy (original);
}

static void
test_subset_gvar_data_offset_overflow_rejected (void)
{
  hb_face_t *valid_face = create_gvar_offsets_face (0x20, gvar_valid_offsets);
  hb_face_t *wrapped_face = create_gvar_offsets_face (0xFFFFFFE0u, gvar_shifted_offsets);
  /* Identical offsets from a base that does not wrap: the data lies outside the table. */
  hb_face_t *outside_face = create_gvar_offsets_face (0x7FFFFFE0u, gvar_shifted_offsets);

  hb_face_t *valid_subset = subset_gvar_offsets_face (valid_face);
  hb_face_t *wrapped_subset = subset_gvar_offsets_face (wrapped_face);
  hb_face_t *outside_subset = subset_gvar_offsets_face (outside_face);

  /* Out-of-range offsets drop the glyph variation data. */
  g_assert_cmpuint (gvar_table_length (outside_subset), <, gvar_table_length (valid_subset));

  /* A base offset plus a glyph offset that wraps past 2^32 must be rejected like any other
   * out-of-range offset, not resolved onto the data it wraps to. */
  hb_subset_test_check (outside_subset, wrapped_subset, HB_TAG ('g','v','a','r'));

  hb_face_destroy (outside_subset);
  hb_face_destroy (wrapped_subset);
  hb_face_destroy (valid_subset);
  hb_face_destroy (outside_face);
  hb_face_destroy (wrapped_face);
  hb_face_destroy (valid_face);
}

static void
check_subset_same_glyphs (hb_face_t *face, hb_subset_input_t *input)
{
  hb_face_t *subset = hb_subset_or_fail (face, input);
  g_assert_nonnull (subset);

  hb_font_t *font = hb_font_create (face);
  hb_font_t *subset_font = hb_font_create (subset);
  hb_variation_t weight = {HB_TAG ('w','g','h','t'), 900};
  hb_font_set_variations (font, &weight, 1);
  hb_font_set_variations (subset_font, &weight, 1);
  hb_draw_funcs_t *funcs = hb_draw_funcs_create ();

  unsigned num_glyphs = hb_face_get_glyph_count (face);
  g_assert_cmpuint (hb_face_get_glyph_count (subset), ==, num_glyphs);
  for (hb_codepoint_t gid = 0; gid < num_glyphs; gid++)
  {
    hb_glyph_extents_t extents, subset_extents;
    g_assert_true (hb_font_get_glyph_extents (font, gid, &extents));
    g_assert_true (hb_font_get_glyph_extents (subset_font, gid, &subset_extents));
    g_assert_cmpmem (&extents, sizeof (extents), &subset_extents, sizeof (subset_extents));
    g_assert_cmpint (hb_font_get_glyph_h_advance (font, gid), ==,
		     hb_font_get_glyph_h_advance (subset_font, gid));
    g_assert_true (hb_font_draw_glyph_or_fail (font, gid, funcs, NULL));
    g_assert_true (hb_font_draw_glyph_or_fail (subset_font, gid, funcs, NULL));
  }

  hb_draw_funcs_destroy (funcs);
  hb_font_destroy (subset_font);
  hb_font_destroy (font);
  hb_face_destroy (subset);
}

static void
check_early_end (const char *path)
{
  hb_face_t *face = hb_test_open_font_file (path);
  hb_subset_input_t *input = hb_subset_input_create_or_fail ();
  hb_subset_input_keep_everything (input);
  check_subset_same_glyphs (face, input);

  g_assert_true (hb_subset_input_pin_axis_location (input, face, HB_TAG ('w','g','h','t'), 900));
  check_subset_same_glyphs (face, input);

  hb_subset_input_destroy (input);
  hb_face_destroy (face);
}

/* loca and gvar end before the last glyph, gvar first in one font and loca in the other. */
static void
test_subset_gvar_early_end (void)
{
  check_early_end ("../shape/data/in-house/fonts/5f6cf4550424e0eb847484752ca8b0893be406d2.ttf");
  check_early_end ("../shape/data/in-house/fonts/58d965328aaa8abe80c117e8c5d4b84a5a62e2f5.ttf");
}

#ifndef HB_NO_BEYOND_64K
static hb_face_t *
create_GVAR_face (const char *path, const char *GVAR_data, unsigned GVAR_length)
{
  hb_face_t *source = hb_test_open_font_file (path);
  hb_face_t *face = hb_face_builder_create ();

  unsigned count = hb_face_get_table_tags (source, 0, NULL, NULL);
  hb_tag_t *tags = g_new (hb_tag_t, count);
  unsigned total = count;
  g_assert_cmpuint (hb_face_get_table_tags (source, 0, &count, tags), ==, total);
  for (unsigned i = 0; i < count; i++)
  {
    if (tags[i] == HB_TAG ('g','v','a','r'))
      continue;
    hb_blob_t *blob = hb_face_reference_table (source, tags[i]);
    g_assert_true (hb_face_builder_add_table (face, tags[i], blob));
    hb_blob_destroy (blob);
  }
  g_free (tags);
  hb_face_destroy (source);

  hb_blob_t *blob = hb_blob_create_or_fail (GVAR_data, GVAR_length,
					     HB_MEMORY_MODE_READONLY,
					     NULL, NULL);
  g_assert_true (hb_face_builder_add_table (face, HB_TAG ('G','V','A','R'), blob));
  hb_blob_destroy (blob);

  return face;
}

static void
test_subset_GVAR_header (void)
{
  static const char GVAR_data[] = {
    0, 1, 0, 0,                 /* version 1.0 */
    0, 2,                       /* axisCount */
    0, 0,                       /* sharedTupleCount */
    0, 0, 0, 31,                /* sharedTuplesOffset */
    0, 0, 4,                    /* glyphCount */
    0, 0,                       /* flags */
    0, 0, 0, 31,                /* glyphVariationDataArrayOffset */
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* glyphVariationDataOffsets */
  };
  hb_face_t *face = create_GVAR_face ("fonts/SourceSansVariable-Roman.abc.ttf",
                                      GVAR_data, sizeof (GVAR_data));

  hb_set_t *codepoints = hb_set_create ();
  hb_set_add (codepoints, 'a');
  hb_set_add (codepoints, 'b');
  hb_set_add (codepoints, 'c');
  hb_face_t *subset = hb_subset_test_create_subset (
      face, hb_subset_test_create_input (codepoints));
  hb_set_destroy (codepoints);

  hb_blob_t *blob = hb_face_reference_table (subset, HB_TAG ('G','V','A','R'));
  unsigned length;
  const char *data = hb_blob_get_data (blob, &length);
  g_assert_cmpuint (length, ==, sizeof (GVAR_data));
  g_assert_cmpmem (data, length, GVAR_data, sizeof (GVAR_data));
  hb_blob_destroy (blob);

  hb_face_destroy (subset);
  hb_face_destroy (face);
}

static void
test_subset_GVAR_partial_instance (void)
{
  /* The two variations in glyf-default-instance-bounds.ttf, encoded as GVAR.
   * At wght=1 the child widens by one unit and the composite shifts right
   * by one unit. The second record starts after a padding byte. */
  static const char data[] = {
    0, 1, 0, 0,                /* version 1.0 */
    0, 2, 0, 1,                /* two axes, one shared tuple */
    0, 0, 0, 29,               /* sharedTuplesOffset */
    0, 0, 3, 0, 0,             /* three glyphs, short offsets */
    0, 0, 0, 33,               /* glyphVariationDataArrayOffset */
    0, 0, 0, 0, 0, 8, 0, 15,   /* offsets in words */
    0x40, 0, 0, 0,             /* shared peak (1, 0) */
    (char) 0x80, 1, 0, 0, 9, 0, 5, 0, 0,  /* child */
    0, (char) 0x80, 0, 1, (char) 0x84, (char) 0x86, 0,
    (char) 0x80, 1, 0, 0, 9, 0, 4, 0, 0,  /* composite */
    0, 0, 1, (char) 0x83, (char) 0x84,
  };
  hb_face_t *face = create_GVAR_face ("fonts/glyf-default-instance-bounds.ttf",
                                      data, sizeof (data));
  hb_subset_input_t *input = hb_subset_input_create_or_fail ();
  hb_set_add (hb_subset_input_unicode_set (input), 'A');
  g_assert_true (hb_subset_input_pin_axis_location (input, face, HB_TAG ('w','d','t','h'), 0));
  hb_face_t *subset = hb_subset_or_fail (face, input);
  g_assert_nonnull (subset);

  hb_font_t *font = hb_font_create (subset);
  hb_variation_t weight = {HB_TAG ('w','g','h','t'), 1};
  hb_font_set_variations (font, &weight, 1);
  hb_codepoint_t glyph;
  hb_glyph_extents_t extents;
  g_assert_true (hb_font_get_nominal_glyph (font, 'A', &glyph));
  g_assert_true (hb_font_get_glyph_extents (font, glyph, &extents));
  g_assert_cmpint (extents.x_bearing, ==, 1);
  g_assert_cmpint (extents.width, ==, 11);

  hb_font_destroy (font);
  hb_face_destroy (subset);
  hb_subset_input_destroy (input);
  hb_face_destroy (face);
}

static void
test_subset_GVAR_all_axes_pinned (void)
{
  static const char GVAR_data[] = "\0";
  hb_face_t *face = create_GVAR_face ("fonts/SourceSansVariable-Roman.abc.ttf",
                                      GVAR_data, sizeof (GVAR_data));

  hb_subset_input_t *input = hb_subset_input_create_or_fail ();
  g_assert_true (hb_subset_input_pin_all_axes_to_default (input, face));
  hb_face_t *subset = hb_subset_or_fail (face, input);
  g_assert_nonnull (subset);

  hb_blob_t *blob = hb_face_reference_table (subset, HB_TAG ('G','V','A','R'));
  g_assert_cmpuint (hb_blob_get_length (blob), ==, 0);
  hb_blob_destroy (blob);

  hb_face_destroy (subset);
  hb_subset_input_destroy (input);
  hb_face_destroy (face);
}

static void
test_subset_GVAR_early_end (void)
{
  check_early_end ("../shape/data/in-house/fonts/e784fb532806dbdad00e68aab2c89f3f581d1c47.ttf");
  check_early_end ("../shape/data/in-house/fonts/878340a05d1adcc31c314a2ad736b1d1daa33dcd.ttf");
}

/* A font with 65537 glyphs.  The glyphCount of gvar is saturated, but it has offsets for
 * all glyphs.  The last glyph is empty.  It has no advance, because hmtx is shorter, and
 * gets one of 40 units at wght=900. */
static hb_face_t *
create_gvar_saturated_face (void)
{
  enum { NUM_GLYPHS = 65537, DATA_OFFSET = 20 + 2 * (NUM_GLYPHS + 1) + 2 };
  static const char MAXP_data[] = {0, 0, 0x50, 0, 1, 0, 1};
  static const char last_glyph[] = {
    (char) 0x80, 1, 0, 8, 0, 5, 0, 0,  /* one tuple for all points, at the shared peak */
    0, (char) 0x80, 0, 40, (char) 0x81, (char) 0x83,
  };
  static const hb_tag_t tags[] = {
    HB_TAG ('h','e','a','d'), HB_TAG ('h','h','e','a'), HB_TAG ('h','m','t','x'),
    HB_TAG ('f','v','a','r'), HB_TAG ('g','l','y','f'), HB_TAG ('l','o','c','a'),
  };
  hb_face_t *source = hb_test_open_font_file ("../shape/data/in-house/fonts/58d965328aaa8abe80c117e8c5d4b84a5a62e2f5.ttf");
  hb_face_t *face = hb_face_builder_create ();
  for (unsigned i = 0; i < G_N_ELEMENTS (tags); i++)
  {
    hb_blob_t *blob = hb_face_reference_table (source, tags[i]);
    g_assert_true (hb_face_builder_add_table (face, tags[i], blob));
    hb_blob_destroy (blob);
  }
  hb_face_destroy (source);

  hb_blob_t *blob = hb_blob_create (MAXP_data, sizeof (MAXP_data), HB_MEMORY_MODE_READONLY, NULL, NULL);
  g_assert_true (hb_face_builder_add_table (face, HB_TAG ('M','A','X','P'), blob));
  hb_blob_destroy (blob);

  unsigned length = DATA_OFFSET + sizeof (last_glyph);
  char *gvar = g_malloc0 (length);
  gvar[1] = 1;                                   /* version 1.0 */
  gvar[5] = 1;                                   /* axisCount */
  gvar[7] = 1;                                   /* sharedTupleCount */
  gvar_put_u32 (gvar + 8, DATA_OFFSET - 2);      /* sharedTuplesOffset */
  gvar_put_u16 (gvar + 12, 0xFFFF);              /* glyphCount */
  gvar_put_u32 (gvar + 16, DATA_OFFSET);         /* glyphVariationDataArrayOffset */
  gvar_put_u16 (gvar + 20 + 2 * NUM_GLYPHS, sizeof (last_glyph) / 2);
  gvar_put_u16 (gvar + DATA_OFFSET - 2, 0x4000); /* the shared peak */
  memcpy (gvar + DATA_OFFSET, last_glyph, sizeof (last_glyph));
  blob = hb_blob_create (gvar, length, HB_MEMORY_MODE_WRITABLE, gvar, g_free);
  g_assert_true (hb_face_builder_add_table (face, HB_TAG ('g','v','a','r'), blob));
  hb_blob_destroy (blob);

  return face;
}

static hb_position_t
last_glyph_advance (hb_face_t *face, float wght)
{
  hb_font_t *font = hb_font_create (face);
  hb_variation_t weight = {HB_TAG ('w','g','h','t'), wght};
  hb_font_set_variations (font, &weight, 1);
  hb_position_t advance = hb_font_get_glyph_h_advance (font, hb_face_get_glyph_count (face) - 1);
  hb_font_destroy (font);
  return advance;
}

static void
test_subset_gvar_saturated_glyph_count (void)
{
  hb_face_t *face = create_gvar_saturated_face ();
  g_assert_cmpuint (hb_face_get_glyph_count (face), ==, 65537);
  g_assert_cmpint (last_glyph_advance (face, 400), ==, 0);
  g_assert_cmpint (last_glyph_advance (face, 900), ==, 40);

  hb_subset_input_t *input = hb_subset_input_create_or_fail ();
  hb_subset_input_keep_everything (input);
  hb_face_t *subset = hb_subset_or_fail (face, input);
  g_assert_nonnull (subset);
  g_assert_cmpint (last_glyph_advance (subset, 900), ==, 40);
  hb_face_destroy (subset);

  g_assert_true (hb_subset_input_set_axis_range (input, face, HB_TAG ('w','g','h','t'), 400, 650, 400));
  subset = hb_subset_or_fail (face, input);
  g_assert_nonnull (subset);
  g_assert_cmpint (last_glyph_advance (subset, 650), ==, 20);
  hb_face_destroy (subset);

  hb_subset_input_destroy (input);
  hb_face_destroy (face);
}
#endif

static void
test_subset_gvar_shared_glyph_data (void)
{
  /* Every even glyph is the same bytes of glyf, which hold 65536 points: a
   * simple glyph of repeated flags, or a composite glyph.  Partial instancing
   * keeps the points of all the retained glyphs in the plan; the plan must
   * fail instead of holding ~300 MB for this 400 KB font. */
  enum { NUM_GLYPHS = 400, NUM_POINTS = 65536 };
  static char head[54] = {
    0, 1, 0, 0,                 /* version 1.0 */
    0, 0, 0, 0,                 /* fontRevision */
    0, 0, 0, 0,                 /* checksumAdjustment */
    0x5F, 0x0F, 0x3C, (char) 0xF5, /* magicNumber */
    0, 0,                       /* flags */
    0x03, (char) 0xE8,          /* unitsPerEm */
    /* ... indexToLocFormat set below */
  };
  static const char maxp[] = {
    0, 0, 0x50, 0,              /* version 0.5 */
    NUM_GLYPHS >> 8, (char) NUM_GLYPHS, /* numGlyphs */
  };
  static const char fvar[] = {
    0, 1, 0, 0,                 /* version 1.0 */
    0, 16,                      /* axesArrayOffset */
    0, 2,                       /* reserved */
    0, 2,                       /* axisCount */
    0, 20,                      /* axisSize */
    0, 0,                       /* instanceCount */
    0, 12,                      /* instanceSize */
    'w', 'g', 'h', 't', 0, 100, 0, 0, 1, (char) 144, 0, 0, 3, (char) 132, 0, 0, 0, 0, 1, 0,
    'w', 'd', 't', 'h', 0, 50, 0, 0, 0, 100, 0, 0, 0, (char) 200, 0, 0, 0, 0, 1, 1,
  };
  static char loca[4 * (NUM_GLYPHS + 1)];
  static char glyf[10 + 6 * NUM_POINTS];

  head[51] = 1; /* indexToLocFormat: long */

  for (unsigned composite = 0; composite < 2; composite++)
  {
    unsigned length = 0;
    memset (glyf, 0, sizeof (glyf));
    if (composite)
    {
      glyf[0] = glyf[1] = (char) 0xFF; /* numberOfContours = -1 */
      for (length = 10; length < sizeof (glyf); length += 6)
      {
	glyf[length + 1] = 0x20; /* flags: MORE_COMPONENTS */
	glyf[length + 3] = 1;    /* glyphIndex */
      }
      glyf[length - 5] = 0; /* last component */
    }
    else
    {
      glyf[1] = 1; /* numberOfContours */
      glyf[10] = glyf[11] = (char) 0xFF; /* endPtsOfContours[0] */
      for (length = 14; length < 14 + 2 * NUM_POINTS / 256; length += 2)
      {
	glyf[length] = 0x39; /* ON_CURVE | REPEAT | X_SAME | Y_SAME */
	glyf[length + 1] = (char) 0xFF; /* repeat count */
      }
    }
    /* loca alternates 0, length: even glyphs share the data, odd are empty. */
    for (unsigned i = 1; i <= NUM_GLYPHS; i += 2)
    {
      loca[4 * i + 1] = (char) (length >> 16);
      loca[4 * i + 2] = (char) (length >> 8);
      loca[4 * i + 3] = (char) length;
    }

    hb_face_t *face = hb_face_builder_create ();
    HB_FACE_ADD_TABLE (face, "head", head);
    HB_FACE_ADD_TABLE (face, "maxp", maxp);
    HB_FACE_ADD_TABLE (face, "fvar", fvar);
    HB_FACE_ADD_TABLE (face, "loca", loca);
    HB_FACE_ADD_TABLE (face, "glyf", glyf);

    for (unsigned all = 0; all < 2; all++)
    {
      hb_subset_input_t *input = hb_subset_input_create_or_fail ();
      hb_set_add_range (hb_subset_input_glyph_set (input), 0, all ? NUM_GLYPHS - 1 : 4);
      g_assert_true (hb_subset_input_pin_axis_location (input, face, HB_TAG ('w','g','h','t'), 500));

      hb_subset_plan_t *plan = hb_subset_plan_create_or_fail (face, input);
      if (all)
	g_assert_null (plan);
      else
	g_assert_nonnull (plan);

      hb_subset_plan_destroy (plan);
      hb_subset_input_destroy (input);
    }

    hb_face_destroy (face);
  }
}

static void
test_subset_gvar_invalid_glyf_format (void)
{
  /* head.glyphDataFormat > 1 disables the glyf accelerator, so
   * reference_glyf_table () hands back no blob.  Partial instancing (only
   * one of the two axes pinned) still enters
   * get_instance_glyphs_contour_points (), which must not take the length of
   * that null blob. */
  static char head[54] = {
    0, 1, 0, 0,                 /* version 1.0 */
    0, 0, 0, 0,                 /* fontRevision */
    0, 0, 0, 0,                 /* checksumAdjustment */
    0x5F, 0x0F, 0x3C, (char) 0xF5, /* magicNumber */
    0, 0,                       /* flags */
    0x03, (char) 0xE8,          /* unitsPerEm */
    /* ... indexToLocFormat and glyphDataFormat set below */
  };
  static const char maxp[] = {
    0, 0, 0x50, 0,              /* version 0.5 */
    0, 2,                       /* numGlyphs */
  };
  static const char fvar[] = {
    0, 1, 0, 0,                 /* version 1.0 */
    0, 16,                      /* axesArrayOffset */
    0, 2,                       /* reserved */
    0, 2,                       /* axisCount */
    0, 20,                      /* axisSize */
    0, 0,                       /* instanceCount */
    0, 12,                      /* instanceSize */
    'w', 'g', 'h', 't', 0, 100, 0, 0, 1, (char) 144, 0, 0, 3, (char) 132, 0, 0, 0, 0, 1, 0,
    'w', 'd', 't', 'h', 0, 50, 0, 0, 0, 100, 0, 0, 0, (char) 200, 0, 0, 0, 0, 1, 1,
  };
  static const char loca[] = { 0, 0, 0, 0, 0, 0 }; /* short loca, 2 empty glyphs */
  static const char glyf[] = { 0 };

  head[51] = 0; /* indexToLocFormat: short */
  head[53] = 2; /* glyphDataFormat: invalid (> 1) */

  hb_face_t *face = hb_face_builder_create ();
  HB_FACE_ADD_TABLE (face, "head", head);
  HB_FACE_ADD_TABLE (face, "maxp", maxp);
  HB_FACE_ADD_TABLE (face, "fvar", fvar);
  HB_FACE_ADD_TABLE (face, "loca", loca);
  HB_FACE_ADD_TABLE (face, "glyf", glyf);

  hb_subset_input_t *input = hb_subset_input_create_or_fail ();
  hb_set_add_range (hb_subset_input_glyph_set (input), 0, 1);
  g_assert_true (hb_subset_input_pin_axis_location (input, face, HB_TAG ('w','g','h','t'), 500));

  /* The point is that this does not crash. */
  hb_subset_plan_t *plan = hb_subset_plan_create_or_fail (face, input);
  hb_subset_plan_destroy (plan);
  hb_subset_input_destroy (input);
  hb_face_destroy (face);
}

int
main (int argc, char **argv)
{
  hb_test_init (&argc, &argv);
  hb_test_add (test_subset_gvar_valid_data_offsets_control);
  hb_test_add (test_subset_gvar_data_offset_overflow_rejected);

  hb_test_add (test_subset_gvar_noop);
  hb_test_add (test_subset_gvar);
  hb_test_add (test_subset_gvar_retaingids);
  hb_test_add (test_subset_gvar_shared_glyph_data);
  hb_test_add (test_subset_gvar_invalid_glyf_format);
  hb_test_add (test_subset_gvar_early_end);
#ifndef HB_NO_BEYOND_64K
  hb_test_add (test_subset_GVAR_header);
  hb_test_add (test_subset_GVAR_partial_instance);
  hb_test_add (test_subset_GVAR_all_axes_pinned);
  hb_test_add (test_subset_GVAR_early_end);
  hb_test_add (test_subset_gvar_saturated_glyph_count);
#endif

  return hb_test_run ();
}
