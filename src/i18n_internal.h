/**
 * @file i18n_internal.h
 * @brief Internal structures and shared BCP-47 helpers for `src/i18n.c` and
 * `src/i18n_format.c`.
 */

#ifndef CFC_I18N_INTERNAL_H
#define CFC_I18N_INTERNAL_H

/* clang-format off */
#include "cfc/i18n.h"
#include "cfc/memory.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Single flattened translation key-value entry inside a locale catalog.
 */
typedef struct cfc_i18n_entry {
  /** @brief Owned NUL-terminated dot-delimited key (e.g. `"auth.login"`). */
  char *key;
  /** @brief Owned NUL-terminated UTF-8 translation string. */
  char *value;
} cfc_i18n_entry_t;

/**
 * @brief Per-locale translation catalog stored inside `cfc_i18n_t`.
 */
typedef struct cfc_i18n_catalog {
  /** @brief Owned NUL-terminated BCP-47 locale tag (e.g. `"fr-CA"`). */
  char *locale;
  /** @brief Dynamic array of translation entries. */
  cfc_i18n_entry_t *entries;
  /** @brief Number of populated entries. */
  size_t count;
  /** @brief Allocated capacity of `entries`. */
  size_t cap;
} cfc_i18n_catalog_t;

/**
 * @brief Concrete implementation of `cfc_i18n_t`.
 */
struct cfc_i18n {
  /** @brief Value copy of custom allocator when supplied. */
  cfc_allocator_t custom_alloc;
  /** @brief Pointer to `&custom_alloc`, or NULL for default system allocator.
   */
  const cfc_allocator_t *alloc;
  /** @brief Owned active BCP-47 locale string (non-NULL). */
  char *locale;
  /** @brief Owned fallback BCP-47 locale string (`""` if disabled). */
  char *fallback_locale;
  /** @brief Cached RTL directionality flag for `locale`. */
  cfc_bool_e is_rtl;
  /** @brief Dynamic array of per-locale catalogs. */
  cfc_i18n_catalog_t *catalogs;
  /** @brief Number of loaded catalogs. */
  size_t cat_count;
  /** @brief Allocated capacity of `catalogs`. */
  size_t cat_cap;
#ifndef CFC_NO_SIGNALS
  /** @brief Optional target signal graph for reactive signals. */
  cfc_signal_graph_t *signal_graph;
  /** @brief Lazily created or active `STRING` signal tracking `locale`. */
  cfc_signal_t *locale_signal;
  /** @brief Lazily created or active `BOOL` signal tracking `is_rtl`. */
  cfc_signal_t *rtl_signal;
#endif
};

/**
 * @brief Preserves the earliest non-OK `cfc_error_e`.
 * @param cur_err Newly observed status.
 * @param prev_err Previously accumulated status.
 * @return `prev_err` if non-OK, otherwise `cur_err`.
 */
CFC_NO_DISCARD cfc_error_e cfc_i18n_err_acc_destroy(cfc_error_e cur_err,
                                                    cfc_error_e prev_err);

/**
 * @brief Extracts the lowercased primary language subtag (up to 8 ASCII chars
 * before `'-'` or `'_'`) from `locale`.
 * @param locale Locale tag (NULL or `""` yields `"en"`).
 * @param out_lang Destination buffer of at least 9 bytes.
 * @return `CFC_OK` always.
 */
CFC_NO_DISCARD cfc_error_e cfc_i18n_extract_lang_destroy(const char *locale,
                                                         char out_lang[9]);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_I18N_INTERNAL_H */
