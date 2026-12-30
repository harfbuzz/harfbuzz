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
  uint8_t rg =
      (uint8_t) hb_min (255u, (unsigned) ((a >> 8) & 0xFF) + ((b >> 8) & 0xFF));
  uint8_t rr = (uint8_t) hb_min (255u, (unsigned) ((a >> 16) & 0xFF) +
					   ((b >> 16) & 0xFF));
  uint8_t ra = (uint8_t) hb_min (255u, (unsigned) (a >> 24) + (b >> 24));
  return hb_raster_pack_pixel (rb, rg, rr, ra);
}

/* Unpack premultiplied pixel (sa > 0, da > 0) to float RGBA [0,1] and
 * unpremultiplied RGB. */
static inline void
unpack_and_unpremul_pair (uint32_t src,
			  uint32_t dst,
			  float &sa,
			  float &da,
			  float &usr,
			  float &usg,
			  float &usb,
			  float &udr,
			  float &udg,
			  float &udb)
{
#ifdef HB_RASTER_COMPOSITE_SSE2
  __m128i zero = _mm_setzero_si128 ();
  __m128 c255 = _mm_set1_ps (255.f);
  __m128i si = _mm_unpacklo_epi16 (
      _mm_unpacklo_epi8 (_mm_cvtsi32_si128 ((int) src), zero), zero);
  __m128i di = _mm_unpacklo_epi16 (
      _mm_unpacklo_epi8 (_mm_cvtsi32_si128 ((int) dst), zero), zero);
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
  usb = us_arr[0];
  usg = us_arr[1];
  usr = us_arr[2];
  udb = ud_arr[0];
  udg = ud_arr[1];
  udr = ud_arr[2];
#else
  float sb = (src & 0xFF) / 255.f;
  float sg = ((src >> 8) & 0xFF) / 255.f;
  float sr = ((src >> 16) & 0xFF) / 255.f;
  sa = (src >> 24) / 255.f;
  float db = (dst & 0xFF) / 255.f;
  float dg = ((dst >> 8) & 0xFF) / 255.f;
  float dr = ((dst >> 16) & 0xFF) / 255.f;
  da = (dst >> 24) / 255.f;
  usr = sr / sa;
  usg = sg / sa;
  usb = sb / sa;
  udr = dr / da;
  udg = dg / da;
  udb = db / da;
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
  return hb_raster_pack_pixel (
      (uint8_t) (hb_clamp (b, 0.f, 1.f) * 255.f + 0.5f),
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
  if (sc <= 0.5f) return dc - (1.f - 2.f * sc) * dc * (1.f - dc);
  float d = (dc <= 0.25f) ? ((16.f * dc - 12.f) * dc + 4.f) * dc : sqrtf (dc);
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
    if (d > 0.f)
    {
      r = l + (r - l) * l / d;
      g = l + (g - l) * l / d;
      b = l + (b - l) * l / d;
    }
  }
  if (mx > 1.f)
  {
    float d = mx - l;
    if (d > 0.f)
    {
      r = l + (r - l) * (1.f - l) / d;
      g = l + (g - l) * (1.f - l) / d;
      b = l + (b - l) * (1.f - l) / d;
    }
  }
}

static inline void
hsl_set_luminosity (float &r, float &g, float &b, float l)
{
  float d = l - hsl_luminosity (r, g, b);
  r += d;
  g += d;
  b += d;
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
    if (g <= b)
      hsl_set_saturation_inner (r, g, b, s);
    else if (r <= b)
      hsl_set_saturation_inner (r, b, g, s);
    else
      hsl_set_saturation_inner (b, r, g, s);
  }
  else
  {
    if (r <= b)
      hsl_set_saturation_inner (g, r, b, s);
    else if (g <= b)
      hsl_set_saturation_inner (g, b, r, s);
    else
      hsl_set_saturation_inner (b, g, r, s);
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
    br = usr;
    bg = usg;
    bb = usb;
    hsl_set_saturation (br, bg, bb, hsl_saturation (udr, udg, udb));
    hsl_set_luminosity (br, bg, bb, hsl_luminosity (udr, udg, udb));
  }
  else if (mode == HB_PAINT_COMPOSITE_MODE_HSL_SATURATION)
  {
    br = udr;
    bg = udg;
    bb = udb;
    hsl_set_saturation (br, bg, bb, hsl_saturation (usr, usg, usb));
    hsl_set_luminosity (br, bg, bb, hsl_luminosity (udr, udg, udb));
  }
  else if (mode == HB_PAINT_COMPOSITE_MODE_HSL_COLOR)
  {
    br = usr;
    bg = usg;
    bb = usb;
    hsl_set_luminosity (br, bg, bb, hsl_luminosity (udr, udg, udb));
  }
  else /* HSL_LUMINOSITY */
  {
    br = udr;
    bg = udg;
    bb = udb;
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
  __m128i t = sse2_alpha_mul_4x (d, _mm_sub_epi16 (c255, sa_lo),
				 _mm_sub_epi16 (c255, sa_hi));
  return _mm_add_epi8 (t, sse2_zero_if_alpha0 (s));
}
#elif defined(HB_RASTER_COMPOSITE_NEON)
static HB_ALWAYS_INLINE uint8x16_t
neon_broadcast_alpha_8 (uint8x16_t px)
{
  static const uint8_t idx[16] = {3,  3,  3,  3,  7,  7,  7,  7,
				  11, 11, 11, 11, 15, 15, 15, 15};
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
  uint16x8_t p_lo = vshrq_n_u16 (
      vaddq_u16 (vmulq_u16 (vmovl_u8 (vget_low_u8 (px)), a_lo), c255), 8);
  uint16x8_t p_hi = vshrq_n_u16 (
      vaddq_u16 (vmulq_u16 (vmovl_u8 (vget_high_u8 (px)), a_hi), c255), 8);
  return neon_pack_u16 (p_lo, p_hi);
}

static HB_ALWAYS_INLINE uint8x16_t
neon_src_over_4x (uint8x16_t s, uint8x16_t d)
{
  uint16x8_t sa_lo, sa_hi;
  neon_splat_alpha_16 (s, sa_lo, sa_hi);
  uint16x8_t c255 = vdupq_n_u16 (255);
  uint8x16_t t =
      neon_alpha_mul_4x (d, vsubq_u16 (c255, sa_lo), vsubq_u16 (c255, sa_hi));
  return vaddq_u8 (t, neon_zero_if_alpha0 (s));
}
#endif

/* Per-mode row compositors (mode switch hoisted out of the pixel loop). */

typedef void (*hb_raster_composite_row_fn_t) (hb_raster_pixel_t *dp,
					      const hb_raster_pixel_t *sp,
					      unsigned count);

template <bool swap_sd>
static void
composite_row_over (hb_raster_pixel_t *dp,
		    const hb_raster_pixel_t *sp,
		    unsigned count)
{
  unsigned x = 0;
#ifdef HB_RASTER_COMPOSITE_SSE2
  for (; x + 4 <= count; x += 4)
  {
    __m128i s = _mm_loadu_si128 ((const __m128i *) (const void *) (sp + x));
    __m128i d = _mm_loadu_si128 ((const __m128i *) (const void *) (dp + x));
    _mm_storeu_si128 ((__m128i *) (void *) (dp + x),
		      swap_sd ? sse2_src_over_4x (d, s)
			      : sse2_src_over_4x (s, d));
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
    dp[x] = hb_raster_pixel_t (swap_sd ? hb_raster_src_over (d, s)
				       : hb_raster_src_over (s, d));
  }
}

/* SRC_IN (false, false), DEST_IN (true, false),
 * SRC_OUT (false, true), DEST_OUT (true, true). */
template <bool swap_sd, bool inv>
static void
composite_row_alpha_mask (hb_raster_pixel_t *dp,
			  const hb_raster_pixel_t *sp,
			  unsigned count)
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
    if (inv)
    {
      ma_lo = _mm_sub_epi16 (c255, ma_lo);
      ma_hi = _mm_sub_epi16 (c255, ma_hi);
    }
    _mm_storeu_si128 ((__m128i *) (void *) (dp + x),
		      sse2_alpha_mul_4x (val, ma_lo, ma_hi));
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
    if (inv)
    {
      ma_lo = vsubq_u16 (c255, ma_lo);
      ma_hi = vsubq_u16 (c255, ma_hi);
    }
    vst1q_u8 ((uint8_t *) (void *) (dp + x),
	      neon_alpha_mul_4x (val, ma_lo, ma_hi));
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
composite_row_porter_duff_dual (hb_raster_pixel_t *dp,
				const hb_raster_pixel_t *sp,
				unsigned count)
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
    if (inv_da)
    {
      da_lo = _mm_sub_epi16 (c255, da_lo);
      da_hi = _mm_sub_epi16 (c255, da_hi);
    }
    if (inv_sa)
    {
      sa_lo = _mm_sub_epi16 (c255, sa_lo);
      sa_hi = _mm_sub_epi16 (c255, sa_hi);
    }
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
    if (inv_da)
    {
      da_lo = vsubq_u16 (c255, da_lo);
      da_hi = vsubq_u16 (c255, da_hi);
    }
    if (inv_sa)
    {
      sa_lo = vsubq_u16 (c255, sa_lo);
      sa_hi = vsubq_u16 (c255, sa_hi);
    }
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
composite_row_plus (hb_raster_pixel_t *dp,
		    const hb_raster_pixel_t *sp,
		    unsigned count)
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
    dp[x] = hb_raster_pixel_t (
	hb_raster_sat_add_px ((uint32_t) sp[x], (uint32_t) dp[x]));
}

/* Separable blend modes using premultiplied integer channels. */

static HB_ALWAYS_INLINE uint8_t
blend_multiply (int sc, int sa, int dc, int da)
{
  return hb_raster_div255_round_u16 (sc * dc + sc * (255 - da) +
				     dc * (255 - sa));
}

static HB_ALWAYS_INLINE uint8_t
blend_screen (int sc, int, int dc, int)
{ return sc + dc - hb_raster_div255_round_u16 (sc * dc); }

static HB_ALWAYS_INLINE uint8_t
blend_darken (int sc, int sa, int dc, int da)
{
  return hb_min (
      255, sc + dc - hb_raster_div255_round_u16 (hb_max (sc * da, dc * sa)));
}

static HB_ALWAYS_INLINE uint8_t
blend_lighten (int sc, int sa, int dc, int da)
{
  return hb_min (
      255, sc + dc - hb_raster_div255_round_u16 (hb_min (sc * da, dc * sa)));
}

static HB_ALWAYS_INLINE uint8_t
blend_difference (int sc, int sa, int dc, int da)
{
  int diff = sc * da - dc * sa;
  return hb_raster_div255_round_u16 (sc * (255 - da) + dc * (255 - sa) +
				     (diff < 0 ? -diff : diff));
}

static HB_ALWAYS_INLINE uint8_t
blend_exclusion (int sc, int, int dc, int)
{ return hb_raster_div255_round_u16 (sc * (255 - dc) + dc * (255 - sc)); }

static HB_ALWAYS_INLINE uint8_t
blend_overlay (int sc, int sa, int dc, int da)
{
  int b =
      (2 * dc <= da) ? (2 * sc * dc) : (sa * da - 2 * (sa - sc) * (da - dc));
  return hb_raster_div255_round_clamp (b + sc * (255 - da) + dc * (255 - sa));
}

static HB_ALWAYS_INLINE uint8_t
blend_hard_light (int sc, int sa, int dc, int da)
{ return blend_overlay (dc, da, sc, sa); }

template <uint8_t (*blend_fn) (int, int, int, int)>
static void
composite_row_separable_int (hb_raster_pixel_t *dp,
			     const hb_raster_pixel_t *sp,
			     unsigned count)
{
  for (unsigned x = 0; x < count; x++)
  {
    uint32_t s = (uint32_t) sp[x];
    uint32_t d = (uint32_t) dp[x];
    int sa = s >> 24, da = d >> 24;
    if (!sa)
    {
      if (!da && d) dp[x] = hb_raster_pixel_t (0);
      continue;
    }
    if (!da)
    {
      dp[x] = hb_raster_pixel_t (s);
      continue;
    }

    uint8_t rb = blend_fn (s & 0xFF, sa, d & 0xFF, da);
    uint8_t rg = blend_fn ((s >> 8) & 0xFF, sa, (d >> 8) & 0xFF, da);
    uint8_t rr = blend_fn ((s >> 16) & 0xFF, sa, (d >> 16) & 0xFF, da);
    uint8_t ra = sa + da - hb_raster_div255_round_u16 (sa * da);
    dp[x] = hb_raster_pixel_t (hb_raster_pack_pixel (rb, rg, rr, ra));
  }
}

template <float (*blend_fn) (float, float)>
static void
composite_row_separable_float (hb_raster_pixel_t *dp,
			       const hb_raster_pixel_t *sp,
			       unsigned count)
{
  for (unsigned x = 0; x < count; x++)
  {
    uint32_t s = (uint32_t) sp[x];
    uint32_t d = (uint32_t) dp[x];
    uint8_t sa = (uint8_t) (s >> 24);
    uint8_t da = (uint8_t) (d >> 24);
    if (!sa)
    {
      if (!da && d) dp[x] = hb_raster_pixel_t (0);
      continue;
    }
    if (!da)
    {
      dp[x] = hb_raster_pixel_t (s);
      continue;
    }
    dp[x] = hb_raster_pixel_t (apply_separable_blend<blend_fn> (s, d));
  }
}

static void
composite_row_hsl_impl (hb_raster_pixel_t *dp,
			const hb_raster_pixel_t *sp,
			unsigned count,
			hb_paint_composite_mode_t mode)
{
  for (unsigned x = 0; x < count; x++)
  {
    uint32_t s = (uint32_t) sp[x];
    uint32_t d = (uint32_t) dp[x];
    uint8_t sa = (uint8_t) (s >> 24);
    uint8_t da = (uint8_t) (d >> 24);
    if (!sa)
    {
      if (!da && d) dp[x] = hb_raster_pixel_t (0);
      continue;
    }
    if (!da)
    {
      dp[x] = hb_raster_pixel_t (s);
      continue;
    }
    dp[x] = hb_raster_pixel_t (apply_hsl_blend (s, d, mode));
  }
}

template <hb_paint_composite_mode_t mode>
static void
composite_row_hsl (hb_raster_pixel_t *dp,
		   const hb_raster_pixel_t *sp,
		   unsigned count)
{ composite_row_hsl_impl (dp, sp, count, mode); }

static hb_raster_composite_row_fn_t
composite_get_row_fn (hb_paint_composite_mode_t mode)
{
  switch (mode)
  {
  case HB_PAINT_COMPOSITE_MODE_CLEAR:
  case HB_PAINT_COMPOSITE_MODE_SRC:
  case HB_PAINT_COMPOSITE_MODE_DEST: return nullptr;
  case HB_PAINT_COMPOSITE_MODE_SRC_OVER: return composite_row_over<false>;
  case HB_PAINT_COMPOSITE_MODE_DEST_OVER: return composite_row_over<true>;
  case HB_PAINT_COMPOSITE_MODE_SRC_IN:
    return composite_row_alpha_mask<false, false>;
  case HB_PAINT_COMPOSITE_MODE_DEST_IN:
    return composite_row_alpha_mask<true, false>;
  case HB_PAINT_COMPOSITE_MODE_SRC_OUT:
    return composite_row_alpha_mask<false, true>;
  case HB_PAINT_COMPOSITE_MODE_DEST_OUT:
    return composite_row_alpha_mask<true, true>;
  case HB_PAINT_COMPOSITE_MODE_SRC_ATOP:
    return composite_row_porter_duff_dual<false, true>;
  case HB_PAINT_COMPOSITE_MODE_DEST_ATOP:
    return composite_row_porter_duff_dual<true, false>;
  case HB_PAINT_COMPOSITE_MODE_XOR:
    return composite_row_porter_duff_dual<true, true>;
  case HB_PAINT_COMPOSITE_MODE_PLUS: return composite_row_plus;
  case HB_PAINT_COMPOSITE_MODE_MULTIPLY:
    return composite_row_separable_int<blend_multiply>;
  case HB_PAINT_COMPOSITE_MODE_SCREEN:
    return composite_row_separable_int<blend_screen>;
  case HB_PAINT_COMPOSITE_MODE_OVERLAY:
    return composite_row_separable_int<blend_overlay>;
  case HB_PAINT_COMPOSITE_MODE_DARKEN:
    return composite_row_separable_int<blend_darken>;
  case HB_PAINT_COMPOSITE_MODE_LIGHTEN:
    return composite_row_separable_int<blend_lighten>;
  case HB_PAINT_COMPOSITE_MODE_COLOR_DODGE:
    return composite_row_separable_float<blend_color_dodge>;
  case HB_PAINT_COMPOSITE_MODE_COLOR_BURN:
    return composite_row_separable_float<blend_color_burn>;
  case HB_PAINT_COMPOSITE_MODE_HARD_LIGHT:
    return composite_row_separable_int<blend_hard_light>;
  case HB_PAINT_COMPOSITE_MODE_SOFT_LIGHT:
    return composite_row_separable_float<blend_soft_light>;
  case HB_PAINT_COMPOSITE_MODE_DIFFERENCE:
    return composite_row_separable_int<blend_difference>;
  case HB_PAINT_COMPOSITE_MODE_EXCLUSION:
    return composite_row_separable_int<blend_exclusion>;
  case HB_PAINT_COMPOSITE_MODE_HSL_HUE:
    return composite_row_hsl<HB_PAINT_COMPOSITE_MODE_HSL_HUE>;
  case HB_PAINT_COMPOSITE_MODE_HSL_SATURATION:
    return composite_row_hsl<HB_PAINT_COMPOSITE_MODE_HSL_SATURATION>;
  case HB_PAINT_COMPOSITE_MODE_HSL_COLOR:
    return composite_row_hsl<HB_PAINT_COMPOSITE_MODE_HSL_COLOR>;
  case HB_PAINT_COMPOSITE_MODE_HSL_LUMINOSITY:
    return composite_row_hsl<HB_PAINT_COMPOSITE_MODE_HSL_LUMINOSITY>;
  default: return composite_row_over<false>;
  }
}

#undef HB_RASTER_COMPOSITE_NEON
#undef HB_RASTER_COMPOSITE_SSE2

void
hb_raster_image_t::composite_from (const hb_raster_image_t *src,
				   hb_paint_composite_mode_t mode,
				   const hb_raster_box_t &box)
{
  unsigned stride = extents.stride;
  /* Never past the image, whatever the box says. */
  unsigned x1 = hb_min (box.x1, extents.width);
  unsigned y1 = hb_min (box.y1, extents.height);
  if (box.x0 >= x1 || box.y0 >= y1) return;

  if (mode == HB_PAINT_COMPOSITE_MODE_DEST) return;

  unsigned count = x1 - box.x0;
  size_t row_bytes = (size_t) count * sizeof (hb_raster_pixel_t);

  if (mode == HB_PAINT_COMPOSITE_MODE_CLEAR)
  {
    for (unsigned y = box.y0; y < y1; y++)
      hb_memset (buffer.arrayZ + (size_t) y * stride +
		     (size_t) box.x0 * sizeof (hb_raster_pixel_t),
		 0, row_bytes);
    return;
  }

  if (mode == HB_PAINT_COMPOSITE_MODE_SRC)
  {
    if (src == this) return;
    for (unsigned y = box.y0; y < y1; y++)
      hb_memcpy (buffer.arrayZ + (size_t) y * stride +
		     (size_t) box.x0 * sizeof (hb_raster_pixel_t),
		 src->buffer.arrayZ + (size_t) y * stride +
		     (size_t) box.x0 * sizeof (hb_raster_pixel_t),
		 row_bytes);
    return;
  }

  hb_raster_composite_row_fn_t row_fn = composite_get_row_fn (mode);
  for (unsigned y = box.y0; y < y1; y++)
  {
    hb_raster_pixel_t *dp =
	(hb_raster_pixel_t *) (buffer.arrayZ + (size_t) y * stride) + box.x0;
    const hb_raster_pixel_t *sp =
	(const hb_raster_pixel_t *) (src->buffer.arrayZ + (size_t) y * stride) +
	box.x0;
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
{ dst->composite_from (src, mode, box); }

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
  case HB_PAINT_COMPOSITE_MODE_PLUS: return true;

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
  default: return false;
  }
}
