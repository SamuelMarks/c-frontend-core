/**
 * @file i18n.h
 * @brief Headless Internationalization (I18n), BCP-47 RTL detection, JSON
 * translation catalogs, CLDR pluralization, template interpolation, and
 * locale-aware number/currency/date formatters.
 *
 * Unifies and supersedes `cmn/a11y_i18n.h` and `c-multiplatform`'s
 * `ui_i18n.h` without global `setlocale` state mutation or 32-bit `time_t`
 * Year-2038 overflow.
 */

#ifndef CFC_I18N_H
#define CFC_I18N_H

/* clang-format off */
#include "cfc/export.h"
#include "cfc/types.h"
#include "cfc/error.h"
#ifndef CFC_NO_SIGNALS
#include "cfc/signals.h"
#endif
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Configuration options for `cfc_i18n_create`.
 */
typedef struct cfc_i18n_config {
  /**
   * @brief Initial active BCP-47 locale tag (e.g., `"en-US"`, `"ar-SA"`).
   * When NULL or empty, defaults to `"en-US"`.
   */
  const char *default_locale;
  /**
   * @brief Fallback BCP-47 locale tag searched after the active locale and its
   * primary language subtag. When NULL, defaults to `"en"`; pass `""` to
   * disable fallback lookup.
   */
  const char *fallback_locale;
  /** @brief Optional custom allocator (NULL uses system `malloc`/`free`). */
  const cfc_allocator_t *allocator;
#ifndef CFC_NO_SIGNALS
  /**
   * @brief Optional signal graph owning reactive `locale_signal` and
   * `rtl_signal` (NULL uses the default global graph).
   */
  cfc_signal_graph_t *signal_graph;
#else
  /** @brief Reserved placeholder when `CFC_NO_SIGNALS` is defined. */
  void *signal_graph;
#endif
} cfc_i18n_config_t;

/**
 * @brief CLDR cardinal plural category classification.
 */
typedef enum cfc_i18n_plural_category {
  /** @brief CLDR `zero` category (e.g., Arabic `n == 0`). */
  CFC_PLURAL_ZERO = 0,
  /** @brief CLDR `one` category (e.g., English `n == 1`, Slavic `21`, French
     `0..1`). */
  CFC_PLURAL_ONE = 1,
  /** @brief CLDR `two` category (e.g., Arabic/Hebrew `n == 2`). */
  CFC_PLURAL_TWO = 2,
  /** @brief CLDR `few` category (e.g., Slavic `2..4`, Arabic `3..10`). */
  CFC_PLURAL_FEW = 3,
  /** @brief CLDR `many` category (e.g., Slavic `0, 5..20`, Arabic `11..99`). */
  CFC_PLURAL_MANY = 4,
  /** @brief CLDR `other` catch-all category. */
  CFC_PLURAL_OTHER = 5
} cfc_i18n_plural_category_e;

/**
 * @brief Six-slot CLDR plural forms table passed to `cfc_i18n_pluralize`.
 *
 * Only `other` is required to be non-NULL; any NULL category slot falls back
 * automatically to `other`. If `zero` is non-NULL and `count == 0`, `zero` is
 * selected across all locales (enabling explicit `"No items"` overrides).
 */
typedef struct cfc_i18n_plural_forms {
  /** @brief Optional string for `zero` (`count == 0`). */
  const char *zero;
  /** @brief Optional string for `one`. */
  const char *one;
  /** @brief Optional string for `two`. */
  const char *two;
  /** @brief Optional string for `few`. */
  const char *few;
  /** @brief Optional string for `many`. */
  const char *many;
  /** @brief Required fallback string for `other`. */
  const char *other;
} cfc_i18n_plural_forms_t;

/**
 * @brief Named key-value placeholder argument for `cfc_i18n_interpolate` and
 * `cfc_i18n_tr_interpolate` (substituting `{{key}}` tokens).
 */
typedef struct cfc_i18n_arg {
  /** @brief Placeholder identifier matched inside `{{key}}`. */
  const char *key;
  /** @brief Replacement string value (NULL is treated as `""`). */
  const char *value;
} cfc_i18n_arg_t;

/* ========================================================================== */
/* Lifecycle & Optional Default Singleton                                     */
/* ========================================================================== */

/**
 * @brief Creates a headless internationalization (`cfc_i18n_t`) engine.
 * @param config Optional configuration (NULL uses `"en-US"` with `"en"`
 * fallback and system allocator).
 * @param out_i18n Non-NULL output pointer receiving the created handle.
 * @return `CFC_OK`, `CFC_ERR_INVAL`, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_i18n_create(const cfc_i18n_config_t *config, cfc_i18n_t **out_i18n);

/**
 * @brief Destroys an internationalization engine and nulls `*i18n`.
 *
 * Safe and idempotent when `*i18n == NULL`. If `*i18n` is currently installed
 * as the process-wide default instance, the default pointer is cleared.
 *
 * @param i18n Non-NULL address of a `cfc_i18n_t *` pointer.
 * @return `CFC_OK` or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_i18n_destroy(cfc_i18n_t **i18n);

/**
 * @brief Retrieves the process-wide default `cfc_i18n_t` singleton, lazily
 * creating one with default configuration if none is installed.
 * @param out_i18n Non-NULL output receiving the borrowed singleton pointer.
 * @return `CFC_OK`, `CFC_ERR_INVAL`, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_i18n_get_default(cfc_i18n_t **out_i18n);

/**
 * @brief Installs an externally managed `cfc_i18n_t *` (or NULL) as the
 * process-wide default singleton, destroying any previously auto-created
 * default singleton first.
 * @param i18n Borrowed `cfc_i18n_t *` to install, or NULL to clear.
 * @return `CFC_OK` on success, or cleanup error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_i18n_set_default(cfc_i18n_t *i18n);

/**
 * @brief Resets the process-wide default `cfc_i18n_t` singleton, destroying it
 * if it was lazily auto-created by `cfc_i18n_get_default`.
 * @return `CFC_OK` on success, or cleanup error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_i18n_reset_default(void);

/* ========================================================================== */
/* Locale Management, BCP-47 RTL Detection & Reactive Signals                 */
/* ========================================================================== */

/**
 * @brief Switches the active locale (e.g., `"ar-SA"`, `"fr-CA"`) and
 * reactively updates the locale and RTL signals.
 * @param i18n Non-NULL i18n handle.
 * @param locale Non-NULL, non-empty BCP-47 locale identifier.
 * @return `CFC_OK`, `CFC_ERR_INVAL`, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_i18n_set_locale(cfc_i18n_t *i18n,
                                                          const char *locale);

/**
 * @brief Retrieves the currently active BCP-47 locale string.
 * @param i18n Non-NULL i18n handle.
 * @param out_locale Non-NULL output receiving borrowed NUL-terminated locale.
 * @return `CFC_OK` or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_i18n_get_locale(const cfc_i18n_t *i18n, const char **out_locale);

/**
 * @brief Configures the fallback BCP-47 locale searched when a key is absent
 * from the active locale and its primary language subtag.
 * @param i18n Non-NULL i18n handle.
 * @param fallback_locale Fallback locale tag, or NULL / `""` to disable
 * fallback lookup.
 * @return `CFC_OK`, `CFC_ERR_INVAL`, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_i18n_set_fallback_locale(cfc_i18n_t *i18n, const char *fallback_locale);

/**
 * @brief Retrieves the configured fallback locale string (`""` if disabled).
 * @param i18n Non-NULL i18n handle.
 * @param out_fallback_locale Non-NULL output receiving borrowed string.
 * @return `CFC_OK` or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_i18n_get_fallback_locale(
    const cfc_i18n_t *i18n, const char **out_fallback_locale);

/**
 * @brief Determines whether a BCP-47 locale tag uses Right-To-Left (RTL) script
 * directionality.
 *
 * Recognizes explicit script subtags (`-Arab`, `-Hebr`, `-Thaa`, `-Syrc` vs
 * explicit LTR `-Latn`, `-Cyrl`) as well as primary RTL language subtags (`ar`,
 * `he`, `iw`, `fa`, `ur`, `yi`, `ji`, `dv`, `ps`, `ku`, `sd`, `ug`).
 *
 * @param locale Non-NULL BCP-47 locale string.
 * @param out_is_rtl Non-NULL output receiving `CFC_TRUE` for RTL or
 * `CFC_FALSE` for LTR.
 * @return `CFC_OK` or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_i18n_is_rtl_locale(const char *locale, cfc_bool_e *out_is_rtl);

/**
 * @brief Queries whether `i18n`'s currently active locale is Right-To-Left.
 * @param i18n Non-NULL i18n handle.
 * @param out_is_rtl Non-NULL output receiving `CFC_TRUE` or `CFC_FALSE`.
 * @return `CFC_OK` or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_i18n_is_rtl(const cfc_i18n_t *i18n,
                                                      cfc_bool_e *out_is_rtl);

/**
 * @brief Retrieves the reactive `CFC_SIGNAL_TYPE_STRING` signal tracking the
 * active locale tag (owned by `i18n`).
 * @param i18n Non-NULL i18n handle.
 * @param out_signal Non-NULL output receiving borrowed `cfc_signal_t *`.
 * @return `CFC_OK`, `CFC_ERR_INVAL`, `CFC_ERR_NOMEM`, or
 * `CFC_ERR_UNSUPPORTED` when `CFC_NO_SIGNALS` is defined.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_i18n_get_locale_signal(cfc_i18n_t *i18n, cfc_signal_t **out_signal);

/**
 * @brief Retrieves the reactive `CFC_SIGNAL_TYPE_BOOL` signal tracking whether
 * the active locale is RTL (owned by `i18n`).
 * @param i18n Non-NULL i18n handle.
 * @param out_signal Non-NULL output receiving borrowed `cfc_signal_t *`.
 * @return `CFC_OK`, `CFC_ERR_INVAL`, `CFC_ERR_NOMEM`, or
 * `CFC_ERR_UNSUPPORTED` when `CFC_NO_SIGNALS` is defined.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_i18n_get_rtl_signal(cfc_i18n_t *i18n, cfc_signal_t **out_signal);

/* ========================================================================== */
/* JSON Translation Catalogs & Fallback-Chain Lookup                          */
/* ========================================================================== */

/**
 * @brief Inserts or updates a translation entry inside `locale`'s catalog.
 * @param i18n Non-NULL i18n handle.
 * @param locale Target locale tag, or NULL to use `i18n`'s active locale.
 * @param key Non-NULL, non-empty dot-delimited translation key.
 * @param value Non-NULL translated UTF-8 string.
 * @return `CFC_OK`, `CFC_ERR_INVAL`, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_i18n_set(cfc_i18n_t *i18n,
                                                   const char *locale,
                                                   const char *key,
                                                   const char *value);

/**
 * @brief Parses a JSON translation catalog string via `cdd-c` and merges all
 * entries into `locale`'s catalog.
 *
 * Supports both flat keys (`{"auth.login": "Sign in"}`) and arbitrarily nested
 * JSON objects (`{"auth": {"login": "Sign in"}}`, flattened with `.`).
 *
 * @param i18n Non-NULL i18n handle.
 * @param locale Non-NULL, non-empty locale tag for this catalog.
 * @param json_string Non-NULL UTF-8 JSON object text.
 * @return `CFC_OK`, `CFC_ERR_INVAL`, `CFC_ERR_PARSE`, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_i18n_load_catalog_json(
    cfc_i18n_t *i18n, const char *locale, const char *json_string);

/**
 * @brief Reads a UTF-8 JSON catalog file from disk via `c-fs` and loads its
 * translations into `locale`'s catalog.
 * @param i18n Non-NULL i18n handle.
 * @param locale Non-NULL, non-empty locale tag for this catalog.
 * @param file_path Non-NULL, non-empty UTF-8 filesystem path.
 * @return `CFC_OK`, `CFC_ERR_INVAL`, `CFC_ERR_NOT_FOUND`, `CFC_ERR_IO`,
 * `CFC_ERR_PARSE`, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_i18n_load_catalog_file(
    cfc_i18n_t *i18n, const char *locale, const char *file_path);

/**
 * @brief Resolves `key` across the fallback chain:
 * active locale (e.g. `"fr-CA"`) -> active base language (`"fr"`) -> fallback
 * locale (`"en-US"`) -> fallback base language (`"en"`).
 *
 * On `CFC_ERR_NOT_FOUND`, `*out_str` is set to `key` as a safe display
 * fallback while returning `CFC_ERR_NOT_FOUND` so callers can detect missing
 * keys.
 *
 * @param i18n Non-NULL i18n handle.
 * @param key Non-NULL, non-empty translation key.
 * @param out_str Non-NULL output receiving borrowed translated UTF-8 string.
 * @return `CFC_OK`, `CFC_ERR_NOT_FOUND`, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_i18n_get(const cfc_i18n_t *i18n,
                                                   const char *key,
                                                   const char **out_str);

/**
 * @brief Resolves `key` across the fallback chain, returning `CFC_OK` with
 * `*out_str = key` when no catalog contains `key` (`cmn_i18n_get` parity).
 * @param i18n Non-NULL i18n handle.
 * @param key Non-NULL, non-empty translation key.
 * @param out_str Non-NULL output receiving borrowed translated string or `key`.
 * @return `CFC_OK` or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_i18n_get_or_key(
    const cfc_i18n_t *i18n, const char *key, const char **out_str);

/* ========================================================================== */
/* Locale-Aware Number, Currency, Date, Pluralization & Template Formatters   */
/* ========================================================================== */

/**
 * @brief Formats a finite floating-point number with locale-appropriate
 * thousands grouping and decimal separators.
 * @param locale BCP-47 locale tag (NULL or `""` defaults to `"en-US"`).
 * @param value Finite numeric value to format.
 * @param decimals Decimal places in `[0, 12]`.
 * @param out_buf Non-NULL destination character buffer.
 * @param out_cap Capacity of `out_buf` in bytes (including NUL).
 * @return `CFC_OK`, `CFC_ERR_INVAL`, or `CFC_ERR_OVERFLOW`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_i18n_format_number(const char *locale,
                                                             double value,
                                                             int decimals,
                                                             char *out_buf,
                                                             size_t out_cap);

/**
 * @brief Formats a monetary amount using ISO 4217 symbol/code placement and
 * currency-specific decimal precision (`USD` `$`, `EUR` `€`, `GBP` `£`,
 * `JPY` `¥` with 0 decimals, or 3-letter ISO 4217 code fallback).
 * @param locale BCP-47 locale tag (NULL or `""` defaults to `"en-US"`).
 * @param currency_code Non-NULL 3-letter ASCII ISO 4217 currency code.
 * @param amount Finite monetary amount.
 * @param out_buf Non-NULL destination character buffer.
 * @param out_cap Capacity of `out_buf` in bytes (including NUL).
 * @return `CFC_OK`, `CFC_ERR_INVAL`, or `CFC_ERR_OVERFLOW`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_i18n_format_currency(const char *locale, const char *currency_code,
                         double amount, char *out_buf, size_t out_cap);

/**
 * @brief Formats a 64-bit UTC Unix timestamp in milliseconds using portable
 * Year-2038-proof civil calendar arithmetic.
 *
 * Supported tokens: `%Y` (year), `%m` (month `01..12`), `%d` (day `01..31`),
 * `%H` (24h hour `00..23`), `%I` (12h hour `01..12`), `%p` (`AM`/`PM`),
 * `%M` (minute `00..59`), `%S` (second `00..59`), `%L` (millisecond
 * `000..999`), and `%%` (literal `%`). When `pattern` is NULL or `""`, selects
 * a locale-appropriate default date pattern (`%m/%d/%Y`, `%d.%m.%Y`,
 * `%d/%m/%Y`, or `%Y-%m-%d`).
 *
 * @param locale BCP-47 locale tag (NULL or `""` defaults to `"en-US"`).
 * @param epoch_ms Signed 64-bit milliseconds since `1970-01-01T00:00:00Z`.
 * @param pattern Optional format pattern string (NULL/`""` uses locale
 * default).
 * @param out_buf Non-NULL destination character buffer.
 * @param out_cap Capacity of `out_buf` in bytes (including NUL).
 * @return `CFC_OK`, `CFC_ERR_INVAL`, `CFC_ERR_PARSE`, or `CFC_ERR_OVERFLOW`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_i18n_format_date(const char *locale,
                                                           int64_t epoch_ms,
                                                           const char *pattern,
                                                           char *out_buf,
                                                           size_t out_cap);

/**
 * @brief Evaluates CLDR integer plural rules for `locale` and `count`.
 * @param locale BCP-47 locale tag (NULL or `""` defaults to `"en-US"`).
 * @param count Signed item count.
 * @param out_category Non-NULL output receiving `cfc_i18n_plural_category_e`.
 * @return `CFC_OK` or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_i18n_select_plural_category(const char *locale, int64_t count,
                                cfc_i18n_plural_category_e *out_category);

/**
 * @brief Selects the localized plural string from `forms` according to CLDR
 * plural rules for `locale` and `count`.
 * @param locale BCP-47 locale tag (NULL or `""` defaults to `"en-US"`).
 * @param count Signed item count.
 * @param forms Non-NULL plural form table (`forms->other` must be non-NULL).
 * @param out_selected Non-NULL output receiving borrowed selected string.
 * @return `CFC_OK` or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_i18n_pluralize(
    const char *locale, int64_t count, const cfc_i18n_plural_forms_t *forms,
    const char **out_selected);

/**
 * @brief Three-form (`zero` / `one` / `other`) convenience pluralizer writing
 * into `out_buf` (`ui_i18n_pluralize` parity).
 * @param locale BCP-47 locale tag (NULL or `""` defaults to `"en-US"`).
 * @param count Signed item count.
 * @param zero_str Optional string for `count == 0` (may be NULL).
 * @param one_str Non-NULL string for `one`.
 * @param other_str Non-NULL string for `other`.
 * @param out_buf Non-NULL destination character buffer.
 * @param out_cap Capacity of `out_buf` in bytes (including NUL).
 * @return `CFC_OK`, `CFC_ERR_INVAL`, or `CFC_ERR_OVERFLOW`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_i18n_pluralize_3(
    const char *locale, int64_t count, const char *zero_str,
    const char *one_str, const char *other_str, char *out_buf, size_t out_cap);

/**
 * @brief Substitutes `{{key}}` placeholders inside `template_str` using `args`
 * with strict destination buffer bounds checking.
 *
 * Unknown placeholder keys are preserved verbatim (`{{unknown}}`). Unclosed
 * `{{` or empty `{{}}` placeholders return `CFC_ERR_PARSE`.
 *
 * @param template_str Non-NULL UTF-8 template string.
 * @param args Array of `num_args` key-value pairs (may be NULL when
 * `num_args == 0`).
 * @param num_args Number of elements in `args`.
 * @param out_buf Non-NULL destination character buffer.
 * @param out_cap Capacity of `out_buf` in bytes (including NUL).
 * @return `CFC_OK`, `CFC_ERR_INVAL`, `CFC_ERR_PARSE`, or `CFC_ERR_OVERFLOW`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_i18n_interpolate(const char *template_str, const cfc_i18n_arg_t *args,
                     size_t num_args, char *out_buf, size_t out_cap);

/**
 * @brief Looks up `catalog_key` in `i18n` (with fallback resolution) and
 * interpolates `{{key}}` placeholders into `out_buf` in one step.
 * @param i18n Non-NULL i18n handle.
 * @param catalog_key Non-NULL, non-empty translation catalog key.
 * @param args Array of `num_args` key-value pairs (may be NULL when
 * `num_args == 0`).
 * @param num_args Number of elements in `args`.
 * @param out_buf Non-NULL destination character buffer.
 * @param out_cap Capacity of `out_buf` in bytes (including NUL).
 * @return `CFC_OK`, `CFC_ERR_INVAL`, `CFC_ERR_NOT_FOUND`, `CFC_ERR_PARSE`, or
 * `CFC_ERR_OVERFLOW`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_i18n_tr_interpolate(
    const cfc_i18n_t *i18n, const char *catalog_key, const cfc_i18n_arg_t *args,
    size_t num_args, char *out_buf, size_t out_cap);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_I18N_H */
