/* Standalone comparison of libraries, including a baseline without the mode API.
 * c++ -O2 -std=c++11 -Isrc perf/benchmark-concat.cc -o build/benchmark-concat
 * build/benchmark-concat LIBRARY FONT TEXT none|default|overlap [ITERATIONS]
 * Timings include buffer population and shaping, with warm font caches. */
#include "hb.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#include <iterator>
#include <string>

int main (int argc, char **argv)
{
  if (argc < 5 || argc > 6) return 1;
  void *lib = dlopen (argv[1], RTLD_NOW | RTLD_LOCAL);
  if (!lib) { fprintf (stderr, "%s\n", dlerror ()); return 1; }
#define LOAD(name) auto name = reinterpret_cast<decltype (&::name)> (dlsym (lib, #name)); if (!name) return 1
  LOAD (hb_blob_create_from_file_or_fail);
  LOAD (hb_face_create);
  LOAD (hb_font_create);
  LOAD (hb_buffer_create);
  LOAD (hb_buffer_set_flags);
  LOAD (hb_buffer_clear_contents);
  LOAD (hb_buffer_add_utf8);
  LOAD (hb_buffer_guess_segment_properties);
  LOAD (hb_shape_full);
  LOAD (hb_buffer_get_glyph_infos);
  LOAD (hb_buffer_destroy);
  LOAD (hb_font_destroy);
  LOAD (hb_face_destroy);
  LOAD (hb_blob_destroy);
#undef LOAD
  std::ifstream input (argv[3]);
  std::string text ((std::istreambuf_iterator<char> (input)), std::istreambuf_iterator<char> ());
  if (text.empty ()) return 1;
  if (text.size () > 4096)
  {
    unsigned end = 4096;
    while ((static_cast<unsigned char> (text[end]) & 0xC0) == 0x80) end--;
    text.resize (end);
  }
  auto *blob = hb_blob_create_from_file_or_fail (argv[2]);
  if (!blob) return 1;
  auto *face = hb_face_create (blob, 0);
  auto *font = hb_font_create (face);
  auto *buffer = hb_buffer_create ();
  if (strcmp (argv[4], "none"))
    hb_buffer_set_flags (buffer, HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT);
  if (!strcmp (argv[4], "overlap"))
  {
    auto setter = reinterpret_cast<decltype (&hb_buffer_set_unsafe_to_concat_mode)>
                  (dlsym (lib, "hb_buffer_set_unsafe_to_concat_mode"));
    if (!setter) return 1;
    setter (buffer, HB_BUFFER_UNSAFE_TO_CONCAT_MODE_OVERLAP);
  }
  auto shape = [&] ()
  {
    hb_buffer_clear_contents (buffer);
    hb_buffer_add_utf8 (buffer, text.data (), text.size (), 0, text.size ());
    hb_buffer_guess_segment_properties (buffer);
    if (!hb_shape_full (font, buffer, nullptr, 0, nullptr)) abort ();
  };
  for (unsigned i = 0; i < 20; i++) shape ();
  unsigned iterations = argc == 6 ? atoi (argv[5]) : 1000;
  if (!iterations) return 1;
  auto begin = std::chrono::steady_clock::now ();
  for (unsigned i = 0; i < iterations; i++) shape ();
  double us = std::chrono::duration<double, std::micro> (std::chrono::steady_clock::now () - begin).count () / iterations;
  unsigned count, clusters = 0, clear = 0;
  auto *info = hb_buffer_get_glyph_infos (buffer, &count);
  for (unsigned i = 0; i < count; i++)
  {
    if (i && info[i].cluster == info[i-1].cluster) continue;
    clusters++;
    bool unsafe = false;
    for (unsigned j = i; j < count && info[j].cluster == info[i].cluster; j++)
      unsafe |= !!(info[j].mask & HB_GLYPH_FLAG_UNSAFE_TO_CONCAT);
    clear += !unsafe;
  }
  printf ("%zu %.3f %u %u\n", text.size (), us, clear, clusters);
  hb_buffer_destroy (buffer);
  hb_font_destroy (font);
  hb_face_destroy (face);
  hb_blob_destroy (blob);
  dlclose (lib);
}
