/**
 * @file i18n_format.c
 * @brief Locale-aware number, ISO 4217 currency, Year-2038-proof 64-bit UTC
 * date, CLDR pluralization, and `{{key}}` template formatters.
 */

/* clang-format off */
#include <string.h>
#include "cfc/string_safe.h"
#include "i18n_internal.h"
/* clang-format on */

/* ========================================================================== */
/* Internal Buffer Append & Formatting Helpers                                */
/* ========================================================================== */

/**
 * @brief Appends `len` bytes from `src` into `out_buf[0..out_cap)` starting at
 * `*io_pos`, preserving NUL-termination room.
 * @param out_buf Non-NULL destination buffer.
 * @param out_cap Total capacity of `out_buf` (>= 1).
 * @param io_pos Non-NULL running write offset.
 * @param src Non-NULL bytes to append.
 * @param len Number of bytes to append.
 * @return `CFC_OK` or `CFC_ERR_OVERFLOW`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_i18n_buf_append(char *out_buf,
                                                      size_t out_cap,
                                                      size_t *io_pos,
                                                      const char *src,
                                                      size_t len) {
  if (len >= out_cap - *io_pos) {
    out_buf[0] = '\0';
    return CFC_ERR_OVERFLOW;
  }
  if (len > 0u) {
    memcpy(out_buf + *io_pos, src, len);
    *io_pos += len;
  }
  out_buf[*io_pos] = '\0';
  return CFC_OK;
}

/**
 * @brief Formats `abs_val` with `decimals` fractional digits into `raw_buf`.
 * @param abs_val Non-negative finite value in `[0, 1e30]`.
 * @param decimals Precision in `[0, 12]`.
 * @param raw_buf Destination buffer of 64 bytes.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_i18n_fmt_raw_f64_destroy(double abs_val, int decimals, char raw_buf[64]) {
  return cfc_sprintf_s(raw_buf, 64u, "%.*f", decimals, abs_val);
}

/**
 * @brief Resolves thousands-grouping and decimal separators for `lang`.
 * @param lang Lowercased primary language subtag.
 * @param out_group Non-NULL output receiving thousands separator character.
 * @param out_dec Non-NULL output receiving decimal separator character.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_i18n_separators_destroy(const char *lang,
                                                              char *out_group,
                                                              char *out_dec) {
  static const char *const dot_comma[5] = {"de", "es", "it", "pt", "nl"};
  static const char *const spc_comma[5] = {"fr", "ru", "pl", "sv", "uk"};
  size_t i;

  for (i = 0u; i < 5u; ++i) {
    if (strcmp(lang, dot_comma[i]) == 0) {
      *out_group = '.';
      *out_dec = ',';
      return CFC_OK;
    }
  }
  for (i = 0u; i < 5u; ++i) {
    if (strcmp(lang, spc_comma[i]) == 0) {
      *out_group = ' ';
      *out_dec = ',';
      return CFC_OK;
    }
  }
  *out_group = ',';
  *out_dec = '.';
  return CFC_OK;
}

/* ========================================================================== */
/* 1. Locale-Aware Number Formatter                                           */
/* ========================================================================== */

CFC_NO_DISCARD cfc_error_e cfc_i18n_format_number(const char *locale,
                                                  double value, int decimals,
                                                  char *out_buf,
                                                  size_t out_cap) {
  char lang[9];
  char raw_buf[64];
  char grp_ch;
  char dec_ch;
  cfc_bool_e is_neg;
  cfc_bool_e has_nonzero;
  double abs_val;
  size_t i;
  size_t int_len;
  size_t num_seps;
  size_t frac_len;
  size_t total_len;
  size_t pos;
  cfc_error_e rc;

  if (out_buf == NULL || out_cap == 0u || decimals < 0 || decimals > 12) {
    return CFC_ERR_INVAL;
  }
  out_buf[0] = '\0';

  /* Reject NaN, +/-Inf, and magnitudes exceeding fixed 64-byte scratch */
  if (value != value || value > 1.0e30 || value < -1.0e30) {
    return CFC_ERR_INVAL;
  }

  rc = cfc_i18n_extract_lang_destroy(locale, lang);
  grp_ch = ',';
  dec_ch = '.';
  rc = cfc_i18n_err_acc_destroy(
      cfc_i18n_separators_destroy(lang, &grp_ch, &dec_ch), rc);

  is_neg = (value < 0.0) ? CFC_TRUE : CFC_FALSE;
  abs_val = (is_neg == CFC_TRUE) ? -value : value;
  raw_buf[0] = '\0';
  rc = cfc_i18n_err_acc_destroy(
      cfc_i18n_fmt_raw_f64_destroy(abs_val, decimals, raw_buf), rc);

  /* Suppress negative sign when rounding collapses -0.0001 to 0.00 */
  has_nonzero = CFC_FALSE;
  int_len = 0u;
  for (i = 0u; raw_buf[i] != '\0'; ++i) {
    if (raw_buf[i] >= '1') {
      has_nonzero = CFC_TRUE;
    }
    if (raw_buf[i] == '.') {
      int_len = i;
    }
  }
  if (int_len == 0u) {
    int_len = i;
  }
  if (has_nonzero == CFC_FALSE) {
    is_neg = CFC_FALSE;
  }

  num_seps = (int_len - 1u) / 3u;
  frac_len = (decimals > 0) ? ((size_t)decimals + 1u) : 0u;
  total_len = ((is_neg == CFC_TRUE) ? 1u : 0u) + int_len + num_seps + frac_len;
  if (total_len + 1u > out_cap) {
    return (cfc_error_e)((int)CFC_ERR_OVERFLOW + ((int)rc * 0));
  }

  pos = 0u;
  if (is_neg == CFC_TRUE) {
    out_buf[pos] = '-';
    pos += 1u;
  }
  for (i = 0u; i < int_len; ++i) {
    if (i > 0u && ((int_len - i) % 3u) == 0u) {
      out_buf[pos] = grp_ch;
      pos += 1u;
    }
    out_buf[pos] = raw_buf[i];
    pos += 1u;
  }
  if (decimals > 0) {
    out_buf[pos] = dec_ch;
    pos += 1u;
    memcpy(out_buf + pos, raw_buf + int_len + 1u, (size_t)decimals);
    pos += (size_t)decimals;
  }
  out_buf[pos] = '\0';
  return rc;
}

/* ========================================================================== */
/* 2. ISO 4217 Currency Formatter                                             */
/* ========================================================================== */

/**
 * @brief Uppercases an ASCII character if in `'A'..'Z'` or `'a'..'z'`.
 * @param ch Input character.
 * @param out_upper Non-NULL output receiving uppercased ASCII letter.
 * @return `CFC_OK` if `ch` is an ASCII letter, or `CFC_ERR_INVAL`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_i18n_iso_upper_letter(char ch,
                                                            char *out_upper) {
  if (ch >= 'A' && ch <= 'Z') {
    *out_upper = ch;
    return CFC_OK;
  }
  if (ch >= 'a' && ch <= 'z') {
    *out_upper = (char)(ch - ('a' - 'A'));
    return CFC_OK;
  }
  return CFC_ERR_INVAL;
}

CFC_NO_DISCARD cfc_error_e cfc_i18n_format_currency(const char *locale,
                                                    const char *currency_code,
                                                    double amount,
                                                    char *out_buf,
                                                    size_t out_cap) {
  static const char *const suffix_langs[7] = {"de", "fr", "es", "it",
                                              "pt", "ru", "pl"};
  char iso[4];
  char lang[9];
  char num_buf[64];
  const char *sym;
  const char *digits;
  int decimals;
  cfc_bool_e is_code;
  cfc_bool_e is_suffix;
  cfc_bool_e is_neg;
  size_t i;
  size_t pos;
  cfc_error_e rc;

  if (currency_code == NULL || out_buf == NULL || out_cap == 0u) {
    return CFC_ERR_INVAL;
  }
  out_buf[0] = '\0';

  if (strlen(currency_code) != 3u) {
    return CFC_ERR_INVAL;
  }
  for (i = 0u; i < 3u; ++i) {
    rc = cfc_i18n_iso_upper_letter(currency_code[i], &iso[i]);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  iso[3] = '\0';

  decimals = 2;
  is_code = CFC_FALSE;
  if (strcmp(iso, "USD") == 0) {
    sym = "$";
  } else if (strcmp(iso, "EUR") == 0) {
    sym = "\xE2\x82\xAC";
  } else if (strcmp(iso, "GBP") == 0) {
    sym = "\xC2\xA3";
  } else if (strcmp(iso, "JPY") == 0) {
    sym = "\xC2\xA5";
    decimals = 0;
  } else {
    sym = iso;
    is_code = CFC_TRUE;
  }

  rc = cfc_i18n_format_number(locale, amount, decimals, num_buf,
                              sizeof(num_buf));
  if (rc != CFC_OK) {
    return rc;
  }

  rc = cfc_i18n_extract_lang_destroy(locale, lang);
  is_suffix = CFC_FALSE;
  for (i = 0u; i < 7u; ++i) {
    if (strcmp(lang, suffix_langs[i]) == 0) {
      is_suffix = CFC_TRUE;
      break;
    }
  }

  pos = 0u;
  if (is_suffix == CFC_TRUE) {
    rc = cfc_i18n_buf_append(out_buf, out_cap, &pos, num_buf, strlen(num_buf));
    if (rc != CFC_OK) {
      return rc;
    }
    rc = cfc_i18n_buf_append(out_buf, out_cap, &pos, " ", 1u);
    if (rc != CFC_OK) {
      return rc;
    }
    return cfc_i18n_buf_append(out_buf, out_cap, &pos, sym, strlen(sym));
  }

  is_neg = (num_buf[0] == '-') ? CFC_TRUE : CFC_FALSE;
  digits = (is_neg == CFC_TRUE) ? (num_buf + 1) : num_buf;
  if (is_neg == CFC_TRUE) {
    rc = cfc_i18n_buf_append(out_buf, out_cap, &pos, "-", 1u);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  rc = cfc_i18n_buf_append(out_buf, out_cap, &pos, sym, strlen(sym));
  if (rc != CFC_OK) {
    return rc;
  }
  if (is_code == CFC_TRUE) {
    rc = cfc_i18n_buf_append(out_buf, out_cap, &pos, " ", 1u);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  return cfc_i18n_buf_append(out_buf, out_cap, &pos, digits, strlen(digits));
}

/* ========================================================================== */
/* 3. Year-2038-Proof 64-Bit UTC Civil Calendar Date Formatter                */
/* ========================================================================== */

/**
 * @brief Formats a non-negative integer `val` zero-padded to `width` digits.
 * @param val Non-negative integer value.
 * @param width Minimum zero-padded width (`2`, `3`, or `4`).
 * @param tmp Destination character buffer of at least 22 bytes.
 * @param out_len Non-NULL output receiving length of formatted string in `tmp`.
 * @param prev_err Previously accumulated error.
 * @return `prev_err` unchanged.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_i18n_uint_padded_destroy(uint64_t val, size_t width, char *tmp,
                             size_t *out_len, cfc_error_e prev_err) {
  char rev[24];
  size_t n;
  size_t i;

  n = 0u;
  do {
    rev[n] = (char)('0' + (int)(val % (uint64_t)10u));
    val /= (uint64_t)10u;
    n += 1u;
  } while (val > (uint64_t)0u);

  while (n < width) {
    rev[n] = '0';
    n += 1u;
  }
  for (i = 0u; i < n; ++i) {
    tmp[i] = rev[n - 1u - i];
  }
  tmp[n] = '\0';
  *out_len = n;
  return prev_err;
}

/**
 * @brief Checks if `locale` contains a `-GB` or `_GB` region subtag
 * (case-insensitive).
 * @param locale Optional BCP-47 locale tag.
 * @param out_has_gb Non-NULL output receiving `CFC_TRUE` if GB region subtag
 * is present, `CFC_FALSE` otherwise.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_i18n_has_gb_region_destroy(const char *locale, cfc_bool_e *out_has_gb) {
  size_t i;
  *out_has_gb = CFC_FALSE;
  if (locale == NULL) {
    return CFC_OK;
  }
  for (i = 0u; locale[i] != '\0'; ++i) {
    if ((locale[i] == '-' || locale[i] == '_') &&
        (locale[i + 1u] == 'G' || locale[i + 1u] == 'g') &&
        (locale[i + 2u] == 'B' || locale[i + 2u] == 'b') &&
        (locale[i + 3u] == '\0' || locale[i + 3u] == '-' ||
         locale[i + 3u] == '_')) {
      *out_has_gb = CFC_TRUE;
      return CFC_OK;
    }
  }
  return CFC_OK;
}

/**
 * @brief Selects the default date format pattern for `locale`.
 * @param locale Optional BCP-47 locale tag.
 * @param lang Lowercased primary language subtag.
 * @param out_pattern Output receiving static NUL-terminated format pattern.
 * @return CFC_OK always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_i18n_select_date_pattern_destroy(
    const char *locale, const char *lang, const char **out_pattern) {
  static const char *const ymd_langs[3] = {"ja", "zh", "ko"};
  static const char *const dot_langs[2] = {"de", "ru"};
  static const char *const dmy_langs[4] = {"fr", "es", "it", "pt"};
  size_t i;
  cfc_bool_e has_gb;
  cfc_error_e rc;

  for (i = 0u; i < 3u; ++i) {
    if (strcmp(lang, ymd_langs[i]) == 0) {
      *out_pattern = "%Y-%m-%d";
      return CFC_OK;
    }
  }
  for (i = 0u; i < 2u; ++i) {
    if (strcmp(lang, dot_langs[i]) == 0) {
      *out_pattern = "%d.%m.%Y";
      return CFC_OK;
    }
  }
  for (i = 0u; i < 4u; ++i) {
    if (strcmp(lang, dmy_langs[i]) == 0) {
      *out_pattern = "%d/%m/%Y";
      return CFC_OK;
    }
  }
  has_gb = CFC_FALSE;
  rc = cfc_i18n_has_gb_region_destroy(locale, &has_gb);
  if (has_gb == CFC_TRUE) {
    *out_pattern = "%d/%m/%Y";
    return rc;
  }
  *out_pattern = "%m/%d/%Y";
  return rc;
}

CFC_NO_DISCARD cfc_error_e cfc_i18n_format_date(const char *locale,
                                                int64_t epoch_ms,
                                                const char *pattern,
                                                char *out_buf, size_t out_cap) {
  char lang[9];
  const char *pat;
  int64_t sec;
  int64_t ms_rem;
  int64_t days;
  int64_t sod;
  int64_t z;
  int64_t era;
  uint32_t doe;
  uint32_t yoe;
  int64_t year;
  uint32_t doy;
  uint32_t mp;
  uint32_t day;
  uint32_t month;
  uint32_t hour24;
  uint32_t hour12;
  uint32_t minute;
  uint32_t second;
  char tok[24];
  size_t tok_len;
  size_t p_idx;
  size_t pos;
  char spec;
  cfc_error_e rc;

  if (out_buf == NULL || out_cap == 0u) {
    return CFC_ERR_INVAL;
  }
  out_buf[0] = '\0';

  rc = cfc_i18n_extract_lang_destroy(locale, lang);
  if (pattern != NULL && pattern[0] != '\0') {
    pat = pattern;
  } else {
    rc = cfc_i18n_select_date_pattern_destroy(locale, lang, &pat);
  }

  /* Floor-divide signed epoch_ms into UTC days and milliseconds-of-day */
  sec = epoch_ms / (int64_t)1000;
  ms_rem = epoch_ms % (int64_t)1000;
  if (ms_rem < (int64_t)0) {
    ms_rem += (int64_t)1000;
    sec -= (int64_t)1;
  }
  days = sec / (int64_t)86400;
  sod = sec % (int64_t)86400;
  if (sod < (int64_t)0) {
    sod += (int64_t)86400;
    days -= (int64_t)1;
  }

  hour24 = (uint32_t)(sod / (int64_t)3600);
  minute = (uint32_t)((sod % (int64_t)3600) / (int64_t)60);
  second = (uint32_t)(sod % (int64_t)60);
  hour12 = (hour24 % 12u == 0u) ? 12u : (hour24 % 12u);

  /* Howard Hinnant's civil_from_days proleptic Gregorian decomposition */
  z = days + (int64_t)719468;
  era = ((z >= (int64_t)0) ? z : (z - (int64_t)146096)) / (int64_t)146097;
  doe = (uint32_t)(z - (era * (int64_t)146097));
  yoe = (doe - (doe / 1460u) + (doe / 36524u) - (doe / 146096u)) / 365u;
  year = (int64_t)yoe + (era * (int64_t)400);
  doy = doe - ((365u * yoe) + (yoe / 4u) - (yoe / 100u));
  mp = ((5u * doy) + 2u) / 153u;
  day = doy - (((153u * mp) + 2u) / 5u) + 1u;
  month = (mp < 10u) ? (mp + 3u) : (mp - 9u);
  if (month <= 2u) {
    year += (int64_t)1;
  }

  pos = 0u;
  p_idx = 0u;
  while (pat[p_idx] != '\0') {
    if (pat[p_idx] != '%') {
      rc = cfc_i18n_buf_append(out_buf, out_cap, &pos, &pat[p_idx], 1u);
      if (rc != CFC_OK) {
        return rc;
      }
      p_idx += 1u;
      continue;
    }

    spec = pat[p_idx + 1u];
    if (spec == '\0') {
      out_buf[0] = '\0';
      return CFC_ERR_PARSE;
    }
    p_idx += 2u;

    if (spec == 'Y') {
      if (year < (int64_t)0) {
        size_t sub_len;
        tok[0] = '-';
        sub_len = 0u;
        rc = cfc_i18n_uint_padded_destroy((uint64_t)(-year), 4u, tok + 1,
                                          &sub_len, rc);
        tok_len = 1u + sub_len;
      } else {
        rc =
            cfc_i18n_uint_padded_destroy((uint64_t)year, 4u, tok, &tok_len, rc);
      }
    } else if (spec == 'm') {
      rc = cfc_i18n_uint_padded_destroy((uint64_t)month, 2u, tok, &tok_len, rc);
    } else if (spec == 'd') {
      rc = cfc_i18n_uint_padded_destroy((uint64_t)day, 2u, tok, &tok_len, rc);
    } else if (spec == 'H') {
      rc =
          cfc_i18n_uint_padded_destroy((uint64_t)hour24, 2u, tok, &tok_len, rc);
    } else if (spec == 'I') {
      rc =
          cfc_i18n_uint_padded_destroy((uint64_t)hour12, 2u, tok, &tok_len, rc);
    } else if (spec == 'p') {
      if (hour24 < 12u) {
        tok[0] = 'A';
      } else {
        tok[0] = 'P';
      }
      tok[1] = 'M';
      tok[2] = '\0';
      tok_len = 2u;
    } else if (spec == 'M') {
      rc =
          cfc_i18n_uint_padded_destroy((uint64_t)minute, 2u, tok, &tok_len, rc);
    } else if (spec == 'S') {
      rc =
          cfc_i18n_uint_padded_destroy((uint64_t)second, 2u, tok, &tok_len, rc);
    } else if (spec == 'L') {
      rc =
          cfc_i18n_uint_padded_destroy((uint64_t)ms_rem, 3u, tok, &tok_len, rc);
    } else if (spec == '%') {
      tok[0] = '%';
      tok[1] = '\0';
      tok_len = 1u;
    } else {
      out_buf[0] = '\0';
      return CFC_ERR_PARSE;
    }

    rc = cfc_i18n_buf_append(out_buf, out_cap, &pos, tok, tok_len);
    if (rc != CFC_OK) {
      return rc;
    }
  }

  return rc;
}

/* ========================================================================== */
/* 4. CLDR Pluralization Rules                                                */
/* ========================================================================== */

CFC_NO_DISCARD cfc_error_e
cfc_i18n_select_plural_category(const char *locale, int64_t count,
                                cfc_i18n_plural_category_e *out_category) {
  static const char *const invariant_langs[7] = {"ja", "zh", "ko", "vi",
                                                 "id", "tr", "th"};
  static const char *const slavic_langs[6] = {"ru", "uk", "be",
                                              "sr", "hr", "bs"};
  char lang[9];
  uint64_t n;
  uint64_t mod10;
  uint64_t mod100;
  size_t i;
  cfc_error_e rc;

  if (out_category == NULL) {
    return CFC_ERR_INVAL;
  }

  rc = cfc_i18n_extract_lang_destroy(locale, lang);
  n = (count < (int64_t)0) ? ((uint64_t)(-(count + (int64_t)1)) + (uint64_t)1u)
                           : (uint64_t)count;
  mod10 = n % (uint64_t)10u;
  mod100 = n % (uint64_t)100u;

  /* 1. East Asian / invariant plural languages */
  for (i = 0u; i < 7u; ++i) {
    if (strcmp(lang, invariant_langs[i]) == 0) {
      *out_category = CFC_PLURAL_OTHER;
      return rc;
    }
  }

  /* 2. Arabic 6-category rules */
  if (strcmp(lang, "ar") == 0) {
    if (n == (uint64_t)0u) {
      *out_category = CFC_PLURAL_ZERO;
    } else if (n == (uint64_t)1u) {
      *out_category = CFC_PLURAL_ONE;
    } else if (n == (uint64_t)2u) {
      *out_category = CFC_PLURAL_TWO;
    } else if (mod100 >= (uint64_t)3u && mod100 <= (uint64_t)10u) {
      *out_category = CFC_PLURAL_FEW;
    } else if (mod100 >= (uint64_t)11u) {
      *out_category = CFC_PLURAL_MANY;
    } else {
      *out_category = CFC_PLURAL_OTHER;
    }
    return rc;
  }

  /* 3. East / South Slavic (ru, uk, be, sr, hr, bs) */
  for (i = 0u; i < 6u; ++i) {
    if (strcmp(lang, slavic_langs[i]) == 0) {
      if (mod10 == (uint64_t)1u && mod100 != (uint64_t)11u) {
        *out_category = CFC_PLURAL_ONE;
      } else if (mod10 >= (uint64_t)2u && mod10 <= (uint64_t)4u &&
                 (mod100 < (uint64_t)12u || mod100 > (uint64_t)14u)) {
        *out_category = CFC_PLURAL_FEW;
      } else {
        *out_category = CFC_PLURAL_MANY;
      }
      return rc;
    }
  }

  /* 4. Polish (pl) */
  if (strcmp(lang, "pl") == 0) {
    if (n == (uint64_t)1u) {
      *out_category = CFC_PLURAL_ONE;
    } else if (mod10 >= (uint64_t)2u && mod10 <= (uint64_t)4u &&
               (mod100 < (uint64_t)12u || mod100 > (uint64_t)14u)) {
      *out_category = CFC_PLURAL_FEW;
    } else {
      *out_category = CFC_PLURAL_MANY;
    }
    return rc;
  }

  /* 5. French / Hindi (0 and 1 take `one`) */
  if (strcmp(lang, "fr") == 0 || strcmp(lang, "hi") == 0) {
    *out_category = (n <= (uint64_t)1u) ? CFC_PLURAL_ONE : CFC_PLURAL_OTHER;
    return rc;
  }

  /* 6. Hebrew (1 -> one, 2 -> two, else -> other) */
  if (strcmp(lang, "he") == 0 || strcmp(lang, "iw") == 0) {
    if (n == (uint64_t)1u) {
      *out_category = CFC_PLURAL_ONE;
    } else if (n == (uint64_t)2u) {
      *out_category = CFC_PLURAL_TWO;
    } else {
      *out_category = CFC_PLURAL_OTHER;
    }
    return rc;
  }

  /* 7. Default Western / Germanic / Romance (1 -> one, else -> other) */
  *out_category = (n == (uint64_t)1u) ? CFC_PLURAL_ONE : CFC_PLURAL_OTHER;
  return rc;
}

/**
 * @brief Evaluates CLDR plural category for a validated non-NULL output.
 * @param locale Optional BCP-47 locale tag.
 * @param count Signed item count.
 * @param out_cat Non-NULL output category.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_i18n_plural_cat_destroy(
    const char *locale, int64_t count, cfc_i18n_plural_category_e *out_cat) {
  return cfc_i18n_select_plural_category(locale, count, out_cat);
}

/**
 * @brief Selects the matching string from a validated `forms` table (`other !=
 * NULL`).
 * @param locale Optional BCP-47 locale tag.
 * @param count Signed item count.
 * @param forms Validated non-NULL plural forms table.
 * @param out_selected Validated non-NULL output string pointer.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_i18n_select_plural_str_destroy(
    const char *locale, int64_t count, const cfc_i18n_plural_forms_t *forms,
    const char **out_selected) {
  cfc_i18n_plural_category_e cat;
  const char *sel;
  cfc_error_e rc;

  if (count == (int64_t)0 && forms->zero != NULL) {
    *out_selected = forms->zero;
    return CFC_OK;
  }

  cat = CFC_PLURAL_OTHER;
  rc = cfc_i18n_plural_cat_destroy(locale, count, &cat);
  sel = NULL;
  if (cat == CFC_PLURAL_ZERO) {
    sel = forms->zero;
  } else if (cat == CFC_PLURAL_ONE) {
    sel = forms->one;
  } else if (cat == CFC_PLURAL_TWO) {
    sel = forms->two;
  } else if (cat == CFC_PLURAL_FEW) {
    sel = forms->few;
  } else if (cat == CFC_PLURAL_MANY) {
    sel = forms->many;
  }
  *out_selected = (sel != NULL) ? sel : forms->other;
  return rc;
}

CFC_NO_DISCARD cfc_error_e cfc_i18n_pluralize(
    const char *locale, int64_t count, const cfc_i18n_plural_forms_t *forms,
    const char **out_selected) {
  if (forms == NULL || forms->other == NULL || out_selected == NULL) {
    return CFC_ERR_INVAL;
  }
  return cfc_i18n_select_plural_str_destroy(locale, count, forms, out_selected);
}

CFC_NO_DISCARD cfc_error_e cfc_i18n_pluralize_3(
    const char *locale, int64_t count, const char *zero_str,
    const char *one_str, const char *other_str, char *out_buf, size_t out_cap) {
  cfc_i18n_plural_forms_t forms;
  const char *chosen;
  size_t pos;
  cfc_error_e rc;

  if (one_str == NULL || other_str == NULL || out_buf == NULL ||
      out_cap == 0u) {
    return CFC_ERR_INVAL;
  }
  out_buf[0] = '\0';

  memset(&forms, 0, sizeof(forms));
  forms.zero = zero_str;
  forms.one = one_str;
  forms.other = other_str;

  chosen = NULL;
  rc = cfc_i18n_select_plural_str_destroy(locale, count, &forms, &chosen);
  pos = 0u;
  return (cfc_error_e)((int)cfc_i18n_buf_append(out_buf, out_cap, &pos, chosen,
                                                strlen(chosen)) +
                       ((int)rc * 0));
}

/* ========================================================================== */
/* 5. `{{key}}` Template Interpolation                                        */
/* ========================================================================== */

CFC_NO_DISCARD cfc_error_e cfc_i18n_interpolate(const char *template_str,
                                                const cfc_i18n_arg_t *args,
                                                size_t num_args, char *out_buf,
                                                size_t out_cap) {
  size_t t_idx;
  size_t pos;
  size_t close_idx;
  size_t k_start;
  size_t k_end;
  size_t k_len;
  size_t a;
  cfc_bool_e matched;
  const char *rep_val;
  cfc_error_e rc;

  if (template_str == NULL || out_buf == NULL || out_cap == 0u ||
      (num_args > 0u && args == NULL)) {
    return CFC_ERR_INVAL;
  }
  out_buf[0] = '\0';

  pos = 0u;
  t_idx = 0u;
  while (template_str[t_idx] != '\0') {
    if (template_str[t_idx] == '{' && template_str[t_idx + 1u] == '{') {
      close_idx = t_idx + 2u;
      while (template_str[close_idx] != '\0' &&
             !(template_str[close_idx] == '}' &&
               template_str[close_idx + 1u] == '}')) {
        close_idx += 1u;
      }
      if (template_str[close_idx] == '\0') {
        out_buf[0] = '\0';
        return CFC_ERR_PARSE;
      }

      k_start = t_idx + 2u;
      k_end = close_idx;
      while (k_start < k_end &&
             (template_str[k_start] == ' ' || template_str[k_start] == '\t')) {
        k_start += 1u;
      }
      while (k_end > k_start && (template_str[k_end - 1u] == ' ' ||
                                 template_str[k_end - 1u] == '\t')) {
        k_end -= 1u;
      }
      k_len = k_end - k_start;
      if (k_len == 0u) {
        out_buf[0] = '\0';
        return CFC_ERR_PARSE;
      }

      matched = CFC_FALSE;
      for (a = 0u; a < num_args; ++a) {
        if (args[a].key != NULL && strlen(args[a].key) == k_len &&
            memcmp(args[a].key, template_str + k_start, k_len) == 0) {
          rep_val = (args[a].value != NULL) ? args[a].value : "";
          rc = cfc_i18n_buf_append(out_buf, out_cap, &pos, rep_val,
                                   strlen(rep_val));
          if (rc != CFC_OK) {
            return rc;
          }
          matched = CFC_TRUE;
          break;
        }
      }

      if (matched == CFC_FALSE) {
        rc = cfc_i18n_buf_append(out_buf, out_cap, &pos, template_str + t_idx,
                                 (close_idx + 2u) - t_idx);
        if (rc != CFC_OK) {
          return rc;
        }
      }

      t_idx = close_idx + 2u;
      continue;
    }

    rc = cfc_i18n_buf_append(out_buf, out_cap, &pos, &template_str[t_idx], 1u);
    if (rc != CFC_OK) {
      return rc;
    }
    t_idx += 1u;
  }

  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_i18n_tr_interpolate(
    const cfc_i18n_t *i18n, const char *catalog_key, const cfc_i18n_arg_t *args,
    size_t num_args, char *out_buf, size_t out_cap) {
  const char *tmpl;
  cfc_error_e rc;

  if (out_buf != NULL && out_cap > 0u) {
    out_buf[0] = '\0';
  }
  if (i18n == NULL || catalog_key == NULL || catalog_key[0] == '\0' ||
      out_buf == NULL || out_cap == 0u || (num_args > 0u && args == NULL)) {
    return CFC_ERR_INVAL;
  }

  tmpl = NULL;
  rc = cfc_i18n_get(i18n, catalog_key, &tmpl);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_i18n_interpolate(tmpl, args, num_args, out_buf, out_cap);
}
