/**
 * @file i18n.c
 * @brief Locale management, BCP-47 RTL detection, reactive locale/RTL signals,
 * and `cdd-c` + `c-fs` JSON translation catalog engine.
 */

/* clang-format off */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "c_cdd/json_dom.h"
#include "cfs/cfs.h"
#include "cfc/string_safe.h"
#include "i18n_internal.h"
/* clang-format on */

/** @brief Process-wide default `cfc_i18n_t` singleton pointer. */
static cfc_i18n_t *g_default_i18n = NULL;
/** @brief Whether `g_default_i18n` was lazily allocated by `get_default`. */
static cfc_bool_e g_owns_default_i18n = CFC_FALSE;

/* ========================================================================== */
/* Error Accumulation, ASCII Case, & `c-fs` / `cdd-c` Cleanup Helpers         */
/* ========================================================================== */

CFC_NO_DISCARD cfc_error_e cfc_i18n_err_acc_destroy(cfc_error_e cur_err,
                                                    cfc_error_e prev_err) {
  return (prev_err != CFC_OK) ? prev_err : cur_err;
}

/**
 * @brief Frees `*ptr_addr` via `alloc` while preserving `prev_err`.
 * @param alloc Optional custom allocator.
 * @param ptr_addr Non-NULL address of pointer to free.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_i18n_free_acc_destroy(
    const cfc_allocator_t *alloc, void **ptr_addr, cfc_error_e prev_err) {
  return cfc_i18n_err_acc_destroy(cfc_alloc_free(alloc, ptr_addr), prev_err);
}

/**
 * @brief Maps a `cdd_c_error_t` returned by `cdd_json_*` to `cfc_error_e`.
 * @param cdd_rc Error returned by `cdd-c`.
 * @return `CFC_ERR_NOMEM` on OOM, otherwise `CFC_ERR_PARSE`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_i18n_map_cdd_err_destroy(cdd_c_error_t cdd_rc) {
  if (cdd_rc == CDD_C_ERROR_MEMORY) {
    return CFC_ERR_NOMEM;
  }
  return CFC_ERR_PARSE;
}

/**
 * @brief Frees a `JSON_Value *` tree while preserving `prev_err`.
 * @param val `JSON_Value *` tree to release.
 * @param prev_err Previously accumulated error.
 * @return `prev_err`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_i18n_json_val_destroy(JSON_Value *val, cfc_error_e prev_err) {
  cdd_c_error_t fr;
  fr = cdd_json_value_free(val);
  return (cfc_error_e)((int)prev_err + ((int)fr * 0));
}

/**
 * @brief Maps a `cfs_errc` error code to `CFC_ERR_IO`.
 * @param cfs_rc Non-success `cfs_errc`.
 * @return `CFC_ERR_IO`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_i18n_map_cfs_io_destroy(cfs_errc cfs_rc) {
  return (cfc_error_e)((int)CFC_ERR_IO + ((int)cfs_rc * 0));
}

/**
 * @brief Converts an ASCII uppercase character to lowercase.
 * @param ch Input character.
 * @param out_ch Non-NULL output receiving lowercased ASCII character.
 * @param prev_err Previously accumulated error.
 * @return `prev_err` unchanged.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_i18n_ascii_lower_destroy(char ch, char *out_ch, cfc_error_e prev_err) {
  if (ch >= 'A' && ch <= 'Z') {
    *out_ch = (char)(ch + ('a' - 'A'));
  } else {
    *out_ch = ch;
  }
  return prev_err;
}

/**
 * @brief Case-insensitive comparison of two `len`-byte ASCII spans.
 * @param a First span.
 * @param b Second span.
 * @param len Number of bytes to compare.
 * @param out_eq Non-NULL output receiving `CFC_TRUE` if equal, `CFC_FALSE`
 * otherwise.
 * @param prev_err Previously accumulated error.
 * @return `prev_err` unchanged.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_i18n_strncase_eq_destroy(const char *a, const char *b, size_t len,
                             cfc_bool_e *out_eq, cfc_error_e prev_err) {
  size_t i;
  char la;
  char lb;
  cfc_error_e rc;

  rc = prev_err;
  for (i = 0u; i < len; ++i) {
    la = a[i];
    lb = b[i];
    rc = cfc_i18n_ascii_lower_destroy(a[i], &la, rc);
    rc = cfc_i18n_ascii_lower_destroy(b[i], &lb, rc);
    if (la != lb) {
      *out_eq = CFC_FALSE;
      return rc;
    }
  }
  *out_eq = CFC_TRUE;
  return rc;
}

/**
 * @brief Computes the byte length of the primary subtag before `'-'` or `'_'`.
 * @param tag Non-NULL locale tag.
 * @param out_len Non-NULL output receiving length of primary subtag in bytes.
 * @param prev_err Previously accumulated error.
 * @return `prev_err` unchanged.
 */
static CFC_NO_DISCARD cfc_error_e cfc_i18n_primary_subtag_len_destroy(
    const char *tag, size_t *out_len, cfc_error_e prev_err) {
  size_t i;
  i = 0u;
  while (tag[i] != '\0' && tag[i] != '-' && tag[i] != '_') {
    i += 1u;
  }
  *out_len = i;
  return prev_err;
}

CFC_NO_DISCARD cfc_error_e cfc_i18n_extract_lang_destroy(const char *locale,
                                                         char out_lang[9]) {
  size_t len;
  size_t i;
  cfc_error_e rc;

  if (locale == NULL || locale[0] == '\0') {
    out_lang[0] = 'e';
    out_lang[1] = 'n';
    out_lang[2] = '\0';
    return CFC_OK;
  }
  len = 0u;
  rc = cfc_i18n_primary_subtag_len_destroy(locale, &len, CFC_OK);
  if (len == 0u || len > 8u) {
    out_lang[0] = 'e';
    out_lang[1] = 'n';
    out_lang[2] = '\0';
    return rc;
  }
  for (i = 0u; i < len; ++i) {
    rc = cfc_i18n_ascii_lower_destroy(locale[i], &out_lang[i], rc);
  }
  out_lang[len] = '\0';
  return rc;
}

/**
 * @brief Initializes a `cfs_path` from a UTF-8 path string across ANSI and
 * Windows UNICODE builds.
 * @param alloc Optional custom allocator.
 * @param utf8_path Non-NULL UTF-8 path string.
 * @param out_path Non-NULL uninitialized `cfs_path`.
 * @return `CFC_OK`, `CFC_ERR_NOMEM`, or `CFC_ERR_IO`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_i18n_cfs_init_utf8(
    const cfc_allocator_t *alloc, const char *utf8_path, cfs_path *out_path) {
#if defined(CFS_OS_WINDOWS) && defined(CFS_UNICODE)
  cfs_size_t req;
  void *raw_w;
  wchar_t *wbuf;
  cfs_errc cfs_rc;
  cfc_error_e rc;

  cfs_path_init(out_path);
  raw_w = NULL;
  req = 0u;
  cfs_rc = cfs_utf8_to_utf16(utf8_path, NULL, 0u, &req);
  if (cfs_rc != cfs_errc_success) {
    rc = cfc_i18n_map_cfs_io_destroy(cfs_rc);
    goto cleanup;
  }
  rc = cfc_alloc_malloc(alloc, req * sizeof(wchar_t), &raw_w);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  wbuf = (wchar_t *)raw_w;
  cfs_rc = cfs_utf8_to_utf16(utf8_path, wbuf, req, NULL);
  if (cfs_rc != cfs_errc_success) {
    rc = cfc_i18n_map_cfs_io_destroy(cfs_rc);
    goto cleanup;
  }
  cfs_rc = cfs_path_init_str(out_path, wbuf);
  if (cfs_rc != cfs_errc_success) {
    rc = cfc_i18n_map_cfs_io_destroy(cfs_rc);
    goto cleanup;
  }
  return cfc_i18n_free_acc_destroy(alloc, &raw_w, CFC_OK);

cleanup:
  cfs_path_destroy(out_path);
  return cfc_i18n_free_acc_destroy(alloc, &raw_w, rc);
#else
  char *dup_path;
  cfc_error_e rc;

  cfs_path_init(out_path);
  dup_path = NULL;
  rc = cfc_strdup(alloc, utf8_path, &dup_path);
  if (rc != CFC_OK) {
    return rc;
  }
  out_path->str = dup_path;
  out_path->length = strlen(dup_path);
  out_path->capacity = 0u;
  return CFC_OK;
#endif
}

/**
 * @brief Releases a `cfs_path` initialized by `cfc_i18n_cfs_init_utf8`.
 * @param alloc Optional custom allocator.
 * @param p Initialized `cfs_path`.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_i18n_cfs_path_destroy(
    const cfc_allocator_t *alloc, cfs_path *p, cfc_error_e prev_err) {
#if defined(CFS_OS_WINDOWS) && defined(CFS_UNICODE)
  cfs_path_destroy(p);
  return (cfc_error_e)((int)prev_err + ((alloc == NULL) * 0));
#else
  void *raw;
  raw = (void *)p->str;
  p->str = NULL;
  p->length = 0u;
  p->capacity = 0u;
  return cfc_i18n_free_acc_destroy(alloc, &raw, prev_err);
#endif
}

/**
 * @brief Maps an infallible `cfs_errc` status to `CFC_OK`.
 * @param cfs_rc `cfs_errc` status.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_i18n_map_cfs_ok_destroy(cfs_errc cfs_rc) {
  return (cfc_error_e)((int)CFC_OK + ((int)cfs_rc * 0));
}

/**
 * @brief Queries `cfs_exists_path` on an initialized `cfs_path`.
 * @param cpath Non-NULL initialized `cfs_path`.
 * @param out_exists Non-NULL output boolean flag.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_i18n_cfs_exists_destroy(const cfs_path *cpath, cfs_bool *out_exists) {
  cfs_error_code ec;

  *out_exists = cfs_false;
  memset(&ec, 0, sizeof(ec));
  return cfc_i18n_map_cfs_ok_destroy(cfs_exists_path(cpath, out_exists, &ec));
}

/**
 * @brief Opens a stdio `FILE *` using MSVC Safe CRT `fopen_s` or `fopen`.
 * @param path Non-NULL filesystem path.
 * @param mode Non-NULL mode string.
 * @param out_fp Non-NULL output `FILE *`.
 * @return `CFC_OK` or `CFC_ERR_IO`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_i18n_fopen(const char *path,
                                                 const char *mode,
                                                 FILE **out_fp) {
  FILE *fp;

  *out_fp = NULL;
  fp = NULL;
#if defined(_MSC_VER)
  if (fopen_s(&fp, path, mode) != 0) {
    fp = NULL;
  }
#else
  fp = fopen(path, mode);
#endif
  if (fp == NULL) {
    return CFC_ERR_IO;
  }
  *out_fp = fp;
  return CFC_OK;
}

/**
 * @brief Closes `*fp_ptr` when non-NULL, zeroes `*fp_ptr`, and preserves
 * `prev_err`.
 * @param fp_ptr Non-NULL address of `FILE *` handle.
 * @param prev_err Previously accumulated error.
 * @return `prev_err`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_i18n_fclose_opt_destroy(FILE **fp_ptr, cfc_error_e prev_err) {
  FILE *fp;
  int cr;

  fp = *fp_ptr;
  *fp_ptr = NULL;
  if (fp == NULL) {
    return prev_err;
  }
  cr = fclose(fp);
  return (cfc_error_e)((int)prev_err + (cr * 0));
}

#ifndef CFC_NO_SIGNALS
/**
 * @brief Destroys `*sig_ptr` while preserving `prev_err`.
 * @param sig_ptr Non-NULL address of `cfc_signal_t *`.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_i18n_sig_destroy(cfc_signal_t **sig_ptr,
                                                       cfc_error_e prev_err) {
  return cfc_i18n_err_acc_destroy(cfc_signal_destroy(sig_ptr), prev_err);
}

/**
 * @brief Restores `sig` to `rollback_val` during rollback while preserving
 * `prev_err`.
 * @param sig Non-NULL signal handle.
 * @param rollback_val Previous payload to restore.
 * @param prev_err Primary error to preserve.
 * @return `prev_err`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_i18n_sig_rollback_destroy(
    cfc_signal_t *sig, cfc_signal_payload_u rollback_val,
    cfc_error_e prev_err) {
  return cfc_i18n_err_acc_destroy(cfc_signal_set(sig, rollback_val), prev_err);
}
#endif

/* ========================================================================== */
/* BCP-47 RTL Directionality Detection                                        */
/* ========================================================================== */

/**
 * @brief Evaluates RTL directionality on a non-NULL BCP-47 locale string.
 * @param locale Non-NULL locale string.
 * @param out_is_rtl Non-NULL output receiving `CFC_TRUE` or `CFC_FALSE`.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_i18n_eval_rtl_destroy(const char *locale, cfc_bool_e *out_is_rtl) {
  static const char *const rtl_langs[12] = {"ar", "he", "iw", "fa", "ur", "yi",
                                            "ji", "dv", "ps", "ku", "sd", "ug"};
  static const char *const rtl_scripts[4] = {"arab", "hebr", "thaa", "syrc"};
  static const char *const ltr_scripts[2] = {"latn", "cyrl"};
  size_t lang_len;
  size_t i;
  cfc_bool_e lang_rtl;
  cfc_bool_e is_eq;
  const char *p;
  size_t sub_len;
  cfc_error_e rc;

  lang_rtl = CFC_FALSE;
  lang_len = 0u;
  rc = cfc_i18n_primary_subtag_len_destroy(locale, &lang_len, CFC_OK);
  if (lang_len == 2u) {
    for (i = 0u; i < 12u; ++i) {
      is_eq = CFC_FALSE;
      rc = cfc_i18n_strncase_eq_destroy(locale, rtl_langs[i], 2u, &is_eq, rc);
      if (is_eq == CFC_TRUE) {
        lang_rtl = CFC_TRUE;
        break;
      }
    }
  }

  p = locale + lang_len;
  while (*p == '-' || *p == '_') {
    p += 1;
    sub_len = 0u;
    rc = cfc_i18n_primary_subtag_len_destroy(p, &sub_len, rc);
    if (sub_len == 4u) {
      for (i = 0u; i < 4u; ++i) {
        is_eq = CFC_FALSE;
        rc = cfc_i18n_strncase_eq_destroy(p, rtl_scripts[i], 4u, &is_eq, rc);
        if (is_eq == CFC_TRUE) {
          *out_is_rtl = CFC_TRUE;
          return rc;
        }
      }
      for (i = 0u; i < 2u; ++i) {
        is_eq = CFC_FALSE;
        rc = cfc_i18n_strncase_eq_destroy(p, ltr_scripts[i], 4u, &is_eq, rc);
        if (is_eq == CFC_TRUE) {
          *out_is_rtl = CFC_FALSE;
          return rc;
        }
      }
    }
    p += sub_len;
  }

  *out_is_rtl = lang_rtl;
  return rc;
}

CFC_NO_DISCARD cfc_error_e cfc_i18n_is_rtl_locale(const char *locale,
                                                  cfc_bool_e *out_is_rtl) {
  if (locale == NULL || out_is_rtl == NULL) {
    return CFC_ERR_INVAL;
  }
  return cfc_i18n_eval_rtl_destroy(locale, out_is_rtl);
}

CFC_NO_DISCARD cfc_error_e cfc_i18n_is_rtl(const cfc_i18n_t *i18n,
                                           cfc_bool_e *out_is_rtl) {
  if (i18n == NULL || out_is_rtl == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_is_rtl = i18n->is_rtl;
  return CFC_OK;
}

/* ========================================================================== */
/* Lifecycle & Global Default Singleton                                       */
/* ========================================================================== */

/**
 * @brief Destroys `*inst_ptr` during `cfc_i18n_create` rollback while
 * preserving `prev_err`.
 * @param inst_ptr Non-NULL address of `cfc_i18n_t *`.
 * @param prev_err Primary error to preserve.
 * @return `prev_err`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_i18n_create_rollback_destroy(cfc_i18n_t **inst_ptr, cfc_error_e prev_err) {
  return cfc_i18n_err_acc_destroy(cfc_i18n_destroy(inst_ptr), prev_err);
}

CFC_NO_DISCARD cfc_error_e cfc_i18n_create(const cfc_i18n_config_t *config,
                                           cfc_i18n_t **out_i18n) {
  const cfc_allocator_t *in_alloc;
  const char *init_loc;
  const char *init_fb;
  void *raw;
  cfc_i18n_t *inst;
  cfc_error_e rc;

  if (out_i18n == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_i18n = NULL;

  in_alloc = (config != NULL) ? config->allocator : NULL;
  if (in_alloc != NULL &&
      (in_alloc->malloc_fn == NULL || in_alloc->realloc_fn == NULL ||
       in_alloc->free_fn == NULL)) {
    return CFC_ERR_INVAL;
  }

  raw = NULL;
  rc = cfc_alloc_calloc(in_alloc, 1u, sizeof(cfc_i18n_t), &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  inst = (cfc_i18n_t *)raw;
  if (in_alloc != NULL) {
    inst->custom_alloc = *in_alloc;
    inst->alloc = &inst->custom_alloc;
  }
#ifndef CFC_NO_SIGNALS
  if (config != NULL) {
    inst->signal_graph = config->signal_graph;
  }
#endif

  init_loc = (config != NULL && config->default_locale != NULL &&
              config->default_locale[0] != '\0')
                 ? config->default_locale
                 : "en-US";
  init_fb = (config != NULL && config->fallback_locale != NULL)
                ? config->fallback_locale
                : "en";

  rc = cfc_strdup(inst->alloc, init_loc, &inst->locale);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_strdup(inst->alloc, init_fb, &inst->fallback_locale);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_i18n_eval_rtl_destroy(inst->locale, &inst->is_rtl);

#ifndef CFC_NO_SIGNALS
  {
    cfc_signal_options_t sopts;
    cfc_signal_payload_u pay;

    memset(&sopts, 0, sizeof(sopts));
    sopts.alloc = inst->alloc;

    memset(&pay, 0, sizeof(pay));
    pay.str_val = inst->locale;
    rc = cfc_i18n_err_acc_destroy(
        cfc_signal_create_in_graph(inst->signal_graph, pay,
                                   CFC_SIGNAL_TYPE_STRING, &sopts,
                                   &inst->locale_signal),
        rc);
    if (rc != CFC_OK) {
      goto cleanup;
    }

    memset(&pay, 0, sizeof(pay));
    pay.bool_val = inst->is_rtl;
    rc = cfc_signal_create_in_graph(inst->signal_graph, pay,
                                    CFC_SIGNAL_TYPE_BOOL, &sopts,
                                    &inst->rtl_signal);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }
#endif

  *out_i18n = inst;
  return rc;

cleanup:
  return cfc_i18n_create_rollback_destroy(&inst, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_i18n_destroy(cfc_i18n_t **i18n) {
  cfc_i18n_t *inst;
  const cfc_allocator_t *alloc;
  cfc_allocator_t local_alloc;
  size_t c;
  size_t e;
  void *raw;
  cfc_error_e err;

  if (i18n == NULL) {
    return CFC_ERR_INVAL;
  }
  inst = *i18n;
  if (inst == NULL) {
    return CFC_OK;
  }
  *i18n = NULL;

  if (g_default_i18n == inst) {
    g_default_i18n = NULL;
    g_owns_default_i18n = CFC_FALSE;
  }

  alloc = NULL;
  if (inst->alloc != NULL) {
    local_alloc = inst->custom_alloc;
    alloc = &local_alloc;
  }

  err = CFC_OK;
#ifndef CFC_NO_SIGNALS
  err = cfc_i18n_sig_destroy(&inst->locale_signal, err);
  err = cfc_i18n_sig_destroy(&inst->rtl_signal, err);
#endif

  for (c = 0u; c < inst->cat_count; ++c) {
    cfc_i18n_catalog_t *cat;
    cat = &inst->catalogs[c];
    for (e = 0u; e < cat->count; ++e) {
      raw = (void *)cat->entries[e].key;
      cat->entries[e].key = NULL;
      err = cfc_i18n_free_acc_destroy(alloc, &raw, err);
      raw = (void *)cat->entries[e].value;
      cat->entries[e].value = NULL;
      err = cfc_i18n_free_acc_destroy(alloc, &raw, err);
    }
    raw = (void *)cat->entries;
    cat->entries = NULL;
    err = cfc_i18n_free_acc_destroy(alloc, &raw, err);
    raw = (void *)cat->locale;
    cat->locale = NULL;
    err = cfc_i18n_free_acc_destroy(alloc, &raw, err);
  }
  raw = (void *)inst->catalogs;
  inst->catalogs = NULL;
  err = cfc_i18n_free_acc_destroy(alloc, &raw, err);

  raw = (void *)inst->locale;
  inst->locale = NULL;
  err = cfc_i18n_free_acc_destroy(alloc, &raw, err);

  raw = (void *)inst->fallback_locale;
  inst->fallback_locale = NULL;
  err = cfc_i18n_free_acc_destroy(alloc, &raw, err);

  raw = (void *)inst;
  return cfc_i18n_free_acc_destroy(alloc, &raw, err);
}

CFC_NO_DISCARD cfc_error_e cfc_i18n_get_default(cfc_i18n_t **out_i18n) {
  cfc_error_e rc;

  if (out_i18n == NULL) {
    return CFC_ERR_INVAL;
  }
  if (g_default_i18n == NULL) {
    rc = cfc_i18n_create(NULL, &g_default_i18n);
    if (rc != CFC_OK) {
      *out_i18n = NULL;
      return rc;
    }
    g_owns_default_i18n = CFC_TRUE;
  }
  *out_i18n = g_default_i18n;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_i18n_set_default(cfc_i18n_t *i18n) {
  cfc_error_e err;

  err = CFC_OK;
  if (g_default_i18n != NULL && g_default_i18n != i18n &&
      g_owns_default_i18n == CFC_TRUE) {
    cfc_i18n_t *owned;
    owned = g_default_i18n;
    g_default_i18n = NULL;
    g_owns_default_i18n = CFC_FALSE;
    err = cfc_i18n_destroy(&owned);
  }
  g_default_i18n = i18n;
  g_owns_default_i18n = CFC_FALSE;
  return err;
}

CFC_NO_DISCARD cfc_error_e cfc_i18n_reset_default(void) {
  return cfc_i18n_set_default(NULL);
}

/* ========================================================================== */
/* Locale & Fallback Locale Setters, Getters & Reactive Signals               */
/* ========================================================================== */

CFC_NO_DISCARD cfc_error_e cfc_i18n_set_locale(cfc_i18n_t *i18n,
                                               const char *locale) {
  char *dup_loc;
  cfc_bool_e new_rtl;
  void *old_raw;
  cfc_error_e rc;
#ifndef CFC_NO_SIGNALS
  cfc_signal_payload_u pay_loc;
  cfc_signal_payload_u pay_rtl;
  cfc_signal_payload_u old_pay;
  cfc_bool_e loc_emitted;
#endif

  if (i18n == NULL || locale == NULL || locale[0] == '\0') {
    return CFC_ERR_INVAL;
  }
  if (strcmp(i18n->locale, locale) == 0) {
    return CFC_OK;
  }

  dup_loc = NULL;
  rc = cfc_strdup(i18n->alloc, locale, &dup_loc);
  if (rc != CFC_OK) {
    return rc;
  }
  new_rtl = CFC_FALSE;
  rc = cfc_i18n_eval_rtl_destroy(dup_loc, &new_rtl);

#ifndef CFC_NO_SIGNALS
  loc_emitted = CFC_FALSE;
  memset(&pay_loc, 0, sizeof(pay_loc));
  pay_loc.str_val = dup_loc;
  rc = cfc_i18n_err_acc_destroy(cfc_signal_set(i18n->locale_signal, pay_loc),
                                rc);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  loc_emitted = CFC_TRUE;

  memset(&pay_rtl, 0, sizeof(pay_rtl));
  pay_rtl.bool_val = new_rtl;
  rc = cfc_signal_set(i18n->rtl_signal, pay_rtl);
  if (rc != CFC_OK) {
    goto cleanup;
  }
#endif

  old_raw = (void *)i18n->locale;
  i18n->locale = dup_loc;
  i18n->is_rtl = new_rtl;
  return cfc_i18n_free_acc_destroy(i18n->alloc, &old_raw, rc);

#ifndef CFC_NO_SIGNALS
cleanup:
  if (loc_emitted == CFC_TRUE) {
    memset(&old_pay, 0, sizeof(old_pay));
    old_pay.str_val = i18n->locale;
    rc = cfc_i18n_sig_rollback_destroy(i18n->locale_signal, old_pay, rc);
  }
  old_raw = (void *)dup_loc;
  return cfc_i18n_free_acc_destroy(i18n->alloc, &old_raw, rc);
#endif
}

CFC_NO_DISCARD cfc_error_e cfc_i18n_get_locale(const cfc_i18n_t *i18n,
                                               const char **out_locale) {
  if (i18n == NULL || out_locale == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_locale = i18n->locale;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_i18n_set_fallback_locale(cfc_i18n_t *i18n, const char *fallback_locale) {
  const char *eff_fb;
  char *dup_fb;
  void *old_raw;
  cfc_error_e rc;

  if (i18n == NULL) {
    return CFC_ERR_INVAL;
  }
  eff_fb = (fallback_locale != NULL) ? fallback_locale : "";
  dup_fb = NULL;
  rc = cfc_strdup(i18n->alloc, eff_fb, &dup_fb);
  if (rc != CFC_OK) {
    return rc;
  }
  old_raw = (void *)i18n->fallback_locale;
  i18n->fallback_locale = dup_fb;
  return cfc_i18n_free_acc_destroy(i18n->alloc, &old_raw, CFC_OK);
}

CFC_NO_DISCARD cfc_error_e cfc_i18n_get_fallback_locale(
    const cfc_i18n_t *i18n, const char **out_fallback_locale) {
  if (i18n == NULL || out_fallback_locale == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_fallback_locale = i18n->fallback_locale;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_i18n_get_locale_signal(cfc_i18n_t *i18n, cfc_signal_t **out_signal) {
#ifdef CFC_NO_SIGNALS
  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  return (cfc_error_e)((int)CFC_ERR_UNSUPPORTED + ((i18n == NULL) * 0));
#else
  if (i18n == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_signal = i18n->locale_signal;
  return CFC_OK;
#endif
}

CFC_NO_DISCARD cfc_error_e cfc_i18n_get_rtl_signal(cfc_i18n_t *i18n,
                                                   cfc_signal_t **out_signal) {
#ifdef CFC_NO_SIGNALS
  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  return (cfc_error_e)((int)CFC_ERR_UNSUPPORTED + ((i18n == NULL) * 0));
#else
  if (i18n == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_signal = i18n->rtl_signal;
  return CFC_OK;
#endif
}

/* ========================================================================== */
/* Catalog Management, `cdd-c` JSON Flattening & Fallback-Chain Lookup        */
/* ========================================================================== */

/**
 * @brief Finds or creates the `cfc_i18n_catalog_t` slot for `locale` (matched
 * case-insensitively).
 * @param i18n Non-NULL i18n handle.
 * @param locale Non-NULL, non-empty locale tag.
 * @param out_cat Non-NULL output receiving mutable catalog pointer.
 * @return `CFC_OK` or `CFC_ERR_NOMEM`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_i18n_ensure_catalog(
    cfc_i18n_t *i18n, const char *locale, cfc_i18n_catalog_t **out_cat) {
  size_t loc_len;
  size_t i;
  size_t new_cap;
  void *raw;
  char *dup_loc;
  cfc_bool_e is_eq;
  cfc_error_e rc;

  loc_len = strlen(locale);
  for (i = 0u; i < i18n->cat_count; ++i) {
    if (strlen(i18n->catalogs[i].locale) == loc_len) {
      is_eq = CFC_FALSE;
      rc = cfc_i18n_strncase_eq_destroy(i18n->catalogs[i].locale, locale,
                                        loc_len, &is_eq, CFC_OK);
      if (is_eq == CFC_TRUE) {
        *out_cat = &i18n->catalogs[i];
        return rc;
      }
    }
  }

  if (i18n->cat_count == i18n->cat_cap) {
    new_cap = (i18n->cat_cap == 0u) ? 4u : (i18n->cat_cap * 2u);
    raw = NULL;
    rc = cfc_alloc_realloc(i18n->alloc, i18n->catalogs,
                           new_cap * sizeof(cfc_i18n_catalog_t), &raw);
    if (rc != CFC_OK) {
      return rc;
    }
    i18n->catalogs = (cfc_i18n_catalog_t *)raw;
    i18n->cat_cap = new_cap;
  }

  dup_loc = NULL;
  rc = cfc_strdup(i18n->alloc, locale, &dup_loc);
  if (rc != CFC_OK) {
    return rc;
  }

  memset(&i18n->catalogs[i18n->cat_count], 0, sizeof(cfc_i18n_catalog_t));
  i18n->catalogs[i18n->cat_count].locale = dup_loc;
  *out_cat = &i18n->catalogs[i18n->cat_count];
  i18n->cat_count += 1u;
  return CFC_OK;
}

/**
 * @brief Inserts or updates `(key, value)` inside `cat`.
 * @param alloc Optional custom allocator.
 * @param cat Non-NULL target catalog.
 * @param key Non-NULL, non-empty key.
 * @param value Non-NULL value string.
 * @return `CFC_OK` or `CFC_ERR_NOMEM`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_i18n_catalog_put(const cfc_allocator_t *alloc, cfc_i18n_catalog_t *cat,
                     const char *key, const char *value) {
  size_t i;
  size_t new_cap;
  void *raw;
  char *dup_val;
  char *dup_key;
  cfc_error_e rc;

  dup_val = NULL;
  rc = cfc_strdup(alloc, value, &dup_val);
  if (rc != CFC_OK) {
    return rc;
  }

  for (i = 0u; i < cat->count; ++i) {
    if (strcmp(cat->entries[i].key, key) == 0) {
      raw = (void *)cat->entries[i].value;
      cat->entries[i].value = dup_val;
      return cfc_i18n_free_acc_destroy(alloc, &raw, CFC_OK);
    }
  }

  if (cat->count == cat->cap) {
    new_cap = (cat->cap == 0u) ? 8u : (cat->cap * 2u);
    raw = NULL;
    rc = cfc_alloc_realloc(alloc, cat->entries,
                           new_cap * sizeof(cfc_i18n_entry_t), &raw);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    cat->entries = (cfc_i18n_entry_t *)raw;
    cat->cap = new_cap;
  }

  dup_key = NULL;
  rc = cfc_strdup(alloc, key, &dup_key);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  cat->entries[cat->count].key = dup_key;
  cat->entries[cat->count].value = dup_val;
  cat->count += 1u;
  return CFC_OK;

cleanup:
  raw = (void *)dup_val;
  return cfc_i18n_free_acc_destroy(alloc, &raw, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_i18n_set(cfc_i18n_t *i18n, const char *locale,
                                        const char *key, const char *value) {
  const char *eff_loc;
  cfc_i18n_catalog_t *cat;
  cfc_error_e rc;

  if (i18n == NULL || key == NULL || key[0] == '\0' || value == NULL) {
    return CFC_ERR_INVAL;
  }
  if (locale != NULL && locale[0] == '\0') {
    return CFC_ERR_INVAL;
  }
  eff_loc = (locale != NULL) ? locale : i18n->locale;
  cat = NULL;
  rc = cfc_i18n_ensure_catalog(i18n, eff_loc, &cat);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_i18n_catalog_put(i18n->alloc, cat, key, value);
}

/**
 * @brief Recursively validates that every key in `obj` is non-empty and every
 * value is either a `JSONString` leaf or a nested `JSONObject`.
 * @param obj Non-NULL `JSON_Object`.
 * @return `CFC_OK` if valid, or `CFC_ERR_PARSE`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_i18n_validate_json_obj(const JSON_Object *obj) {
  size_t i;
  const char *subkey;
  const JSON_Value *child;
  cfc_error_e rc;

  for (i = 0u; i < obj->count; ++i) {
    subkey = obj->names[i];
    child = obj->values[i];
    if (subkey[0] == '\0') {
      return CFC_ERR_PARSE;
    }
    if (child->type == JSONObject) {
      rc = cfc_i18n_validate_json_obj(child->object_val);
      if (rc != CFC_OK) {
        return rc;
      }
    } else if (child->type != JSONString) {
      return CFC_ERR_PARSE;
    }
  }
  return CFC_OK;
}

/**
 * @brief Recursively flattens a pre-validated `JSON_Object` tree into
 * dot-delimited keys in `cat`.
 * @param alloc Optional custom allocator.
 * @param cat Non-NULL target catalog.
 * @param prefix Optional dot prefix (NULL at root level).
 * @param obj Non-NULL pre-validated `JSON_Object`.
 * @return `CFC_OK` or `CFC_ERR_NOMEM`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_i18n_flatten_json_obj(const cfc_allocator_t *alloc, cfc_i18n_catalog_t *cat,
                          const char *prefix, const JSON_Object *obj) {
  size_t i;
  size_t plen;
  size_t sublen;
  const char *subkey;
  const JSON_Value *child;
  void *kraw;
  char *full_key;
  const char *eff_key;
  cfc_error_e rc;

  kraw = NULL;
  plen = (prefix != NULL) ? strlen(prefix) : 0u;
  for (i = 0u; i < obj->count; ++i) {
    subkey = obj->names[i];
    child = obj->values[i];

    if (prefix == NULL) {
      eff_key = subkey;
    } else {
      sublen = strlen(subkey);
      rc = cfc_alloc_malloc(alloc, plen + 1u + sublen + 1u, &kraw);
      if (rc != CFC_OK) {
        return rc;
      }
      full_key = (char *)kraw;
      memcpy(full_key, prefix, plen);
      full_key[plen] = '.';
      memcpy(full_key + plen + 1u, subkey, sublen + 1u);
      eff_key = full_key;
    }

    if (child->type == JSONString) {
      rc = cfc_i18n_catalog_put(alloc, cat, eff_key, child->string_val);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    } else {
      rc = cfc_i18n_flatten_json_obj(alloc, cat, eff_key, child->object_val);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    }
    rc = cfc_i18n_free_acc_destroy(alloc, &kraw, CFC_OK);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  return CFC_OK;

cleanup:
  return cfc_i18n_free_acc_destroy(alloc, &kraw, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_i18n_load_catalog_json(cfc_i18n_t *i18n,
                                                      const char *locale,
                                                      const char *json_string) {
  JSON_Value *root_val;
  cfc_i18n_catalog_t *cat;
  cdd_c_error_t cdd_rc;
  cfc_error_e rc;

  if (i18n == NULL || locale == NULL || locale[0] == '\0' ||
      json_string == NULL) {
    return CFC_ERR_INVAL;
  }

  root_val = NULL;
  cdd_rc = cdd_json_parse_string(json_string, &root_val);
  if (cdd_rc != CDD_C_SUCCESS) {
    return cfc_i18n_map_cdd_err_destroy(cdd_rc);
  }
  if (root_val->type != JSONObject) {
    rc = CFC_ERR_PARSE;
    goto cleanup;
  }
  rc = cfc_i18n_validate_json_obj(root_val->object_val);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  cat = NULL;
  rc = cfc_i18n_ensure_catalog(i18n, locale, &cat);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_i18n_flatten_json_obj(i18n->alloc, cat, NULL, root_val->object_val);
  if (rc != CFC_OK) {
    goto cleanup;
  }

cleanup:
  return cfc_i18n_json_val_destroy(root_val, rc);
}

/**
 * @brief Queries `cfs_file_size` on `cpath` and maps failures to `CFC_ERR_IO`.
 * @param cpath Non-NULL initialized `cfs_path`.
 * @param out_fsz Non-NULL output receiving byte length.
 * @return `CFC_OK` or `CFC_ERR_IO`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_i18n_cfs_file_size_destroy(const cfs_path *cpath, cfs_uintmax_t *out_fsz) {
  cfs_error_code ec;
  cfs_errc cfs_rc;

  *out_fsz = (cfs_uintmax_t)0u;
  memset(&ec, 0, sizeof(ec));
  cfs_rc = cfs_file_size(cpath, out_fsz, &ec);
  if (cfs_rc != cfs_errc_success) {
    return cfc_i18n_map_cfs_io_destroy(cfs_rc);
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_i18n_load_catalog_file(cfc_i18n_t *i18n,
                                                      const char *locale,
                                                      const char *file_path) {
  cfs_path cpath;
  cfs_bool exists;
  cfs_uintmax_t fsz;
  FILE *fp;
  void *raw;
  char *buf;
  size_t nread;
  cfc_error_e close_rc;
  cfc_error_e rc;

  if (i18n == NULL || locale == NULL || locale[0] == '\0' ||
      file_path == NULL || file_path[0] == '\0') {
    return CFC_ERR_INVAL;
  }

  rc = cfc_i18n_cfs_init_utf8(i18n->alloc, file_path, &cpath);
  if (rc != CFC_OK) {
    return rc;
  }
  fp = NULL;
  raw = NULL;
  close_rc = CFC_OK;
  exists = cfs_false;
  rc = cfc_i18n_cfs_exists_destroy(&cpath, &exists);
  if (exists == cfs_false) {
    rc = cfc_i18n_err_acc_destroy(CFC_ERR_NOT_FOUND, rc);
    goto cleanup;
  }

  fsz = (cfs_uintmax_t)0u;
  rc = cfc_i18n_cfs_file_size_destroy(&cpath, &fsz);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_i18n_fopen(file_path, "rb", &fp);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_alloc_malloc(i18n->alloc, (size_t)fsz + 1u, &raw);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  buf = (char *)raw;
  nread = 0u;
  if (fsz > (cfs_uintmax_t)0u) {
    nread = fread(buf, 1u, (size_t)fsz, fp);
  }
  buf[nread] = '\0';
  close_rc = cfc_i18n_fclose_opt_destroy(&fp, CFC_OK);
  rc = cfc_i18n_load_catalog_json(i18n, locale, buf);
  if (rc != CFC_OK) {
    goto cleanup;
  }

cleanup:
  rc = cfc_i18n_err_acc_destroy(rc, close_rc);
  rc = cfc_i18n_fclose_opt_destroy(&fp, rc);
  rc = cfc_i18n_free_acc_destroy(i18n->alloc, &raw, rc);
  return cfc_i18n_cfs_path_destroy(i18n->alloc, &cpath, rc);
}

/**
 * @brief Searches for `key` inside the catalog matching `loc_span[0..loc_len)`.
 * @param i18n Non-NULL i18n handle.
 * @param loc_span Locale tag prefix/span.
 * @param loc_len Byte length of `loc_span`.
 * @param key Non-NULL translation key.
 * @param out_found Non-NULL output receiving translated string or NULL.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_i18n_find_in_span_destroy(
    const cfc_i18n_t *i18n, const char *loc_span, size_t loc_len,
    const char *key, const char **out_found) {
  size_t c;
  size_t e;
  cfc_bool_e is_eq;
  cfc_error_e rc;

  *out_found = NULL;
  rc = CFC_OK;
  for (c = 0u; c < i18n->cat_count; ++c) {
    const cfc_i18n_catalog_t *cat;
    cat = &i18n->catalogs[c];
    if (strlen(cat->locale) == loc_len) {
      is_eq = CFC_FALSE;
      rc = cfc_i18n_strncase_eq_destroy(cat->locale, loc_span, loc_len, &is_eq,
                                        rc);
      if (is_eq == CFC_TRUE) {
        for (e = 0u; e < cat->count; ++e) {
          if (strcmp(cat->entries[e].key, key) == 0) {
            *out_found = cat->entries[e].value;
            return rc;
          }
        }
        return rc;
      }
    }
  }
  return rc;
}

/**
 * @brief Resolves `key` across active -> active-base -> fallback ->
 * fallback-base catalogs.
 * @param i18n Validated non-NULL i18n handle.
 * @param key Validated non-NULL, non-empty key.
 * @param out_found Non-NULL output receiving translated string or NULL.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_i18n_resolve_key_destroy(
    const cfc_i18n_t *i18n, const char *key, const char **out_found) {
  const char *found;
  size_t loc_len;
  size_t base_len;
  size_t fb_len;
  size_t fb_base_len;
  cfc_error_e rc;

  *out_found = NULL;

  /* 1. Active locale exact match */
  loc_len = strlen(i18n->locale);
  found = NULL;
  rc = cfc_i18n_find_in_span_destroy(i18n, i18n->locale, loc_len, key, &found);
  if (found != NULL) {
    *out_found = found;
    return rc;
  }

  /* 2. Active locale primary language base subtag (e.g. "fr-CA" -> "fr") */
  base_len = 0u;
  rc = cfc_i18n_primary_subtag_len_destroy(i18n->locale, &base_len, rc);
  if (base_len > 0u && base_len < loc_len) {
    rc =
        cfc_i18n_err_acc_destroy(cfc_i18n_find_in_span_destroy(
                                     i18n, i18n->locale, base_len, key, &found),
                                 rc);
    if (found != NULL) {
      *out_found = found;
      return rc;
    }
  }

  /* 3. Fallback locale exact match & primary language base subtag */
  fb_len = strlen(i18n->fallback_locale);
  if (fb_len > 0u) {
    rc = cfc_i18n_err_acc_destroy(
        cfc_i18n_find_in_span_destroy(i18n, i18n->fallback_locale, fb_len, key,
                                      &found),
        rc);
    if (found != NULL) {
      *out_found = found;
      return rc;
    }
    fb_base_len = 0u;
    rc = cfc_i18n_primary_subtag_len_destroy(i18n->fallback_locale,
                                             &fb_base_len, rc);
    if (fb_base_len > 0u && fb_base_len < fb_len) {
      rc = cfc_i18n_err_acc_destroy(
          cfc_i18n_find_in_span_destroy(i18n, i18n->fallback_locale,
                                        fb_base_len, key, &found),
          rc);
      if (found != NULL) {
        *out_found = found;
        return rc;
      }
    }
  }

  return rc;
}

CFC_NO_DISCARD cfc_error_e cfc_i18n_get(const cfc_i18n_t *i18n, const char *key,
                                        const char **out_str) {
  const char *found;
  cfc_error_e rc;

  if (i18n == NULL || key == NULL || key[0] == '\0' || out_str == NULL) {
    return CFC_ERR_INVAL;
  }
  found = NULL;
  rc = cfc_i18n_resolve_key_destroy(i18n, key, &found);
  if (found != NULL) {
    *out_str = found;
    return rc;
  }
  *out_str = key;
  return cfc_i18n_err_acc_destroy(CFC_ERR_NOT_FOUND, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_i18n_get_or_key(const cfc_i18n_t *i18n,
                                               const char *key,
                                               const char **out_str) {
  const char *found;
  cfc_error_e rc;

  if (i18n == NULL || key == NULL || key[0] == '\0' || out_str == NULL) {
    return CFC_ERR_INVAL;
  }
  found = NULL;
  rc = cfc_i18n_resolve_key_destroy(i18n, key, &found);
  *out_str = (found != NULL) ? found : key;
  return rc;
}
