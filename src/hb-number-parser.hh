/*
 * Copyright © 2019-2026  Ebrahim Byagowi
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

#ifndef HB_NUMBER_PARSER_HH
#define HB_NUMBER_PARSER_HH

#include "hb.hh"

/* Grammar:
 *   number  := sign? mantissa exponent?
 *   sign    := '+' | '-'
 *   mantissa:= digits ('.' digits?)?
 *            | '.' digits
 *   exponent:= ('e'|'E') sign? digits
 */
struct hb_number_parser_t
{
  /* Returns true if c was accepted; false ends the parse (c not consumed). */
  bool consume (char c)
  {
    switch (state)
    {
      case Start:
	if (c == '+' || c == '-') { neg = (c == '-'); state = Sign; pos++; return true; }
	if ('0' <= c && c <= '9') { add_int_digit (c - '0'); state = IntDigits; pos++; return true; }
	if (c == '.') { state = AfterDotFromStart; pos++; return true; }
	return false;

      case Sign:
	if ('0' <= c && c <= '9') { add_int_digit (c - '0'); state = IntDigits; pos++; return true; }
	if (c == '.') { state = AfterDotFromStart; pos++; return true; }
	return false;

      case IntDigits:
	if ('0' <= c && c <= '9') { add_int_digit (c - '0'); pos++; return true; }
	if (c == '.') { state = AfterDotFromInt; pos++; return true; }
	if (c == 'e' || c == 'E') { enter_exponent (); return true; }
	return false;

      case AfterDotFromInt:
	if ('0' <= c && c <= '9') { add_fraction_digit (c - '0'); state = FracDigits; pos++; return true; }
	if (c == 'e' || c == 'E') { enter_exponent (); return true; }
	return false;

      case AfterDotFromStart:
	if ('0' <= c && c <= '9') { add_fraction_digit (c - '0'); state = FracDigits; pos++; return true; }
	return false;

      case FracDigits:
	if ('0' <= c && c <= '9') { add_fraction_digit (c - '0'); pos++; return true; }
	if (c == 'e' || c == 'E') { enter_exponent (); return true; }
	return false;

      case ExpStart:
	if (c == '+' || c == '-') { exp_neg = (c == '-'); state = ExpSign; pos++; return true; }
	if ('0' <= c && c <= '9') { exp = c - '0'; state = ExpDigits; pos++; return true; }
	rollback_exponent ();
	return false;

      case ExpSign:
	if ('0' <= c && c <= '9') { exp = c - '0'; state = ExpDigits; pos++; return true; }
	rollback_exponent ();
	return false;

      case ExpDigits:
	if ('0' <= c && c <= '9')
	{
	  /* Saturate instead of overflowing; get_value() only needs to
	   * know the exponent is far outside the double range, unless
	   * exp_adjust (from a very long mantissa) cancels it. */
	  if (likely (exp <= (INT64_MAX - 9) / 10)) exp = exp * 10 + (c - '0');
	  pos++;
	  return true;
	}
	return false;
    }
    return false;
  }

  /* Signal end of input.  Rolls back a dangling exponent.  Returns the
   * accepted length, or 0 if no valid number was parsed. */
  HB_NODISCARD size_t commit ()
  {
    if (state == ExpStart || state == ExpSign) rollback_exponent ();
    return (state == Sign || state == AfterDotFromStart) ? 0 : pos;
  }

  /* Valid after `commit ()` returned nonzero. */
  double get_value () const
  {
    double v = value;
    if (!fraction.is_empty ()) v += fraction.get_value ();
    if (neg) v *= -1.;

    /* Zero mantissa: any exponent gives zero, and this avoids
     * 0 * HUGE_VAL = nan for "0e441" where _pow10(441) is HUGE_VAL
     * but exp_overflow didn't fire.  Preserves -0.0 for "-0e<...>". */
    if (v == 0) return v;

    /* Net exponent: the explicit exponent plus the adjustment for
     * mantissa digits that could not be accumulated without
     * overflowing/underflowing the double mantissa (e.g. the
     * 400-digit mantissa in "1" followed by 400 zeros and "e-400",
     * whose value is 1, not infinity).  Apply it in 1e308 chunks;
     * the loop ends after a few iterations once v saturates to
     * infinity or zero, however large the exponent is. */
    int64_t e = (exp_neg ? -exp : exp) + exp_adjust;
    while (e > 308 && v != HUGE_VAL && v != -HUGE_VAL)
    {
      v *= 1e308;
      e -= 308;
    }
    while (e < -308 && v != 0)
    {
      v /= 1e308;
      e += 308;
    }
    if (e > 0)
      v *= hb_pow10 ((unsigned) (e > 308 ? 308 : e));
    else if (e < 0)
      v /= hb_pow10 ((unsigned) (-e > 308 ? 308 : -e));
    return v;
  }

private:
  static constexpr uint64_t MAX_FRACT = 10000000000000000000ull; // 10^19
  struct /* fraction */
  {
    void add (int digit)
    {
      if (likely (fraction <= MAX_FRACT / 10))
      {
	fraction = fraction * 10 + digit;
	++count;
      }
      else if (drop < 0) drop = digit;
      else if (digit != 0) sticky = true;
    }

    double get_value () const
    {
      /* (double) fraction rounds to nearest; division by an exact
       * power of ten rounds once more.  Combined error < 1 ULP. */
      double result = (double) fraction;
      if (drop > 5 || (drop == 5 && (sticky || (fraction & 1))))
	result += 1;
      return result / hb_pow10 (count);
    }

    bool is_empty () const { return !count; }
    bool is_zero () const { return !fraction; }
    unsigned get_count () const { return count; }

  private:
    unsigned count = 0;
    uint64_t fraction = 0;
    int drop = -1; /* drop is the first digit we couldn't accumulate */
    bool sticky = false; /* sticky is set when any later digit was nonzero. */
  } fraction;

  enum /* State */
  {
    Start, Sign, IntDigits,
    AfterDotFromInt, AfterDotFromStart, FracDigits,
    ExpStart, ExpSign, ExpDigits,
  } state = Start, pre_exp_state = Start;

  double value = 0;
  int64_t exp = 0;
  int64_t exp_adjust = 0;
  bool neg = false, exp_neg = false, exp_speculation_active = false;
  size_t pos = 0, pre_exp_pos = 0;

  void add_int_digit (int digit)
  {
    /* Stop accumulating before the mantissa can overflow to
     * infinity; each further integer digit is a factor of ten
     * accounted for in exp_adjust instead. */
    if (likely (value <= 1e307))
      value = value * 10. + digit;
    else
      exp_adjust++;
  }

  void add_fraction_digit (int digit)
  {
    /* With a zero integer part, a long run of fraction leading
     * zeros would underflow fraction.get_value() to zero before
     * a positive exponent could recover it.  Count only the
     * first 300 such zeros in the fraction and account for the
     * rest in exp_adjust.  With a nonzero integer part those
     * digits are negligible and are simply dropped. */
    if (unlikely (fraction.is_zero () && fraction.get_count () >= 300))
    {
      if (value == 0 && digit == 0)
	exp_adjust--;
      else if (value == 0)
	fraction.add (digit);
      return;
    }
    fraction.add (digit);
  }

  void enter_exponent ()
  {
    pre_exp_state = state;
    pre_exp_pos = pos;
    exp_speculation_active = true;
    state = ExpStart;
    pos++;
  }

  void rollback_exponent ()
  {
    if (unlikely (!exp_speculation_active)) return;
    state = pre_exp_state;
    pos = pre_exp_pos;
    exp = 0;
    exp_neg = false;
    exp_speculation_active = false;
  }
};

#endif /* HB_NUMBER_PARSER_HH */
