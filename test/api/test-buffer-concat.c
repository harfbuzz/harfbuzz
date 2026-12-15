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
#endif

int
main (int argc, char **argv)
{
  hb_test_init (&argc, &argv);
#ifndef HB_NO_OT_SHAPE
  hb_test_add (test_overlap);
#endif
  return hb_test_run ();
}
