/**
 * @file test_i18n.c
 * @brief Comprehensive unit, BCP-47 RTL, JSON catalog fallback, CLDR plural,
 * Year-2038 date, number/currency/template formatter, and OOM tests for
 * `cfc/i18n.h`.
 */

/* clang-format off */
#define GREATEST_IMPLEMENTATION
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "c_cdd/json_dom.h"
#include "cfs/cfs.h"
#include "cfc/cfc.h"
#include "greatest.h"
#include "test_oom_common.h"
/* clang-format on */

#ifdef CFC_TESTING
static CFC_NO_DISCARD cfc_error_e i18n_try_malloc_destroy(size_t sz,
                                                          void **out_p) {
  return cfc_malloc(sz, out_p);
}

static void *cdd_i18n_hook_malloc(size_t sz) {
  void *p;
  cfc_error_e rc;
  p = NULL;
  rc = i18n_try_malloc_destroy(sz, &p);
  return (rc == CFC_OK) ? p : NULL;
}

static void cdd_i18n_hook_free(void *p) {
  cfc_error_e rc;
  rc = cfc_free(&p);
  if (rc != CFC_OK) {
    return;
  }
}
#endif

/**
 * @brief Removes a temporary test file if present.
 * @param utf8_path Path to remove.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e
cleanup_i18n_tmp_destroy(const char *utf8_path) {
  int rr;
  rr = remove(utf8_path);
  return (cfc_error_e)((int)CFC_OK + (rr * 0));
}

/**
 * @brief Writes raw bytes to `utf8_path`.
 * @param utf8_path Destination path.
 * @param content Text content.
 * @return `CFC_OK` or `CFC_ERR_IO`.
 */
static CFC_NO_DISCARD cfc_error_e write_i18n_file(const char *utf8_path,
                                                  const char *content) {
  FILE *fp;
  size_t len;
  size_t nw;
  int cr;

  fp = NULL;
#if defined(_MSC_VER)
  if (fopen_s(&fp, utf8_path, "wb") != 0) {
    fp = NULL;
  }
#else
  fp = fopen(utf8_path, "wb");
#endif
  if (fp == NULL) {
    return CFC_ERR_IO;
  }
  len = strlen(content);
  nw = (len > 0u) ? fwrite(content, 1u, len, fp) : 0u;
  cr = fclose(fp);
  return (cr == 0 && nw == len) ? CFC_OK : CFC_ERR_IO;
}

/* ========================================================================== */
/* Custom Fault-Injecting Allocator for Free-Error Percolation                */
/* ========================================================================== */

typedef struct i18n_fail_free_ctx {
  cfc_error_e free_err;
} i18n_fail_free_ctx_t;

static CFC_NO_DISCARD cfc_error_e i18n_fault_malloc_cb(void *ctx, size_t sz,
                                                       void **out_p) {
  return cfc_malloc(sz + ((size_t)(ctx == (void *)out_p) * 0u), out_p);
}

static CFC_NO_DISCARD cfc_error_e i18n_fault_realloc_cb(void *ctx, void *p,
                                                        size_t sz,
                                                        void **out_p) {
  return cfc_realloc(p, sz + ((size_t)(ctx == p) * 0u), out_p);
}

static CFC_NO_DISCARD cfc_error_e i18n_fault_free_cb(void *ctx, void *p) {
  i18n_fail_free_ctx_t *fc;
  cfc_error_e rc;
  fc = (i18n_fail_free_ctx_t *)ctx;
  rc = cfc_free(&p);
  if (fc != NULL && fc->free_err != CFC_OK) {
    return fc->free_err;
  }
  return rc;
}

/* ========================================================================== */
/* Suite 1: Lifecycle, Default Singleton, RTL Detection & Reactive Signals    */
/* ========================================================================== */

#ifndef CFC_NO_SIGNALS
typedef struct i18n_reactive_spy {
  cfc_signal_t *loc_sig;
  cfc_signal_t *rtl_sig;
  char last_loc[32];
  cfc_bool_e last_rtl;
  int runs;
} i18n_reactive_spy_t;

static CFC_NO_DISCARD cfc_error_e i18n_spy_effect_cb(void *userdata) {
  i18n_reactive_spy_t *spy;
  cfc_signal_payload_u lp;
  cfc_signal_payload_u rp;
  cfc_error_e rc;

  spy = (i18n_reactive_spy_t *)userdata;
  rc = cfc_signal_get(spy->loc_sig, &lp);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_get(spy->rtl_sig, &rp);
  if (rc != CFC_OK) {
    return rc;
  }
  spy->runs += 1;
  spy->last_rtl = rp.bool_val;
  return cfc_strcpy_s(spy->last_loc, sizeof(spy->last_loc), lp.str_val);
}
#endif

TEST test_i18n_lifecycle_singleton_rtl_and_signals(void) {
  cfc_i18n_config_t cfg;
  cfc_allocator_t bad_alloc;
  cfc_i18n_t *i18n;
  cfc_i18n_t *def1;
  cfc_i18n_t *def2;
  const char *loc;
  const char *fb;
  cfc_bool_e is_rtl;

  /* 1. Validation guards */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_create(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_destroy(NULL));
  i18n = NULL;
  ASSERT_EQ(CFC_OK, cfc_i18n_destroy(&i18n));

  memset(&bad_alloc, 0, sizeof(bad_alloc));
  memset(&cfg, 0, sizeof(cfg));
  cfg.allocator = &bad_alloc;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_create(&cfg, &i18n));
  bad_alloc.malloc_fn = i18n_fault_malloc_cb;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_create(&cfg, &i18n));
  bad_alloc.realloc_fn = i18n_fault_realloc_cb;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_create(&cfg, &i18n));

  /* 2. Default singleton lifecycle */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_get_default(NULL));
  ASSERT_EQ(CFC_OK, cfc_i18n_reset_default());
  def1 = NULL;
  def2 = NULL;
  ASSERT_EQ(CFC_OK, cfc_i18n_get_default(&def1));
  ASSERT(def1 != NULL);
  ASSERT_EQ(CFC_OK, cfc_i18n_get_default(&def2));
  ASSERT(def1 == def2);
  /* Setting same pointer keeps it intact; installing custom replaces owned */
  ASSERT_EQ(CFC_OK, cfc_i18n_set_default(def1));
  memset(&cfg, 0, sizeof(cfg));
  cfg.default_locale = "ar-EG";
  cfg.fallback_locale = "en-GB";
  ASSERT_EQ(CFC_OK, cfc_i18n_create(&cfg, &i18n));
  /* Re-create owned singleton then replace with external i18n */
  ASSERT_EQ(CFC_OK, cfc_i18n_destroy(&def1));
  ASSERT_EQ(CFC_OK, cfc_i18n_get_default(&def1));
  ASSERT_EQ(CFC_OK, cfc_i18n_set_default(i18n));
  ASSERT_EQ(CFC_OK, cfc_i18n_get_default(&def2));
  ASSERT(def2 == i18n);
  /* Replacing non-owned default with NULL then re-installing tests both paths
   */
  ASSERT_EQ(CFC_OK, cfc_i18n_reset_default());
  ASSERT_EQ(CFC_OK, cfc_i18n_set_default(i18n));
  /* Destroying the active external default automatically clears default slot */
  ASSERT_EQ(CFC_OK, cfc_i18n_destroy(&i18n));
  ASSERT_EQ(CFC_OK, cfc_i18n_get_default(&def1));
  ASSERT(def1 != NULL);
  ASSERT_EQ(CFC_OK, cfc_i18n_get_locale(def1, &loc));
  ASSERT_STR_EQ("en-US", loc);
  ASSERT_EQ(CFC_OK, cfc_i18n_reset_default());

  /* 3. BCP-47 RTL detection across primary subtags & script overrides */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_is_rtl_locale(NULL, &is_rtl));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_is_rtl_locale("en", NULL));
  {
    static const char *const rtl_cases[] = {
        "ar",      "AR-SA",    "ar_EG",  "he",      "he-IL",   "iw",
        "fa-IR",   "ur_PK",    "yi",     "ji",      "dv-MV",   "ps",
        "ku",      "sd",       "ug",     "az-Arab", "pa_ARAB", "yi-Hebr",
        "dv-Thaa", "syr-Syrc", "ar-1994"};
    static const char *const ltr_cases[] = {
        "",      "en",      "en-US",   "fr_CA",      "zh-Hans-CN",
        "ja-JP", "ku-Latn", "ug_CYRL", "de-1996-DE", "eng"};
    size_t idx;
    for (idx = 0u; idx < sizeof(rtl_cases) / sizeof(rtl_cases[0]); ++idx) {
      is_rtl = CFC_FALSE;
      ASSERT_EQ(CFC_OK, cfc_i18n_is_rtl_locale(rtl_cases[idx], &is_rtl));
      ASSERT_EQ(CFC_TRUE, is_rtl);
    }
    for (idx = 0u; idx < sizeof(ltr_cases) / sizeof(ltr_cases[0]); ++idx) {
      is_rtl = CFC_TRUE;
      ASSERT_EQ(CFC_OK, cfc_i18n_is_rtl_locale(ltr_cases[idx], &is_rtl));
      ASSERT_EQ(CFC_FALSE, is_rtl);
    }
  }

  /* 4. Locale / fallback getters, setters & reactive signals */
  memset(&cfg, 0, sizeof(cfg));
  cfg.default_locale = "";
  cfg.fallback_locale = NULL;
  ASSERT_EQ(CFC_OK, cfc_i18n_create(&cfg, &i18n));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_get_locale(NULL, &loc));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_get_locale(i18n, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_set_locale(NULL, "en"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_set_locale(i18n, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_set_locale(i18n, ""));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_is_rtl(NULL, &is_rtl));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_is_rtl(i18n, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_set_fallback_locale(NULL, "en"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_get_fallback_locale(NULL, &fb));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_get_fallback_locale(i18n, NULL));

  ASSERT_EQ(CFC_OK, cfc_i18n_get_locale(i18n, &loc));
  ASSERT_STR_EQ("en-US", loc);
  ASSERT_EQ(CFC_OK, cfc_i18n_get_fallback_locale(i18n, &fb));
  ASSERT_STR_EQ("en", fb);
  ASSERT_EQ(CFC_OK, cfc_i18n_is_rtl(i18n, &is_rtl));
  ASSERT_EQ(CFC_FALSE, is_rtl);

#ifndef CFC_NO_SIGNALS
  {
    i18n_reactive_spy_t spy;
    cfc_effect_t *eff;

    ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_get_locale_signal(NULL, &spy.loc_sig));
    ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_get_locale_signal(i18n, NULL));
    ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_get_rtl_signal(NULL, &spy.rtl_sig));
    ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_get_rtl_signal(i18n, NULL));

    memset(&spy, 0, sizeof(spy));
    ASSERT_EQ(CFC_OK, cfc_i18n_get_locale_signal(i18n, &spy.loc_sig));
    ASSERT_EQ(CFC_OK, cfc_i18n_get_rtl_signal(i18n, &spy.rtl_sig));
    eff = NULL;
    ASSERT_EQ(CFC_OK, cfc_effect_create(i18n_spy_effect_cb, NULL, &spy, NULL,
                                        NULL, &eff));
    ASSERT_EQ(1, spy.runs);
    ASSERT_STR_EQ("en-US", spy.last_loc);
    ASSERT_EQ(CFC_FALSE, spy.last_rtl);

    /* Setting identical locale is a no-op */
    ASSERT_EQ(CFC_OK, cfc_i18n_set_locale(i18n, "en-US"));
    ASSERT_EQ(1, spy.runs);

    /* Switching to Arabic updates both locale_signal and rtl_signal! */
    ASSERT_EQ(CFC_OK, cfc_i18n_set_locale(i18n, "ar-SA"));
    ASSERT_STR_EQ("ar-SA", spy.last_loc);
    ASSERT_EQ(CFC_TRUE, spy.last_rtl);
    ASSERT(spy.runs >= 2);
    ASSERT_EQ(CFC_OK, cfc_i18n_is_rtl(i18n, &is_rtl));
    ASSERT_EQ(CFC_TRUE, is_rtl);

    ASSERT_EQ(CFC_OK, cfc_effect_destroy(&eff));
  }
#endif

  ASSERT_EQ(CFC_OK, cfc_i18n_set_fallback_locale(i18n, "de-DE"));
  ASSERT_EQ(CFC_OK, cfc_i18n_get_fallback_locale(i18n, &fb));
  ASSERT_STR_EQ("de-DE", fb);
  ASSERT_EQ(CFC_OK, cfc_i18n_set_fallback_locale(i18n, NULL));
  ASSERT_EQ(CFC_OK, cfc_i18n_get_fallback_locale(i18n, &fb));
  ASSERT_STR_EQ("", fb);

  ASSERT_EQ(CFC_OK, cfc_i18n_destroy(&i18n));
  PASS();
}

/* ========================================================================== */
/* Suite 2: Flat & Nested JSON Catalogs, File Loading & Fallback Resolution   */
/* ========================================================================== */

TEST test_i18n_catalogs_fallback_and_io_errors(void) {
  const char *cat_path = "cfc_test_i18n_fr.json";
  cfc_i18n_config_t cfg;
  cfc_allocator_t bad_alloc;
  i18n_fail_free_ctx_t fctx;
  cfc_i18n_t *i18n;
  const char *val;
  int k;
  char kbuf[24];

  ASSERT_EQ(CFC_OK, cleanup_i18n_tmp_destroy(cat_path));

  memset(&cfg, 0, sizeof(cfg));
  cfg.default_locale = "fr-CA";
  cfg.fallback_locale = "en-US";
  ASSERT_EQ(CFC_OK, cfc_i18n_create(&cfg, &i18n));

  /* Parameter validation */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_set(NULL, "en", "k", "v"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_set(i18n, "", "k", "v"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_set(i18n, "en", NULL, "v"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_set(i18n, "en", "", "v"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_set(i18n, "en", "k", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_load_catalog_json(NULL, "en", "{}"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_load_catalog_json(i18n, NULL, "{}"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_load_catalog_json(i18n, "", "{}"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_load_catalog_json(i18n, "en", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_load_catalog_file(NULL, "en", "a.json"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_load_catalog_file(i18n, NULL, "a.json"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_load_catalog_file(i18n, "", "a.json"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_load_catalog_file(i18n, "en", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_load_catalog_file(i18n, "en", ""));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_get(NULL, "k", &val));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_get(i18n, NULL, &val));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_get(i18n, "", &val));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_get(i18n, "k", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_get_or_key(NULL, "k", &val));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_get_or_key(i18n, NULL, &val));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_get_or_key(i18n, "", &val));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_get_or_key(i18n, "k", NULL));

  /* Load base "en", regional "en-US", base "fr" (from disk!), and "fr-CA" */
  ASSERT_EQ(CFC_OK, cfc_i18n_load_catalog_json(
                        i18n, "en",
                        "{\"common\":{\"save\":\"Save\",\"cancel\":\"Cancel\"},"
                        "\"flat.only_en\":\"From EN Base\"}"));
  ASSERT_EQ(CFC_OK,
            cfc_i18n_load_catalog_json(
                i18n, "en-US", "{\"regional\":{\"color\":\"Color US\"}}"));
  ASSERT_EQ(CFC_OK,
            write_i18n_file(cat_path,
                            "{\"common\":{\"save\":\"Enregistrer\"},"
                            "\"nav\":{\"home\":{\"title\":\"Accueil\"}}}"));
  ASSERT_EQ(CFC_OK, cfc_i18n_load_catalog_file(i18n, "fr", cat_path));

  /* Runtime cfc_i18n_set with locale == NULL targets active "fr-CA" */
  ASSERT_EQ(CFC_OK, cfc_i18n_set(i18n, NULL, "ca.greeting", "Allo QC"));
  /* Overwrite existing key in place + add >8 keys and >4 catalogs for growth */
  ASSERT_EQ(CFC_OK, cfc_i18n_set(i18n, "fr-CA", "ca.greeting", "Bonjour QC"));
  for (k = 0; k < 10; ++k) {
    ASSERT_EQ(CFC_OK, cfc_sprintf_s(kbuf, sizeof(kbuf), "extra.k%d", k));
    ASSERT_EQ(CFC_OK, cfc_i18n_set(i18n, "fr-CA", kbuf, "v"));
  }
  ASSERT_EQ(CFC_OK, cfc_i18n_set(i18n, "de", "x", "1"));
  ASSERT_EQ(CFC_OK, cfc_i18n_set(i18n, "es", "x", "2"));

  /* Verify full 4-tier fallback chain: fr-CA -> fr -> en-US -> en -> missing */
  ASSERT_EQ(CFC_OK, cfc_i18n_get(i18n, "ca.greeting", &val));
  ASSERT_STR_EQ("Bonjour QC", val);
  ASSERT_EQ(CFC_OK, cfc_i18n_get(i18n, "common.save", &val));
  ASSERT_STR_EQ("Enregistrer", val);
  ASSERT_EQ(CFC_OK, cfc_i18n_get(i18n, "nav.home.title", &val));
  ASSERT_STR_EQ("Accueil", val);
  ASSERT_EQ(CFC_OK, cfc_i18n_get(i18n, "regional.color", &val));
  ASSERT_STR_EQ("Color US", val);
  ASSERT_EQ(CFC_OK, cfc_i18n_get(i18n, "flat.only_en", &val));
  ASSERT_STR_EQ("From EN Base", val);

  ASSERT_EQ(CFC_ERR_NOT_FOUND, cfc_i18n_get(i18n, "unknown.key", &val));
  ASSERT_STR_EQ("unknown.key", val);
  ASSERT_EQ(CFC_OK, cfc_i18n_get_or_key(i18n, "unknown.key", &val));
  ASSERT_STR_EQ("unknown.key", val);
  ASSERT_EQ(CFC_OK, cfc_i18n_get_or_key(i18n, "common.save", &val));
  ASSERT_STR_EQ("Enregistrer", val);

  /* Primary-only active & fallback locales + disabled fallback */
  ASSERT_EQ(CFC_OK, cfc_i18n_set_locale(i18n, "fr"));
  ASSERT_EQ(CFC_OK, cfc_i18n_set_fallback_locale(i18n, "en"));
  ASSERT_EQ(CFC_OK, cfc_i18n_get(i18n, "flat.only_en", &val));
  ASSERT_STR_EQ("From EN Base", val);
  ASSERT_EQ(CFC_OK, cfc_i18n_set_fallback_locale(i18n, ""));
  ASSERT_EQ(CFC_ERR_NOT_FOUND, cfc_i18n_get(i18n, "flat.only_en", &val));
  /* Leading-hyphen degenerate locale tags (base_len == 0) */
  ASSERT_EQ(CFC_OK, cfc_i18n_set_locale(i18n, "-x"));
  ASSERT_EQ(CFC_OK, cfc_i18n_set_fallback_locale(i18n, "-y"));
  ASSERT_EQ(CFC_ERR_NOT_FOUND, cfc_i18n_get(i18n, "flat.only_en", &val));

  /* Malformed JSON catalog payloads */
  ASSERT_EQ(CFC_ERR_PARSE, cfc_i18n_load_catalog_json(i18n, "en", "{bad"));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_i18n_load_catalog_json(i18n, "en", "[1,2]"));
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_i18n_load_catalog_json(i18n, "en", "{\"\":\"val\"}"));
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_i18n_load_catalog_json(i18n, "en", "{\"a\":{\"\":\"val\"}}"));
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_i18n_load_catalog_json(i18n, "en", "{\"num\":42}"));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_i18n_load_catalog_json(
                               i18n, "en", "{\"nested\":{\"arr\":[]}}"));
  /* Atomic pre-flight validation ensures malformed multi-key JSON does not
   * create or partially populate a new locale catalog */
  ASSERT_EQ(CFC_ERR_PARSE, cfc_i18n_load_catalog_json(
                               i18n, "de", "{\"good\":\"Hallo\",\"bad\":42}"));
  ASSERT_EQ(CFC_OK, cfc_i18n_set_locale(i18n, "de"));
  ASSERT_EQ(CFC_ERR_NOT_FOUND, cfc_i18n_get(i18n, "good", &val));

  /* File I/O error branches on cfc_i18n_load_catalog_file */
  ASSERT_EQ(CFC_ERR_NOT_FOUND, cfc_i18n_load_catalog_file(
                                   i18n, "en", "nonexistent_i18n_99999.json"));
  ASSERT_EQ(CFC_ERR_IO, cfc_i18n_load_catalog_file(i18n, "en", "."));
  ASSERT_EQ(CFC_OK, write_i18n_file(cat_path, ""));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_i18n_load_catalog_file(i18n, "en", cat_path));
  ASSERT_EQ(CFC_OK, write_i18n_file(cat_path, "{\"ok\":\"1\"}"));
#if !defined(_WIN32)
  {
    cfs_path cp;
    cfs_error_code cec;
    cfs_path_init(&cp);
    ASSERT_EQ(cfs_errc_success,
              cfs_path_init_str(&cp, CFS_STR("cfc_test_i18n_fr.json")));
    memset(&cec, 0, sizeof(cec));
    if (cfs_permissions(&cp, cfs_perms_none, cfs_perm_options_replace, &cec) ==
        cfs_errc_success) {
      FILE *probe_fp;
      probe_fp = fopen(cat_path, "rb");
      if (probe_fp != NULL) {
        /* Elevated privileges (e.g. Cygwin Administrator with SeBackupPrivilege
         * or POSIX root) bypass 0000 DACL/mode read restrictions. */
        ASSERT_EQ(0, fclose(probe_fp));
      } else {
        ASSERT_EQ(CFC_ERR_IO, cfc_i18n_load_catalog_file(i18n, "en", cat_path));
      }
      ASSERT_EQ(cfs_errc_success,
                cfs_permissions(
                    &cp,
                    (cfs_perms)(cfs_perms_owner_read | cfs_perms_owner_write),
                    cfs_perm_options_replace, &cec));
    }
    cfs_path_destroy(&cp);
  }
#endif

  ASSERT_EQ(CFC_OK, cfc_i18n_destroy(&i18n));

  /* Custom allocator free_fn error percolation on cfs_path_destroy & destroy */
  memset(&fctx, 0, sizeof(fctx));
  bad_alloc.ctx = &fctx;
  bad_alloc.malloc_fn = i18n_fault_malloc_cb;
  bad_alloc.realloc_fn = i18n_fault_realloc_cb;
  bad_alloc.free_fn = i18n_fault_free_cb;
  memset(&cfg, 0, sizeof(cfg));
  cfg.allocator = &bad_alloc;
  ASSERT_EQ(CFC_OK, cfc_i18n_create(&cfg, &i18n));
  ASSERT_EQ(CFC_OK, cfc_i18n_set(i18n, "en", "k", "v1"));
  fctx.free_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_i18n_load_catalog_file(i18n, "en", cat_path));
  ASSERT_EQ(CFC_ERR_IO,
            cfc_i18n_load_catalog_json(i18n, "en", "{\"nest\":{\"a\":\"b\"}}"));
  ASSERT_EQ(CFC_ERR_IO, cfc_i18n_set(i18n, "en", "k", "v2"));
  ASSERT_EQ(CFC_ERR_IO, cfc_i18n_destroy(&i18n));

  ASSERT_EQ(CFC_OK, cleanup_i18n_tmp_destroy(cat_path));
  PASS();
}

/* ========================================================================== */
/* Suite 3: Number, Currency, Date, Pluralization & Interpolation Formatters  */
/* ========================================================================== */

TEST test_i18n_formatters_plurals_and_interpolation(void) {
  char buf[128];
  char tiny[6];
  double zero_d;
  double nan_val;
  cfc_i18n_plural_category_e cat;
  cfc_i18n_plural_forms_t forms;
  const char *sel;
  cfc_i18n_arg_t args[4];
  cfc_i18n_t *i18n;

  zero_d = 0.0;
  nan_val = zero_d / zero_d;

  /* 1. cfc_i18n_format_number */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_format_number("en", 1.0, 2, NULL, 10u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_format_number("en", 1.0, 2, buf, 0u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_format_number("en", 1.0, -1, buf, 32u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_format_number("en", 1.0, 13, buf, 32u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_format_number("en", nan_val, 2, buf, sizeof(buf)));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_format_number("en", 1.0e35, 2, buf, sizeof(buf)));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_format_number("en", -1.0e35, 2, buf, sizeof(buf)));

  ASSERT_EQ(CFC_OK,
            cfc_i18n_format_number("", 1234567.89, 2, buf, sizeof(buf)));
  ASSERT_STR_EQ("1,234,567.89", buf);
  ASSERT_EQ(CFC_OK,
            cfc_i18n_format_number(NULL, 1234567.89, 2, buf, sizeof(buf)));
  ASSERT_STR_EQ("1,234,567.89", buf);
  ASSERT_EQ(CFC_OK,
            cfc_i18n_format_number("-bad", 1000.0, 0, buf, sizeof(buf)));
  ASSERT_STR_EQ("1,000", buf);
  ASSERT_EQ(CFC_OK, cfc_i18n_format_number("verylongsubtag", 42.5, 1, buf,
                                           sizeof(buf)));
  ASSERT_STR_EQ("42.5", buf);
  ASSERT_EQ(CFC_OK,
            cfc_i18n_format_number("de-DE", -1234567.89, 2, buf, sizeof(buf)));
  ASSERT_STR_EQ("-1.234.567,89", buf);
  ASSERT_EQ(CFC_OK,
            cfc_i18n_format_number("fr-FR", 1234567.5, 2, buf, sizeof(buf)));
  ASSERT_STR_EQ("1 234 567,50", buf);
  /* -0.0001 rounded to 2 decimals suppresses negative sign -> "0.00" */
  ASSERT_EQ(CFC_OK,
            cfc_i18n_format_number("en-US", -0.0001, 2, buf, sizeof(buf)));
  ASSERT_STR_EQ("0.00", buf);
  ASSERT_EQ(CFC_ERR_OVERFLOW,
            cfc_i18n_format_number("en-US", 12345.67, 2, tiny, sizeof(tiny)));

  /* 2. cfc_i18n_format_currency */
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_format_currency("en", NULL, 10.0, buf, sizeof(buf)));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_format_currency("en", "USD", 10.0, NULL, 16u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_format_currency("en", "USD", 10.0, buf, 0u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_format_currency("en", "US", 10.0, buf, sizeof(buf)));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_format_currency("en", "US1", 10.0, buf, sizeof(buf)));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_format_currency("en", "US~", 10.0, buf, sizeof(buf)));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_format_currency("en", "USD", nan_val, buf, sizeof(buf)));

  ASSERT_EQ(CFC_OK,
            cfc_i18n_format_currency("en-US", "usd", 1234.5, buf, sizeof(buf)));
  ASSERT_STR_EQ("$1,234.50", buf);
  ASSERT_EQ(CFC_OK, cfc_i18n_format_currency("en-US", "USD", -1234.5, buf,
                                             sizeof(buf)));
  ASSERT_STR_EQ("-$1,234.50", buf);
  ASSERT_EQ(CFC_OK,
            cfc_i18n_format_currency("de-DE", "EUR", 1234.5, buf, sizeof(buf)));
  ASSERT_STR_EQ("1.234,50 \xE2\x82\xAC", buf);
  ASSERT_EQ(CFC_OK,
            cfc_i18n_format_currency("en-GB", "GBP", 99.5, buf, sizeof(buf)));
  ASSERT_STR_EQ("\xC2\xA3"
                "99.50",
                buf);
  ASSERT_EQ(CFC_OK, cfc_i18n_format_currency("ja-JP", "JPY", 12345.0, buf,
                                             sizeof(buf)));
  ASSERT_STR_EQ("\xC2\xA5"
                "12,345",
                buf);
  ASSERT_EQ(CFC_OK,
            cfc_i18n_format_currency("en-US", "chf", -50.25, buf, sizeof(buf)));
  ASSERT_STR_EQ("-CHF 50.25", buf);
  ASSERT_EQ(CFC_OK,
            cfc_i18n_format_currency("fr-FR", "CHF", 50.25, buf, sizeof(buf)));
  ASSERT_STR_EQ("50,25 CHF", buf);

  /* Sweep currency buffer capacities 1..11 on prefix & suffix to cover all
   * cfc_i18n_buf_append overflow exits */
  {
    size_t cap;
    for (cap = 1u; cap <= 10u; ++cap) {
      ASSERT_EQ(CFC_ERR_OVERFLOW,
                cfc_i18n_format_currency("en-US", "CHF", -12.34, buf, cap));
    }
    for (cap = 1u; cap <= 9u; ++cap) {
      ASSERT_EQ(CFC_ERR_OVERFLOW,
                cfc_i18n_format_currency("fr-FR", "CHF", 12.34, buf, cap));
    }
  }

  /* 3. cfc_i18n_format_date (epoch 0, negative pre-1970, BCE, leap year,
   * post-2038!) */
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_format_date("en", (int64_t)0, "%Y", NULL, 16u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_format_date("en", (int64_t)0, "%Y", buf, 0u));

  /* Epoch 0 -> 1970-01-01 00:00:00.000 (12:00:00 AM) */
  ASSERT_EQ(CFC_OK, cfc_i18n_format_date("en-US", (int64_t)0,
                                         "%Y-%m-%d %H:%M:%S.%L %I %p %%", buf,
                                         sizeof(buf)));
  ASSERT_STR_EQ("1970-01-01 00:00:00.000 12 AM %", buf);

  /* -1 ms -> 1969-12-31 23:59:59.999 (11 PM) */
  ASSERT_EQ(CFC_OK, cfc_i18n_format_date("en-US", (int64_t)-1,
                                         "%Y-%m-%d %H:%M:%S.%L %I %p", buf,
                                         sizeof(buf)));
  ASSERT_STR_EQ("1969-12-31 23:59:59.999 11 PM", buf);

  /* Negative proleptic year (-62167305600000 ms is before 0000-01-01 -> -0001)
   */
  ASSERT_EQ(CFC_OK, cfc_i18n_format_date(
                        "en-US", (int64_t)-62167305600.0 * (int64_t)1000,
                        "%Y-%m-%d", buf, sizeof(buf)));
  ASSERT_STR_EQ("-0001-12-31", buf);

  /* Leap day 2024-02-29T12:30:45.123Z -> 1709209845123 ms */
  ASSERT_EQ(CFC_OK,
            cfc_i18n_format_date(
                "en-US", ((int64_t)1709209845 * (int64_t)1000) + (int64_t)123,
                "%Y-%m-%d %H:%M:%S.%L %I %p", buf, sizeof(buf)));
  ASSERT_STR_EQ("2024-02-29 12:30:45.123 12 PM", buf);

  /* Post-2038 timestamp: 2050-12-31T15:04:05.007Z -> 2556111845007 ms */
  ASSERT_EQ(CFC_OK,
            cfc_i18n_format_date(
                "en-US", ((int64_t)2556111845UL * (int64_t)1000) + (int64_t)7,
                "%Y-%m-%d %H:%M:%S.%L %I %p", buf, sizeof(buf)));
  ASSERT_STR_EQ("2050-12-31 15:04:05.007 03 PM", buf);

  /* Locale default patterns when pattern == NULL or "" */
  ASSERT_EQ(CFC_OK,
            cfc_i18n_format_date(NULL, (int64_t)0, NULL, buf, sizeof(buf)));
  ASSERT_STR_EQ("01/01/1970", buf);
  ASSERT_EQ(CFC_OK, cfc_i18n_format_date("en-GB", (int64_t)86400000, "", buf,
                                         sizeof(buf)));
  ASSERT_STR_EQ("02/01/1970", buf);
  ASSERT_EQ(CFC_OK, cfc_i18n_format_date("en_gb-posix", (int64_t)86400000, NULL,
                                         buf, sizeof(buf)));
  ASSERT_STR_EQ("02/01/1970", buf);
  ASSERT_EQ(CFC_OK, cfc_i18n_format_date("en_gb_posix", (int64_t)86400000, NULL,
                                         buf, sizeof(buf)));
  ASSERT_STR_EQ("02/01/1970", buf);
  ASSERT_EQ(CFC_OK, cfc_i18n_format_date("en-US", (int64_t)86400000, NULL, buf,
                                         sizeof(buf)));
  ASSERT_STR_EQ("01/02/1970", buf);
  ASSERT_EQ(CFC_OK, cfc_i18n_format_date("en-GA", (int64_t)86400000, NULL, buf,
                                         sizeof(buf)));
  ASSERT_STR_EQ("01/02/1970", buf);
  ASSERT_EQ(CFC_OK, cfc_i18n_format_date("en-GBP", (int64_t)86400000, NULL, buf,
                                         sizeof(buf)));
  ASSERT_STR_EQ("01/02/1970", buf);
  ASSERT_EQ(CFC_OK, cfc_i18n_format_date("fr-FR", (int64_t)86400000, NULL, buf,
                                         sizeof(buf)));
  ASSERT_STR_EQ("02/01/1970", buf);
  ASSERT_EQ(CFC_OK, cfc_i18n_format_date("de-DE", (int64_t)86400000, NULL, buf,
                                         sizeof(buf)));
  ASSERT_STR_EQ("02.01.1970", buf);
  ASSERT_EQ(CFC_OK, cfc_i18n_format_date("ja-JP", (int64_t)86400000, NULL, buf,
                                         sizeof(buf)));
  ASSERT_STR_EQ("1970-01-02", buf);

  /* Malformed patterns & overflow */
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_i18n_format_date("en", (int64_t)0, "%Y%", buf, sizeof(buf)));
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_i18n_format_date("en", (int64_t)0, "%Q", buf, sizeof(buf)));
  ASSERT_EQ(CFC_ERR_OVERFLOW,
            cfc_i18n_format_date("en", (int64_t)0, "literal_long", tiny, 4u));
  ASSERT_EQ(CFC_ERR_OVERFLOW,
            cfc_i18n_format_date("en", (int64_t)0, "%Y-%m", tiny, 4u));

  /* 4. CLDR Pluralization */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_select_plural_category("en", 1, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_pluralize("en", 1, NULL, &sel));
  memset(&forms, 0, sizeof(forms));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_pluralize("en", 1, &forms, &sel));
  forms.other = "other";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_pluralize("en", 1, &forms, NULL));

  /* East Asian */
  ASSERT_EQ(CFC_OK, cfc_i18n_select_plural_category("ja-JP", 1, &cat));
  ASSERT_EQ(CFC_PLURAL_OTHER, cat);

  /* Arabic 6 forms (populated & fallback to other when optional slots NULL) */
  ASSERT_EQ(CFC_OK, cfc_i18n_pluralize("ar", 0, &forms, &sel));
  ASSERT_STR_EQ("other", sel);
  ASSERT_EQ(CFC_OK, cfc_i18n_pluralize("ar", 2, &forms, &sel));
  ASSERT_STR_EQ("other", sel);
  ASSERT_EQ(CFC_OK, cfc_i18n_pluralize("ar", 5, &forms, &sel));
  ASSERT_STR_EQ("other", sel);
  ASSERT_EQ(CFC_OK, cfc_i18n_pluralize("ar", 15, &forms, &sel));
  ASSERT_STR_EQ("other", sel);

  forms.zero = "z";
  forms.one = "o";
  forms.two = "t";
  forms.few = "f";
  forms.many = "m";
  forms.other = "x";
  ASSERT_EQ(CFC_OK, cfc_i18n_pluralize("ar-SA", 0, &forms, &sel));
  ASSERT_STR_EQ("z", sel);
  ASSERT_EQ(CFC_OK, cfc_i18n_pluralize("ar-SA", 1, &forms, &sel));
  ASSERT_STR_EQ("o", sel);
  ASSERT_EQ(CFC_OK, cfc_i18n_pluralize("ar-SA", 2, &forms, &sel));
  ASSERT_STR_EQ("t", sel);
  ASSERT_EQ(CFC_OK, cfc_i18n_pluralize("ar-SA", 5, &forms, &sel));
  ASSERT_STR_EQ("f", sel);
  ASSERT_EQ(CFC_OK, cfc_i18n_pluralize("ar-SA", 15, &forms, &sel));
  ASSERT_STR_EQ("m", sel);
  ASSERT_EQ(CFC_OK, cfc_i18n_pluralize("ar-SA", 100, &forms, &sel));
  ASSERT_STR_EQ("x", sel);
  /* Trigger ZERO via select_plural_str when count != 0 cannot be zero, or when
   * forms.zero == NULL for Arabic count == 0 (already tested above!) */

  /* Russian Slavic rules */
  ASSERT_EQ(CFC_OK, cfc_i18n_select_plural_category("ru-RU", -1, &cat));
  ASSERT_EQ(CFC_PLURAL_ONE, cat);
  ASSERT_EQ(CFC_OK, cfc_i18n_select_plural_category("ru-RU", 21, &cat));
  ASSERT_EQ(CFC_PLURAL_ONE, cat);
  ASSERT_EQ(CFC_OK, cfc_i18n_select_plural_category("ru-RU", 11, &cat));
  ASSERT_EQ(CFC_PLURAL_MANY, cat);
  ASSERT_EQ(CFC_OK, cfc_i18n_select_plural_category("ru-RU", 2, &cat));
  ASSERT_EQ(CFC_PLURAL_FEW, cat);
  ASSERT_EQ(CFC_OK, cfc_i18n_select_plural_category("ru-RU", 13, &cat));
  ASSERT_EQ(CFC_PLURAL_MANY, cat);
  ASSERT_EQ(CFC_OK, cfc_i18n_select_plural_category("ru-RU", 24, &cat));
  ASSERT_EQ(CFC_PLURAL_FEW, cat);
  ASSERT_EQ(CFC_OK, cfc_i18n_select_plural_category("ru-RU", 5, &cat));
  ASSERT_EQ(CFC_PLURAL_MANY, cat);

  /* Polish rules */
  ASSERT_EQ(CFC_OK, cfc_i18n_select_plural_category("pl-PL", 1, &cat));
  ASSERT_EQ(CFC_PLURAL_ONE, cat);
  ASSERT_EQ(CFC_OK, cfc_i18n_select_plural_category("pl-PL", 21, &cat));
  ASSERT_EQ(CFC_PLURAL_MANY, cat);
  ASSERT_EQ(CFC_OK, cfc_i18n_select_plural_category("pl-PL", 3, &cat));
  ASSERT_EQ(CFC_PLURAL_FEW, cat);
  ASSERT_EQ(CFC_OK, cfc_i18n_select_plural_category("pl-PL", 12, &cat));
  ASSERT_EQ(CFC_PLURAL_MANY, cat);
  ASSERT_EQ(CFC_OK, cfc_i18n_select_plural_category("pl-PL", 22, &cat));
  ASSERT_EQ(CFC_PLURAL_FEW, cat);
  ASSERT_EQ(CFC_OK, cfc_i18n_select_plural_category("pl-PL", 5, &cat));
  ASSERT_EQ(CFC_PLURAL_MANY, cat);

  /* French / Hindi, Hebrew, English & 3-form convenience */
  ASSERT_EQ(CFC_OK, cfc_i18n_select_plural_category("fr-FR", 0, &cat));
  ASSERT_EQ(CFC_PLURAL_ONE, cat);
  ASSERT_EQ(CFC_OK, cfc_i18n_select_plural_category("hi-IN", 2, &cat));
  ASSERT_EQ(CFC_PLURAL_OTHER, cat);
  ASSERT_EQ(CFC_OK, cfc_i18n_select_plural_category("he-IL", 1, &cat));
  ASSERT_EQ(CFC_PLURAL_ONE, cat);
  ASSERT_EQ(CFC_OK, cfc_i18n_select_plural_category("iw", 2, &cat));
  ASSERT_EQ(CFC_PLURAL_TWO, cat);
  ASSERT_EQ(CFC_OK, cfc_i18n_select_plural_category("he", 5, &cat));
  ASSERT_EQ(CFC_PLURAL_OTHER, cat);

  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_pluralize_3("en", 1, "z", NULL, "o", buf, sizeof(buf)));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_pluralize_3("en", 1, "z", "1", NULL, buf, sizeof(buf)));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_pluralize_3("en", 1, "z", "1", "o", NULL, 10u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_pluralize_3("en", 1, "z", "1", "o", buf, 0u));
  ASSERT_EQ(CFC_OK, cfc_i18n_pluralize_3("en-US", 0, "No items", "1 item",
                                         "Many items", buf, sizeof(buf)));
  ASSERT_STR_EQ("No items", buf);
  ASSERT_EQ(CFC_OK, cfc_i18n_pluralize_3("en-US", 0, NULL, "1 item",
                                         "Many items", buf, sizeof(buf)));
  ASSERT_STR_EQ("Many items", buf);
  ASSERT_EQ(CFC_OK, cfc_i18n_pluralize_3("en-US", 1, "No items", "1 item",
                                         "Many items", buf, sizeof(buf)));
  ASSERT_STR_EQ("1 item", buf);
  ASSERT_EQ(CFC_ERR_OVERFLOW,
            cfc_i18n_pluralize_3("en-US", 2, NULL, "1", "Many items", tiny,
                                 sizeof(tiny)));

  /* 5. Template Interpolation & tr_interpolate */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_interpolate(NULL, NULL, 0u, buf, 16u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_interpolate("hi", NULL, 0u, NULL, 16u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_interpolate("hi", NULL, 0u, buf, 0u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_i18n_interpolate("hi", NULL, 1u, buf, 16u));

  args[0].key = NULL;
  args[0].value = "ignored";
  args[1].key = "name";
  args[1].value = "Ada";
  args[2].key = "empty";
  args[2].value = NULL;
  args[3].key = "miss_xx";
  args[3].value = "nope";

  ASSERT_EQ(CFC_OK, cfc_i18n_interpolate(
                        "Hi {literal} {{ \tname\t }}{{empty}} & {{missing}}!",
                        args, 4u, buf, sizeof(buf)));
  ASSERT_STR_EQ("Hi {literal} Ada & {{missing}}!", buf);

  ASSERT_EQ(CFC_ERR_PARSE, cfc_i18n_interpolate("Unclosed {{name", args, 3u,
                                                buf, sizeof(buf)));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_i18n_interpolate("Unclosed single } {{name}",
                                                args, 3u, buf, sizeof(buf)));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_i18n_interpolate("Empty {{  \t }}!", args, 3u,
                                                buf, sizeof(buf)));
  ASSERT_EQ(CFC_ERR_OVERFLOW,
            cfc_i18n_interpolate("Literal too long", NULL, 0u, tiny, 5u));
  ASSERT_EQ(CFC_ERR_OVERFLOW,
            cfc_i18n_interpolate("{{name}}____", args, 3u, tiny, 3u));
  ASSERT_EQ(CFC_ERR_OVERFLOW,
            cfc_i18n_interpolate("{{missing}}", args, 3u, tiny, 5u));

  i18n = NULL;
  ASSERT_EQ(CFC_OK, cfc_i18n_create(NULL, &i18n));
  ASSERT_EQ(CFC_OK,
            cfc_i18n_set(i18n, "en-US", "welcome", "Welcome, {{name}}!"));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_tr_interpolate(NULL, "welcome", args, 3u, buf, 32u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_tr_interpolate(i18n, NULL, args, 3u, buf, 32u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_tr_interpolate(i18n, "", args, 3u, buf, 32u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_tr_interpolate(i18n, "welcome", args, 3u, NULL, 32u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_tr_interpolate(i18n, "welcome", args, 3u, buf, 0u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_i18n_tr_interpolate(i18n, "welcome", NULL, 1u, buf, 32u));
  ASSERT_EQ(CFC_ERR_NOT_FOUND,
            cfc_i18n_tr_interpolate(i18n, "missing_k", args, 3u, buf, 32u));
  ASSERT_EQ(CFC_OK, cfc_i18n_tr_interpolate(i18n, "welcome", args, 4u, buf,
                                            sizeof(buf)));
  ASSERT_STR_EQ("Welcome, Ada!", buf);
  ASSERT_EQ(CFC_OK, cfc_i18n_tr_interpolate(i18n, "welcome", NULL, 0u, buf,
                                            sizeof(buf)));
  ASSERT_STR_EQ("Welcome, {{name}}!", buf);
  ASSERT_EQ(CFC_OK, cfc_i18n_destroy(&i18n));
  PASS();
}

#ifdef CFC_TESTING
/* ========================================================================== */
/* Suite 4: Deterministic OOM Fault-Injection Sweeps                          */
/* ========================================================================== */

#ifndef CFC_NO_SIGNALS
static CFC_NO_DISCARD cfc_error_e i18n_oom_rtl_only_cb(void *userdata) {
  cfc_signal_t *rtl_sig;
  cfc_signal_payload_u pay;
  rtl_sig = (cfc_signal_t *)userdata;
  return cfc_signal_get(rtl_sig, &pay);
}
#endif

CFC_NO_DISCARD static cfc_error_e
run_i18n_oom_workload(const char *catalog_file) {
  cfc_i18n_t *def_inst;
  cfc_i18n_t *i18n;
  const char *val;
  int k;
  char kbuf[24];
  cfc_error_e rc;
  cfc_error_e dr;
#ifndef CFC_NO_SIGNALS
  cfc_signal_t *loc_sig;
  cfc_signal_t *rtl_sig;
  cfc_effect_t *eff_loc;
  cfc_effect_t *eff_rtl;
  i18n_reactive_spy_t spy;
#endif

  rc = cfc_i18n_reset_default();
  if (rc != CFC_OK) {
    return rc;
  }
  def_inst = NULL;
  rc = cfc_i18n_get_default(&def_inst);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_i18n_reset_default();
  if (rc != CFC_OK) {
    return rc;
  }

  i18n = NULL;
  rc = cfc_i18n_create(NULL, &i18n);
  if (rc != CFC_OK) {
    return rc;
  }

#ifndef CFC_NO_SIGNALS
  memset(&spy, 0, sizeof(spy));
  loc_sig = NULL;
  rtl_sig = NULL;
  eff_loc = NULL;
  eff_rtl = NULL;
  rc = cfc_i18n_get_locale_signal(i18n, &loc_sig);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_i18n_get_rtl_signal(i18n, &rtl_sig);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  spy.loc_sig = loc_sig;
  spy.rtl_sig = rtl_sig;
  rc = cfc_effect_create(i18n_spy_effect_cb, NULL, &spy, NULL, NULL, &eff_loc);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  /* First locale switch tests locale_signal propagation OOM */
  rc = cfc_i18n_set_locale(i18n, "fr-CA");
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_effect_destroy(&eff_loc);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  /* Second switch with subscriber ONLY on rtl_signal tests rtl_signal OOM
   * rollback! */
  rc = cfc_effect_create(i18n_oom_rtl_only_cb, NULL, rtl_sig, NULL, NULL,
                         &eff_rtl);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_i18n_set_locale(i18n, "ar-SA");
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_effect_destroy(&eff_rtl);
  if (rc != CFC_OK) {
    goto cleanup;
  }
#else
  rc = cfc_i18n_set_locale(i18n, "ar-SA");
  if (rc != CFC_OK) {
    goto cleanup;
  }
#endif

  rc = cfc_i18n_set_fallback_locale(i18n, "en-US");
  if (rc != CFC_OK) {
    goto cleanup;
  }

  /* Populate >4 catalogs and >8 entries + nested JSON + file load */
  rc = cfc_i18n_set(i18n, "c1", "k", "v");
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_i18n_set(i18n, "c2", "k", "v");
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_i18n_set(i18n, "c3", "k", "v");
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_i18n_set(i18n, "c4", "k", "v");
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_i18n_set(i18n, "c5", "k", "v");
  if (rc != CFC_OK) {
    goto cleanup;
  }
  for (k = 0; k < 9; ++k) {
    rc = cfc_sprintf_s(kbuf, sizeof(kbuf), "k%d", k);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    rc = cfc_i18n_set(i18n, "ar-SA", kbuf, "val");
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }
  rc = cfc_i18n_set(i18n, "ar-SA", "k0", "updated");
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_i18n_load_catalog_json(
      i18n, "en-US", "{\"auth\":{\"login\":{\"btn\":\"Sign in\"}}}");
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_i18n_load_catalog_file(i18n, "fr", catalog_file);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_i18n_get(i18n, "auth.login.btn", &val);
  if (rc != CFC_OK) {
    goto cleanup;
  }

cleanup:
#ifndef CFC_NO_SIGNALS
  dr = cfc_effect_destroy(&eff_loc);
  rc = (rc != CFC_OK) ? rc : dr;
  dr = cfc_effect_destroy(&eff_rtl);
  rc = (rc != CFC_OK) ? rc : dr;
#endif
  dr = cfc_i18n_destroy(&i18n);
  return (rc != CFC_OK) ? rc : dr;
}

/** @brief Tracked greatest.h OOM sweep target over run_i18n_oom_workload. */
static NO_DISCARD greatest_err_t sweep_i18n_greatest_oom_target(void *udata) {
  const char *cat_file = udata != NULL ? (const char *)udata : "I18N_OOM.JSN";
  cfc_error_e rc = CFC_OK;
  cfc_error_e cr = CFC_OK;

  rc = run_i18n_oom_workload(cat_file);
  cr = cfc_i18n_reset_default();
  if (rc == CFC_OK && cr != CFC_OK) {
    rc = cr;
  }
#ifndef CFC_NO_SIGNALS
  cr = cfc_signal_graph_shutdown_default();
  if (rc == CFC_OK && cr != CFC_OK) {
    rc = cr;
  }
#endif
  return cfc_greatest_oom_rc(rc);
}

TEST test_i18n_oom_sweeps(void) {
  static char fat_cat[] = "I18N_OOM.JSN";
  const char *oom_cat = "cfc_test_i18n_oom.json";
  int step;
  cfc_error_e rc;

  ASSERT_EQ(CFC_OK,
            write_i18n_file(oom_cat, "{\"menu\":{\"file\":\"Fichier\"}}"));
  ASSERT_EQ(CDD_C_SUCCESS, cdd_json_set_allocation_functions(
                               cdd_i18n_hook_malloc, cdd_i18n_hook_free));

  for (step = 0; step < 300; ++step) {
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, step));
    rc = run_i18n_oom_workload(oom_cat);
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
    ASSERT_EQ(CFC_OK, cfc_i18n_reset_default());
    if (rc == CFC_OK) {
      break;
    }
    ASSERT_EQ(CFC_ERR_NOMEM, rc);
  }

  ASSERT_EQ(CDD_C_SUCCESS, cdd_json_set_allocation_functions(NULL, NULL));
  ASSERT(step > 20 && step < 300);
  ASSERT_EQ(CFC_OK, cleanup_i18n_tmp_destroy(oom_cat));

  /* Leak-verified greatest.h tracked OOM sweep across I18n + cdd-c JSON */
  ASSERT_ENUM_EQ(CFC_OK,
                 write_i18n_file(fat_cat, "{\"menu\":{\"file\":\"Fichier\"}}"),
                 cfc_greatest_error_str);
  ASSERT_ENUM_EQ(CFC_OK, cfc_i18n_reset_default(), cfc_greatest_error_str);
#ifndef CFC_NO_SIGNALS
  ASSERT_ENUM_EQ(CFC_OK, cfc_signal_graph_shutdown_default(),
                 cfc_greatest_error_str);
#endif
  OOM_RESET();
  TRY(cfc_greatest_oom_install_default());
  DEFER(cfc_greatest_oom_uninstall_defer_cb, NULL);
  TRY(cfc_greatest_cdd_oom_install());
  DEFER(cfc_greatest_cdd_oom_uninstall_defer_cb, NULL);
  ASSERT_OOM_SWEEP(sweep_i18n_greatest_oom_target, fat_cat, 1);
  ASSERT_NO_LEAKS();
  TRY(cfc_greatest_cdd_oom_uninstall());
  TRY(cfc_greatest_oom_uninstall_default());
  ASSERT_ENUM_EQ(CFC_OK, cleanup_i18n_tmp_destroy(fat_cat),
                 cfc_greatest_error_str);
  PASS();
}
#endif /* CFC_TESTING */

SUITE(i18n_suite) {
  RUN_TEST(test_i18n_lifecycle_singleton_rtl_and_signals);
  RUN_TEST(test_i18n_catalogs_fallback_and_io_errors);
  RUN_TEST(test_i18n_formatters_plurals_and_interpolation);
#ifdef CFC_TESTING
  RUN_TEST(test_i18n_oom_sweeps);
#endif
}

int main(int argc, char **argv) {
  GREATEST_MAIN_BEGIN();
  RUN_SUITE(i18n_suite);
  GREATEST_MAIN_END();
}
