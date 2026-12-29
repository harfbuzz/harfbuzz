/* Test the selectable unsafe-to-concat guarantee against full shaping. */
#include "hb-test.h"

#ifndef HB_NO_OT_SHAPE
static hb_buffer_t *
shape (hb_font_t *font, const hb_codepoint_t *text, unsigned len,
       hb_direction_t direction, hb_buffer_unsafe_to_concat_mode_t mode,
       hb_bool_t verify)
{
  hb_buffer_t *buffer = hb_buffer_create ();
  hb_buffer_set_direction (buffer, direction);
  hb_buffer_set_script (buffer, HB_SCRIPT_LATIN);
  hb_buffer_set_language (buffer, hb_language_from_string ("en", -1));
  hb_buffer_set_flags (buffer, HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT |
                              (verify ? HB_BUFFER_FLAG_VERIFY : 0));
  hb_buffer_set_unsafe_to_concat_mode (buffer, mode);
  hb_buffer_add_utf32 (buffer, text, len, 0, len);
  g_assert_true (hb_shape_full (font, buffer, NULL, 0, NULL));
  g_assert_true (hb_buffer_allocation_successful (buffer));
  return buffer;
}

static void
test_overlap (void)
{
  hb_face_t *face = hb_test_open_font_file ("../shape/data/in-house/fonts/unsafe-to-concat-overlap.ttf");
  hb_font_t *font = hb_font_create (face);
  hb_face_destroy (face);
  const hb_codepoint_t alphabet[] = {'a', 'b', 'c', 'e', 'f', 'x', 0x301};
  hb_codepoint_t text[5];
  for (unsigned d = 0; d < 2; d++)
    for (unsigned sample = 0; sample < 2401; sample++)
    {
      unsigned value = sample;
      for (unsigned i = 0; i < 4; i++)
      {
        text[i] = alphabet[value % G_N_ELEMENTS (alphabet)];
        value /= G_N_ELEMENTS (alphabet);
      }
      text[4] = 'x';
      hb_direction_t direction = d ? HB_DIRECTION_RTL : HB_DIRECTION_LTR;
      hb_buffer_t *original = shape (font, text, 5, direction,
                                    HB_BUFFER_UNSAFE_TO_CONCAT_MODE_DEFAULT, FALSE);
      hb_buffer_t *overlap = shape (font, text, 5, direction,
                                   HB_BUFFER_UNSAFE_TO_CONCAT_MODE_OVERLAP, TRUE);
      g_assert_cmpint (hb_buffer_diff (original, overlap, (hb_codepoint_t) -1, 0) &
                       ~HB_BUFFER_DIFF_FLAG_GLYPH_FLAGS_MISMATCH, ==, 0);
      hb_buffer_destroy (original);
      hb_buffer_destroy (overlap);
    }
  hb_font_destroy (font);
}

static hb_buffer_t *
shape_run (hb_font_t *font, const hb_codepoint_t *text, unsigned len,
           unsigned post_context, const hb_feature_t *feature)
{
  hb_buffer_t *buffer = hb_buffer_create ();
  hb_buffer_add_utf32 (buffer, text, len + post_context, 0, len);
  hb_buffer_guess_segment_properties (buffer);
  hb_buffer_set_flags (buffer, HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT);
  hb_buffer_set_unsafe_to_concat_mode (buffer, HB_BUFFER_UNSAFE_TO_CONCAT_MODE_OVERLAP);
  g_assert_true (hb_shape_full (font, buffer, feature, feature ? 1 : 0, NULL));
  g_assert_true (hb_buffer_allocation_successful (buffer));
  return buffer;
}

static void
assert_clear (hb_buffer_t *buffer, unsigned index)
{
  g_assert_cmpuint (index, <, hb_buffer_get_length (buffer));
  g_assert_false (hb_glyph_info_get_glyph_flags (hb_buffer_get_glyph_infos (buffer, NULL) + index) &
                  HB_GLYPH_FLAG_UNSAFE_TO_CONCAT);
}

static void
test_overlap_feature_range (void)
{
  hb_face_t *face = hb_test_open_font_file ("../shape/data/in-house/fonts/unsafe-to-concat-overlap.ttf");
  hb_font_t *font = hb_font_create (face);
  hb_face_destroy (face);

  /* Insert two x's before xx|x|fa. Keep liga disabled on the reused fa. */
  const hb_codepoint_t text[] = {'x', 'x', 'x', 'x', 'x', 'f', 'a'};
  hb_feature_t liga = {HB_TAG ('l','i','g','a'), 0, 3, 5};
  hb_buffer_t *old = shape_run (font, text + 2, 5, 0, &liga);
  assert_clear (old, 2);
  assert_clear (old, 3);
  liga.start += 2;
  liga.end += 2;
  hb_buffer_t *partial = shape_run (font, text, 5, 0, &liga);
  hb_buffer_t *whole = shape_run (font, text, 7, 0, &liga);
  assert_clear (partial, 4);
  hb_buffer_append (partial, old, 3, -1);
  unsigned len;
  hb_glyph_info_t *info = hb_buffer_get_glyph_infos (partial, &len);
  for (unsigned i = 5; i < len; i++)
    info[i].cluster += 2;
  g_assert_cmpint (hb_buffer_diff (partial, whole, (hb_codepoint_t) -1, 0) &
                   ~HB_BUFFER_DIFF_FLAG_GLYPH_FLAGS_MISMATCH, ==, 0);
  hb_buffer_destroy (whole);
  hb_buffer_destroy (partial);
  hb_buffer_destroy (old);
  hb_font_destroy (font);
}

static void
test_overlap_post_context (void)
{
  hb_face_t *face = hb_test_open_font_file ("../shape/data/in-house/fonts/unsafe-to-concat-overlap-joining.ttf");
  hb_font_t *font = hb_font_create (face);
  hb_face_destroy (face);

  /* Replace the first space with alef. The beh outside the run must
   * stay after the final space, or it would join the overlap beh. */
  hb_codepoint_t text[] = {' ', 0x0628, ' ', 0x0628};
  hb_buffer_t *old = shape_run (font, text, 3, 1, NULL);
  assert_clear (old, 1);
  assert_clear (old, 0);
  text[0] = 0x0627;
  hb_buffer_t *partial = shape_run (font, text, 2, 0, NULL);
  hb_buffer_t *whole = shape_run (font, text, 3, 1, NULL);
  assert_clear (partial, 0);
  /* In RTL the reused suffix comes first in the buffer. */
  hb_buffer_set_length (old, 1);
  hb_buffer_append (old, partial, 0, -1);
  g_assert_cmpint (hb_buffer_diff (old, whole, (hb_codepoint_t) -1, 0) &
                   ~HB_BUFFER_DIFF_FLAG_GLYPH_FLAGS_MISMATCH, ==, 0);
  hb_buffer_destroy (whole);
  hb_buffer_destroy (partial);
  hb_buffer_destroy (old);
  hb_font_destroy (font);
}

#if !defined(HB_NO_BUFFER_VERIFY) && !defined(HB_NO_BUFFER_MESSAGE)
/* Simulate an under-marked boundary in the original run. The verifier's
 * buffers do not inherit the message callback. */
static hb_bool_t
clear_concat_flag (hb_buffer_t *buffer, hb_font_t *font HB_UNUSED,
                   const char *message, void *user_data)
{
  if (g_str_has_prefix (message, "end table GPOS"))
  {
    unsigned len;
    hb_glyph_info_t *info = hb_buffer_get_glyph_infos (buffer, &len);
    for (unsigned i = 0; i < len; i++)
      if (info[i].cluster == *(unsigned *) user_data)
        info[i].mask &= ~HB_GLYPH_FLAG_UNSAFE_TO_CONCAT;
  }
  return true;
}

static void
check_bad_cut (const char *file, const char *text, unsigned cluster)
{
  const char *shapers[] = {"ot", NULL};
  hb_face_t *face = hb_test_open_font_file (file);
  hb_font_t *font = hb_font_create (face);
  hb_buffer_t *buffer = hb_buffer_create ();
  hb_buffer_add_utf8 (buffer, text, -1, 0, -1);
  hb_buffer_guess_segment_properties (buffer);
  hb_buffer_set_flags (buffer, HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT | HB_BUFFER_FLAG_VERIFY);
  hb_buffer_set_unsafe_to_concat_mode (buffer, HB_BUFFER_UNSAFE_TO_CONCAT_MODE_OVERLAP);
  hb_buffer_set_message_func (buffer, clear_concat_flag, &cluster, NULL);
  g_assert_false (hb_shape_full (font, buffer, NULL, 0, shapers));
  g_assert_true (hb_buffer_allocation_successful (buffer));
  hb_buffer_destroy (buffer);
  hb_font_destroy (font);
  hb_face_destroy (face);
}

static void
test_overlap_split (void)
{
  /* Two joining behs. Keeping the opposite side as context hides the error. */
  check_bad_cut ("../shape/data/in-house/fonts/65984dfce552a785f564422aadf4715fa07795ad.ttf",
                 "\xD8\xA8\xD8\xA8", 2);
}

static void
test_overlap_edit (void)
{
  /* The first x cannot change the second x. The final o kerns with T across fa. */
  check_bad_cut ("../shape/data/in-house/fonts/unsafe-to-concat-overlap.ttf", "xTfaxo", 2);
}
#endif
#endif

int
main (int argc, char **argv)
{
  hb_test_init (&argc, &argv);
#ifndef HB_NO_OT_SHAPE
  hb_test_add (test_overlap);
  hb_test_add (test_overlap_feature_range);
  hb_test_add (test_overlap_post_context);
#if !defined(HB_NO_BUFFER_VERIFY) && !defined(HB_NO_BUFFER_MESSAGE)
  hb_test_add (test_overlap_split);
  hb_test_add (test_overlap_edit);
#endif
#endif
  return hb_test_run ();
}
