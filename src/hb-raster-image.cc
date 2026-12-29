/*
 * Copyright © 2026  Behdad Esfahbod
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
 * Author(s): Behdad Esfahbod
 */

#include "hb.hh"

#include "hb-raster-image.hh"

#include <math.h>

/**
 * SECTION:hb-raster
 * @title: hb-raster
 * @short_description: Glyph rasterization
 * @include: hb-raster.h
 *
 * Functions for rasterizing glyph outlines into pixel buffers.
 *
 * #hb_raster_draw_t rasterizes outline geometry and always outputs
 * @HB_RASTER_FORMAT_A8. Typical flow:
 *
 * |[<!-- language="plain" -->
 * hb_raster_draw_t *draw = hb_raster_draw_create_or_fail ();
 * hb_raster_draw_set_scale_factor (draw, 64.f, 64.f);
 * hb_raster_draw_set_transform (draw, 1.f, 0.f, 0.f, 1.f, 0.f, 0.f);
 * hb_glyph_extents_t glyph_extents;
 * hb_font_get_glyph_extents (font, gid, &glyph_extents);
 * hb_raster_draw_set_glyph_extents (draw, &glyph_extents);
 * hb_raster_draw_glyph (draw, font, gid);
 * hb_raster_image_t *mask = hb_raster_draw_render (draw);
 * hb_raster_extents_t image_extents;
 * hb_raster_image_get_extents (mask, &image_extents);
 * ]|
 *
 * #hb_raster_paint_t renders color paint graphs and always outputs
 * @HB_RASTER_FORMAT_BGRA32. Typical flow:
 *
 * |[<!-- language="plain" -->
 * hb_raster_paint_t *paint = hb_raster_paint_create_or_fail ();
 * hb_raster_paint_set_scale_factor (paint, 64.f, 64.f);
 * hb_raster_paint_set_transform (paint, 1.f, 0.f, 0.f, 1.f, 0.f, 0.f);
 * hb_raster_paint_set_foreground (paint, foreground);
 * hb_glyph_extents_t glyph_extents;
 * hb_font_get_glyph_extents (font, gid, &glyph_extents);
 * hb_raster_paint_set_glyph_extents (paint, &glyph_extents);
 * hb_raster_paint_glyph (paint, font, gid);
 * hb_raster_image_t *img = hb_raster_paint_render (paint);
 * hb_raster_extents_t image_extents;
 * hb_raster_image_get_extents (img, &image_extents);
 * ]|
 *
 * In both modes, set extents explicitly (or via glyph extents) before
 * rendering to avoid implicit allocations and to get deterministic bounds.
 * When caching individual glyph images for later composition, position each
 * image using the `x_origin` and `y_origin` members returned by
 * hb_raster_image_get_extents().  These are the pixel-space left and bottom
 * edges after raster-bound rounding; do not reconstruct them from glyph
 * bearings and image dimensions.
 **/

#ifdef HAVE_PNG
#include <png.h>
#endif

#ifdef HAVE_PNG
struct hb_raster_png_read_blob_t
{
  const uint8_t *data = nullptr;
  size_t size = 0;
  size_t offset = 0;
  uint8_t *rgba = nullptr;
  png_bytep *rows = nullptr;
};

static void
hb_raster_png_error (png_structp png,
		     png_const_charp msg HB_UNUSED)
{
#ifdef PNG_SETJMP_SUPPORTED
  longjmp (png_jmpbuf (png), 1);
#endif
}

static void
hb_raster_png_warning (png_structp png HB_UNUSED,
		       png_const_charp msg HB_UNUSED)
{}

static void
hb_raster_png_read_blob (png_structp png, png_bytep out, png_size_t length)
{
  hb_raster_png_read_blob_t *r = (hb_raster_png_read_blob_t *) png_get_io_ptr (png);

  if (!r || !r->data || length > r->size - r->offset)
    png_error (png, "read error");

  hb_memcpy (out, r->data + r->offset, length);
  r->offset += length;
}

static void
hb_raster_png_read_blob_fini (hb_raster_png_read_blob_t *r)
{
  if (!r)
    return;

  hb_free (r->rgba);
  hb_free (r->rows);
  hb_free (r);
}

struct hb_raster_png_write_blob_t
{
  char *data = nullptr;
  size_t length = 0;
  size_t allocated = 0;
  uint8_t *rgba = nullptr;
  png_bytep *rows = nullptr;
};

static void
hb_raster_png_write_blob (png_structp png, png_bytep in, png_size_t length)
{
  hb_raster_png_write_blob_t *w = (hb_raster_png_write_blob_t *) png_get_io_ptr (png);
  if (!w)
    png_error (png, "write error");

  size_t old_length = w->length;
  if ((size_t) length > (size_t) -1 - old_length)
    png_error (png, "write error");

  size_t new_length = old_length + length;
  if (new_length > w->allocated)
  {
    size_t new_allocated = w->allocated ? w->allocated : 4096;
    while (new_allocated < new_length)
    {
      size_t next = new_allocated * 2;
      if (next <= new_allocated)
      {
	new_allocated = new_length;
	break;
      }
      new_allocated = next;
    }

    char *data = (char *) hb_realloc (w->data, new_allocated);
    if (!data)
      png_error (png, "write error");
    w->data = data;
    w->allocated = new_allocated;
  }

  hb_memcpy (w->data + old_length, in, length);
  w->length = new_length;
}

static void
hb_raster_png_flush_blob (png_structp png HB_UNUSED)
{}

static void
hb_raster_png_write_blob_fini (hb_raster_png_write_blob_t *w)
{
  if (!w)
    return;

  hb_free (w->data);
  hb_free (w->rgba);
  hb_free (w->rows);
  hb_free (w);
}
#endif


/*
 * Image compositing
 */

/* Little-endian BGRA32 SIMD paths.  hb_raster_pixel_t stores little-endian
 * BGRA bytes on every host without alignment guarantees, so NEON is restricted
 * to little-endian AArch64 and all vector loads/stores are unaligned. */
#ifndef HB_OPTIMIZE_SIZE
#if defined(_M_ARM64) || (defined(__aarch64__) && defined(__BYTE_ORDER__) && \
			  __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
#include <arm_neon.h>
#define HB_RASTER_COMPOSITE_NEON 1
#elif defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
#include <emmintrin.h>
#define HB_RASTER_COMPOSITE_SSE2 1
#endif
#endif

/* Exact rounded division by 255 for 0 <= x <= 65025 (clamps to 255 above):
 *   t = x + 128; ((t + (t >> 8)) >> 8) == (x + 127) / 255.
 * Derivation: write x + 127 = 255*q + r (0 <= r < 255, 0 <= q <= 255).
 * Then x + 128 = 256*q + (r + 1 - q).
 *   If r + 1 >= q: (x + 128) >> 8 == q,     and (x + 128 + q)     >> 8 == q.
 *   If r + 1 <  q: (x + 128) >> 8 == q - 1, and (x + 128 + q - 1) >> 8 == q.
 * Max intermediate on [0, 65025]: t = 65153, t + (t >> 8) = 65407 <= 65535. */
static HB_ALWAYS_INLINE uint8_t
hb_raster_div255_round_u16 (unsigned x)
{
  if (x >= 65025u) return 255u;
  unsigned t = x + 128u;
  return (uint8_t) ((t + (t >> 8)) >> 8);
}

static HB_ALWAYS_INLINE uint8_t
hb_raster_div255_round_clamp (int x)
{
  if (x <= 0) return 0u;
  if (x >= 65025) return 255u;
  unsigned t = (unsigned) x + 128u;
  return (uint8_t) ((t + (t >> 8)) >> 8);
}

static HB_ALWAYS_INLINE uint32_t
hb_raster_sat_add_px (uint32_t a, uint32_t b)
{
  uint8_t rb = (uint8_t) hb_min (255u, (unsigned) (a & 0xFF) + (b & 0xFF));
  uint8_t rg = (uint8_t) hb_min (255u, (unsigned) ((a >> 8) & 0xFF) + ((b >> 8) & 0xFF));
  uint8_t rr = (uint8_t) hb_min (255u, (unsigned) ((a >> 16) & 0xFF) + ((b >> 16) & 0xFF));
  uint8_t ra = (uint8_t) hb_min (255u, (unsigned) (a >> 24) + (b >> 24));
  return hb_raster_pack_pixel (rb, rg, rr, ra);
}

/* Unpack premultiplied pixel (sa > 0, da > 0) to float RGBA [0,1] and
 * unpremultiplied RGB. */
static inline void
unpack_and_unpremul_pair (uint32_t src, uint32_t dst,
			  float &sa, float &da,
			  float &usr, float &usg, float &usb,
			  float &udr, float &udg, float &udb)
{
#ifdef HB_RASTER_COMPOSITE_SSE2
  __m128i zero = _mm_setzero_si128 ();
  __m128 c255 = _mm_set1_ps (255.f);
  __m128i si = _mm_unpacklo_epi16 (_mm_unpacklo_epi8 (_mm_cvtsi32_si128 ((int) src), zero), zero);
  __m128i di = _mm_unpacklo_epi16 (_mm_unpacklo_epi8 (_mm_cvtsi32_si128 ((int) dst), zero), zero);
  __m128 sv = _mm_div_ps (_mm_cvtepi32_ps (si), c255);
  __m128 dv = _mm_div_ps (_mm_cvtepi32_ps (di), c255);
  __m128 sav = _mm_shuffle_ps (sv, sv, 0xFF);
  __m128 dav = _mm_shuffle_ps (dv, dv, 0xFF);
  __m128 usv = _mm_div_ps (sv, sav);
  __m128 udv = _mm_div_ps (dv, dav);
  float us_arr[4], ud_arr[4];
  _mm_storeu_ps (us_arr, usv);
  _mm_storeu_ps (ud_arr, udv);
  sa = _mm_cvtss_f32 (sav);
  da = _mm_cvtss_f32 (dav);
  usb = us_arr[0]; usg = us_arr[1]; usr = us_arr[2];
  udb = ud_arr[0]; udg = ud_arr[1]; udr = ud_arr[2];
#else
  float sb = (src & 0xFF) / 255.f;
  float sg = ((src >> 8) & 0xFF) / 255.f;
  float sr = ((src >> 16) & 0xFF) / 255.f;
  sa = (src >> 24) / 255.f;
  float db = (dst & 0xFF) / 255.f;
  float dg = ((dst >> 8) & 0xFF) / 255.f;
  float dr = ((dst >> 16) & 0xFF) / 255.f;
  da = (dst >> 24) / 255.f;
  usr = sr / sa; usg = sg / sa; usb = sb / sa;
  udr = dr / da; udg = dg / da; udb = db / da;
#endif
}

/* Pack float RGBA [0,1] premultiplied back to uint32_t. */
static inline uint32_t
pack_from_float (float r, float g, float b, float a)
{
#ifdef HB_RASTER_COMPOSITE_SSE2
  __m128 v = _mm_set_ps (a, r, g, b);
  v = _mm_min_ps (_mm_max_ps (v, _mm_setzero_ps ()), _mm_set1_ps (1.f));
  v = _mm_add_ps (_mm_mul_ps (v, _mm_set1_ps (255.f)), _mm_set1_ps (0.5f));
  __m128i vi = _mm_cvttps_epi32 (v);
  vi = _mm_packs_epi32 (vi, vi);
  vi = _mm_packus_epi16 (vi, vi);
  return (uint32_t) _mm_cvtsi128_si32 (vi);
#else
  return hb_raster_pack_pixel ((uint8_t) (hb_clamp (b, 0.f, 1.f) * 255.f + 0.5f),
			       (uint8_t) (hb_clamp (g, 0.f, 1.f) * 255.f + 0.5f),
			       (uint8_t) (hb_clamp (r, 0.f, 1.f) * 255.f + 0.5f),
			       (uint8_t) (hb_clamp (a, 0.f, 1.f) * 255.f + 0.5f));
#endif
}

/* Non-polynomial separable blend mode functions on unpremultiplied [0,1]. */
static inline float
blend_color_dodge (float sc, float dc)
{
  if (dc <= 0.f) return 0.f;
  if (sc >= 1.f) return 1.f;
  return hb_min (1.f, dc / (1.f - sc));
}
static inline float
blend_color_burn (float sc, float dc)
{
  if (dc >= 1.f) return 1.f;
  if (sc <= 0.f) return 0.f;
  return 1.f - hb_min (1.f, (1.f - dc) / sc);
}
static inline float
blend_soft_light (float sc, float dc)
{
  if (sc <= 0.5f)
    return dc - (1.f - 2.f * sc) * dc * (1.f - dc);
  float d = (dc <= 0.25f) ? ((16.f * dc - 12.f) * dc + 4.f) * dc
			   : sqrtf (dc);
  return dc + (2.f * sc - 1.f) * (d - dc);
}

/* Apply a separable float blend mode per-pixel (sa > 0 && da > 0). */
template <float (*blend_fn) (float, float)>
static inline uint32_t
apply_separable_blend (uint32_t src, uint32_t dst)
{
  float sa, da, usr, usg, usb, udr, udg, udb;
  unpack_and_unpremul_pair (src, dst, sa, da, usr, usg, usb, udr, udg, udb);

  float br = blend_fn (usr, udr);
  float bg = blend_fn (usg, udg);
  float bb = blend_fn (usb, udb);

  float ra = sa + da - sa * da;
  float sada = sa * da;
  float s_ida = sa * (1.f - da);
  float d_isa = (1.f - sa) * da;
  float rr = sada * br + s_ida * usr + d_isa * udr;
  float rg = sada * bg + s_ida * usg + d_isa * udg;
  float rb = sada * bb + s_ida * usb + d_isa * udb;

  return pack_from_float (rr, rg, rb, ra);
}

/* HSL helpers */
static inline float
hsl_luminosity (float r, float g, float b)
{ return 0.3f * r + 0.59f * g + 0.11f * b; }

static inline float
hsl_saturation (float r, float g, float b)
{ return hb_max (hb_max (r, g), b) - hb_min (hb_min (r, g), b); }

static inline void
hsl_clip_color (float &r, float &g, float &b)
{
  float l = hsl_luminosity (r, g, b);
  float mn = hb_min (hb_min (r, g), b);
  float mx = hb_max (hb_max (r, g), b);
  if (mn < 0.f)
  {
    float d = l - mn;
    if (d > 0.f) { r = l + (r - l) * l / d; g = l + (g - l) * l / d; b = l + (b - l) * l / d; }
  }
  if (mx > 1.f)
  {
    float d = mx - l;
    if (d > 0.f) { r = l + (r - l) * (1.f - l) / d; g = l + (g - l) * (1.f - l) / d; b = l + (b - l) * (1.f - l) / d; }
  }
}

static inline void
hsl_set_luminosity (float &r, float &g, float &b, float l)
{
  float d = l - hsl_luminosity (r, g, b);
  r += d; g += d; b += d;
  hsl_clip_color (r, g, b);
}

static inline void
hsl_set_saturation_inner (float &mn, float &mid, float &mx, float s)
{
  if (mx > mn)
  {
    mid = (mid - mn) * s / (mx - mn);
    mx = s;
  }
  else
    mid = mx = 0.f;
  mn = 0.f;
}

static inline void
hsl_set_saturation (float &r, float &g, float &b, float s)
{
  if (r <= g)
  {
    if (g <= b)      hsl_set_saturation_inner (r, g, b, s);
    else if (r <= b) hsl_set_saturation_inner (r, b, g, s);
    else             hsl_set_saturation_inner (b, r, g, s);
  }
  else
  {
    if (r <= b)      hsl_set_saturation_inner (g, r, b, s);
    else if (g <= b) hsl_set_saturation_inner (g, b, r, s);
    else             hsl_set_saturation_inner (b, g, r, s);
  }
}

static uint32_t
apply_hsl_blend (uint32_t src, uint32_t dst, hb_paint_composite_mode_t mode)
{
  float sa, da, usr, usg, usb, udr, udg, udb;
  unpack_and_unpremul_pair (src, dst, sa, da, usr, usg, usb, udr, udg, udb);

  float br = udr, bg = udg, bb = udb;

  if (mode == HB_PAINT_COMPOSITE_MODE_HSL_HUE)
  {
    br = usr; bg = usg; bb = usb;
    hsl_set_saturation (br, bg, bb, hsl_saturation (udr, udg, udb));
    hsl_set_luminosity (br, bg, bb, hsl_luminosity (udr, udg, udb));
  }
  else if (mode == HB_PAINT_COMPOSITE_MODE_HSL_SATURATION)
  {
    br = udr; bg = udg; bb = udb;
    hsl_set_saturation (br, bg, bb, hsl_saturation (usr, usg, usb));
    hsl_set_luminosity (br, bg, bb, hsl_luminosity (udr, udg, udb));
  }
  else if (mode == HB_PAINT_COMPOSITE_MODE_HSL_COLOR)
  {
    br = usr; bg = usg; bb = usb;
    hsl_set_luminosity (br, bg, bb, hsl_luminosity (udr, udg, udb));
  }
  else /* HSL_LUMINOSITY */
  {
    br = udr; bg = udg; bb = udb;
    hsl_set_luminosity (br, bg, bb, hsl_luminosity (usr, usg, usb));
  }

  float ra = sa + da - sa * da;
  float sada = sa * da;
  float s_ida = sa * (1.f - da);
  float d_isa = (1.f - sa) * da;
  float rr = sada * br + s_ida * usr + d_isa * udr;
  float rg = sada * bg + s_ida * usg + d_isa * udg;
  float rb = sada * bb + s_ida * usb + d_isa * udb;

  return pack_from_float (rr, rg, rb, ra);
}

/* SIMD primitives for 4 BGRA32 pixels (16 bytes) per step. */
#ifdef HB_RASTER_COMPOSITE_SSE2
static HB_ALWAYS_INLINE void
sse2_splat_alpha_16 (__m128i px, __m128i &a_lo, __m128i &a_hi)
{
  __m128i zero = _mm_setzero_si128 ();
  __m128i p_lo = _mm_unpacklo_epi8 (px, zero);
  __m128i p_hi = _mm_unpackhi_epi8 (px, zero);
  a_lo = _mm_shufflehi_epi16 (_mm_shufflelo_epi16 (p_lo, 0xFF), 0xFF);
  a_hi = _mm_shufflehi_epi16 (_mm_shufflelo_epi16 (p_hi, 0xFF), 0xFF);
}

static HB_ALWAYS_INLINE __m128i
sse2_zero_if_alpha0 (__m128i px)
{
  __m128i zero = _mm_setzero_si128 ();
  __m128i alpha_mask = _mm_set1_epi32 ((int) 0xFF000000u);
  __m128i zero_a = _mm_cmpeq_epi32 (_mm_and_si128 (px, alpha_mask), zero);
  return _mm_andnot_si128 (zero_a, px);
}

static HB_ALWAYS_INLINE __m128i
sse2_alpha_mul_4x (__m128i px, __m128i a_lo, __m128i a_hi)
{
  __m128i zero = _mm_setzero_si128 ();
  __m128i c255 = _mm_set1_epi16 (255);
  __m128i p_lo = _mm_unpacklo_epi8 (px, zero);
  __m128i p_hi = _mm_unpackhi_epi8 (px, zero);
  p_lo = _mm_srli_epi16 (_mm_add_epi16 (_mm_mullo_epi16 (p_lo, a_lo), c255), 8);
  p_hi = _mm_srli_epi16 (_mm_add_epi16 (_mm_mullo_epi16 (p_hi, a_hi), c255), 8);
  return _mm_packus_epi16 (p_lo, p_hi);
}

static HB_ALWAYS_INLINE __m128i
sse2_src_over_4x (__m128i s, __m128i d)
{
  __m128i sa_lo, sa_hi;
  sse2_splat_alpha_16 (s, sa_lo, sa_hi);
  __m128i c255 = _mm_set1_epi16 (255);
  __m128i t = sse2_alpha_mul_4x (d, _mm_sub_epi16 (c255, sa_lo), _mm_sub_epi16 (c255, sa_hi));
  return _mm_add_epi8 (t, sse2_zero_if_alpha0 (s));
}

static HB_ALWAYS_INLINE __m128i
sse2_div255_round_sat_16 (__m128i v)
{
  __m128i t = _mm_adds_epu16 (v, _mm_set1_epi16 (128));
  return _mm_srli_epi16 (_mm_adds_epu16 (t, _mm_srli_epi16 (t, 8)), 8);
}

static HB_ALWAYS_INLINE __m128i
sse2_merge_blend_alpha (__m128i rgb, __m128i sa_lo, __m128i sa_hi, __m128i da_lo, __m128i da_hi)
{
  __m128i ra_lo = _mm_sub_epi16 (_mm_add_epi16 (sa_lo, da_lo),
				 sse2_div255_round_sat_16 (_mm_mullo_epi16 (sa_lo, da_lo)));
  __m128i ra_hi = _mm_sub_epi16 (_mm_add_epi16 (sa_hi, da_hi),
				 sse2_div255_round_sat_16 (_mm_mullo_epi16 (sa_hi, da_hi)));
  __m128i alpha = _mm_packus_epi16 (ra_lo, ra_hi);
  __m128i alpha_mask = _mm_set1_epi32 ((int) 0xFF000000u);
  return _mm_or_si128 (_mm_andnot_si128 (alpha_mask, rgb), _mm_and_si128 (alpha_mask, alpha));
}

static HB_ALWAYS_INLINE __m128i
sse2_umin_epu16 (__m128i a, __m128i b)
{ return _mm_sub_epi16 (a, _mm_subs_epu16 (a, b)); }

static HB_ALWAYS_INLINE __m128i
sse2_umax_epu16 (__m128i a, __m128i b)
{ return _mm_add_epi16 (b, _mm_subs_epu16 (a, b)); }

static HB_ALWAYS_INLINE __m128i
sse2_uabs_diff_epu16 (__m128i a, __m128i b)
{ return _mm_or_si128 (_mm_subs_epu16 (a, b), _mm_subs_epu16 (b, a)); }
#elif defined(HB_RASTER_COMPOSITE_NEON)
static HB_ALWAYS_INLINE uint8x16_t
neon_broadcast_alpha_8 (uint8x16_t px)
{
  static const uint8_t idx[16] = {3, 3, 3, 3, 7, 7, 7, 7, 11, 11, 11, 11, 15, 15, 15, 15};
  return vqtbl1q_u8 (px, vld1q_u8 (idx));
}

static HB_ALWAYS_INLINE void
neon_splat_alpha_16 (uint8x16_t px, uint16x8_t &a_lo, uint16x8_t &a_hi)
{
  uint8x16_t a8 = neon_broadcast_alpha_8 (px);
  a_lo = vmovl_u8 (vget_low_u8 (a8));
  a_hi = vmovl_u8 (vget_high_u8 (a8));
}

static HB_ALWAYS_INLINE uint8x16_t
neon_zero_if_alpha0 (uint8x16_t px)
{
  uint8x16_t a8 = neon_broadcast_alpha_8 (px);
  return vandq_u8 (px, vtstq_u8 (a8, a8));
}

static HB_ALWAYS_INLINE uint8x16_t
neon_pack_u16 (uint16x8_t lo, uint16x8_t hi)
{ return vcombine_u8 (vqmovn_u16 (lo), vqmovn_u16 (hi)); }

static HB_ALWAYS_INLINE uint8x16_t
neon_alpha_mul_4x (uint8x16_t px, uint16x8_t a_lo, uint16x8_t a_hi)
{
  uint16x8_t c255 = vdupq_n_u16 (255);
  uint16x8_t p_lo = vshrq_n_u16 (vaddq_u16 (vmulq_u16 (vmovl_u8 (vget_low_u8 (px)), a_lo), c255), 8);
  uint16x8_t p_hi = vshrq_n_u16 (vaddq_u16 (vmulq_u16 (vmovl_u8 (vget_high_u8 (px)), a_hi), c255), 8);
  return neon_pack_u16 (p_lo, p_hi);
}

static HB_ALWAYS_INLINE uint8x16_t
neon_src_over_4x (uint8x16_t s, uint8x16_t d)
{
  uint16x8_t sa_lo, sa_hi;
  neon_splat_alpha_16 (s, sa_lo, sa_hi);
  uint16x8_t c255 = vdupq_n_u16 (255);
  uint8x16_t t = neon_alpha_mul_4x (d, vsubq_u16 (c255, sa_lo), vsubq_u16 (c255, sa_hi));
  return vaddq_u8 (t, neon_zero_if_alpha0 (s));
}

static HB_ALWAYS_INLINE uint16x8_t
neon_div255_round_sat_16 (uint16x8_t v)
{
  uint16x8_t t = vqaddq_u16 (v, vdupq_n_u16 (128));
  return vshrq_n_u16 (vqaddq_u16 (t, vshrq_n_u16 (t, 8)), 8);
}

static HB_ALWAYS_INLINE uint8x16_t
neon_merge_blend_alpha (uint8x16_t rgb, uint16x8_t sa_lo, uint16x8_t sa_hi, uint16x8_t da_lo, uint16x8_t da_hi)
{
  uint16x8_t ra_lo = vsubq_u16 (vaddq_u16 (sa_lo, da_lo),
				neon_div255_round_sat_16 (vmulq_u16 (sa_lo, da_lo)));
  uint16x8_t ra_hi = vsubq_u16 (vaddq_u16 (sa_hi, da_hi),
				neon_div255_round_sat_16 (vmulq_u16 (sa_hi, da_hi)));
  uint8x16_t alpha = neon_pack_u16 (ra_lo, ra_hi);
  uint8x16_t alpha_mask = vreinterpretq_u8_u32 (vdupq_n_u32 (0xFF000000u));
  return vbslq_u8 (alpha_mask, alpha, rgb);
}
#endif

/* Per-mode row compositors (mode switch hoisted out of the pixel loop). */

typedef void (*hb_raster_composite_row_fn_t) (hb_raster_pixel_t *dp,
					      const hb_raster_pixel_t *sp,
					      unsigned count);

template <bool swap_sd>
static void
composite_row_over (hb_raster_pixel_t *dp, const hb_raster_pixel_t *sp, unsigned count)
{
  unsigned x = 0;
#ifdef HB_RASTER_COMPOSITE_SSE2
  for (; x + 4 <= count; x += 4)
  {
    __m128i s = _mm_loadu_si128 ((const __m128i *) (const void *) (sp + x));
    __m128i d = _mm_loadu_si128 ((const __m128i *) (const void *) (dp + x));
    _mm_storeu_si128 ((__m128i *) (void *) (dp + x),
		      swap_sd ? sse2_src_over_4x (d, s) : sse2_src_over_4x (s, d));
  }
#elif defined(HB_RASTER_COMPOSITE_NEON)
  for (; x + 4 <= count; x += 4)
  {
    uint8x16_t s = vld1q_u8 ((const uint8_t *) (const void *) (sp + x));
    uint8x16_t d = vld1q_u8 ((const uint8_t *) (const void *) (dp + x));
    vst1q_u8 ((uint8_t *) (void *) (dp + x),
	      swap_sd ? neon_src_over_4x (d, s) : neon_src_over_4x (s, d));
  }
#endif
  for (; x < count; x++)
  {
    uint32_t s = (uint32_t) sp[x];
    uint32_t d = (uint32_t) dp[x];
    dp[x] = hb_raster_pixel_t (swap_sd ? hb_raster_src_over (d, s) : hb_raster_src_over (s, d));
  }
}

/* SRC_IN (false, false), DEST_IN (true, false),
 * SRC_OUT (false, true), DEST_OUT (true, true). */
template <bool swap_sd, bool inv>
static void
composite_row_alpha_mask (hb_raster_pixel_t *dp, const hb_raster_pixel_t *sp, unsigned count)
{
  unsigned x = 0;
#ifdef HB_RASTER_COMPOSITE_SSE2
  __m128i c255 = _mm_set1_epi16 (255);
  for (; x + 4 <= count; x += 4)
  {
    __m128i s = _mm_loadu_si128 ((const __m128i *) (const void *) (sp + x));
    __m128i d = _mm_loadu_si128 ((const __m128i *) (const void *) (dp + x));
    __m128i val = swap_sd ? d : s;
    __m128i mask = swap_sd ? s : d;
    __m128i ma_lo, ma_hi;
    sse2_splat_alpha_16 (mask, ma_lo, ma_hi);
    if (inv) { ma_lo = _mm_sub_epi16 (c255, ma_lo); ma_hi = _mm_sub_epi16 (c255, ma_hi); }
    _mm_storeu_si128 ((__m128i *) (void *) (dp + x), sse2_alpha_mul_4x (val, ma_lo, ma_hi));
  }
#elif defined(HB_RASTER_COMPOSITE_NEON)
  uint16x8_t c255 = vdupq_n_u16 (255);
  for (; x + 4 <= count; x += 4)
  {
    uint8x16_t s = vld1q_u8 ((const uint8_t *) (const void *) (sp + x));
    uint8x16_t d = vld1q_u8 ((const uint8_t *) (const void *) (dp + x));
    uint8x16_t val = swap_sd ? d : s;
    uint8x16_t mask = swap_sd ? s : d;
    uint16x8_t ma_lo, ma_hi;
    neon_splat_alpha_16 (mask, ma_lo, ma_hi);
    if (inv) { ma_lo = vsubq_u16 (c255, ma_lo); ma_hi = vsubq_u16 (c255, ma_hi); }
    vst1q_u8 ((uint8_t *) (void *) (dp + x), neon_alpha_mul_4x (val, ma_lo, ma_hi));
  }
#endif
  for (; x < count; x++)
  {
    uint32_t s = (uint32_t) sp[x];
    uint32_t d = (uint32_t) dp[x];
    uint32_t val = swap_sd ? d : s;
    unsigned a = (uint8_t) ((swap_sd ? s : d) >> 24);
    dp[x] = hb_raster_pixel_t (hb_raster_alpha_mul (val, inv ? 255u - a : a));
  }
}

/* SRC_ATOP (false, true), DEST_ATOP (true, false), XOR (true, true). */
template <bool inv_da, bool inv_sa>
static void
composite_row_porter_duff_dual (hb_raster_pixel_t *dp, const hb_raster_pixel_t *sp, unsigned count)
{
  unsigned x = 0;
#ifdef HB_RASTER_COMPOSITE_SSE2
  __m128i c255 = _mm_set1_epi16 (255);
  for (; x + 4 <= count; x += 4)
  {
    __m128i s = _mm_loadu_si128 ((const __m128i *) (const void *) (sp + x));
    __m128i d = _mm_loadu_si128 ((const __m128i *) (const void *) (dp + x));
    __m128i sa_lo, sa_hi, da_lo, da_hi;
    sse2_splat_alpha_16 (s, sa_lo, sa_hi);
    sse2_splat_alpha_16 (d, da_lo, da_hi);
    if (inv_da) { da_lo = _mm_sub_epi16 (c255, da_lo); da_hi = _mm_sub_epi16 (c255, da_hi); }
    if (inv_sa) { sa_lo = _mm_sub_epi16 (c255, sa_lo); sa_hi = _mm_sub_epi16 (c255, sa_hi); }
    __m128i a = sse2_alpha_mul_4x (s, da_lo, da_hi);
    __m128i b = sse2_alpha_mul_4x (d, sa_lo, sa_hi);
    _mm_storeu_si128 ((__m128i *) (void *) (dp + x), _mm_adds_epu8 (a, b));
  }
#elif defined(HB_RASTER_COMPOSITE_NEON)
  uint16x8_t c255 = vdupq_n_u16 (255);
  for (; x + 4 <= count; x += 4)
  {
    uint8x16_t s = vld1q_u8 ((const uint8_t *) (const void *) (sp + x));
    uint8x16_t d = vld1q_u8 ((const uint8_t *) (const void *) (dp + x));
    uint16x8_t sa_lo, sa_hi, da_lo, da_hi;
    neon_splat_alpha_16 (s, sa_lo, sa_hi);
    neon_splat_alpha_16 (d, da_lo, da_hi);
    if (inv_da) { da_lo = vsubq_u16 (c255, da_lo); da_hi = vsubq_u16 (c255, da_hi); }
    if (inv_sa) { sa_lo = vsubq_u16 (c255, sa_lo); sa_hi = vsubq_u16 (c255, sa_hi); }
    uint8x16_t a = neon_alpha_mul_4x (s, da_lo, da_hi);
    uint8x16_t b = neon_alpha_mul_4x (d, sa_lo, sa_hi);
    vst1q_u8 ((uint8_t *) (void *) (dp + x), vqaddq_u8 (a, b));
  }
#endif
  for (; x < count; x++)
  {
    uint32_t s = (uint32_t) sp[x];
    uint32_t d = (uint32_t) dp[x];
    unsigned da = (uint8_t) (d >> 24);
    unsigned sa = (uint8_t) (s >> 24);
    uint32_t a = hb_raster_alpha_mul (s, inv_da ? 255u - da : da);
    uint32_t b = hb_raster_alpha_mul (d, inv_sa ? 255u - sa : sa);
    dp[x] = hb_raster_pixel_t (hb_raster_sat_add_px (a, b));
  }
}

static void
composite_row_plus (hb_raster_pixel_t *dp, const hb_raster_pixel_t *sp, unsigned count)
{
  unsigned x = 0;
#ifdef HB_RASTER_COMPOSITE_SSE2
  for (; x + 4 <= count; x += 4)
  {
    __m128i s = _mm_loadu_si128 ((const __m128i *) (const void *) (sp + x));
    __m128i d = _mm_loadu_si128 ((const __m128i *) (const void *) (dp + x));
    _mm_storeu_si128 ((__m128i *) (void *) (dp + x), _mm_adds_epu8 (s, d));
  }
#elif defined(HB_RASTER_COMPOSITE_NEON)
  for (; x + 4 <= count; x += 4)
  {
    uint8x16_t s = vld1q_u8 ((const uint8_t *) (const void *) (sp + x));
    uint8x16_t d = vld1q_u8 ((const uint8_t *) (const void *) (dp + x));
    vst1q_u8 ((uint8_t *) (void *) (dp + x), vqaddq_u8 (s, d));
  }
#endif
  for (; x < count; x++)
    dp[x] = hb_raster_pixel_t (hb_raster_sat_add_px ((uint32_t) sp[x], (uint32_t) dp[x]));
}

/* Exact premultiplied integer row compositors for the polynomial/piecewise
 * separable blend modes (bit-identical to the W3C float formulas across all
 * 1,082,081,025 premultiplied byte tuples, with zero-alpha masking). */

static void
composite_row_multiply (hb_raster_pixel_t *dp, const hb_raster_pixel_t *sp, unsigned count)
{
  unsigned x = 0;
#ifdef HB_RASTER_COMPOSITE_SSE2
  __m128i zero = _mm_setzero_si128 ();
  __m128i c255 = _mm_set1_epi16 (255);
  for (; x + 4 <= count; x += 4)
  {
    __m128i s = _mm_loadu_si128 ((const __m128i *) (const void *) (sp + x));
    __m128i d = _mm_loadu_si128 ((const __m128i *) (const void *) (dp + x));
    __m128i sa_lo, sa_hi, da_lo, da_hi;
    sse2_splat_alpha_16 (s, sa_lo, sa_hi);
    sse2_splat_alpha_16 (d, da_lo, da_hi);
    __m128i sm = sse2_zero_if_alpha0 (s);
    __m128i dm = sse2_zero_if_alpha0 (d);
    __m128i s_lo = _mm_unpacklo_epi8 (sm, zero), s_hi = _mm_unpackhi_epi8 (sm, zero);
    __m128i d_lo = _mm_unpacklo_epi8 (dm, zero), d_hi = _mm_unpackhi_epi8 (dm, zero);
    __m128i isa_lo = _mm_sub_epi16 (c255, sa_lo), isa_hi = _mm_sub_epi16 (c255, sa_hi);
    __m128i ida_lo = _mm_sub_epi16 (c255, da_lo), ida_hi = _mm_sub_epi16 (c255, da_hi);
    __m128i r_lo = sse2_div255_round_sat_16 (_mm_adds_epu16 (
		     _mm_adds_epu16 (_mm_mullo_epi16 (s_lo, d_lo), _mm_mullo_epi16 (s_lo, ida_lo)),
		     _mm_mullo_epi16 (d_lo, isa_lo)));
    __m128i r_hi = sse2_div255_round_sat_16 (_mm_adds_epu16 (
		     _mm_adds_epu16 (_mm_mullo_epi16 (s_hi, d_hi), _mm_mullo_epi16 (s_hi, ida_hi)),
		     _mm_mullo_epi16 (d_hi, isa_hi)));
    __m128i rgb = _mm_packus_epi16 (r_lo, r_hi);
    _mm_storeu_si128 ((__m128i *) (void *) (dp + x),
		      sse2_merge_blend_alpha (rgb, sa_lo, sa_hi, da_lo, da_hi));
  }
#elif defined(HB_RASTER_COMPOSITE_NEON)
  uint16x8_t c255 = vdupq_n_u16 (255);
  for (; x + 4 <= count; x += 4)
  {
    uint8x16_t s = vld1q_u8 ((const uint8_t *) (const void *) (sp + x));
    uint8x16_t d = vld1q_u8 ((const uint8_t *) (const void *) (dp + x));
    uint16x8_t sa_lo, sa_hi, da_lo, da_hi;
    neon_splat_alpha_16 (s, sa_lo, sa_hi);
    neon_splat_alpha_16 (d, da_lo, da_hi);
    uint8x16_t sm = neon_zero_if_alpha0 (s);
    uint8x16_t dm = neon_zero_if_alpha0 (d);
    uint16x8_t s_lo = vmovl_u8 (vget_low_u8 (sm)), s_hi = vmovl_u8 (vget_high_u8 (sm));
    uint16x8_t d_lo = vmovl_u8 (vget_low_u8 (dm)), d_hi = vmovl_u8 (vget_high_u8 (dm));
    uint16x8_t isa_lo = vsubq_u16 (c255, sa_lo), isa_hi = vsubq_u16 (c255, sa_hi);
    uint16x8_t ida_lo = vsubq_u16 (c255, da_lo), ida_hi = vsubq_u16 (c255, da_hi);
    uint16x8_t r_lo = neon_div255_round_sat_16 (vqaddq_u16 (
		       vqaddq_u16 (vmulq_u16 (s_lo, d_lo), vmulq_u16 (s_lo, ida_lo)),
		       vmulq_u16 (d_lo, isa_lo)));
    uint16x8_t r_hi = neon_div255_round_sat_16 (vqaddq_u16 (
		       vqaddq_u16 (vmulq_u16 (s_hi, d_hi), vmulq_u16 (s_hi, ida_hi)),
		       vmulq_u16 (d_hi, isa_hi)));
    uint8x16_t rgb = neon_pack_u16 (r_lo, r_hi);
    vst1q_u8 ((uint8_t *) (void *) (dp + x),
	      neon_merge_blend_alpha (rgb, sa_lo, sa_hi, da_lo, da_hi));
  }
#endif
  for (; x < count; x++)
  {
    uint32_t s = (uint32_t) sp[x];
    uint32_t d = (uint32_t) dp[x];
    unsigned sa = s >> 24, da = d >> 24;
    if (!sa) { if (!da && d) dp[x] = hb_raster_pixel_t (0); continue; }
    if (!da) { dp[x] = hb_raster_pixel_t (s); continue; }
    unsigned isa = 255u - sa, ida = 255u - da;
    unsigned sb = s & 0xFF, sg = (s >> 8) & 0xFF, sr = (s >> 16) & 0xFF;
    unsigned db = d & 0xFF, dg = (d >> 8) & 0xFF, dr = (d >> 16) & 0xFF;
    uint8_t rb = hb_raster_div255_round_u16 (sb * db + sb * ida + db * isa);
    uint8_t rg = hb_raster_div255_round_u16 (sg * dg + sg * ida + dg * isa);
    uint8_t rr = hb_raster_div255_round_u16 (sr * dr + sr * ida + dr * isa);
    uint8_t ra = (uint8_t) (sa + da - hb_raster_div255_round_u16 (sa * da));
    dp[x] = hb_raster_pixel_t (hb_raster_pack_pixel (rb, rg, rr, ra));
  }
}

static void
composite_row_screen (hb_raster_pixel_t *dp, const hb_raster_pixel_t *sp, unsigned count)
{
  unsigned x = 0;
#ifdef HB_RASTER_COMPOSITE_SSE2
  __m128i zero = _mm_setzero_si128 ();
  for (; x + 4 <= count; x += 4)
  {
    __m128i s = sse2_zero_if_alpha0 (_mm_loadu_si128 ((const __m128i *) (const void *) (sp + x)));
    __m128i d = sse2_zero_if_alpha0 (_mm_loadu_si128 ((const __m128i *) (const void *) (dp + x)));
    __m128i s_lo = _mm_unpacklo_epi8 (s, zero), s_hi = _mm_unpackhi_epi8 (s, zero);
    __m128i d_lo = _mm_unpacklo_epi8 (d, zero), d_hi = _mm_unpackhi_epi8 (d, zero);
    __m128i r_lo = _mm_sub_epi16 (_mm_add_epi16 (s_lo, d_lo),
				  sse2_div255_round_sat_16 (_mm_mullo_epi16 (s_lo, d_lo)));
    __m128i r_hi = _mm_sub_epi16 (_mm_add_epi16 (s_hi, d_hi),
				  sse2_div255_round_sat_16 (_mm_mullo_epi16 (s_hi, d_hi)));
    _mm_storeu_si128 ((__m128i *) (void *) (dp + x), _mm_packus_epi16 (r_lo, r_hi));
  }
#elif defined(HB_RASTER_COMPOSITE_NEON)
  for (; x + 4 <= count; x += 4)
  {
    uint8x16_t s = neon_zero_if_alpha0 (vld1q_u8 ((const uint8_t *) (const void *) (sp + x)));
    uint8x16_t d = neon_zero_if_alpha0 (vld1q_u8 ((const uint8_t *) (const void *) (dp + x)));
    uint16x8_t s_lo = vmovl_u8 (vget_low_u8 (s)), s_hi = vmovl_u8 (vget_high_u8 (s));
    uint16x8_t d_lo = vmovl_u8 (vget_low_u8 (d)), d_hi = vmovl_u8 (vget_high_u8 (d));
    uint16x8_t r_lo = vsubq_u16 (vaddq_u16 (s_lo, d_lo),
				 neon_div255_round_sat_16 (vmulq_u16 (s_lo, d_lo)));
    uint16x8_t r_hi = vsubq_u16 (vaddq_u16 (s_hi, d_hi),
				 neon_div255_round_sat_16 (vmulq_u16 (s_hi, d_hi)));
    vst1q_u8 ((uint8_t *) (void *) (dp + x), neon_pack_u16 (r_lo, r_hi));
  }
#endif
  for (; x < count; x++)
  {
    uint32_t s = (uint32_t) sp[x];
    uint32_t d = (uint32_t) dp[x];
    unsigned sa = s >> 24, da = d >> 24;
    if (!sa) { if (!da && d) dp[x] = hb_raster_pixel_t (0); continue; }
    if (!da) { dp[x] = hb_raster_pixel_t (s); continue; }
    unsigned sb = s & 0xFF, sg = (s >> 8) & 0xFF, sr = (s >> 16) & 0xFF;
    unsigned db = d & 0xFF, dg = (d >> 8) & 0xFF, dr = (d >> 16) & 0xFF;
    uint8_t rb = (uint8_t) (sb + db - hb_raster_div255_round_u16 (sb * db));
    uint8_t rg = (uint8_t) (sg + dg - hb_raster_div255_round_u16 (sg * dg));
    uint8_t rr = (uint8_t) (sr + dr - hb_raster_div255_round_u16 (sr * dr));
    uint8_t ra = (uint8_t) (sa + da - hb_raster_div255_round_u16 (sa * da));
    dp[x] = hb_raster_pixel_t (hb_raster_pack_pixel (rb, rg, rr, ra));
  }
}

/* DARKEN (true) and LIGHTEN (false). */
template <bool is_darken>
static void
composite_row_minmax (hb_raster_pixel_t *dp, const hb_raster_pixel_t *sp, unsigned count)
{
  unsigned x = 0;
#ifdef HB_RASTER_COMPOSITE_SSE2
  __m128i zero = _mm_setzero_si128 ();
  for (; x + 4 <= count; x += 4)
  {
    __m128i s = _mm_loadu_si128 ((const __m128i *) (const void *) (sp + x));
    __m128i d = _mm_loadu_si128 ((const __m128i *) (const void *) (dp + x));
    __m128i sa_lo, sa_hi, da_lo, da_hi;
    sse2_splat_alpha_16 (s, sa_lo, sa_hi);
    sse2_splat_alpha_16 (d, da_lo, da_hi);
    __m128i sm = sse2_zero_if_alpha0 (s);
    __m128i dm = sse2_zero_if_alpha0 (d);
    __m128i s_lo = _mm_unpacklo_epi8 (sm, zero), s_hi = _mm_unpackhi_epi8 (sm, zero);
    __m128i d_lo = _mm_unpacklo_epi8 (dm, zero), d_hi = _mm_unpackhi_epi8 (dm, zero);
    __m128i a_lo = _mm_mullo_epi16 (s_lo, da_lo), b_lo = _mm_mullo_epi16 (d_lo, sa_lo);
    __m128i a_hi = _mm_mullo_epi16 (s_hi, da_hi), b_hi = _mm_mullo_epi16 (d_hi, sa_hi);
    __m128i m_lo = is_darken ? sse2_umax_epu16 (a_lo, b_lo) : sse2_umin_epu16 (a_lo, b_lo);
    __m128i m_hi = is_darken ? sse2_umax_epu16 (a_hi, b_hi) : sse2_umin_epu16 (a_hi, b_hi);
    __m128i r_lo = _mm_sub_epi16 (_mm_add_epi16 (s_lo, d_lo), sse2_div255_round_sat_16 (m_lo));
    __m128i r_hi = _mm_sub_epi16 (_mm_add_epi16 (s_hi, d_hi), sse2_div255_round_sat_16 (m_hi));
    __m128i rgb = _mm_packus_epi16 (r_lo, r_hi);
    _mm_storeu_si128 ((__m128i *) (void *) (dp + x),
		      sse2_merge_blend_alpha (rgb, sa_lo, sa_hi, da_lo, da_hi));
  }
#elif defined(HB_RASTER_COMPOSITE_NEON)
  for (; x + 4 <= count; x += 4)
  {
    uint8x16_t s = vld1q_u8 ((const uint8_t *) (const void *) (sp + x));
    uint8x16_t d = vld1q_u8 ((const uint8_t *) (const void *) (dp + x));
    uint16x8_t sa_lo, sa_hi, da_lo, da_hi;
    neon_splat_alpha_16 (s, sa_lo, sa_hi);
    neon_splat_alpha_16 (d, da_lo, da_hi);
    uint8x16_t sm = neon_zero_if_alpha0 (s);
    uint8x16_t dm = neon_zero_if_alpha0 (d);
    uint16x8_t s_lo = vmovl_u8 (vget_low_u8 (sm)), s_hi = vmovl_u8 (vget_high_u8 (sm));
    uint16x8_t d_lo = vmovl_u8 (vget_low_u8 (dm)), d_hi = vmovl_u8 (vget_high_u8 (dm));
    uint16x8_t a_lo = vmulq_u16 (s_lo, da_lo), b_lo = vmulq_u16 (d_lo, sa_lo);
    uint16x8_t a_hi = vmulq_u16 (s_hi, da_hi), b_hi = vmulq_u16 (d_hi, sa_hi);
    uint16x8_t m_lo = is_darken ? vmaxq_u16 (a_lo, b_lo) : vminq_u16 (a_lo, b_lo);
    uint16x8_t m_hi = is_darken ? vmaxq_u16 (a_hi, b_hi) : vminq_u16 (a_hi, b_hi);
    uint16x8_t r_lo = vsubq_u16 (vaddq_u16 (s_lo, d_lo), neon_div255_round_sat_16 (m_lo));
    uint16x8_t r_hi = vsubq_u16 (vaddq_u16 (s_hi, d_hi), neon_div255_round_sat_16 (m_hi));
    uint8x16_t rgb = neon_pack_u16 (r_lo, r_hi);
    vst1q_u8 ((uint8_t *) (void *) (dp + x),
	      neon_merge_blend_alpha (rgb, sa_lo, sa_hi, da_lo, da_hi));
  }
#endif
  for (; x < count; x++)
  {
    uint32_t s = (uint32_t) sp[x];
    uint32_t d = (uint32_t) dp[x];
    unsigned sa = s >> 24, da = d >> 24;
    if (!sa) { if (!da && d) dp[x] = hb_raster_pixel_t (0); continue; }
    if (!da) { dp[x] = hb_raster_pixel_t (s); continue; }
    unsigned sb = s & 0xFF, sg = (s >> 8) & 0xFF, sr = (s >> 16) & 0xFF;
    unsigned db = d & 0xFF, dg = (d >> 8) & 0xFF, dr = (d >> 16) & 0xFF;
    unsigned mb = is_darken ? hb_max (sb * da, db * sa) : hb_min (sb * da, db * sa);
    unsigned mg = is_darken ? hb_max (sg * da, dg * sa) : hb_min (sg * da, dg * sa);
    unsigned mr = is_darken ? hb_max (sr * da, dr * sa) : hb_min (sr * da, dr * sa);
    uint8_t rb = (uint8_t) hb_min (255u, sb + db - hb_raster_div255_round_u16 (mb));
    uint8_t rg = (uint8_t) hb_min (255u, sg + dg - hb_raster_div255_round_u16 (mg));
    uint8_t rr = (uint8_t) hb_min (255u, sr + dr - hb_raster_div255_round_u16 (mr));
    uint8_t ra = (uint8_t) (sa + da - hb_raster_div255_round_u16 (sa * da));
    dp[x] = hb_raster_pixel_t (hb_raster_pack_pixel (rb, rg, rr, ra));
  }
}

static void
composite_row_difference (hb_raster_pixel_t *dp, const hb_raster_pixel_t *sp, unsigned count)
{
  unsigned x = 0;
#ifdef HB_RASTER_COMPOSITE_SSE2
  __m128i zero = _mm_setzero_si128 ();
  __m128i c255 = _mm_set1_epi16 (255);
  for (; x + 4 <= count; x += 4)
  {
    __m128i s = _mm_loadu_si128 ((const __m128i *) (const void *) (sp + x));
    __m128i d = _mm_loadu_si128 ((const __m128i *) (const void *) (dp + x));
    __m128i sa_lo, sa_hi, da_lo, da_hi;
    sse2_splat_alpha_16 (s, sa_lo, sa_hi);
    sse2_splat_alpha_16 (d, da_lo, da_hi);
    __m128i sm = sse2_zero_if_alpha0 (s);
    __m128i dm = sse2_zero_if_alpha0 (d);
    __m128i s_lo = _mm_unpacklo_epi8 (sm, zero), s_hi = _mm_unpackhi_epi8 (sm, zero);
    __m128i d_lo = _mm_unpacklo_epi8 (dm, zero), d_hi = _mm_unpackhi_epi8 (dm, zero);
    __m128i isa_lo = _mm_sub_epi16 (c255, sa_lo), isa_hi = _mm_sub_epi16 (c255, sa_hi);
    __m128i ida_lo = _mm_sub_epi16 (c255, da_lo), ida_hi = _mm_sub_epi16 (c255, da_hi);
    __m128i ad_lo = sse2_uabs_diff_epu16 (_mm_mullo_epi16 (s_lo, da_lo), _mm_mullo_epi16 (d_lo, sa_lo));
    __m128i ad_hi = sse2_uabs_diff_epu16 (_mm_mullo_epi16 (s_hi, da_hi), _mm_mullo_epi16 (d_hi, sa_hi));
    __m128i r_lo = sse2_div255_round_sat_16 (_mm_adds_epu16 (
		     _mm_adds_epu16 (_mm_mullo_epi16 (s_lo, ida_lo), _mm_mullo_epi16 (d_lo, isa_lo)),
		     ad_lo));
    __m128i r_hi = sse2_div255_round_sat_16 (_mm_adds_epu16 (
		     _mm_adds_epu16 (_mm_mullo_epi16 (s_hi, ida_hi), _mm_mullo_epi16 (d_hi, isa_hi)),
		     ad_hi));
    __m128i rgb = _mm_packus_epi16 (r_lo, r_hi);
    _mm_storeu_si128 ((__m128i *) (void *) (dp + x),
		      sse2_merge_blend_alpha (rgb, sa_lo, sa_hi, da_lo, da_hi));
  }
#elif defined(HB_RASTER_COMPOSITE_NEON)
  uint16x8_t c255 = vdupq_n_u16 (255);
  for (; x + 4 <= count; x += 4)
  {
    uint8x16_t s = vld1q_u8 ((const uint8_t *) (const void *) (sp + x));
    uint8x16_t d = vld1q_u8 ((const uint8_t *) (const void *) (dp + x));
    uint16x8_t sa_lo, sa_hi, da_lo, da_hi;
    neon_splat_alpha_16 (s, sa_lo, sa_hi);
    neon_splat_alpha_16 (d, da_lo, da_hi);
    uint8x16_t sm = neon_zero_if_alpha0 (s);
    uint8x16_t dm = neon_zero_if_alpha0 (d);
    uint16x8_t s_lo = vmovl_u8 (vget_low_u8 (sm)), s_hi = vmovl_u8 (vget_high_u8 (sm));
    uint16x8_t d_lo = vmovl_u8 (vget_low_u8 (dm)), d_hi = vmovl_u8 (vget_high_u8 (dm));
    uint16x8_t isa_lo = vsubq_u16 (c255, sa_lo), isa_hi = vsubq_u16 (c255, sa_hi);
    uint16x8_t ida_lo = vsubq_u16 (c255, da_lo), ida_hi = vsubq_u16 (c255, da_hi);
    uint16x8_t ad_lo = vabdq_u16 (vmulq_u16 (s_lo, da_lo), vmulq_u16 (d_lo, sa_lo));
    uint16x8_t ad_hi = vabdq_u16 (vmulq_u16 (s_hi, da_hi), vmulq_u16 (d_hi, sa_hi));
    uint16x8_t r_lo = neon_div255_round_sat_16 (vqaddq_u16 (
		       vqaddq_u16 (vmulq_u16 (s_lo, ida_lo), vmulq_u16 (d_lo, isa_lo)),
		       ad_lo));
    uint16x8_t r_hi = neon_div255_round_sat_16 (vqaddq_u16 (
		       vqaddq_u16 (vmulq_u16 (s_hi, ida_hi), vmulq_u16 (d_hi, isa_hi)),
		       ad_hi));
    uint8x16_t rgb = neon_pack_u16 (r_lo, r_hi);
    vst1q_u8 ((uint8_t *) (void *) (dp + x),
	      neon_merge_blend_alpha (rgb, sa_lo, sa_hi, da_lo, da_hi));
  }
#endif
  for (; x < count; x++)
  {
    uint32_t s = (uint32_t) sp[x];
    uint32_t d = (uint32_t) dp[x];
    unsigned sa = s >> 24, da = d >> 24;
    if (!sa) { if (!da && d) dp[x] = hb_raster_pixel_t (0); continue; }
    if (!da) { dp[x] = hb_raster_pixel_t (s); continue; }
    unsigned isa = 255u - sa, ida = 255u - da;
    unsigned sb = s & 0xFF, sg = (s >> 8) & 0xFF, sr = (s >> 16) & 0xFF;
    unsigned db = d & 0xFF, dg = (d >> 8) & 0xFF, dr = (d >> 16) & 0xFF;
    unsigned adb = sb * da > db * sa ? sb * da - db * sa : db * sa - sb * da;
    unsigned adg = sg * da > dg * sa ? sg * da - dg * sa : dg * sa - sg * da;
    unsigned adr = sr * da > dr * sa ? sr * da - dr * sa : dr * sa - sr * da;
    uint8_t rb = hb_raster_div255_round_u16 (sb * ida + db * isa + adb);
    uint8_t rg = hb_raster_div255_round_u16 (sg * ida + dg * isa + adg);
    uint8_t rr = hb_raster_div255_round_u16 (sr * ida + dr * isa + adr);
    uint8_t ra = (uint8_t) (sa + da - hb_raster_div255_round_u16 (sa * da));
    dp[x] = hb_raster_pixel_t (hb_raster_pack_pixel (rb, rg, rr, ra));
  }
}

static void
composite_row_exclusion (hb_raster_pixel_t *dp, const hb_raster_pixel_t *sp, unsigned count)
{
  unsigned x = 0;
#ifdef HB_RASTER_COMPOSITE_SSE2
  __m128i zero = _mm_setzero_si128 ();
  __m128i c255 = _mm_set1_epi16 (255);
  for (; x + 4 <= count; x += 4)
  {
    __m128i s = _mm_loadu_si128 ((const __m128i *) (const void *) (sp + x));
    __m128i d = _mm_loadu_si128 ((const __m128i *) (const void *) (dp + x));
    __m128i sa_lo, sa_hi, da_lo, da_hi;
    sse2_splat_alpha_16 (s, sa_lo, sa_hi);
    sse2_splat_alpha_16 (d, da_lo, da_hi);
    __m128i sm = sse2_zero_if_alpha0 (s);
    __m128i dm = sse2_zero_if_alpha0 (d);
    __m128i s_lo = _mm_unpacklo_epi8 (sm, zero), s_hi = _mm_unpackhi_epi8 (sm, zero);
    __m128i d_lo = _mm_unpacklo_epi8 (dm, zero), d_hi = _mm_unpackhi_epi8 (dm, zero);
    __m128i r_lo = sse2_div255_round_sat_16 (_mm_add_epi16 (
		     _mm_mullo_epi16 (s_lo, _mm_sub_epi16 (c255, d_lo)),
		     _mm_mullo_epi16 (d_lo, _mm_sub_epi16 (c255, s_lo))));
    __m128i r_hi = sse2_div255_round_sat_16 (_mm_add_epi16 (
		     _mm_mullo_epi16 (s_hi, _mm_sub_epi16 (c255, d_hi)),
		     _mm_mullo_epi16 (d_hi, _mm_sub_epi16 (c255, s_hi))));
    __m128i rgb = _mm_packus_epi16 (r_lo, r_hi);
    _mm_storeu_si128 ((__m128i *) (void *) (dp + x),
		      sse2_merge_blend_alpha (rgb, sa_lo, sa_hi, da_lo, da_hi));
  }
#elif defined(HB_RASTER_COMPOSITE_NEON)
  uint16x8_t c255 = vdupq_n_u16 (255);
  for (; x + 4 <= count; x += 4)
  {
    uint8x16_t s = vld1q_u8 ((const uint8_t *) (const void *) (sp + x));
    uint8x16_t d = vld1q_u8 ((const uint8_t *) (const void *) (dp + x));
    uint16x8_t sa_lo, sa_hi, da_lo, da_hi;
    neon_splat_alpha_16 (s, sa_lo, sa_hi);
    neon_splat_alpha_16 (d, da_lo, da_hi);
    uint8x16_t sm = neon_zero_if_alpha0 (s);
    uint8x16_t dm = neon_zero_if_alpha0 (d);
    uint16x8_t s_lo = vmovl_u8 (vget_low_u8 (sm)), s_hi = vmovl_u8 (vget_high_u8 (sm));
    uint16x8_t d_lo = vmovl_u8 (vget_low_u8 (dm)), d_hi = vmovl_u8 (vget_high_u8 (dm));
    uint16x8_t r_lo = neon_div255_round_sat_16 (vaddq_u16 (
		       vmulq_u16 (s_lo, vsubq_u16 (c255, d_lo)),
		       vmulq_u16 (d_lo, vsubq_u16 (c255, s_lo))));
    uint16x8_t r_hi = neon_div255_round_sat_16 (vaddq_u16 (
		       vmulq_u16 (s_hi, vsubq_u16 (c255, d_hi)),
		       vmulq_u16 (d_hi, vsubq_u16 (c255, s_hi))));
    uint8x16_t rgb = neon_pack_u16 (r_lo, r_hi);
    vst1q_u8 ((uint8_t *) (void *) (dp + x),
	      neon_merge_blend_alpha (rgb, sa_lo, sa_hi, da_lo, da_hi));
  }
#endif
  for (; x < count; x++)
  {
    uint32_t s = (uint32_t) sp[x];
    uint32_t d = (uint32_t) dp[x];
    unsigned sa = s >> 24, da = d >> 24;
    if (!sa) { if (!da && d) dp[x] = hb_raster_pixel_t (0); continue; }
    if (!da) { dp[x] = hb_raster_pixel_t (s); continue; }
    unsigned sb = s & 0xFF, sg = (s >> 8) & 0xFF, sr = (s >> 16) & 0xFF;
    unsigned db = d & 0xFF, dg = (d >> 8) & 0xFF, dr = (d >> 16) & 0xFF;
    uint8_t rb = hb_raster_div255_round_u16 (sb * (255u - db) + db * (255u - sb));
    uint8_t rg = hb_raster_div255_round_u16 (sg * (255u - dg) + dg * (255u - sg));
    uint8_t rr = hb_raster_div255_round_u16 (sr * (255u - dr) + dr * (255u - sr));
    uint8_t ra = (uint8_t) (sa + da - hb_raster_div255_round_u16 (sa * da));
    dp[x] = hb_raster_pixel_t (hb_raster_pack_pixel (rb, rg, rr, ra));
  }
}

static HB_ALWAYS_INLINE uint8_t
overlay_channel_int (int sc, int sa, int dc, int da)
{
  int b = (2 * dc <= da) ? (2 * sc * dc)
			 : (sa * da - 2 * (sa - sc) * (da - dc));
  return hb_raster_div255_round_clamp (b + sc * (255 - da) + dc * (255 - sa));
}

/* OVERLAY (false) and HARD_LIGHT (true). */
template <bool swap_sd>
static void
composite_row_overlay_impl (hb_raster_pixel_t *dp, const hb_raster_pixel_t *sp, unsigned count)
{
  for (unsigned x = 0; x < count; x++)
  {
    uint32_t s = (uint32_t) sp[x];
    uint32_t d = (uint32_t) dp[x];
    int sa = (int) (s >> 24), da = (int) (d >> 24);
    if (!sa) { if (!da && d) dp[x] = hb_raster_pixel_t (0); continue; }
    if (!da) { dp[x] = hb_raster_pixel_t (s); continue; }
    uint32_t a = swap_sd ? d : s, b = swap_sd ? s : d;
    int aa = swap_sd ? da : sa, ba = swap_sd ? sa : da;
    uint8_t rb = overlay_channel_int ((int) (a & 0xFF), aa, (int) (b & 0xFF), ba);
    uint8_t rg = overlay_channel_int ((int) ((a >> 8) & 0xFF), aa, (int) ((b >> 8) & 0xFF), ba);
    uint8_t rr = overlay_channel_int ((int) ((a >> 16) & 0xFF), aa, (int) ((b >> 16) & 0xFF), ba);
    uint8_t ra = (uint8_t) (sa + da - hb_raster_div255_round_u16 ((unsigned) (sa * da)));
    dp[x] = hb_raster_pixel_t (hb_raster_pack_pixel (rb, rg, rr, ra));
  }
}

template <float (*blend_fn) (float, float)>
static void
composite_row_separable_float (hb_raster_pixel_t *dp, const hb_raster_pixel_t *sp, unsigned count)
{
  for (unsigned x = 0; x < count; x++)
  {
    uint32_t s = (uint32_t) sp[x];
    uint32_t d = (uint32_t) dp[x];
    uint8_t sa = (uint8_t) (s >> 24);
    uint8_t da = (uint8_t) (d >> 24);
    if (!sa) { if (!da && d) dp[x] = hb_raster_pixel_t (0); continue; }
    if (!da) { dp[x] = hb_raster_pixel_t (s); continue; }
    dp[x] = hb_raster_pixel_t (apply_separable_blend<blend_fn> (s, d));
  }
}

static void
composite_row_hsl_impl (hb_raster_pixel_t *dp, const hb_raster_pixel_t *sp, unsigned count,
			hb_paint_composite_mode_t mode)
{
  for (unsigned x = 0; x < count; x++)
  {
    uint32_t s = (uint32_t) sp[x];
    uint32_t d = (uint32_t) dp[x];
    uint8_t sa = (uint8_t) (s >> 24);
    uint8_t da = (uint8_t) (d >> 24);
    if (!sa) { if (!da && d) dp[x] = hb_raster_pixel_t (0); continue; }
    if (!da) { dp[x] = hb_raster_pixel_t (s); continue; }
    dp[x] = hb_raster_pixel_t (apply_hsl_blend (s, d, mode));
  }
}

template <hb_paint_composite_mode_t mode>
static void
composite_row_hsl (hb_raster_pixel_t *dp, const hb_raster_pixel_t *sp, unsigned count)
{
  composite_row_hsl_impl (dp, sp, count, mode);
}

static hb_raster_composite_row_fn_t
composite_get_row_fn (hb_paint_composite_mode_t mode)
{
  switch (mode)
  {
  case HB_PAINT_COMPOSITE_MODE_CLEAR:
  case HB_PAINT_COMPOSITE_MODE_SRC:
  case HB_PAINT_COMPOSITE_MODE_DEST:
    return nullptr;
  case HB_PAINT_COMPOSITE_MODE_SRC_OVER:       return composite_row_over<false>;
  case HB_PAINT_COMPOSITE_MODE_DEST_OVER:      return composite_row_over<true>;
  case HB_PAINT_COMPOSITE_MODE_SRC_IN:         return composite_row_alpha_mask<false, false>;
  case HB_PAINT_COMPOSITE_MODE_DEST_IN:        return composite_row_alpha_mask<true, false>;
  case HB_PAINT_COMPOSITE_MODE_SRC_OUT:        return composite_row_alpha_mask<false, true>;
  case HB_PAINT_COMPOSITE_MODE_DEST_OUT:       return composite_row_alpha_mask<true, true>;
  case HB_PAINT_COMPOSITE_MODE_SRC_ATOP:       return composite_row_porter_duff_dual<false, true>;
  case HB_PAINT_COMPOSITE_MODE_DEST_ATOP:      return composite_row_porter_duff_dual<true, false>;
  case HB_PAINT_COMPOSITE_MODE_XOR:            return composite_row_porter_duff_dual<true, true>;
  case HB_PAINT_COMPOSITE_MODE_PLUS:           return composite_row_plus;
  case HB_PAINT_COMPOSITE_MODE_MULTIPLY:       return composite_row_multiply;
  case HB_PAINT_COMPOSITE_MODE_SCREEN:         return composite_row_screen;
  case HB_PAINT_COMPOSITE_MODE_OVERLAY:        return composite_row_overlay_impl<false>;
  case HB_PAINT_COMPOSITE_MODE_DARKEN:         return composite_row_minmax<true>;
  case HB_PAINT_COMPOSITE_MODE_LIGHTEN:        return composite_row_minmax<false>;
  case HB_PAINT_COMPOSITE_MODE_COLOR_DODGE:    return composite_row_separable_float<blend_color_dodge>;
  case HB_PAINT_COMPOSITE_MODE_COLOR_BURN:     return composite_row_separable_float<blend_color_burn>;
  case HB_PAINT_COMPOSITE_MODE_HARD_LIGHT:     return composite_row_overlay_impl<true>;
  case HB_PAINT_COMPOSITE_MODE_SOFT_LIGHT:     return composite_row_separable_float<blend_soft_light>;
  case HB_PAINT_COMPOSITE_MODE_DIFFERENCE:     return composite_row_difference;
  case HB_PAINT_COMPOSITE_MODE_EXCLUSION:      return composite_row_exclusion;
  case HB_PAINT_COMPOSITE_MODE_HSL_HUE:        return composite_row_hsl<HB_PAINT_COMPOSITE_MODE_HSL_HUE>;
  case HB_PAINT_COMPOSITE_MODE_HSL_SATURATION: return composite_row_hsl<HB_PAINT_COMPOSITE_MODE_HSL_SATURATION>;
  case HB_PAINT_COMPOSITE_MODE_HSL_COLOR:      return composite_row_hsl<HB_PAINT_COMPOSITE_MODE_HSL_COLOR>;
  case HB_PAINT_COMPOSITE_MODE_HSL_LUMINOSITY: return composite_row_hsl<HB_PAINT_COMPOSITE_MODE_HSL_LUMINOSITY>;
  default:                                     return composite_row_over<false>;
  }
}

#undef HB_RASTER_COMPOSITE_NEON
#undef HB_RASTER_COMPOSITE_SSE2

/* hb_raster_image_t */

unsigned
hb_raster_image_t::bytes_per_pixel (hb_raster_format_t format)
{
  return format == HB_RASTER_FORMAT_BGRA32 ? 4u : 1u;
}

bool
hb_raster_image_t::configure (hb_raster_format_t format,
			      hb_raster_extents_t extents)
{
  if (format != HB_RASTER_FORMAT_A8 &&
      format != HB_RASTER_FORMAT_BGRA32)
    format = HB_RASTER_FORMAT_A8;

  unsigned bpp = bytes_per_pixel (format);
  if (extents.width > UINT_MAX / bpp)
    return false;

  unsigned min_stride = extents.width * bpp;
  if (extents.stride == 0 || extents.stride < min_stride)
    extents.stride = min_stride;

  if (extents.height && extents.stride > (size_t) -1 / extents.height)
    return false;

  size_t buf_size = (size_t) extents.stride * extents.height;
  if (buf_size > HB_RASTER_MAX_BUFFER_SIZE)
    return false;
  if (unlikely (!buffer.resize_dirty (buf_size)))
    return false;

  this->format = format;
  this->extents = extents;
  return true;
}

/* Images wider or taller than max_dimension are rejected before anything
 * is allocated; the decoder otherwise allocates and fills the whole image
 * at the size its header declares. */
bool
hb_raster_image_t::deserialize_from_png (hb_blob_t *blob,
					 unsigned max_dimension)
{
#ifndef HAVE_PNG
  return false;
#else
  if (!blob)
    return false;

  unsigned blob_len = 0;
  const uint8_t *blob_data = (const uint8_t *) hb_blob_get_data (blob, &blob_len);
  if (!blob_data || !blob_len)
    return false;

  png_structp png = png_create_read_struct (PNG_LIBPNG_VER_STRING, nullptr,
					    hb_raster_png_error,
					    hb_raster_png_warning);
  if (!png)
    return false;

  png_infop info = png_create_info_struct (png);
  if (!info)
  {
    png_destroy_read_struct (&png, nullptr, nullptr);
    return false;
  }

  hb_raster_png_read_blob_t *reader = (hb_raster_png_read_blob_t *) hb_calloc (1, sizeof (*reader));
  if (!reader)
  {
    png_destroy_read_struct (&png, &info, nullptr);
    return false;
  }

  reader->data = blob_data;
  reader->size = (size_t) blob_len;
  png_set_read_fn (png, reader, hb_raster_png_read_blob);
  if (setjmp (png_jmpbuf (png)))
  {
    png_destroy_read_struct (&png, &info, nullptr);
    hb_raster_png_read_blob_fini (reader);
    return false;
  }

  png_read_info (png, info);

  png_uint_32 w = 0, h = 0;
  int bit_depth = 0, color_type = 0;
  int interlace_type = 0, compression_type = 0, filter_method = 0;
  png_get_IHDR (png, info, &w, &h, &bit_depth, &color_type,
		&interlace_type, &compression_type, &filter_method);

  if (!w || !h || w > (png_uint_32) max_dimension || h > (png_uint_32) max_dimension)
  {
    png_destroy_read_struct (&png, &info, nullptr);
    hb_raster_png_read_blob_fini (reader);
    return false;
  }

  bool has_trns = png_get_valid (png, info, PNG_INFO_tRNS);

  if (bit_depth == 16)
    png_set_strip_16 (png);
  if (color_type == PNG_COLOR_TYPE_PALETTE)
    png_set_palette_to_rgb (png);
  if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8)
    png_set_expand_gray_1_2_4_to_8 (png);
  if (has_trns)
    png_set_tRNS_to_alpha (png);
  if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA)
    png_set_gray_to_rgb (png);
  if (!(color_type & PNG_COLOR_MASK_ALPHA) && !has_trns)
    png_set_add_alpha (png, 0xff, PNG_FILLER_AFTER);
  if (interlace_type != PNG_INTERLACE_NONE)
    png_set_interlace_handling (png);

  png_read_update_info (png, info);

  if (png_get_bit_depth (png, info) != 8 || png_get_channels (png, info) != 4)
  {
    png_destroy_read_struct (&png, &info, nullptr);
    hb_raster_png_read_blob_fini (reader);
    return false;
  }

  png_size_t rowbytes = png_get_rowbytes (png, info);
  if (rowbytes < (png_size_t) w * 4u)
  {
    png_destroy_read_struct (&png, &info, nullptr);
    hb_raster_png_read_blob_fini (reader);
    return false;
  }

  size_t rgba_size = (size_t) rowbytes * (size_t) h;
  if ((h && rgba_size / (size_t) h != (size_t) rowbytes) ||
      rgba_size > HB_RASTER_MAX_BUFFER_SIZE)
  {
    png_destroy_read_struct (&png, &info, nullptr);
    hb_raster_png_read_blob_fini (reader);
    return false;
  }

  reader->rgba = (uint8_t *) hb_malloc (rgba_size);
  if (!reader->rgba)
  {
    png_destroy_read_struct (&png, &info, nullptr);
    hb_raster_png_read_blob_fini (reader);
    return false;
  }

  size_t rows_size = (size_t) h * sizeof (png_bytep);
  if (h && rows_size / (size_t) h != sizeof (png_bytep))
  {
    png_destroy_read_struct (&png, &info, nullptr);
    hb_raster_png_read_blob_fini (reader);
    return false;
  }

  reader->rows = (png_bytep *) hb_malloc (rows_size);
  if (!reader->rows)
  {
    png_destroy_read_struct (&png, &info, nullptr);
    hb_raster_png_read_blob_fini (reader);
    return false;
  }

  for (unsigned y = 0; y < (unsigned) h; y++)
    reader->rows[y] = (png_bytep) (reader->rgba + (size_t) y * (size_t) rowbytes);

  png_read_image (png, reader->rows);
  png_read_end (png, nullptr);
  png_destroy_read_struct (&png, &info, nullptr);

  hb_raster_image_t decoded;
  hb_raster_extents_t decoded_extents = {0, 0, (unsigned) w, (unsigned) h, 0};
  if (!decoded.configure (HB_RASTER_FORMAT_BGRA32, decoded_extents))
  {
    hb_raster_png_read_blob_fini (reader);
    return false;
  }

  for (unsigned y = 0; y < (unsigned) h; y++)
  {
    hb_raster_pixel_t *dst = (hb_raster_pixel_t *) (decoded.buffer.arrayZ + (size_t) ((unsigned) h - 1 - y) * decoded.extents.stride);
    const uint8_t *src = reader->rgba + (size_t) y * (size_t) rowbytes;
    for (unsigned x = 0; x < (unsigned) w; x++)
    {
      uint8_t r = src[4 * x + 0];
      uint8_t g = src[4 * x + 1];
      uint8_t b = src[4 * x + 2];
      uint8_t a = src[4 * x + 3];
      dst[x] = hb_raster_pixel_t ((uint32_t) hb_raster_div255 (b * a)
				    | ((uint32_t) hb_raster_div255 (g * a) << 8)
				    | ((uint32_t) hb_raster_div255 (r * a) << 16)
				    | ((uint32_t) a << 24));
    }
  }

  hb_swap (buffer, decoded.buffer);
  hb_swap (this->extents, decoded.extents);
  hb_swap (format, decoded.format);
  hb_raster_png_read_blob_fini (reader);
  return true;
#endif
}

hb_blob_t *
hb_raster_image_t::serialize_to_png_or_fail () const
{
#ifndef HAVE_PNG
  return nullptr;
#else
  if (format != HB_RASTER_FORMAT_BGRA32 || !extents.width || !extents.height)
    return nullptr;

  png_structp png = png_create_write_struct (PNG_LIBPNG_VER_STRING, nullptr,
					     hb_raster_png_error,
					     hb_raster_png_warning);
  if (!png)
    return nullptr;

  png_infop info = png_create_info_struct (png);
  if (!info)
  {
    png_destroy_write_struct (&png, nullptr);
    return nullptr;
  }

  hb_raster_png_write_blob_t *writer = (hb_raster_png_write_blob_t *) hb_calloc (1, sizeof (*writer));
  if (!writer)
  {
    png_destroy_write_struct (&png, &info);
    return nullptr;
  }

  png_set_write_fn (png, writer, hb_raster_png_write_blob, hb_raster_png_flush_blob);
  if (setjmp (png_jmpbuf (png)))
  {
    png_destroy_write_struct (&png, &info);
    hb_raster_png_write_blob_fini (writer);
    return nullptr;
  }

  png_set_IHDR (png, info,
		extents.width, extents.height,
		8, PNG_COLOR_TYPE_RGBA,
		PNG_INTERLACE_NONE,
		PNG_COMPRESSION_TYPE_DEFAULT,
		PNG_FILTER_TYPE_DEFAULT);
  png_write_info (png, info);

  size_t rowbytes = (size_t) extents.width * 4u;
  size_t rgba_size = rowbytes * (size_t) extents.height;
  if (extents.height && rgba_size / (size_t) extents.height != rowbytes)
  {
    png_destroy_write_struct (&png, &info);
    hb_raster_png_write_blob_fini (writer);
    return nullptr;
  }

  writer->rgba = (uint8_t *) hb_malloc (rgba_size);
  if (!writer->rgba)
  {
    png_destroy_write_struct (&png, &info);
    hb_raster_png_write_blob_fini (writer);
    return nullptr;
  }

  size_t rows_size = (size_t) extents.height * sizeof (png_bytep);
  if (extents.height && rows_size / (size_t) extents.height != sizeof (png_bytep))
  {
    png_destroy_write_struct (&png, &info);
    hb_raster_png_write_blob_fini (writer);
    return nullptr;
  }

  writer->rows = (png_bytep *) hb_malloc (rows_size);
  if (!writer->rows)
  {
    png_destroy_write_struct (&png, &info);
    hb_raster_png_write_blob_fini (writer);
    return nullptr;
  }

  for (unsigned y = 0; y < extents.height; y++)
  {
    uint8_t *dst = writer->rgba + (size_t) y * rowbytes;
    const uint8_t *src = buffer.arrayZ + (size_t) (extents.height - 1 - y) * extents.stride;

    for (unsigned x = 0; x < extents.width; x++)
    {
      uint32_t px = *(const hb_raster_pixel_t *) (src + x * 4);
      uint8_t b = (uint8_t) (px & 0xFF);
      uint8_t g = (uint8_t) ((px >> 8) & 0xFF);
      uint8_t r = (uint8_t) ((px >> 16) & 0xFF);
      uint8_t a = (uint8_t) (px >> 24);

      dst[4 * x + 3] = a;
      if (a)
      {
	dst[4 * x + 0] = (uint8_t) hb_min (255u, ((unsigned) r * 255u + a / 2u) / a);
	dst[4 * x + 1] = (uint8_t) hb_min (255u, ((unsigned) g * 255u + a / 2u) / a);
	dst[4 * x + 2] = (uint8_t) hb_min (255u, ((unsigned) b * 255u + a / 2u) / a);
      }
      else
	dst[4 * x + 0] = dst[4 * x + 1] = dst[4 * x + 2] = 0;
    }

    writer->rows[y] = (png_bytep) dst;
  }

  png_write_image (png, writer->rows);
  png_write_end (png, info);
  png_destroy_write_struct (&png, &info);

  if (writer->length > (size_t) (unsigned) -1)
  {
    hb_raster_png_write_blob_fini (writer);
    return nullptr;
  }

  unsigned length = (unsigned) writer->length;
  char *data = writer->data;
  writer->data = nullptr;
  hb_raster_png_write_blob_fini (writer);
  if (!data && length)
    return nullptr;

  /* Frees data if it fails. */
  return hb_blob_create_or_fail (data, length,
				 HB_MEMORY_MODE_WRITABLE,
				 data, hb_free);
#endif
}

void
hb_raster_image_t::clear ()
{
  size_t buf_size = (size_t) extents.stride * extents.height;
  hb_memset (buffer.arrayZ, 0, buf_size);
  painted = {0, 0, 0, 0};
}

void
hb_raster_image_t::clear_painted ()
{
  /* Painted all over, or holding whatever: clear it whole, row padding
   * included. */
  if (painted.x0 == 0 && painted.y0 == 0 &&
      painted.x1 >= extents.width && painted.y1 >= extents.height)
  {
    clear ();
    return;
  }

  /* Never past the image, whatever the box says. */
  unsigned x1 = hb_min (painted.x1, extents.width);
  unsigned y1 = hb_min (painted.y1, extents.height);
  if (painted.x0 < x1)
  {
    unsigned bpp = bytes_per_pixel (format);
    for (unsigned y = painted.y0; y < y1; y++)
      hb_memset (buffer.arrayZ + (size_t) y * extents.stride + (size_t) painted.x0 * bpp,
		 0, (size_t) (x1 - painted.x0) * bpp);
  }
  painted = {0, 0, 0, 0};
}

const uint8_t *
hb_raster_image_t::get_buffer () const
{
  return buffer.arrayZ;
}

void
hb_raster_image_t::composite_from (const hb_raster_image_t *src,
				   hb_paint_composite_mode_t mode,
				   const hb_raster_box_t &box)
{
  unsigned stride = extents.stride;
  /* Never past the image, whatever the box says. */
  unsigned x1 = hb_min (box.x1, extents.width);
  unsigned y1 = hb_min (box.y1, extents.height);
  if (box.x0 >= x1 || box.y0 >= y1)
    return;

  if (mode == HB_PAINT_COMPOSITE_MODE_DEST)
    return;

  unsigned count = x1 - box.x0;
  size_t row_bytes = (size_t) count * sizeof (hb_raster_pixel_t);

  if (mode == HB_PAINT_COMPOSITE_MODE_CLEAR)
  {
    for (unsigned y = box.y0; y < y1; y++)
      hb_memset (buffer.arrayZ + (size_t) y * stride + (size_t) box.x0 * sizeof (hb_raster_pixel_t),
		 0, row_bytes);
    return;
  }

  if (mode == HB_PAINT_COMPOSITE_MODE_SRC)
  {
    if (src == this)
      return;
    for (unsigned y = box.y0; y < y1; y++)
      hb_memcpy (buffer.arrayZ + (size_t) y * stride + (size_t) box.x0 * sizeof (hb_raster_pixel_t),
		 src->buffer.arrayZ + (size_t) y * stride + (size_t) box.x0 * sizeof (hb_raster_pixel_t),
		 row_bytes);
    return;
  }

  hb_raster_composite_row_fn_t row_fn = composite_get_row_fn (mode);
  for (unsigned y = box.y0; y < y1; y++)
  {
    hb_raster_pixel_t *dp = (hb_raster_pixel_t *) (buffer.arrayZ + (size_t) y * stride) + box.x0;
    const hb_raster_pixel_t *sp = (const hb_raster_pixel_t *) (src->buffer.arrayZ + (size_t) y * stride) + box.x0;
    row_fn (dp, sp, count);
  }
}

/* Composite src image onto dst image, within box.
 * Both images must have the same extents and BGRA32 format. */
void
hb_raster_image_composite (hb_raster_image_t *dst,
			   const hb_raster_image_t *src,
			   hb_paint_composite_mode_t mode,
			   const hb_raster_box_t &box)
{
  dst->composite_from (src, mode, box);
}

bool
hb_raster_composite_mode_ignores_clear_source (hb_paint_composite_mode_t mode)
{
  switch (mode)
  {
  /* These give back the destination pixel, whatever it holds. */
  case HB_PAINT_COMPOSITE_MODE_DEST:
  case HB_PAINT_COMPOSITE_MODE_SRC_OVER:
  case HB_PAINT_COMPOSITE_MODE_DEST_OUT:
  case HB_PAINT_COMPOSITE_MODE_SRC_ATOP:
  case HB_PAINT_COMPOSITE_MODE_XOR:
  case HB_PAINT_COMPOSITE_MODE_PLUS:
    return true;

  /* These clear the destination where the source is clear. */
  case HB_PAINT_COMPOSITE_MODE_CLEAR:
  case HB_PAINT_COMPOSITE_MODE_SRC:
  case HB_PAINT_COMPOSITE_MODE_SRC_IN:
  case HB_PAINT_COMPOSITE_MODE_DEST_IN:
  case HB_PAINT_COMPOSITE_MODE_SRC_OUT:
  case HB_PAINT_COMPOSITE_MODE_DEST_ATOP:

  /* These give back a destination pixel that has alpha, but clear one
   * that has color without it. */
  case HB_PAINT_COMPOSITE_MODE_DEST_OVER:
  case HB_PAINT_COMPOSITE_MODE_MULTIPLY:
  case HB_PAINT_COMPOSITE_MODE_SCREEN:
  case HB_PAINT_COMPOSITE_MODE_OVERLAY:
  case HB_PAINT_COMPOSITE_MODE_DARKEN:
  case HB_PAINT_COMPOSITE_MODE_LIGHTEN:
  case HB_PAINT_COMPOSITE_MODE_COLOR_DODGE:
  case HB_PAINT_COMPOSITE_MODE_COLOR_BURN:
  case HB_PAINT_COMPOSITE_MODE_HARD_LIGHT:
  case HB_PAINT_COMPOSITE_MODE_SOFT_LIGHT:
  case HB_PAINT_COMPOSITE_MODE_DIFFERENCE:
  case HB_PAINT_COMPOSITE_MODE_EXCLUSION:
  case HB_PAINT_COMPOSITE_MODE_HSL_HUE:
  case HB_PAINT_COMPOSITE_MODE_HSL_SATURATION:
  case HB_PAINT_COMPOSITE_MODE_HSL_COLOR:
  case HB_PAINT_COMPOSITE_MODE_HSL_LUMINOSITY:

  /* Anything else composites as SRC_OVER does; taking it not to costs
   * work only. */
  default:
    return false;
  }
}

/**
 * hb_raster_image_create_or_fail:
 *
 * Creates a new raster image object.
 *
 * Return value: (transfer full):
 * A newly allocated #hb_raster_image_t with a reference count of 1,
 * or `NULL` on allocation failure.
 *
 * The returned image can be released with hb_raster_image_destroy(), or
 * transferred for reuse with hb_raster_draw_recycle_image() or
 * hb_raster_paint_recycle_image().
 *
 * Since: 13.0.0
 **/
hb_raster_image_t *
hb_raster_image_create_or_fail (void)
{
  return hb_object_create<hb_raster_image_t> ();
}

/**
 * hb_raster_image_reference: (skip)
 * @image: a raster image
 *
 * Increases the reference count on @image by one.
 *
 * This prevents @image from being destroyed until a matching
 * call to hb_raster_image_destroy() is made.
 *
 * Return value: (transfer full):
 * The referenced #hb_raster_image_t.
 *
 * Since: 13.0.0
 **/
hb_raster_image_t *
hb_raster_image_reference (hb_raster_image_t *image)
{
  return hb_object_reference (image);
}

/**
 * hb_raster_image_destroy: (skip)
 * @image: a raster image
 *
 * Decreases the reference count on @image by one. When the
 * reference count reaches zero, the image and its pixel buffer
 * are freed.
 *
 * Since: 13.0.0
 **/
void
hb_raster_image_destroy (hb_raster_image_t *image)
{
  if (!hb_object_destroy (image)) return;
  hb_free (image);
}

/**
 * hb_raster_image_set_user_data: (skip)
 * @image: a raster image
 * @key: the user-data key
 * @data: a pointer to the user data
 * @destroy: (nullable): a callback to call when @data is not needed anymore
 * @replace: whether to replace an existing data with the same key
 *
 * Attaches a user-data key/data pair to the specified raster image.
 *
 * Return value: `true` if success, `false` otherwise
 *
 * Since: 13.0.0
 **/
hb_bool_t
hb_raster_image_set_user_data (hb_raster_image_t  *image,
			       hb_user_data_key_t *key,
			       void               *data,
			       hb_destroy_func_t   destroy,
			       hb_bool_t           replace)
{
  return hb_object_set_user_data (image, key, data, destroy, replace);
}

/**
 * hb_raster_image_get_user_data: (skip)
 * @image: a raster image
 * @key: the user-data key
 *
 * Fetches the user-data associated with the specified key,
 * attached to the specified raster image.
 *
 * Return value: (transfer none):
 * A pointer to the user data
 *
 * Since: 13.0.0
 **/
void *
hb_raster_image_get_user_data (const hb_raster_image_t  *image,
			       hb_user_data_key_t *key)
{
  return hb_object_get_user_data (image, key);
}

/**
 * hb_raster_image_configure:
 * @image: a raster image
 * @format: the pixel format
 * @extents: (nullable): desired image extents
 *
 * Configures @image format and extents together, resizing backing storage
 * at most once. This function does not clear pixel contents.
 *
 * Passing `NULL` for @extents clears extents and releases the backing
 * allocation.
 *
 * Return value: `true` if configuration succeeds, `false` on allocation
 * failure
 *
 * Since: 13.0.0
 **/
hb_bool_t
hb_raster_image_configure (hb_raster_image_t         *image,
			   hb_raster_format_t        format,
			   const hb_raster_extents_t *extents)
{
  if (unlikely (!extents))
  {
    image->extents = {};
    image->buffer.resize_exact (0);
    return true;
  }
  return image->configure (format, *extents);
}

/**
 * hb_raster_image_clear:
 * @image: a raster image
 *
 * Clears @image pixels to zero while keeping current extents and format.
 *
 * Since: 13.0.0
 **/
void
hb_raster_image_clear (hb_raster_image_t *image)
{
  image->clear ();
}

/**
 * hb_raster_image_get_buffer:
 * @image: a raster image
 *
 * Fetches the raw pixel buffer of @image.  The buffer layout is
 * described by the extents obtained from hb_raster_image_get_extents()
 * and the format from hb_raster_image_get_format(). Rows are stored
 * bottom-to-top.
 *
 * Return value: (transfer none) (array):
 * The pixel buffer, or `NULL`
 *
 * Since: 13.0.0
 **/
const uint8_t *
hb_raster_image_get_buffer (const hb_raster_image_t *image)
{
  return image->get_buffer ();
}

/**
 * hb_raster_image_get_extents:
 * @image: a raster image
 * @extents: (out) (nullable): the image extents
 *
 * Fetches the pixel-buffer extents of @image.
 *
 * Since: 13.0.0
 **/
void
hb_raster_image_get_extents (const hb_raster_image_t   *image,
			     hb_raster_extents_t *extents)
{
  if (extents)
    *extents = image->extents;
}

/**
 * hb_raster_image_get_format:
 * @image: a raster image
 *
 * Fetches the pixel format of @image.
 *
 * Return value:
 * The #hb_raster_format_t of the image
 *
 * Since: 13.0.0
 **/
hb_raster_format_t
hb_raster_image_get_format (const hb_raster_image_t *image)
{
  return image->format;
}

/**
 * hb_raster_image_deserialize_from_png_or_fail:
 * @image: a raster image
 * @png: PNG data
 *
 * Replaces @image contents by deserializing a PNG blob into a
 * #HB_RASTER_FORMAT_BGRA32 raster image.
 *
 * On success, @image extents are reset to pixel extents with origin
 * `(0, 0)`. Rows in the resulting image buffer are stored bottom-to-top.
 * On failure, @image is left unchanged.
 *
 * Return value: `true` if deserialization succeeded, `false` otherwise
 *
 * Since: 13.1.0
 **/
hb_bool_t
hb_raster_image_deserialize_from_png_or_fail (hb_raster_image_t *image,
					      hb_blob_t         *png)
{
  return image->deserialize_from_png (png);
}

/**
 * hb_raster_image_serialize_to_png_or_fail:
 * @image: a raster image
 *
 * Serializes @image to a PNG blob.
 *
 * Currently only #HB_RASTER_FORMAT_BGRA32 images are supported.
 *
 * Return value: (transfer full):
 * A newly allocated PNG #hb_blob_t, or `NULL` on failure
 *
 * Since: 13.1.0
 **/
hb_blob_t *
hb_raster_image_serialize_to_png_or_fail (const hb_raster_image_t *image)
{
  return image->serialize_to_png_or_fail ();
}
