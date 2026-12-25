/*
 * Copyright © 2018  Ebrahim Byagowi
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
 */

#include "hb-test.h"

#include <hb-ot.h>

static hb_face_t *face;

static void
test_ot_layout_feature_get_name_ids_and_characters (void)
{
  hb_tag_t cv01 = HB_TAG ('c','v','0','1');
  unsigned int feature_index;
  unsigned int num_named_parameters;
  hb_ot_name_id_t label_id;
  hb_ot_name_id_t tooltip_id;
  hb_ot_name_id_t sample_id;
  hb_ot_name_id_t first_param_id;
  hb_codepoint_t characters[100];
  unsigned int char_count = 100;
  unsigned int all_chars;
  if (!hb_ot_layout_language_find_feature (face,
					   HB_OT_TAG_GSUB,
					   0,
					   HB_OT_LAYOUT_DEFAULT_LANGUAGE_INDEX,
					   cv01,
					   &feature_index))
     g_error ("Failed to find feature index");

  if (!hb_ot_layout_feature_get_name_ids (face, HB_OT_TAG_GSUB, feature_index,
					  &label_id, &tooltip_id, &sample_id,
					  &num_named_parameters, &first_param_id))
    g_error ("Failed to get name ids");

  g_assert_cmpint (label_id, ==, 256);
  g_assert_cmpint (tooltip_id, ==, 257);
  g_assert_cmpint (sample_id, ==, 258);
  g_assert_cmpint (num_named_parameters, ==, 2);
  g_assert_cmpint (first_param_id, ==, 259);

  all_chars = hb_ot_layout_feature_get_characters (face, HB_OT_TAG_GSUB, feature_index,
						   0, &char_count, characters);

  g_assert_cmpint (all_chars, ==, 2);
  g_assert_cmpint (char_count, ==, 2);
  g_assert_cmpint (characters[0], ==, 10);
  g_assert_cmpint (characters[1], ==, 24030);

  char_count = 100;
  characters[1] = 1234;
  all_chars = hb_ot_layout_feature_get_characters (face, HB_OT_TAG_GSUB, feature_index,
						   1, &char_count, characters);
  g_assert_cmpint (all_chars, ==, 2);
  g_assert_cmpint (char_count, ==, 1);
  g_assert_cmpint (characters[0], ==, 24030);
  g_assert_cmpint (characters[1], ==, 1234);
}

static void
test_ot_name (void)
{
  unsigned int num_entries;
  const hb_ot_name_entry_t *entries;
  hb_ot_name_id_t name_id;
  hb_language_t lang;
  char text[10];
  unsigned int text_size = 10;
  entries = hb_ot_name_list_names (face, &num_entries);
  /* Mac English and Windows US English, twelve names each. */
  g_assert_cmpuint (24, ==, num_entries);
  g_assert_cmpstr (hb_language_to_string (entries[6].language), ==, "en");
  name_id = entries[7].name_id;
  g_assert_cmpuint (3, ==, name_id);
  lang = entries[7].language;

  g_assert_cmpstr (hb_language_to_string (lang), ==, "en-us");
  g_assert_cmpuint (27, ==, hb_ot_name_get_utf8 (face, name_id, lang, &text_size, text));
  g_assert_cmpuint (9, ==, text_size);
  g_assert_cmpstr (text, ==, "FontForge");

  g_assert_cmpuint (27, ==, hb_ot_name_get_utf8 (face, name_id, hb_language_from_string ("en_US", -1), &text_size, text));
  g_assert_cmpuint (8, ==, text_size);
  g_assert_cmpstr (text, ==, "FontForg");

  g_assert_cmpuint (0, ==, hb_ot_name_get_utf8 (face, name_id, hb_language_from_string ("fa_IR", -1), &text_size, text));
}

static hb_face_t *
create_face_with_name_table (const char *name_table, unsigned int length)
{
  hb_face_t *builder = hb_face_builder_create ();
  hb_blob_t *blob = hb_blob_create (name_table, length,
				    HB_MEMORY_MODE_READONLY, NULL, NULL);
  hb_face_builder_add_table (builder, HB_TAG ('n','a','m','e'), blob);
  hb_blob_destroy (blob);
  blob = hb_face_reference_blob (builder);
  hb_face_destroy (builder);
  hb_face_t *result = hb_face_create (blob, 0);
  hb_blob_destroy (blob);
  return result;
}

static void
test_ot_name_mac_roman (void)
{
  /* A name table holding a Mac Roman-script family name, "Groß © 1–2",
   * in English and in Turkish.  Turkish uses a variant of Mac OS Roman,
   * which we read as ASCII only. */
  static const char name_table[] =
    "\x00\x00" "\x00\x02" "\x00\x1E"				/* format, count, stringOffset */
    "\x00\x01" "\x00\x00" "\x00\x00" "\x00\x01" "\x00\x0A" "\x00\x00"	/* Mac, Roman, English, family */
    "\x00\x01" "\x00\x00" "\x00\x11" "\x00\x01" "\x00\x0A" "\x00\x00"	/* Mac, Roman, Turkish, family */
    "Gro\xA7 \xA9 1\xD0" "2";
  hb_face_t *mac_face = create_face_with_name_table (name_table, sizeof (name_table) - 1);

  char text[32];
  unsigned int text_size = sizeof (text);
  g_assert_cmpuint (14, ==, hb_ot_name_get_utf8 (mac_face, HB_OT_NAME_ID_FONT_FAMILY,
						  hb_language_from_string ("en", -1),
						  &text_size, text));
  g_assert_cmpstr (text, ==, "Gro\xC3\x9F \xC2\xA9 1\xE2\x80\x93" "2");

  uint32_t text32[16];
  text_size = G_N_ELEMENTS (text32);
  g_assert_cmpuint (10, ==, hb_ot_name_get_utf32 (mac_face, HB_OT_NAME_ID_FONT_FAMILY,
						   hb_language_from_string ("en", -1),
						   &text_size, text32));
  g_assert_cmpuint (text32[3], ==, 0x00DFu);
  g_assert_cmpuint (text32[5], ==, 0x00A9u);
  g_assert_cmpuint (text32[8], ==, 0x2013u);

  text_size = sizeof (text);
  g_assert_cmpuint (16, ==, hb_ot_name_get_utf8 (mac_face, HB_OT_NAME_ID_FONT_FAMILY,
						  hb_language_from_string ("tr", -1),
						  &text_size, text));
  g_assert_cmpstr (text, ==, "Gro\xEF\xBF\xBD \xEF\xBF\xBD 1\xEF\xBF\xBD" "2");

  hb_face_destroy (mac_face);
}

static void
check_family_name (hb_face_t *f, const char *language, const char *expected)
{
  char text[8];
  unsigned int text_size = sizeof (text);
  hb_language_t lang = language ? hb_language_from_string (language, -1) : HB_LANGUAGE_INVALID;
  hb_ot_name_get_utf8 (f, HB_OT_NAME_ID_FONT_FAMILY, lang, &text_size, text);
  g_assert_cmpstr (text, ==, expected);
}

static void
test_ot_name_regions (void)
{
  /* A family name in Mac English, Windows US English and Windows UK
   * English. */
  static const char name_table[] =
    "\x00\x00" "\x00\x03" "\x00\x2A"				/* format, count, stringOffset */
    "\x00\x01" "\x00\x00" "\x00\x00" "\x00\x01" "\x00\x03" "\x00\x00"	/* Mac, Roman, English, family */
    "\x00\x03" "\x00\x01" "\x04\x09" "\x00\x01" "\x00\x04" "\x00\x03"	/* Windows, Unicode BMP, en-US */
    "\x00\x03" "\x00\x01" "\x08\x09" "\x00\x01" "\x00\x04" "\x00\x07"	/* Windows, Unicode BMP, en-GB */
    "Mac" "\x00U\x00S" "\x00U\x00K";
  hb_face_t *regions_face = create_face_with_name_table (name_table, sizeof (name_table) - 1);

  unsigned int num_entries;
  const hb_ot_name_entry_t *entries = hb_ot_name_list_names (regions_face, &num_entries);
  g_assert_cmpuint (3, ==, num_entries);
  g_assert_cmpstr (hb_language_to_string (entries[0].language), ==, "en");
  g_assert_cmpstr (hb_language_to_string (entries[1].language), ==, "en-gb");
  g_assert_cmpstr (hb_language_to_string (entries[2].language), ==, "en-us");

  /* Windows beats Mac on encoding, then US beats UK on font order. */
  check_family_name (regions_face, NULL, "US");
  check_family_name (regions_face, "en", "US");
  check_family_name (regions_face, "en-US", "US");
  check_family_name (regions_face, "en-GB", "UK");
  check_family_name (regions_face, "en-CA", "US");	/* Falls back to "en". */
  check_family_name (regions_face, "fr", "");

  hb_face_destroy (regions_face);
}

#ifndef HB_NO_OT_NAME_LANGUAGE_AAT
static void
test_ot_name_exact_language (void)
{
  /* Two equally encoded names, with the more specific one first. */
  static const char ltag[] =
    "\x00\x00\x00\x01" "\x00\x00\x00\x00" "\x00\x00\x00\x02"
    "\x00\x14\x00\x0A" "\x00\x14\x00\x05"
    "de-CH-1901";
  static const char name_table[] =
    "\x00\x00" "\x00\x02" "\x00\x1E"				/* format, count, stringOffset */
    "\x00\x00" "\x00\x04" "\x00\x00" "\x00\x01" "\x00\x06" "\x00\x00"	/* de-CH-1901 */
    "\x00\x00" "\x00\x04" "\x00\x01" "\x00\x01" "\x00\x04" "\x00\x06"	/* de-CH */
    "\0O\0l\0d" "\0C\0H";
  hb_face_t *names = hb_face_builder_create ();
  HB_FACE_ADD_TABLE (names, "ltag", ltag);
  HB_FACE_ADD_TABLE (names, "name", name_table);

  check_family_name (names, "de-CH", "CH");
  check_family_name (names, "de-CH-1901", "Old");
  check_family_name (names, "de-CH-1996", "CH");	/* Falls back to "de-CH". */
  check_family_name (names, "de", "Old");		/* No exact match; use font order. */

  hb_face_destroy (names);
}
#endif

int
main (int argc, char **argv)
{
  unsigned int status;
  hb_test_init (&argc, &argv);

  hb_test_add (test_ot_layout_feature_get_name_ids_and_characters);
  hb_test_add (test_ot_name);
  hb_test_add (test_ot_name_mac_roman);
  hb_test_add (test_ot_name_regions);
#ifndef HB_NO_OT_NAME_LANGUAGE_AAT
  hb_test_add (test_ot_name_exact_language);
#endif

  face = hb_test_open_font_file ("fonts/cv01.otf");
  status = hb_test_run ();
  hb_face_destroy (face);
  return status;
}
