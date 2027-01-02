#include "harfbuzz.cc"

int
main ()
{
  const char **loaders = hb_face_list_loaders ();
  hb_always_assert (loaders[0] && !strcmp (loaders[0], "ot"));

  /* A TrueType header with no tables is enough to create a face. */
  static const char sfnt[12] = {0, 1};
  hb_blob_t *blob = hb_blob_create (sfnt, sizeof (sfnt), HB_MEMORY_MODE_READONLY, nullptr, nullptr);
  const char *file = "test/api/fonts/Roboto-Regular.ac.ttf";
  const char *names[] = {nullptr, "", "ot"};
  for (const char *name : names)
  {
    hb_face_t *face = hb_face_create_or_fail_using (blob, 0, name);
    hb_always_assert (face);
    hb_face_destroy (face);

    face = hb_face_create_from_file_or_fail_using (file, 0, name);
#ifdef HB_NO_OPEN
    hb_always_assert (!face);
#else
    hb_always_assert (face);
#endif
    hb_face_destroy (face);
  }
  hb_blob_destroy (blob);
  return 0;
}
