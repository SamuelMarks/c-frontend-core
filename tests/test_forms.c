/**
 * @file test_forms.c
 * @brief Unit, CVA loop-prevention, debounce, async ticket staleness,
 * hierarchical aggregation, multi-step wizard, `c_orm_validate`, and OOM tests
 * for Phase 8 Headless Reactive Forms.
 */

/* clang-format off */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef CFC_NO_ROOM
#include "c_orm_api.h"
#include "c_orm_inline_macros.h"
#endif
#include "cfc/cfc.h"
#include "../src/form_internal.h"
#include "greatest.h"
/* clang-format on */

/* ========================================================================== */
/* Fallback Suite When Built With CFC_NO_SIGNALS                              */
/* ========================================================================== */

#ifdef CFC_NO_SIGNALS

TEST test_forms_without_signals(void) {
  cfc_form_control_t *ctrl;
  cfc_form_group_t *grp;
  cfc_form_array_t *arr;
  cfc_wizard_t *wiz;
  cfc_signal_payload_u val;
  cfc_signal_t *sig;
  cfc_form_status_e st;

  memset(&val, 0, sizeof(val));
  val.str_val = (char *)(size_t)("");
  ctrl = NULL;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(val, CFC_SIGNAL_TYPE_STRING, NULL, &ctrl));
  ASSERT_EQ(CFC_OK,
            cfc_form_control_add_validator(ctrl, cfc_validator_required, NULL));
  ASSERT_EQ(CFC_OK, cfc_form_control_get_status(ctrl, &st));
  ASSERT_EQ(CFC_FORM_INVALID, st);

  val.str_val = (char *)(size_t)("hello");
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ctrl, val));
  ASSERT_EQ(CFC_OK, cfc_form_control_get_status(ctrl, &st));
  ASSERT_EQ(CFC_FORM_VALID, st);

  sig = NULL;
  ASSERT_EQ(CFC_ERR_UNSUPPORTED, cfc_form_control_get_value_signal(ctrl, &sig));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED,
            cfc_form_control_get_status_signal(ctrl, &sig));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED,
            cfc_form_control_get_touched_signal(ctrl, &sig));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED, cfc_form_control_get_dirty_signal(ctrl, &sig));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED, cfc_form_control_get_error_signal(ctrl, &sig));

  grp = NULL;
  ASSERT_EQ(CFC_OK, cfc_form_group_create(NULL, &grp));
  ASSERT_EQ(CFC_OK, cfc_form_group_add_control(grp, "field", ctrl));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED, cfc_form_group_get_status_signal(grp, &sig));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED, cfc_form_group_get_is_valid_signal(grp, &sig));

  arr = NULL;
  ASSERT_EQ(CFC_OK, cfc_form_array_create(NULL, &arr));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED, cfc_form_array_get_status_signal(arr, &sig));

  wiz = NULL;
  ASSERT_EQ(CFC_OK, cfc_wizard_create(NULL, &wiz));
  ASSERT_EQ(CFC_OK, cfc_wizard_add_page(wiz, "p1", grp));
  ASSERT_EQ(CFC_OK, cfc_wizard_next(wiz));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED,
            cfc_wizard_get_current_index_signal(wiz, &sig));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED, cfc_wizard_get_can_next_signal(wiz, &sig));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED, cfc_wizard_get_can_prev_signal(wiz, &sig));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED, cfc_wizard_get_is_complete_signal(wiz, &sig));

  ASSERT_EQ(CFC_OK, cfc_wizard_destroy(&wiz));
  ASSERT_EQ(CFC_OK, cfc_form_array_destroy(&arr));
  ASSERT_EQ(CFC_OK, cfc_form_group_destroy(&grp));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&ctrl));
  PASS();
}

SUITE(forms_suite) { RUN_TEST(test_forms_without_signals); }

#else /* !CFC_NO_SIGNALS */

/* ========================================================================== */
/* Suite 1: Built-In Validators, Email & Portable C89 Pattern Matcher         */
/* ========================================================================== */

TEST test_builtin_validators_email_and_pattern(void) {
  cfc_form_control_t *sctrl;
  cfc_form_control_t *bctrl;
  cfc_form_control_t *pctrl;
  cfc_form_control_t *ictrl;
  cfc_form_control_t *i64ctrl;
  cfc_form_control_t *f32ctrl;
  cfc_form_control_t *f64ctrl;
  cfc_signal_payload_u v;
  cfc_bool_e ok;
  const char *msg;
  size_t len_bound;
  cfc_validator_range_int32_args_t r_i32;
  cfc_validator_range_float64_args_t r_f64;
  char long_buf[300];
  size_t i;

  memset(&v, 0, sizeof(v));
  sctrl = NULL;
  bctrl = NULL;
  pctrl = NULL;
  ictrl = NULL;
  i64ctrl = NULL;
  f32ctrl = NULL;
  f64ctrl = NULL;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &sctrl));
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_BOOL, NULL, &bctrl));
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_POINTER, NULL, &pctrl));
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_INT32, NULL, &ictrl));
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_INT64, NULL, &i64ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_control_create(v, CFC_SIGNAL_TYPE_FLOAT32, NULL,
                                            &f32ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_control_create(v, CFC_SIGNAL_TYPE_FLOAT64, NULL,
                                            &f64ctrl));

  /* 1. Required validator */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_validator_required(NULL, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_validator_required(sctrl, v, NULL, NULL, &msg));

  v.str_val = NULL;
  ASSERT_EQ(CFC_OK, cfc_validator_required(sctrl, v, NULL, &ok, NULL));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("");
  ASSERT_EQ(CFC_OK, cfc_validator_required(
                        sctrl, v, (void *)(size_t)("Need text"), &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_STR_EQ("Need text", msg);
  v.str_val = (char *)(size_t)("ok");
  ASSERT_EQ(CFC_OK, cfc_validator_required(sctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT(msg == NULL);

  v.bool_val = CFC_FALSE;
  ASSERT_EQ(CFC_OK, cfc_validator_required(bctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.bool_val = CFC_TRUE;
  ASSERT_EQ(CFC_OK, cfc_validator_required(bctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);

  v.ptr_val = NULL;
  ASSERT_EQ(CFC_OK, cfc_validator_required(pctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.ptr_val = (void *)&ok;
  ASSERT_EQ(CFC_OK, cfc_validator_required(pctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);

  v.i32_val = 0;
  ASSERT_EQ(CFC_OK, cfc_validator_required(ictrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);

  /* 2. min_length & max_length */
  len_bound = 3u;
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_min_length(NULL, v, &len_bound, &ok, &msg));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_validator_min_length(sctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_min_length(sctrl, v, &len_bound, NULL, &msg));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_min_length(ictrl, v, &len_bound, &ok, &msg));

  v.str_val = NULL;
  ASSERT_EQ(CFC_OK, cfc_validator_min_length(sctrl, v, &len_bound, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("abc");
  ASSERT_EQ(CFC_OK, cfc_validator_min_length(sctrl, v, &len_bound, &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);

  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_max_length(NULL, v, &len_bound, &ok, &msg));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_validator_max_length(sctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_max_length(sctrl, v, &len_bound, NULL, &msg));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_max_length(ictrl, v, &len_bound, &ok, &msg));

  v.str_val = NULL;
  ASSERT_EQ(CFC_OK, cfc_validator_max_length(sctrl, v, &len_bound, &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);
  v.str_val = (char *)(size_t)("abcd");
  ASSERT_EQ(CFC_OK, cfc_validator_max_length(sctrl, v, &len_bound, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);

  /* 3. range_int32 & range_float64 */
  r_i32.min_val = 10;
  r_i32.max_val = 5;
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_range_int32(NULL, v, &r_i32, &ok, &msg));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_range_int32(ictrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_range_int32(ictrl, v, &r_i32, NULL, &msg));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_range_int32(ictrl, v, &r_i32, &ok, &msg));

  r_i32.min_val = -10;
  r_i32.max_val = 20;
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_range_int32(bctrl, v, &r_i32, &ok, &msg));
  v.i32_val = 15;
  ASSERT_EQ(CFC_OK, cfc_validator_range_int32(ictrl, v, &r_i32, &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);
  v.i32_val = 25;
  ASSERT_EQ(CFC_OK, cfc_validator_range_int32(ictrl, v, &r_i32, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.i64_val = (int64_t)-20;
  ASSERT_EQ(CFC_OK, cfc_validator_range_int32(i64ctrl, v, &r_i32, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = NULL;
  ASSERT_EQ(CFC_OK, cfc_validator_range_int32(sctrl, v, &r_i32, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("");
  ASSERT_EQ(CFC_OK, cfc_validator_range_int32(sctrl, v, &r_i32, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("+");
  ASSERT_EQ(CFC_OK, cfc_validator_range_int32(sctrl, v, &r_i32, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("-");
  ASSERT_EQ(CFC_OK, cfc_validator_range_int32(sctrl, v, &r_i32, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("12x");
  ASSERT_EQ(CFC_OK, cfc_validator_range_int32(sctrl, v, &r_i32, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("12 ");
  ASSERT_EQ(CFC_OK, cfc_validator_range_int32(sctrl, v, &r_i32, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("9223372036854775808");
  ASSERT_EQ(CFC_OK, cfc_validator_range_int32(sctrl, v, &r_i32, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("-9223372036854775808");
  ASSERT_EQ(CFC_OK, cfc_validator_range_int32(sctrl, v, &r_i32, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("+12");
  ASSERT_EQ(CFC_OK, cfc_validator_range_int32(sctrl, v, &r_i32, &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);
  v.str_val = (char *)(size_t)("-5");
  ASSERT_EQ(CFC_OK, cfc_validator_range_int32(sctrl, v, &r_i32, &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);

  r_f64.min_val = 5.0;
  r_f64.max_val = 1.0;
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_range_float64(NULL, v, &r_f64, &ok, &msg));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_range_float64(f64ctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_range_float64(f64ctrl, v, &r_f64, NULL, &msg));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_range_float64(f64ctrl, v, &r_f64, &ok, &msg));

  r_f64.min_val = -2.5;
  r_f64.max_val = 10.5;
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_range_float64(bctrl, v, &r_f64, &ok, &msg));
  v.f64_val = 3.25;
  ASSERT_EQ(CFC_OK, cfc_validator_range_float64(f64ctrl, v, &r_f64, &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);
  v.f32_val = -5.0f;
  ASSERT_EQ(CFC_OK, cfc_validator_range_float64(f32ctrl, v, &r_f64, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.i32_val = 4;
  ASSERT_EQ(CFC_OK, cfc_validator_range_float64(ictrl, v, &r_f64, &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);
  v.i64_val = (int64_t)20;
  ASSERT_EQ(CFC_OK, cfc_validator_range_float64(i64ctrl, v, &r_f64, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = NULL;
  ASSERT_EQ(CFC_OK, cfc_validator_range_float64(sctrl, v, &r_f64, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("");
  ASSERT_EQ(CFC_OK, cfc_validator_range_float64(sctrl, v, &r_f64, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("bad");
  ASSERT_EQ(CFC_OK, cfc_validator_range_float64(sctrl, v, &r_f64, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("1.5z");
  ASSERT_EQ(CFC_OK, cfc_validator_range_float64(sctrl, v, &r_f64, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("1e5000");
  ASSERT_EQ(CFC_OK, cfc_validator_range_float64(sctrl, v, &r_f64, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("9.75");
  ASSERT_EQ(CFC_OK, cfc_validator_range_float64(sctrl, v, &r_f64, &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);

  /* 4. Email validator */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_validator_email(NULL, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_validator_email(sctrl, v, NULL, NULL, &msg));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_validator_email(ictrl, v, NULL, &ok, &msg));

  v.str_val = (char *)(size_t)("first.last+tag@sub-1.example.co.nz");
  ASSERT_EQ(CFC_OK, cfc_validator_email(sctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);

  {
    static const char *const k_bad_emails[] = {NULL,
                                               "",
                                               "no_at_sign.com",
                                               "two@@example.com",
                                               "@example.com",
                                               "a@b.c",
                                               ".lead@example.com",
                                               "trail.@example.com",
                                               "doub..le@example.com",
                                               "bad space@example.com",
                                               "u@.example.com",
                                               "u@example..com",
                                               "u@-bad.com",
                                               "u@bad-.com",
                                               "u@bad_char.com",
                                               "u@nodot",
                                               "u@example.c",
                                               "u@example.12",
                                               "u@example.c-"};
    size_t k;
    for (k = 0u; k < sizeof(k_bad_emails) / sizeof(k_bad_emails[0]); ++k) {
      v.str_val = (char *)(size_t)k_bad_emails[k];
      ASSERT_EQ(CFC_OK, cfc_validator_email(
                            sctrl, v, (void *)(size_t)("Bad mail"), &ok, &msg));
      ASSERT_EQ(CFC_FALSE, ok);
      ASSERT_STR_EQ("Bad mail", msg);
    }
  }
  /* >64-char local part, >63-char domain label, and >253-char domain */
  memset(long_buf, 'a', 65u);
  ASSERT_EQ(CFC_OK,
            cfc_strcpy_s(long_buf + 65u, sizeof(long_buf) - 65u, "@ex.com"));
  v.str_val = long_buf;
  ASSERT_EQ(CFC_OK, cfc_validator_email(sctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);

  long_buf[0] = 'u';
  long_buf[1] = '@';
  memset(long_buf + 2u, 'd', 64u);
  ASSERT_EQ(CFC_OK,
            cfc_strcpy_s(long_buf + 66u, sizeof(long_buf) - 66u, ".com"));
  ASSERT_EQ(CFC_OK, cfc_validator_email(sctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);

  long_buf[0] = 'u';
  long_buf[1] = '@';
  for (i = 2u; i < 260u; ++i) {
    long_buf[i] = ((i % 10u) == 0u) ? '.' : 'a';
  }
  ASSERT_EQ(CFC_OK,
            cfc_strcpy_s(long_buf + 260u, sizeof(long_buf) - 260u, ".com"));
  ASSERT_EQ(CFC_OK, cfc_validator_email(sctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);

  /* 5. Portable C89 pattern matcher & pattern validator */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_pattern_match(NULL, "a", &ok));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_pattern_match("a", NULL, &ok));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_pattern_match("a", "a", NULL));

  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("[", "a", &ok));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("[]", "a", &ok));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("[^]", "a", &ok));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("[abc", "a", &ok));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("[\\]", "a", &ok));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("[a\\", "a", &ok));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("[a-\\", "a", &ok));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("[z-a]", "m", &ok));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("abc\\", "abc", &ok));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("*abc", "abc", &ok));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("+abc", "abc", &ok));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("?abc", "abc", &ok));

  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[A-Za-z_][\\w]*\\s+\\d+\\.?\\d*$",
                                      "item_1 \t 42.5", &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[^0-9]+$", "abcXYZ", &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[^0-9]+$", "abc7", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[\\[-\\]]+$", "[]", &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("a.*b", "xxaxxbxx", &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("a+b", "bbb", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^a?b$", "ab", &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^a?b$", "aab", &ok));
  ASSERT_EQ(CFC_FALSE, ok);

  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_pattern(NULL, v, (void *)(size_t)("^a$"), &ok, &msg));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_validator_pattern(sctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_validator_pattern(
                               sctrl, v, (void *)(size_t)("^a$"), NULL, &msg));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_validator_pattern(
                               ictrl, v, (void *)(size_t)("^a$"), &ok, &msg));

  v.str_val = NULL;
  ASSERT_EQ(CFC_OK, cfc_validator_pattern(sctrl, v, (void *)(size_t)("^\\d+$"),
                                          &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("12345");
  ASSERT_EQ(CFC_OK, cfc_validator_pattern(sctrl, v, (void *)(size_t)("^\\d+$"),
                                          &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_ERR_PARSE, cfc_validator_pattern(
                               sctrl, v, (void *)(size_t)("[bad"), &ok, &msg));

  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&f64ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&f32ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&i64ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&ictrl));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&pctrl));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&bctrl));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&sctrl));
  PASS();
}

/* ========================================================================== */
/* Suite 2: FormControl, CVA Loop Prevention, Debounce & Async Validation     */
/* ========================================================================== */

typedef struct mock_cva_widget {
  char text[128];
  cfc_bool_e is_disabled;
  cfc_cva_change_cb on_change;
  void *change_ud;
  cfc_cva_touch_cb on_touch;
  void *touch_ud;
  int write_count;
  cfc_bool_e echo_back_on_write;
  cfc_error_e write_err;
  cfc_error_e reg_change_err;
  cfc_error_e reg_touch_err;
  cfc_error_e disable_err;
} mock_cva_widget_t;

static CFC_NO_DISCARD cfc_error_e mock_cva_write(void *widget,
                                                 cfc_signal_payload_u value) {
  mock_cva_widget_t *w;
  const char *s;
  cfc_error_e rc;

  w = (mock_cva_widget_t *)widget;
  w->write_count += 1;
  if (w->write_err != CFC_OK) {
    return w->write_err;
  }
  s = (value.str_val != NULL) ? value.str_val : "";
  rc = cfc_strcpy_s(w->text, sizeof(w->text), s);
  if (rc != CFC_OK) {
    return rc;
  }
  /* Simulate naughty UI widget that fires on_change synchronously inside
   * write_value — FormControl's re-entrancy guard MUST prevent infinite loop!
   */
  if (w->echo_back_on_write == CFC_TRUE && w->on_change != NULL) {
    return w->on_change(value, w->change_ud);
  }
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e mock_cva_reg_change(void *widget,
                                                      cfc_cva_change_cb cb,
                                                      void *userdata) {
  mock_cva_widget_t *w;
  w = (mock_cva_widget_t *)widget;
  if (w->reg_change_err != CFC_OK && cb != NULL) {
    return w->reg_change_err;
  }
  w->on_change = cb;
  w->change_ud = userdata;
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e mock_cva_reg_touch(void *widget,
                                                     cfc_cva_touch_cb cb,
                                                     void *userdata) {
  mock_cva_widget_t *w;
  w = (mock_cva_widget_t *)widget;
  if (w->reg_touch_err != CFC_OK && cb != NULL) {
    return w->reg_touch_err;
  }
  w->on_touch = cb;
  w->touch_ud = userdata;
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e
mock_cva_set_disabled(void *widget, cfc_bool_e is_disabled) {
  mock_cva_widget_t *w;
  w = (mock_cva_widget_t *)widget;
  if (w->disable_err != CFC_OK) {
    return w->disable_err;
  }
  w->is_disabled = is_disabled;
  return CFC_OK;
}

typedef struct async_val_ctx {
  uint64_t last_ticket;
  int calls;
  cfc_error_e start_err;
} async_val_ctx_t;

static CFC_NO_DISCARD cfc_error_e
mock_async_validator(cfc_form_control_t *ctrl, cfc_signal_payload_u value,
                     uint64_t ticket_id, void *userdata) {
  async_val_ctx_t *actx;
  int zero_mask;

  zero_mask = ((int)(ctrl != NULL) * 0) + ((int)(value.str_val != NULL) * 0);
  actx = (async_val_ctx_t *)userdata;
  actx->calls += 1;
  actx->last_ticket = ticket_id;
  return (cfc_error_e)((int)actx->start_err + zero_mask);
}

typedef struct mock_ui_queue {
  cfc_dispatch_task_fn fn;
  void *arg;
  cfc_error_e post_err;
  int posted;
} mock_ui_queue_t;

static CFC_NO_DISCARD cfc_error_e mock_post_to_ui(cfc_dispatch_task_fn task_fn,
                                                  void *task_arg,
                                                  void *ui_ctx) {
  mock_ui_queue_t *q;
  q = (mock_ui_queue_t *)ui_ctx;
  if (q->post_err != CFC_OK) {
    return q->post_err;
  }
  q->fn = task_fn;
  q->arg = task_arg;
  q->posted += 1;
  return CFC_OK;
}

static int g_ptr_dtor_count = 0;

static CFC_NO_DISCARD cfc_error_e test_ptr_dtor(cfc_signal_payload_u val) {
  if (val.ptr_val != NULL) {
    g_ptr_dtor_count += 1;
    free(val.ptr_val);
  }
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e test_custom_eq(cfc_signal_payload_u a,
                                                 cfc_signal_payload_u b,
                                                 cfc_bool_e *out_eq) {
  *out_eq = (a.i32_val == b.i32_val) ? CFC_TRUE : CFC_FALSE;
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e always_pass_val(cfc_form_control_t *ctrl,
                                                  cfc_signal_payload_u value,
                                                  void *userdata,
                                                  cfc_bool_e *out_valid,
                                                  const char **out_error_msg) {
  int mask;
  mask = ((int)(ctrl != NULL) * 0) + ((int)(value.str_val != NULL) * 0) +
         ((int)(userdata != NULL) * 0);
  *out_valid = CFC_TRUE;
  if (out_error_msg != NULL) {
    *out_error_msg = NULL;
  }
  return (cfc_error_e)((int)CFC_OK + mask);
}

static CFC_NO_DISCARD cfc_error_e empty_msg_fail_val(
    cfc_form_control_t *ctrl, cfc_signal_payload_u value, void *userdata,
    cfc_bool_e *out_valid, const char **out_error_msg) {
  int mask;
  mask = ((int)(ctrl != NULL) * 0) + ((int)(value.str_val != NULL) * 0) +
         ((int)(userdata != NULL) * 0);
  *out_valid = CFC_FALSE;
  if (out_error_msg != NULL) {
    *out_error_msg = "";
  }
  return (cfc_error_e)((int)CFC_OK + mask);
}

TEST test_form_control_cva_debounce_and_async_tickets(void) {
  cfc_form_control_t *ctrl;
  cfc_form_control_config_t cfg;
  cfc_allocator_t def_alloc;
  cfc_allocator_t bad_alloc;
  mock_cva_widget_t widget;
  cfc_cva_t cva;
  async_val_ctx_t actx;
  mock_ui_queue_t uiq;
  cfc_signal_payload_u v;
  cfc_signal_payload_u got_v;
  cfc_signal_type_e vtype;
  cfc_form_status_e st;
  cfc_bool_e flag;
  const char *err_str;
  uint32_t deb_ms;
  uint64_t t1;
  uint64_t t2;
  cfc_signal_t *sig;
  int k;

  memset(&v, 0, sizeof(v));
  ctrl = NULL;

  /* 1. Argument validation & custom allocator checks */
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_form_control_create(v, (cfc_signal_type_e)99, NULL, &ctrl));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_destroy(NULL));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&ctrl));

  ASSERT_EQ(CFC_OK, cfc_allocator_get_default(&def_alloc));
  bad_alloc = def_alloc;
  bad_alloc.malloc_fn = NULL;
  memset(&cfg, 0, sizeof(cfg));
  cfg.allocator = &bad_alloc;
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, &cfg, &ctrl));
  bad_alloc = def_alloc;
  bad_alloc.realloc_fn = NULL;
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, &cfg, &ctrl));
  bad_alloc = def_alloc;
  bad_alloc.free_fn = NULL;
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, &cfg, &ctrl));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_value_type(NULL, &vtype));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_value(NULL, &got_v));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_set_value(NULL, v));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_patch_value(NULL, v));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_reset(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_mark_as_touched(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_mark_as_pristine(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_disable(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_enable(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_set_error(NULL, "e"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_error(NULL, &err_str));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_status(NULL, &st));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_is_touched(NULL, &flag));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_is_dirty(NULL, &flag));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_form_control_add_validator(NULL, cfc_validator_required, NULL));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_form_control_set_async_validator(NULL, NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_complete_async_validation(
                               NULL, 1u, CFC_TRUE, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_validate(NULL, &st));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_set_debounce_ms(NULL, 100u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_debounce_ms(NULL, &deb_ms));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_tick(NULL, 10u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_bind_cva(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_value_signal(NULL, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_value_signal(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_status_signal(NULL, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_status_signal(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_touched_signal(NULL, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_touched_signal(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_dirty_signal(NULL, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_dirty_signal(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_error_signal(NULL, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_error_signal(NULL, NULL));

  /* 2. Two-way CVA binding with re-entrancy loop protection */
  memset(&uiq, 0, sizeof(uiq));
  memset(&cfg, 0, sizeof(cfg));
  cfg.allocator = &def_alloc;
  cfg.ui_dispatcher.ui_ctx = &uiq;
  cfg.ui_dispatcher.dispatch_fn = mock_post_to_ui;

  v.str_val = (char *)(size_t)("initial");
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, &cfg, &ctrl));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_value_type(ctrl, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_value(ctrl, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_error(ctrl, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_status(ctrl, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_is_touched(ctrl, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_is_dirty(ctrl, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_add_validator(ctrl, NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_debounce_ms(ctrl, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_value_signal(ctrl, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_status_signal(ctrl, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_touched_signal(ctrl, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_dirty_signal(ctrl, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_get_error_signal(ctrl, NULL));

  ASSERT_EQ(CFC_OK, cfc_form_control_get_value_type(ctrl, &vtype));
  ASSERT_EQ(CFC_SIGNAL_TYPE_STRING, vtype);
  ASSERT_EQ(CFC_OK, cfc_form_control_get_value_signal(ctrl, &sig));
  ASSERT(sig != NULL);
  ASSERT_EQ(CFC_OK, cfc_form_control_get_status_signal(ctrl, &sig));
  ASSERT(sig != NULL);
  ASSERT_EQ(CFC_OK, cfc_form_control_get_touched_signal(ctrl, &sig));
  ASSERT(sig != NULL);
  ASSERT_EQ(CFC_OK, cfc_form_control_get_dirty_signal(ctrl, &sig));
  ASSERT(sig != NULL);
  ASSERT_EQ(CFC_OK, cfc_form_control_get_error_signal(ctrl, &sig));
  ASSERT(sig != NULL);

  memset(&cva, 0, sizeof(cva));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_control_bind_cva(ctrl, &cva));

  memset(&widget, 0, sizeof(widget));
  widget.echo_back_on_write = CFC_TRUE;
  cva.widget = &widget;
  cva.write_value_fn = mock_cva_write;
  cva.register_on_change_fn = mock_cva_reg_change;
  cva.register_on_touched_fn = mock_cva_reg_touch;
  cva.set_disabled_state_fn = mock_cva_set_disabled;

  /* Test CVA bind error rollbacks */
  widget.write_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_bind_cva(ctrl, &cva));
  widget.write_err = CFC_OK;
  widget.disable_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_bind_cva(ctrl, &cva));
  widget.disable_err = CFC_OK;
  widget.reg_change_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_bind_cva(ctrl, &cva));
  widget.reg_change_err = CFC_OK;
  widget.reg_touch_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_bind_cva(ctrl, &cva));
  widget.reg_touch_err = CFC_OK;

  widget.write_count = 0;
  ASSERT_EQ(CFC_OK, cfc_form_control_bind_cva(ctrl, &cva));
  ASSERT_STR_EQ("initial", widget.text);
  ASSERT_EQ(1, widget.write_count);

  /* Model -> View: even with echo_back_on_write == CFC_TRUE, write_count
   * increments by EXACTLY 1 (no infinite recursion!) */
  v.str_val = (char *)(size_t)("from_model");
  ASSERT_EQ(CFC_OK, cfc_form_control_patch_value(ctrl, v));
  ASSERT_EQ(2, widget.write_count);
  ASSERT_STR_EQ("from_model", widget.text);
  ASSERT_EQ(CFC_OK, cfc_form_control_is_dirty(ctrl, &flag));
  ASSERT_EQ(CFC_TRUE, flag);

  /* Setting identical value does not re-clone, still marks dirty */
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ctrl, v));

  /* View -> Model: user typing in widget updates control WITHOUT calling
   * write_value_fn back onto widget! */
  v.str_val = (char *)(size_t)("from_view");
  ASSERT_EQ(CFC_OK, widget.on_change(v, widget.change_ud));
  ASSERT_EQ(2, widget.write_count);
  ASSERT_EQ(CFC_OK, cfc_form_control_get_value(ctrl, &got_v));
  ASSERT_STR_EQ("from_view", got_v.str_val);

  /* View blur -> marks control touched */
  ASSERT_EQ(CFC_OK, cfc_form_control_is_touched(ctrl, &flag));
  ASSERT_EQ(CFC_FALSE, flag);
  ASSERT_EQ(CFC_OK, widget.on_touch(widget.touch_ud));
  ASSERT_EQ(CFC_OK, cfc_form_control_is_touched(ctrl, &flag));
  ASSERT_EQ(CFC_TRUE, flag);

  ASSERT_EQ(CFC_OK, cfc_form_control_mark_as_pristine(ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_control_is_dirty(ctrl, &flag));
  ASSERT_EQ(CFC_FALSE, flag);

  /* Disable / Enable propagating to CVA + reset while disabled & enabled */
  widget.disable_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_disable(ctrl));
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_enable(ctrl));
  widget.disable_err = CFC_OK;

  ASSERT_EQ(CFC_OK, cfc_form_control_disable(ctrl));
  ASSERT_EQ(CFC_TRUE, widget.is_disabled);
  ASSERT_EQ(CFC_OK, cfc_form_control_get_status(ctrl, &st));
  ASSERT_EQ(CFC_FORM_DISABLED, st);
  ASSERT_EQ(CFC_OK, cfc_form_control_validate(ctrl, &st));
  ASSERT_EQ(CFC_FORM_DISABLED, st);
  ASSERT_EQ(CFC_OK, cfc_form_control_set_error(ctrl, "ignored_while_disabled"));
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ctrl, v));
  ASSERT_EQ(CFC_OK, cfc_form_control_reset(ctrl));
  ASSERT_STR_EQ("initial", widget.text);

  ASSERT_EQ(CFC_OK, cfc_form_control_enable(ctrl));
  ASSERT_EQ(CFC_FALSE, widget.is_disabled);
  ASSERT_EQ(CFC_OK, cfc_form_control_get_status(ctrl, &st));
  ASSERT_EQ(CFC_FORM_VALID, st);

  /* write_err on set_value & reset still finalizes dirty/status invariants */
  {
    cfc_bool_e d_ok;
    widget.write_err = CFC_ERR_IO;
    v.str_val = (char *)(size_t)("err_w");
    ASSERT_EQ(CFC_ERR_IO, cfc_form_control_set_value(ctrl, v));
    ASSERT_EQ(CFC_OK, cfc_form_control_is_dirty(ctrl, &d_ok));
    ASSERT_EQ(CFC_TRUE, d_ok);
    ASSERT_EQ(CFC_ERR_IO, cfc_form_control_reset(ctrl));
    ASSERT_EQ(CFC_OK, cfc_form_control_is_dirty(ctrl, &d_ok));
    ASSERT_EQ(CFC_FALSE, d_ok);
    widget.write_err = CFC_OK;
    ASSERT_EQ(CFC_OK, cfc_form_control_reset(ctrl));
  }

  /* Unbind CVA with NULL */
  ASSERT_EQ(CFC_OK, cfc_form_control_bind_cva(ctrl, NULL));
  ASSERT(widget.on_change == NULL);

  /* 3. Debounce timer expiry, reset-on-keystroke, and flush-on-zero */
  for (k = 0; k < 5; ++k) {
    ASSERT_EQ(CFC_OK,
              cfc_form_control_add_validator(ctrl, always_pass_val, NULL));
  }
  ASSERT_EQ(CFC_OK,
            cfc_form_control_add_validator(ctrl, cfc_validator_required, NULL));
  ASSERT_EQ(CFC_OK, cfc_form_control_set_debounce_ms(ctrl, 300u));
  ASSERT_EQ(CFC_OK, cfc_form_control_get_debounce_ms(ctrl, &deb_ms));
  ASSERT_EQ(300u, deb_ms);
  /* Tick when idle is a clean no-op */
  ASSERT_EQ(CFC_OK, cfc_form_control_tick(ctrl, 100u));

  v.str_val = (char *)(size_t)("");
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ctrl, v));
  ASSERT_EQ(CFC_OK, cfc_form_control_get_status(ctrl, &st));
  ASSERT_EQ(CFC_FORM_PENDING, st);

  /* 200ms passes (100ms left), then another keystroke resets timer back to
   * 300ms! */
  ASSERT_EQ(CFC_OK, cfc_form_control_tick(ctrl, 200u));
  ASSERT_EQ(CFC_OK, cfc_form_control_get_status(ctrl, &st));
  ASSERT_EQ(CFC_FORM_PENDING, st);

  v.str_val = NULL;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ctrl, v));
  ASSERT_EQ(CFC_OK, cfc_form_control_tick(ctrl, 200u));
  ASSERT_EQ(CFC_OK, cfc_form_control_get_status(ctrl, &st));
  ASSERT_EQ(CFC_FORM_PENDING, st);

  /* Remaining 100ms expires -> validates as INVALID! */
  ASSERT_EQ(CFC_OK, cfc_form_control_tick(ctrl, 100u));
  ASSERT_EQ(CFC_OK, cfc_form_control_get_status(ctrl, &st));
  ASSERT_EQ(CFC_FORM_INVALID, st);
  ASSERT_EQ(CFC_OK, cfc_form_control_get_error(ctrl, &err_str));
  ASSERT(err_str != NULL);

  /* Setting debounce_ms = 0 while debounce_pending flushes validation! */
  v.str_val = (char *)(size_t)("flushed");
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ctrl, v));
  ASSERT_EQ(CFC_OK, cfc_form_control_get_status(ctrl, &st));
  ASSERT_EQ(CFC_FORM_PENDING, st);
  ASSERT_EQ(CFC_OK, cfc_form_control_set_debounce_ms(ctrl, 0u));
  ASSERT_EQ(CFC_OK, cfc_form_control_get_status(ctrl, &st));
  ASSERT_EQ(CFC_FORM_VALID, st);

  /* Manual set_error & clear */
  ASSERT_EQ(CFC_OK, cfc_form_control_set_error(ctrl, "Server rejected"));
  ASSERT_EQ(CFC_OK, cfc_form_control_get_status(ctrl, &st));
  ASSERT_EQ(CFC_FORM_INVALID, st);
  ASSERT_EQ(CFC_OK, cfc_form_control_set_error(ctrl, NULL));
  ASSERT_EQ(CFC_OK, cfc_form_control_get_status(ctrl, &st));
  ASSERT_EQ(CFC_FORM_VALID, st);

  /* 4. Async validator with stale ticket cancellation & UI dispatcher */
  memset(&actx, 0, sizeof(actx));
  ASSERT_EQ(CFC_OK, cfc_form_control_set_async_validator(
                        ctrl, mock_async_validator, &actx));
  v.str_val = (char *)(size_t)("alice");
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ctrl, v));
  t1 = actx.last_ticket;
  ASSERT_EQ(CFC_OK, cfc_form_control_get_status(ctrl, &st));
  ASSERT_EQ(CFC_FORM_PENDING, st);

  /* Newer edit bumps ticket to t2 before t1 finishes! */
  v.str_val = (char *)(size_t)("alice2");
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ctrl, v));
  t2 = actx.last_ticket;
  ASSERT(t2 > t1);

  /* Stale t1 fails with "Username taken", marshaled through ui_dispatcher ->
   * MUST BE IGNORED so status remains PENDING! */
  ASSERT_EQ(CFC_OK, cfc_form_control_complete_async_validation(
                        ctrl, t1, CFC_FALSE, "Username taken"));
  ASSERT_EQ(1, uiq.posted);
  ASSERT_EQ(CFC_OK, uiq.fn(uiq.arg));
  ASSERT_EQ(CFC_OK, cfc_form_control_get_status(ctrl, &st));
  ASSERT_EQ(CFC_FORM_PENDING, st);

  /* Active t2 fails with empty message (uses default fallback), then re-run and
   * succeed! */
  uiq.post_err = CFC_ERR_SYNC;
  ASSERT_EQ(CFC_ERR_SYNC, cfc_form_control_complete_async_validation(
                              ctrl, t2, CFC_FALSE, "post_fail"));
  uiq.post_err = CFC_OK;

  ASSERT_EQ(CFC_OK, cfc_form_control_complete_async_validation(ctrl, t2,
                                                               CFC_FALSE, ""));
  ASSERT_EQ(CFC_OK, uiq.fn(uiq.arg));
  ASSERT_EQ(CFC_OK, cfc_form_control_get_status(ctrl, &st));
  ASSERT_EQ(CFC_FORM_INVALID, st);

  /* Also test direct async completion (without ui_dispatcher) + async start_err
   */
  ctrl->ui_dispatcher.dispatch_fn = NULL;
  ASSERT_EQ(CFC_OK, cfc_form_control_validate(ctrl, &st));
  ASSERT_EQ(CFC_FORM_PENDING, st);
  ASSERT_EQ(CFC_OK, cfc_form_control_complete_async_validation(
                        ctrl, actx.last_ticket, CFC_TRUE, NULL));
  ASSERT_EQ(CFC_OK, cfc_form_control_get_status(ctrl, &st));
  ASSERT_EQ(CFC_FORM_VALID, st);

  actx.start_err = CFC_ERR_NETWORK;
  ASSERT_EQ(CFC_ERR_NETWORK, cfc_form_control_validate(ctrl, &st));
  actx.start_err = CFC_OK;

  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&ctrl));

  /* 5. Remaining scalar/pointer payload types & empty-message sync validator */
  {
    cfc_form_control_t *c_ptr;
    cfc_form_control_t *c_i32;
    cfc_form_control_t *c_i64;
    cfc_form_control_t *c_f32;
    cfc_form_control_t *c_f64;
    cfc_form_control_t *c_bool;
    int *p1;
    int *p2;

    g_ptr_dtor_count = 0;
    p1 = (int *)malloc(sizeof(int));
    p2 = (int *)malloc(sizeof(int));
    ASSERT(p1 != NULL && p2 != NULL);
    *p1 = 1;
    *p2 = 2;

    memset(&cfg, 0, sizeof(cfg));
    cfg.destructor_fn = test_ptr_dtor;
    memset(&v, 0, sizeof(v));
    v.ptr_val = p1;
    c_ptr = NULL;
    ASSERT_EQ(CFC_OK, cfc_form_control_create(v, CFC_SIGNAL_TYPE_POINTER, &cfg,
                                              &c_ptr));
    /* Replace p1 -> p2 (p1 kept in initial_value!), then reset (frees p2!),
     * then destroy (frees p1 once!) */
    v.ptr_val = p2;
    ASSERT_EQ(CFC_OK, cfc_form_control_set_value(c_ptr, v));
    ASSERT_EQ(0, g_ptr_dtor_count);
    ASSERT_EQ(CFC_OK, cfc_form_control_reset(c_ptr));
    ASSERT_EQ(1, g_ptr_dtor_count);
    ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&c_ptr));
    ASSERT_EQ(2, g_ptr_dtor_count);

    memset(&cfg, 0, sizeof(cfg));
    cfg.equality_fn = test_custom_eq;
    v.i32_val = 10;
    c_i32 = NULL;
    ASSERT_EQ(CFC_OK,
              cfc_form_control_create(v, CFC_SIGNAL_TYPE_INT32, &cfg, &c_i32));
    v.i32_val = 20;
    ASSERT_EQ(CFC_OK, cfc_form_control_set_value(c_i32, v));
    ASSERT_EQ(CFC_OK,
              cfc_form_control_add_validator(c_i32, empty_msg_fail_val, NULL));
    ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&c_i32));

    c_i32 = NULL;
    ASSERT_EQ(CFC_OK,
              cfc_form_control_create(v, CFC_SIGNAL_TYPE_INT32, NULL, &c_i32));
    v.i32_val = 30;
    ASSERT_EQ(CFC_OK, cfc_form_control_set_value(c_i32, v));
    ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&c_i32));

    v.i64_val = (int64_t)100;
    c_i64 = NULL;
    ASSERT_EQ(CFC_OK,
              cfc_form_control_create(v, CFC_SIGNAL_TYPE_INT64, NULL, &c_i64));
    v.i64_val = (int64_t)200;
    ASSERT_EQ(CFC_OK, cfc_form_control_set_value(c_i64, v));
    ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&c_i64));

    v.f32_val = 1.0f;
    c_f32 = NULL;
    ASSERT_EQ(CFC_OK, cfc_form_control_create(v, CFC_SIGNAL_TYPE_FLOAT32, NULL,
                                              &c_f32));
    v.f32_val = 2.0f;
    ASSERT_EQ(CFC_OK, cfc_form_control_set_value(c_f32, v));
    ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&c_f32));

    v.f64_val = 1.0;
    c_f64 = NULL;
    ASSERT_EQ(CFC_OK, cfc_form_control_create(v, CFC_SIGNAL_TYPE_FLOAT64, NULL,
                                              &c_f64));
    v.f64_val = 2.0;
    ASSERT_EQ(CFC_OK, cfc_form_control_set_value(c_f64, v));
    ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&c_f64));

    v.bool_val = CFC_FALSE;
    c_bool = NULL;
    ASSERT_EQ(CFC_OK,
              cfc_form_control_create(v, CFC_SIGNAL_TYPE_BOOL, NULL, &c_bool));
    v.bool_val = CFC_TRUE;
    ASSERT_EQ(CFC_OK, cfc_form_control_set_value(c_bool, v));
    ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&c_bool));
  }

  PASS();
}

/* ========================================================================== */
/* Suite 3: Hierarchical FormGroup, FormArray & Multi-Step Wizard             */
/* ========================================================================== */

TEST test_form_group_array_aggregation_cycles_and_wizard(void) {
  cfc_form_container_config_t ccfg;
  cfc_wizard_config_t wcfg;
  cfc_allocator_t def_alloc;
  cfc_allocator_t bad_alloc;
  cfc_form_group_t *root;
  cfc_form_group_t *sub_grp;
  cfc_form_array_t *tags_arr;
  cfc_form_control_t *c_user;
  cfc_form_control_t *c_city;
  cfc_form_control_t *c_tag0;
  cfc_form_control_t *c_tag1;
  cfc_form_node_t node;
  cfc_form_control_t *got_ctrl;
  cfc_signal_payload_u v;
  cfc_form_status_e st;
  cfc_bool_e ok;
  size_t cnt;
  cfc_signal_t *sig;
  cfc_wizard_t *wiz;
  cfc_form_group_t *p1;
  cfc_form_group_t *p2;
  cfc_form_group_t *p3;
  cfc_form_control_t *p1_c;
  cfc_form_control_t *p2_c;
  cfc_form_control_t *p3_c;
  size_t cur_idx;
  const char *cur_id;
  cfc_form_group_t *cur_grp;

  /* 1. Node wrapper & Group/Array/Wizard invalid argument checks */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_node_from_control(NULL, &node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_node_from_group(NULL, &node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_node_from_array(NULL, &node));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_create(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_destroy(NULL));
  root = NULL;
  ASSERT_EQ(CFC_OK, cfc_form_group_destroy(&root));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_create(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_destroy(NULL));
  tags_arr = NULL;
  ASSERT_EQ(CFC_OK, cfc_form_array_destroy(&tags_arr));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_create(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_destroy(NULL));
  wiz = NULL;
  ASSERT_EQ(CFC_OK, cfc_wizard_destroy(&wiz));

  ASSERT_EQ(CFC_OK, cfc_allocator_get_default(&def_alloc));
  bad_alloc = def_alloc;
  bad_alloc.malloc_fn = NULL;
  memset(&ccfg, 0, sizeof(ccfg));
  ccfg.allocator = &bad_alloc;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_create(&ccfg, &root));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_create(&ccfg, &tags_arr));
  memset(&wcfg, 0, sizeof(wcfg));
  wcfg.allocator = &bad_alloc;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_create(&wcfg, &wiz));

  bad_alloc = def_alloc;
  bad_alloc.realloc_fn = NULL;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_create(&ccfg, &root));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_create(&ccfg, &tags_arr));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_create(&wcfg, &wiz));

  bad_alloc = def_alloc;
  bad_alloc.free_fn = NULL;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_create(&ccfg, &root));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_create(&ccfg, &tags_arr));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_create(&wcfg, &wiz));

  /* 2. Build nested hierarchy: root -> { "user": c_user, "addr":
   * sub_grp("city": c_city), "tags": tags_arr([c_tag0, c_tag1]) } with
   * owns_children = TRUE */
  ccfg.allocator = &def_alloc;
  ccfg.owns_children = CFC_TRUE;
  ASSERT_EQ(CFC_OK, cfc_form_group_create(&ccfg, &root));
  ASSERT_EQ(CFC_OK, cfc_form_group_create(&ccfg, &sub_grp));
  ASSERT_EQ(CFC_OK, cfc_form_array_create(&ccfg, &tags_arr));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_node_from_group(root, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_node_from_array(tags_arr, NULL));

  memset(&v, 0, sizeof(v));
  v.str_val = (char *)(size_t)("");
  c_user = NULL;
  c_city = NULL;
  c_tag0 = NULL;
  c_tag1 = NULL;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &c_user));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_node_from_control(c_user, NULL));
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &c_city));
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &c_tag0));
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &c_tag1));

  ASSERT_EQ(CFC_OK, cfc_form_control_add_validator(
                        c_user, cfc_validator_required, NULL));
  ASSERT_EQ(CFC_OK, cfc_form_control_add_validator(
                        c_city, cfc_validator_required, NULL));
  ASSERT_EQ(CFC_OK, cfc_form_control_add_validator(
                        c_tag0, cfc_validator_required, NULL));
  ASSERT_EQ(CFC_OK, cfc_form_control_add_validator(
                        c_tag1, cfc_validator_required, NULL));

  ASSERT_EQ(CFC_OK, cfc_form_group_add_control(root, "user", c_user));
  /* Duplicate key & already-attached control rejected with CFC_ERR_CONFLICT */
  ASSERT_EQ(CFC_ERR_CONFLICT, cfc_form_group_add_control(root, "user", c_city));
  ASSERT_EQ(CFC_ERR_CONFLICT,
            cfc_form_group_add_control(root, "user2", c_user));

  ASSERT_EQ(CFC_OK, cfc_form_group_add_control(sub_grp, "city", c_city));
  ASSERT_EQ(CFC_OK, cfc_form_node_from_group(sub_grp, &node));
  ASSERT_EQ(CFC_OK, cfc_form_group_add_node(root, "addr", node));
  /* Ancestor cycle checks: adding root into root or into sub_grp or tags_arr!
   */
  ASSERT_EQ(CFC_OK, cfc_form_node_from_group(root, &node));
  ASSERT_EQ(CFC_ERR_CYCLE, cfc_form_group_add_node(root, "self", node));
  ASSERT_EQ(CFC_ERR_CYCLE, cfc_form_group_add_node(sub_grp, "anc", node));
  /* Already attached group rejected */
  ASSERT_EQ(CFC_OK, cfc_form_node_from_group(sub_grp, &node));
  ASSERT_EQ(CFC_ERR_CONFLICT, cfc_form_array_push(tags_arr, node));

  ASSERT_EQ(CFC_OK, cfc_form_node_from_control(c_tag1, &node));
  ASSERT_EQ(CFC_OK, cfc_form_array_push(tags_arr, node));
  ASSERT_EQ(CFC_OK, cfc_form_node_from_control(c_tag0, &node));
  ASSERT_EQ(CFC_OK, cfc_form_array_insert_at(tags_arr, 0u, node));

  ASSERT_EQ(CFC_OK, cfc_form_node_from_array(tags_arr, &node));
  ASSERT_EQ(CFC_ERR_CYCLE, cfc_form_array_push(tags_arr, node));
  ASSERT_EQ(CFC_OK, cfc_form_group_add_node(root, "tags", node));
  ASSERT_EQ(CFC_ERR_CONFLICT, cfc_form_group_add_node(sub_grp, "tags2", node));
  ASSERT_EQ(CFC_OK, cfc_form_node_from_group(root, &node));
  ASSERT_EQ(CFC_ERR_CYCLE, cfc_form_array_push(tags_arr, node));

  /* Bad node variants */
  memset(&node, 0, sizeof(node));
  node.type = CFC_FORM_NODE_CONTROL;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_add_node(root, "bad1", node));
  node.type = CFC_FORM_NODE_GROUP;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_add_node(root, "bad2", node));
  node.type = CFC_FORM_NODE_ARRAY;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_add_node(root, "bad3", node));
  node.type = (cfc_form_node_type_e)88;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_add_node(root, "bad4", node));

  /* Lookup helpers */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_control(root, "addr", &got_ctrl));
  ASSERT_EQ(CFC_ERR_NOT_FOUND,
            cfc_form_group_get_control(root, "missing", &got_ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_group_get_control(root, "user", &got_ctrl));
  ASSERT(got_ctrl == c_user);

  ASSERT_EQ(CFC_OK, cfc_form_array_count(tags_arr, &cnt));
  ASSERT_EQ(2u, cnt);
  ASSERT_EQ(CFC_OK, cfc_form_array_get_node(tags_arr, 0u, &node));
  ASSERT(node.as.control == c_tag0);
  ASSERT_EQ(CFC_ERR_NOT_FOUND, cfc_form_array_get_node(tags_arr, 5u, &node));
  ASSERT_EQ(CFC_ERR_NOT_FOUND, cfc_form_array_remove_at(tags_arr, 5u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_insert_at(tags_arr, 5u, node));

  ASSERT_EQ(CFC_OK, cfc_form_group_get_status_signal(root, &sig));
  ASSERT_EQ(CFC_OK, cfc_form_group_get_is_valid_signal(root, &sig));
  ASSERT_EQ(CFC_OK, cfc_form_array_get_status_signal(tags_arr, &sig));

  /* 3. Aggregation rules: INVALID -> PENDING -> VALID -> DISABLED */
  ASSERT_EQ(CFC_OK, cfc_form_group_get_status(root, &st));
  ASSERT_EQ(CFC_FORM_INVALID, st);
  ASSERT_EQ(CFC_OK, cfc_form_group_is_valid(root, &ok));
  ASSERT_EQ(CFC_FALSE, ok);

  v.str_val = (char *)(size_t)("samuel");
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(c_user, v));
  v.str_val = (char *)(size_t)("Auckland");
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(c_city, v));
  v.str_val = (char *)(size_t)("c89");
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(c_tag0, v));

  /* Put c_tag1 into debounce PENDING while all others are VALID -> root becomes
   * PENDING! */
  ASSERT_EQ(CFC_OK, cfc_form_control_set_debounce_ms(c_tag1, 200u));
  v.str_val = (char *)(size_t)("orm");
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(c_tag1, v));
  ASSERT_EQ(CFC_OK, cfc_form_group_get_status(root, &st));
  ASSERT_EQ(CFC_FORM_PENDING, st);

  /* validate_all flushes debounce across nested groups & arrays -> VALID! */
  ASSERT_EQ(CFC_OK, cfc_form_group_validate_all(root, &st));
  ASSERT_EQ(CFC_FORM_VALID, st);
  ASSERT_EQ(CFC_OK, cfc_form_group_is_valid(root, &ok));
  ASSERT_EQ(CFC_TRUE, ok);

  /* Disabling all leaf controls aggregates to DISABLED! */
  ASSERT_EQ(CFC_OK, cfc_form_control_disable(c_user));
  ASSERT_EQ(CFC_OK, cfc_form_control_disable(c_city));
  ASSERT_EQ(CFC_OK, cfc_form_control_disable(c_tag0));
  ASSERT_EQ(CFC_OK, cfc_form_control_disable(c_tag1));
  ASSERT_EQ(CFC_OK, cfc_form_group_get_status(root, &st));
  ASSERT_EQ(CFC_FORM_DISABLED, st);

  ASSERT_EQ(CFC_OK, cfc_form_control_enable(c_user));
  ASSERT_EQ(CFC_OK, cfc_form_control_enable(c_city));
  ASSERT_EQ(CFC_OK, cfc_form_control_enable(c_tag0));
  ASSERT_EQ(CFC_OK, cfc_form_control_enable(c_tag1));

  /* mark_all_as_touched & reset cascade recursively */
  ASSERT_EQ(CFC_OK, cfc_form_group_mark_all_as_touched(root));
  ASSERT_EQ(CFC_OK, cfc_form_control_is_touched(c_tag1, &ok));
  ASSERT_EQ(CFC_TRUE, ok);

  ASSERT_EQ(CFC_OK, cfc_form_group_reset(root));
  ASSERT_EQ(CFC_OK, cfc_form_control_is_touched(c_tag1, &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_form_group_get_status(root, &st));
  ASSERT_EQ(CFC_FORM_INVALID, st);

  /* remove_at, clear, and group remove */
  ASSERT_EQ(CFC_OK, cfc_form_array_remove_at(tags_arr, 0u));
  ASSERT_EQ(CFC_OK, cfc_form_array_clear(tags_arr));
  ASSERT_EQ(CFC_ERR_NOT_FOUND, cfc_form_group_remove(root, "no_such"));
  ASSERT_EQ(CFC_OK, cfc_form_group_remove(root, "user"));
  ASSERT_EQ(CFC_OK, cfc_form_group_destroy(&root));

  /* 4. Multi-step Wizard (`cfc_wizard_t`) */
  wcfg.allocator = &def_alloc;
  wcfg.owns_groups = CFC_TRUE;
  ASSERT_EQ(CFC_OK, cfc_wizard_create(&wcfg, &wiz));

  /* Empty wizard checks */
  ASSERT_EQ(CFC_ERR_NOT_FOUND,
            cfc_wizard_get_current_page(wiz, &cur_idx, &cur_id, &cur_grp));
  ASSERT_EQ(CFC_ERR_EMPTY_STACK, cfc_wizard_next(wiz));
  ASSERT_EQ(CFC_ERR_EMPTY_STACK, cfc_wizard_prev(wiz));
  ASSERT_EQ(CFC_ERR_NOT_FOUND, cfc_wizard_go_to_index(wiz, 0u));

  ASSERT_EQ(CFC_OK, cfc_form_group_create(&ccfg, &p1));
  ASSERT_EQ(CFC_OK, cfc_form_group_create(&ccfg, &p2));
  ASSERT_EQ(CFC_OK, cfc_form_group_create(&ccfg, &p3));

  v.str_val = (char *)(size_t)("");
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &p1_c));
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &p2_c));
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &p3_c));
  ASSERT_EQ(CFC_OK,
            cfc_form_control_add_validator(p1_c, cfc_validator_required, NULL));
  ASSERT_EQ(CFC_OK,
            cfc_form_control_add_validator(p2_c, cfc_validator_required, NULL));
  ASSERT_EQ(CFC_OK,
            cfc_form_control_add_validator(p3_c, cfc_validator_required, NULL));
  ASSERT_EQ(CFC_OK, cfc_form_group_add_control(p1, "f1", p1_c));
  ASSERT_EQ(CFC_OK, cfc_form_group_add_control(p2, "f2", p2_c));
  ASSERT_EQ(CFC_OK, cfc_form_group_add_control(p3, "f3", p3_c));

  ASSERT_EQ(CFC_OK, cfc_wizard_add_page(wiz, "step1", p1));
  ASSERT_EQ(CFC_ERR_CONFLICT, cfc_wizard_add_page(wiz, "step1", p2));
  ASSERT_EQ(CFC_ERR_CONFLICT, cfc_wizard_add_page(wiz, "dup_grp", p1));
  ASSERT_EQ(CFC_OK, cfc_wizard_add_page(wiz, "step2", p2));
  ASSERT_EQ(CFC_OK, cfc_wizard_add_page(wiz, "step3", p3));

  ASSERT_EQ(CFC_OK, cfc_wizard_get_page_count(wiz, &cnt));
  ASSERT_EQ(3u, cnt);
  ASSERT_EQ(CFC_OK, cfc_wizard_get_current_index_signal(wiz, &sig));
  ASSERT_EQ(CFC_OK, cfc_wizard_get_can_next_signal(wiz, &sig));
  ASSERT_EQ(CFC_OK, cfc_wizard_get_can_prev_signal(wiz, &sig));
  ASSERT_EQ(CFC_OK, cfc_wizard_get_is_complete_signal(wiz, &sig));

  /* Attempting next on invalid step1 fails with CFC_ERR_VALIDATION and marks
   * p1_c touched! */
  ASSERT_EQ(CFC_ERR_VALIDATION, cfc_wizard_next(wiz));
  ASSERT_EQ(CFC_OK, cfc_form_control_is_touched(p1_c, &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_ERR_EMPTY_STACK, cfc_wizard_prev(wiz));

  /* Satisfy step1 -> go_to_index(2) validates step1 (OK) then stops at invalid
   * step2 (`current_index == 1`)! */
  v.str_val = (char *)(size_t)("ok1");
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(p1_c, v));
  ASSERT_EQ(CFC_ERR_VALIDATION, cfc_wizard_go_to_index(wiz, 2u));
  ASSERT_EQ(CFC_OK,
            cfc_wizard_get_current_page(wiz, &cur_idx, &cur_id, &cur_grp));
  ASSERT_EQ(1u, cur_idx);
  ASSERT_STR_EQ("step2", cur_id);
  ASSERT(cur_grp == p2);
  ASSERT_EQ(CFC_OK, cfc_form_control_is_touched(p2_c, &ok));
  ASSERT_EQ(CFC_TRUE, ok);

  /* Jump back to 0, then satisfy step2 and disable step3 -> complete wizard! */
  ASSERT_EQ(CFC_OK, cfc_wizard_prev(wiz));
  v.str_val = (char *)(size_t)("ok2");
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(p2_c, v));
  ASSERT_EQ(CFC_OK, cfc_form_control_disable(p3_c));
  ASSERT_EQ(CFC_OK, cfc_wizard_go_to_index(wiz, 2u));
  ASSERT_EQ(CFC_OK, cfc_wizard_is_complete(wiz, &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_wizard_next(wiz));
  ASSERT_EQ(CFC_OK, cfc_wizard_is_complete(wiz, &ok));
  ASSERT_EQ(CFC_TRUE, ok);

  /* Reset wizard rewinds to index 0 and resets all page groups */
  ASSERT_EQ(CFC_OK, cfc_form_control_enable(p3_c));
  ASSERT_EQ(CFC_OK, cfc_wizard_reset(wiz));
  ASSERT_EQ(CFC_OK, cfc_wizard_is_complete(wiz, &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_wizard_get_current_page(wiz, &cur_idx, NULL, NULL));
  ASSERT_EQ(0u, cur_idx);

  ASSERT_EQ(CFC_OK, cfc_wizard_destroy(&wiz));
  PASS();
}

#ifndef CFC_NO_ROOM

/* ========================================================================== */
/* Suite 4: `c_orm_validate` Column & FormGroup Schema Validation             */
/* ========================================================================== */

typedef struct orm_company {
  int32_t id;
} orm_company_t;

static const c_orm_column_meta_t g_comp_cols[] = {
    C_ORM_DEFINE_COLUMN("id", C_ORM_TYPE_INT32, offsetof(orm_company_t, id),
                        true, false, NULL, false, false)};

static const c_orm_table_meta_t g_comp_meta =
    C_ORM_DEFINE_MODEL("companies", g_comp_cols, 1u, sizeof(orm_company_t), "",
                       "", "", "", "", "", false, 0u, 0u, NULL, 0u);

typedef struct orm_employee_form {
  int32_t id;
  int32_t company_id;
  char *name;
  char code[6];
  char *fixed_ptr_code;
  int64_t salary;
  float rating;
  double bonus;
  bool active;
  struct {
    void *lazy_ctx;
    orm_company_t *data;
  } company;
} orm_employee_form_t;

static c_orm_relation_meta_t g_emp_rels[1];
static c_orm_column_meta_t g_emp_cols[10];
static c_orm_table_meta_t g_emp_meta;

static CFC_NO_DISCARD cfc_error_e init_emp_orm_meta(void) {
  memset(g_emp_rels, 0, sizeof(g_emp_rels));
  g_emp_rels[0].field_name = "company";
  g_emp_rels[0].type = C_ORM_RELATION_BELONGS_TO;
  g_emp_rels[0].target_table = "companies";
  g_emp_rels[0].foreign_key = "company_id";
  g_emp_rels[0].local_key = "id";
  g_emp_rels[0].struct_offset = offsetof(orm_employee_form_t, company);
  g_emp_rels[0].data_offset = offsetof(orm_employee_form_t, company.data);
  g_emp_rels[0].lazy_ctx_offset =
      offsetof(orm_employee_form_t, company.lazy_ctx);
  g_emp_rels[0].target_meta = &g_comp_meta;

  memset(g_emp_cols, 0, sizeof(g_emp_cols));

  g_emp_cols[0].name = "id";
  g_emp_cols[0].type = C_ORM_TYPE_INT32;
  g_emp_cols[0].offset = offsetof(orm_employee_form_t, id);
  g_emp_cols[0].is_pk = true;

  g_emp_cols[1].name = "company_id";
  g_emp_cols[1].type = C_ORM_TYPE_INT32;
  g_emp_cols[1].offset = offsetof(orm_employee_form_t, company_id);
  g_emp_cols[1].is_nullable = false;

  g_emp_cols[2].name = "name";
  g_emp_cols[2].type = C_ORM_TYPE_STRING;
  g_emp_cols[2].offset = offsetof(orm_employee_form_t, name);
  g_emp_cols[2].is_nullable = false;

  g_emp_cols[3].name = "code";
  g_emp_cols[3].type = C_ORM_TYPE_CHAR_FIXED;
  g_emp_cols[3].offset = offsetof(orm_employee_form_t, code);
  g_emp_cols[3].fixed_length = 5u;
  g_emp_cols[3].is_nullable = true;

  g_emp_cols[4].name = "fixed_ptr_code";
  g_emp_cols[4].type = C_ORM_TYPE_CHAR_FIXED;
  g_emp_cols[4].offset = offsetof(orm_employee_form_t, fixed_ptr_code);
  g_emp_cols[4].fixed_length = 0u;
  g_emp_cols[4].precision = 4;
  g_emp_cols[4].is_nullable = true;

  g_emp_cols[5].name = "salary";
  g_emp_cols[5].type = C_ORM_TYPE_INT64;
  g_emp_cols[5].offset = offsetof(orm_employee_form_t, salary);

  g_emp_cols[6].name = "rating";
  g_emp_cols[6].type = C_ORM_TYPE_FLOAT;
  g_emp_cols[6].offset = offsetof(orm_employee_form_t, rating);

  g_emp_cols[7].name = "bonus";
  g_emp_cols[7].type = C_ORM_TYPE_DOUBLE;
  g_emp_cols[7].offset = offsetof(orm_employee_form_t, bonus);

  g_emp_cols[8].name = "active";
  g_emp_cols[8].type = C_ORM_TYPE_BOOL;
  g_emp_cols[8].offset = offsetof(orm_employee_form_t, active);

  memset(&g_emp_meta, 0, sizeof(g_emp_meta));
  g_emp_meta.name = "employees";
  g_emp_meta.columns = g_emp_cols;
  g_emp_meta.num_columns = 9u;
  g_emp_meta.struct_size = sizeof(orm_employee_form_t);
  g_emp_meta.relations = g_emp_rels;
  g_emp_meta.num_relations = 1u;
  return CFC_OK;
}

TEST test_form_orm_column_and_group_validation(void) {
  cfc_form_container_config_t ccfg;
  cfc_form_group_t *grp;
  cfc_form_control_t *c_comp;
  cfc_form_control_t *c_name;
  cfc_form_control_t *c_code;
  cfc_form_control_t *c_fpcode;
  cfc_form_control_t *c_sal;
  cfc_form_control_t *c_rat;
  cfc_form_control_t *c_bon;
  cfc_form_control_t *c_act;
  cfc_form_control_t *c_wrong;
  cfc_validator_orm_column_args_t col_args;
  cfc_signal_payload_u v;
  cfc_bool_e ok;
  const char *msg;

  ASSERT_EQ(CFC_OK, init_emp_orm_meta());

  /* 1. Single-column cfc_validator_orm_column checks */
  memset(&v, 0, sizeof(v));
  c_fpcode = NULL;
  c_wrong = NULL;
  ASSERT_EQ(CFC_OK, cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL,
                                            &c_fpcode));
  ASSERT_EQ(CFC_OK, cfc_form_control_create(v, CFC_SIGNAL_TYPE_POINTER, NULL,
                                            &c_wrong));

  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_orm_column(NULL, v, &col_args, &ok, &msg));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_orm_column(c_fpcode, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_orm_column(c_fpcode, v, &col_args, NULL, &msg));

  memset(&col_args, 0, sizeof(col_args));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_orm_column(c_fpcode, v, &col_args, &ok, &msg));
  col_args.meta = &g_emp_meta;
  col_args.column_name = "no_such_col";
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_validator_orm_column(c_fpcode, v, &col_args, &ok, &msg));

  /* c_orm_validate precision check on CHAR_FIXED (precision=4): "ABCDE" fails
   * inside c_orm_validate with C_ORM_ERROR_TRUNCATION! */
  col_args.column_name = "fixed_ptr_code";
  v.str_val = (char *)(size_t)("ABCDE");
  ASSERT_EQ(CFC_OK,
            cfc_validator_orm_column(c_fpcode, v, &col_args, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("ABCD");
  ASSERT_EQ(CFC_OK,
            cfc_validator_orm_column(c_fpcode, v, &col_args, &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);

  /* fixed_length check ("code" fixed_length=5), required ("name"), type
   * mismatches */
  col_args.column_name = "code";
  v.str_val = (char *)(size_t)("123456");
  ASSERT_EQ(CFC_OK,
            cfc_validator_orm_column(c_fpcode, v, &col_args, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("12345");
  ASSERT_EQ(CFC_OK,
            cfc_validator_orm_column(c_fpcode, v, &col_args, &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);

  col_args.column_name = "name";
  ASSERT_EQ(CFC_OK, cfc_validator_orm_column(c_wrong, v, &col_args, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("");
  ASSERT_EQ(CFC_OK,
            cfc_validator_orm_column(c_fpcode, v, &col_args, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);

  col_args.column_name = "salary";
  v.str_val = (char *)(size_t)("not_i64");
  ASSERT_EQ(CFC_OK,
            cfc_validator_orm_column(c_fpcode, v, &col_args, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("120000");
  ASSERT_EQ(CFC_OK,
            cfc_validator_orm_column(c_fpcode, v, &col_args, &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_OK, cfc_validator_orm_column(c_wrong, v, &col_args, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);

  col_args.column_name = "bonus";
  v.str_val = (char *)(size_t)("not_f64");
  ASSERT_EQ(CFC_OK,
            cfc_validator_orm_column(c_fpcode, v, &col_args, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("5000.50");
  ASSERT_EQ(CFC_OK,
            cfc_validator_orm_column(c_fpcode, v, &col_args, &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_OK, cfc_validator_orm_column(c_wrong, v, &col_args, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);

  col_args.column_name = "active";
  ASSERT_EQ(CFC_OK, cfc_validator_orm_column(c_wrong, v, &col_args, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);

  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&c_wrong));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&c_fpcode));

  /* 2. Full struct cfc_form_group_validate_orm_meta including BELONGS_TO FK */
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_form_group_validate_orm_meta(NULL, &g_emp_meta, &ok));
  memset(&ccfg, 0, sizeof(ccfg));
  ccfg.owns_children = CFC_TRUE;
  grp = NULL;
  ASSERT_EQ(CFC_OK, cfc_form_group_create(&ccfg, &grp));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_validate_orm_meta(grp, NULL, &ok));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_form_group_validate_orm_meta(grp, &g_emp_meta, NULL));

  /* Missing non-nullable "name" & "company_id" controls -> valid == FALSE */
  ASSERT_EQ(CFC_OK, cfc_form_group_validate_orm_meta(grp, &g_emp_meta, &ok));
  ASSERT_EQ(CFC_FALSE, ok);

  memset(&v, 0, sizeof(v));
  v.i32_val = 0; /* 0 FK fails BELONGS_TO in c_orm_validate! */
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_INT32, NULL, &c_comp));
  v.str_val = (char *)(size_t)("Jane");
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &c_name));
  v.str_val = (char *)(size_t)("NZ01");
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &c_code));
  v.str_val = (char *)(size_t)("A1");
  ASSERT_EQ(CFC_OK, cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL,
                                            &c_fpcode));
  v.i64_val = (int64_t)95000;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_INT64, NULL, &c_sal));
  v.f32_val = 4.8f;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_FLOAT32, NULL, &c_rat));
  v.f64_val = 2500.0;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_FLOAT64, NULL, &c_bon));
  v.bool_val = CFC_TRUE;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_BOOL, NULL, &c_act));

  ASSERT_EQ(CFC_OK, cfc_form_group_add_control(grp, "company_id", c_comp));
  ASSERT_EQ(CFC_OK, cfc_form_group_add_control(grp, "name", c_name));
  ASSERT_EQ(CFC_OK, cfc_form_group_add_control(grp, "code", c_code));
  ASSERT_EQ(CFC_OK,
            cfc_form_group_add_control(grp, "fixed_ptr_code", c_fpcode));
  ASSERT_EQ(CFC_OK, cfc_form_group_add_control(grp, "salary", c_sal));
  ASSERT_EQ(CFC_OK, cfc_form_group_add_control(grp, "rating", c_rat));
  ASSERT_EQ(CFC_OK, cfc_form_group_add_control(grp, "bonus", c_bon));
  ASSERT_EQ(CFC_OK, cfc_form_group_add_control(grp, "active", c_act));

  /* company_id == 0 -> c_orm_validate fails BELONGS_TO and sets error on
   * company_id control! */
  ASSERT_EQ(CFC_OK, cfc_form_group_validate_orm_meta(grp, &g_emp_meta, &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_form_control_get_error(c_comp, &msg));
  ASSERT(msg != NULL);

  /* Set company_id = 7 -> passes 100%! */
  v.i32_val = 7;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(c_comp, v));
  ASSERT_EQ(CFC_OK, cfc_form_group_validate_orm_meta(grp, &g_emp_meta, &ok));
  ASSERT_EQ(CFC_TRUE, ok);

  /* Also verify non-nullable BOOL column populated with CFC_FALSE */
  memset(&v, 0, sizeof(v));
  v.bool_val = CFC_FALSE;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(c_act, v));
  ASSERT_EQ(CFC_OK, cfc_form_group_validate_orm_meta(grp, &g_emp_meta, &ok));
  ASSERT_EQ(CFC_TRUE, ok);

  ASSERT_EQ(CFC_OK, cfc_form_group_destroy(&grp));
  PASS();
}

#endif /* !CFC_NO_ROOM */

#ifdef CFC_TESTING

/* ========================================================================== */
/* Suite 5: OOM & Exhaustive Edge-Case Branch Sweeps                          */
/* ========================================================================== */

static CFC_NO_DISCARD cfc_error_e run_forms_oom_workload(void) {
  cfc_form_container_config_t ccfg;
  cfc_wizard_config_t wcfg;
  cfc_form_control_config_t fcfg;
  mock_ui_queue_t uiq;
  async_val_ctx_t actx;
  cfc_wizard_t *wiz;
  cfc_form_group_t *g[5];
  cfc_form_array_t *arr;
  cfc_form_control_t *c;
  cfc_form_node_t node;
  cfc_signal_payload_u v;
  char pid[16];
  int i;
  cfc_error_e rc;
  cfc_error_e dr;

  memset(&uiq, 0, sizeof(uiq));
  memset(&actx, 0, sizeof(actx));
  memset(&fcfg, 0, sizeof(fcfg));
  fcfg.ui_dispatcher.ui_ctx = &uiq;
  fcfg.ui_dispatcher.dispatch_fn = mock_post_to_ui;

  memset(&ccfg, 0, sizeof(ccfg));
  ccfg.owns_children = CFC_TRUE;
  memset(&wcfg, 0, sizeof(wcfg));
  wcfg.owns_groups = CFC_TRUE;

  wiz = NULL;
  rc = cfc_wizard_create(&wcfg, &wiz);
  if (rc != CFC_OK) {
    return rc;
  }

  for (i = 0; i < 5; ++i) {
    g[i] = NULL;
    rc = cfc_form_group_create(&ccfg, &g[i]);
    if (rc != CFC_OK) {
      dr = cfc_wizard_destroy(&wiz);
      return (rc != CFC_OK) ? rc : dr;
    }
    memset(&v, 0, sizeof(v));
    v.str_val = (char *)(size_t)("init");
    c = NULL;
    rc = cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, &fcfg, &c);
    if (rc != CFC_OK) {
      dr = cfc_form_group_destroy(&g[i]);
      dr = cfc_wizard_destroy(&wiz);
      return (rc != CFC_OK) ? rc : dr;
    }
    rc = cfc_form_control_add_validator(c, cfc_validator_required, NULL);
    if (rc != CFC_OK) {
      dr = cfc_form_control_destroy(&c);
      dr = cfc_form_group_destroy(&g[i]);
      dr = cfc_wizard_destroy(&wiz);
      return (rc != CFC_OK) ? rc : dr;
    }
    rc = cfc_form_group_add_control(g[i], "f", c);
    if (rc != CFC_OK) {
      dr = cfc_form_control_destroy(&c);
      dr = cfc_form_group_destroy(&g[i]);
      dr = cfc_wizard_destroy(&wiz);
      return (rc != CFC_OK) ? rc : dr;
    }
    if (i == 0) {
      int k;
      for (k = 0; k < 5; ++k) {
        cfc_form_control_t *extra_c;
        char fnm[16];
        rc = cfc_sprintf_s(fnm, sizeof(fnm), "ef%d", k);
        if (rc != CFC_OK) {
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        extra_c = NULL;
        rc = cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &extra_c);
        if (rc != CFC_OK) {
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        rc = cfc_form_group_add_control(g[i], fnm, extra_c);
        if (rc != CFC_OK) {
          dr = cfc_form_control_destroy(&extra_c);
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
      }
      arr = NULL;
      rc = cfc_form_array_create(&ccfg, &arr);
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      for (k = 0; k < 5; ++k) {
        cfc_form_control_t *ac;
        ac = NULL;
        rc = cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &ac);
        if (rc != CFC_OK) {
          dr = cfc_form_array_destroy(&arr);
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        rc = cfc_form_node_from_control(ac, &node);
        if (rc != CFC_OK) {
          dr = cfc_form_control_destroy(&ac);
          dr = cfc_form_array_destroy(&arr);
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        rc = cfc_form_array_push(arr, node);
        if (rc != CFC_OK) {
          dr = cfc_form_control_destroy(&ac);
          dr = cfc_form_array_destroy(&arr);
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
      }
      rc = cfc_form_node_from_array(arr, &node);
      if (rc != CFC_OK) {
        dr = cfc_form_array_destroy(&arr);
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      rc = cfc_form_group_add_node(g[i], "arr", node);
      if (rc != CFC_OK) {
        dr = cfc_form_array_destroy(&arr);
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }

      /* Exercise set_value, set_error, touched+reset, async completion under
       * OOM */
      v.str_val = (char *)(size_t)("");
      rc = cfc_form_control_set_value(c, v);
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      rc = cfc_form_control_mark_as_touched(c);
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      rc = cfc_form_control_set_error(c, "temp_err");
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      rc = cfc_form_control_reset(c);
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      {
        /* Also exercise add_node / array_push rollback when child is INVALID */
        cfc_form_control_t *inv_c;
        cfc_form_control_t *inv_ac;
        v.str_val = (char *)(size_t)("");
        inv_c = NULL;
        rc = cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &inv_c);
        if (rc != CFC_OK) {
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        rc =
            cfc_form_control_add_validator(inv_c, cfc_validator_required, NULL);
        if (rc != CFC_OK) {
          dr = cfc_form_control_destroy(&inv_c);
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        rc = cfc_form_group_add_control(g[i], "inv_f", inv_c);
        if (rc != CFC_OK) {
          dr = cfc_form_control_destroy(&inv_c);
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        v.str_val = (char *)(size_t)("ok");
        rc = cfc_form_control_set_value(inv_c, v);
        if (rc != CFC_OK) {
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }

        v.str_val = (char *)(size_t)("");
        inv_ac = NULL;
        rc = cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &inv_ac);
        if (rc != CFC_OK) {
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        rc = cfc_form_control_add_validator(inv_ac, cfc_validator_required,
                                            NULL);
        if (rc != CFC_OK) {
          dr = cfc_form_control_destroy(&inv_ac);
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        rc = cfc_form_node_from_control(inv_ac, &node);
        if (rc != CFC_OK) {
          dr = cfc_form_control_destroy(&inv_ac);
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        rc = cfc_form_array_insert_at(arr, 0u, node);
        if (rc != CFC_OK) {
          dr = cfc_form_control_destroy(&inv_ac);
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        v.str_val = (char *)(size_t)("ok");
        rc = cfc_form_control_set_value(inv_ac, v);
        if (rc != CFC_OK) {
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
      }
      rc = cfc_form_control_set_async_validator(c, mock_async_validator, &actx);
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      rc = cfc_form_control_validate(c, NULL);
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      rc = cfc_form_control_complete_async_validation(c, actx.last_ticket,
                                                      CFC_FALSE, "async_err");
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      rc = uiq.fn(uiq.arg);
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      rc = cfc_form_control_set_async_validator(c, NULL, NULL);
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      rc = cfc_form_control_validate(c, NULL);
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
    }

    rc = cfc_sprintf_s(pid, sizeof(pid), "p%d", i);
    if (rc != CFC_OK) {
      dr = cfc_form_group_destroy(&g[i]);
      dr = cfc_wizard_destroy(&wiz);
      return rc;
    }
    rc = cfc_wizard_add_page(wiz, pid, g[i]);
    if (rc != CFC_OK) {
      dr = cfc_form_group_destroy(&g[i]);
      dr = cfc_wizard_destroy(&wiz);
      return rc;
    }
  }

  /* Exercise wizard navigation & reset under OOM */
  rc = cfc_wizard_next(wiz);
  if (rc != CFC_OK) {
    dr = cfc_wizard_destroy(&wiz);
    return rc;
  }
  rc = cfc_wizard_prev(wiz);
  if (rc != CFC_OK) {
    dr = cfc_wizard_destroy(&wiz);
    return rc;
  }
  rc = cfc_wizard_go_to_index(wiz, 2u);
  if (rc != CFC_OK) {
    dr = cfc_wizard_destroy(&wiz);
    return rc;
  }
  rc = cfc_wizard_reset(wiz);
  if (rc != CFC_OK) {
    dr = cfc_wizard_destroy(&wiz);
    return rc;
  }

  dr = cfc_wizard_destroy(&wiz);
  return dr;
}

TEST test_forms_oom_sweeps(void) {
  int step;
  cfc_error_e rc;

  for (step = 0; step < 650; ++step) {
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, step));
    rc = run_forms_oom_workload();
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
    if (rc == CFC_OK) {
      break;
    }
    ASSERT_EQ(CFC_ERR_NOMEM, rc);
  }
  ASSERT(step > 20 && step < 650);

#ifndef CFC_NO_ROOM
  /* OOM on cfc_validator_orm_column & cfc_form_group_validate_orm_meta */
  {
    cfc_form_group_t *grp;
    cfc_form_control_t *ctrl;
    cfc_signal_payload_u v;
    cfc_validator_orm_column_args_t args;
    cfc_bool_e ok;

    ASSERT_EQ(CFC_OK, init_emp_orm_meta());
    memset(&v, 0, sizeof(v));
    v.str_val = (char *)(size_t)("Jane");
    ctrl = NULL;
    ASSERT_EQ(CFC_OK,
              cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &ctrl));
    args.meta = &g_emp_meta;
    args.column_name = "name";
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 0));
    ASSERT_EQ(CFC_ERR_NOMEM,
              cfc_validator_orm_column(ctrl, v, &args, &ok, NULL));
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());

    grp = NULL;
    ASSERT_EQ(CFC_OK, cfc_form_group_create(NULL, &grp));
    ASSERT_EQ(CFC_OK, cfc_form_group_add_control(grp, "name", ctrl));
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 0));
    ASSERT_EQ(CFC_ERR_NOMEM,
              cfc_form_group_validate_orm_meta(grp, &g_emp_meta, &ok));
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());

    ASSERT_EQ(CFC_OK, cfc_form_group_destroy(&grp));
    ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&ctrl));
  }
#endif

  PASS();
}

#endif /* CFC_TESTING */

/* ========================================================================== */
/* Suite 6: Exhaustive Edge-Case & Fault-Callback Branch Verification         */
/* ========================================================================== */

typedef struct fault_ctrl_ctx {
  cfc_error_e free_err;
  cfc_error_e eq_err;
  cfc_error_e dtor_err;
  cfc_error_e val_err;
  cfc_bool_e val_empty_msg;
  cfc_bool_e val_null_msg;
  int dtor_count;
} fault_ctrl_ctx_t;

static CFC_NO_DISCARD cfc_error_e fault_malloc_cb(void *ctx, size_t size,
                                                  void **out_ptr) {
  return cfc_malloc(size + ((size_t)(ctx == (void *)out_ptr) * 0u), out_ptr);
}

static CFC_NO_DISCARD cfc_error_e fault_realloc_cb(void *ctx, void *ptr,
                                                   size_t new_size,
                                                   void **out_ptr) {
  return cfc_realloc(ptr, new_size + ((size_t)(ctx == ptr) * 0u), out_ptr);
}

static CFC_NO_DISCARD cfc_error_e fault_free_cb(void *ctx, void *ptr) {
  fault_ctrl_ctx_t *fc;
  cfc_error_e rc;
  fc = (fault_ctrl_ctx_t *)ctx;
  rc = cfc_free(&ptr);
  if (fc != NULL && fc->free_err != CFC_OK) {
    return fc->free_err;
  }
  return rc;
}

static CFC_NO_DISCARD cfc_error_e fault_eq_cb(cfc_signal_payload_u a,
                                              cfc_signal_payload_u b,
                                              cfc_bool_e *out_eq) {
  if (a.i32_val == -999 || b.i32_val == -999) {
    return CFC_ERR_IO;
  }
  *out_eq = (a.i32_val == b.i32_val) ? CFC_TRUE : CFC_FALSE;
  return CFC_OK;
}

static fault_ctrl_ctx_t *g_active_fault_ctx = NULL;

static CFC_NO_DISCARD cfc_error_e fault_ptr_dtor_cb(cfc_signal_payload_u val) {
  if (val.ptr_val != NULL && g_active_fault_ctx != NULL) {
    g_active_fault_ctx->dtor_count += 1;
    if (g_active_fault_ctx->dtor_err != CFC_OK) {
      return g_active_fault_ctx->dtor_err;
    }
  }
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e fault_sync_validator_cb(
    cfc_form_control_t *ctrl, cfc_signal_payload_u value, void *userdata,
    cfc_bool_e *out_valid, const char **out_error_msg) {
  fault_ctrl_ctx_t *fc;
  fc = (fault_ctrl_ctx_t *)userdata;
  if (fc->val_err != CFC_OK) {
    return (cfc_error_e)((int)fc->val_err +
                         (((ctrl == NULL) + (value.i32_val == 0)) * 0));
  }
  if (fc->val_null_msg == CFC_TRUE) {
    *out_valid = CFC_FALSE;
    if (out_error_msg != NULL) {
      *out_error_msg = NULL;
    }
    return CFC_OK;
  }
  if (fc->val_empty_msg == CFC_TRUE) {
    *out_valid = CFC_FALSE;
    if (out_error_msg != NULL) {
      *out_error_msg = "";
    }
    return CFC_OK;
  }
  *out_valid = CFC_TRUE;
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e unreg_fail_reg_change_cb(void *widget,
                                                           cfc_cva_change_cb cb,
                                                           void *userdata) {
  if (cb == NULL) {
    return CFC_ERR_IO;
  }
  return mock_cva_reg_change(widget, cb, userdata);
}

static CFC_NO_DISCARD cfc_error_e min_cva_write_cb(void *widget,
                                                   cfc_signal_payload_u val) {
  int *cnt;
  cnt = (int *)widget;
  *cnt += 1 + ((val.i32_val == 0) * 0);
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e
reentrant_cva_write_cb(void *widget, cfc_signal_payload_u val) {
  cfc_form_control_t *c;
  c = (cfc_form_control_t *)widget;
  val.i32_val += 1;
  return cfc_form_control_set_value(c, val);
}

static CFC_NO_DISCARD cfc_error_e int_cva_write_cb(void *widget,
                                                   cfc_signal_payload_u val) {
  mock_cva_widget_t *w;
  w = (mock_cva_widget_t *)widget;
  w->write_count += 1 + ((val.i32_val == 0) * 0);
  if (w->write_err != CFC_OK) {
    return w->write_err;
  }
  return CFC_OK;
}

TEST test_forms_exhaustive_branches(void) {
  cfc_bool_e ok;
  cfc_signal_payload_u v;
  cfc_form_control_t *ctrl;
  cfc_form_control_t *f32c;
  cfc_form_control_t *f64c;
  cfc_form_control_t *ptrc;
  cfc_form_control_config_t fcfg;
  cfc_form_container_config_t ccfg;
  cfc_wizard_config_t wcfg;
  cfc_allocator_t bad_alloc;
  fault_ctrl_ctx_t fctx;
  cfc_form_status_e st;
  const char *msg;
  cfc_cva_t min_cva;
  mock_cva_widget_t w;
  cfc_cva_t full_cva;
  mock_ui_queue_t uiq;
  async_val_ctx_t actx;
  int min_writes;
  int dummy_a;
  int dummy_b;
  int dummy_c;
  cfc_form_group_t *grp;
  cfc_form_group_t *subg;
  cfc_form_array_t *arr;
  cfc_wizard_t *wiz;
  cfc_form_node_t node;
  cfc_signal_t *sig;
  size_t cnt;

  /* 1. Remaining email & pattern matcher branches */
  memset(&v, 0, sizeof(v));
  ctrl = NULL;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &ctrl));
  v.str_val = (char *)(size_t)("a+b_0@Ex1.Co");
  ASSERT_EQ(CFC_OK, cfc_validator_email(ctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);
  v.str_val = (char *)(size_t)("Alice@Ex1.Co");
  ASSERT_EQ(CFC_OK, cfc_validator_email(ctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);
  v.str_val = (char *)(size_t)("a\x7f@Ex1.Co");
  ASSERT_EQ(CFC_OK, cfc_validator_email(ctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("a@b.c-");
  ASSERT_EQ(CFC_OK, cfc_validator_email(ctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("a@b/c.com");
  ASSERT_EQ(CFC_OK, cfc_validator_email(ctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("a@b:c.com");
  ASSERT_EQ(CFC_OK, cfc_validator_email(ctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("a@b_c.com");
  ASSERT_EQ(CFC_OK, cfc_validator_email(ctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("a@b~c.com");
  ASSERT_EQ(CFC_OK, cfc_validator_email(ctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("a@b."
                               "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
                               "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
  ASSERT_EQ(CFC_OK, cfc_validator_email(ctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);

  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[\\d\\s-]+$", "1 \t\r\n-", &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[\\d\\s-]+$", "x", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[\\w]+$", "Az09_", &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[\\w]+$", "/", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[\\w]+$", ":", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[\\w]+$", "[", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[\\w]+$", "~", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[0-9]$", "/", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[0-9]$", ":", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("[\\d-", "1", &ok));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("[a-", "a", &ok));
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[a-]$", "-", &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("^[\\d-z]$", "1", &ok));
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[\\d-]$", "-", &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("^[a-\\d]$", "a", &ok));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("^[a-\\w]$", "a", &ok));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("^[a-\\s]$", "a", &ok));
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^\\w+$", "Az_9", &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^\\d+$", "a", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^\\w+$", "/", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^\\w+$", ":", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^\\w+$", "[", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^\\w+$", "~", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^\\s+$", " \t\r\n", &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^\\s+$", "x", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("a$b", "a$b", &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("a$", "abc", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^a?b$", "b", &ok));
  ASSERT_EQ(CFC_TRUE, ok);

  /* STRING NULL vs NULL, NULL vs non-NULL, non-NULL vs NULL equality */
  v.str_val = NULL;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ctrl, v));
  v.str_val = (char *)(size_t)("hi");
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ctrl, v));
  v.str_val = NULL;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ctrl, v));
  ASSERT_EQ(CFC_OK, cfc_form_control_set_error(ctrl, ""));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&ctrl));

  /* 2. FLOAT32, FLOAT64, POINTER equality/release & invalid create args */
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_form_control_create(v, (cfc_signal_type_e)-1, NULL, &ctrl));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_form_control_create(v, (cfc_signal_type_e)99, NULL, &ctrl));
  memset(&bad_alloc, 0, sizeof(bad_alloc));
  memset(&fcfg, 0, sizeof(fcfg));
  fcfg.allocator = &bad_alloc;
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_INT32, &fcfg, &ctrl));
  bad_alloc.malloc_fn = fault_malloc_cb;
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_INT32, &fcfg, &ctrl));
  bad_alloc.realloc_fn = fault_realloc_cb;
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_INT32, &fcfg, &ctrl));

  memset(&v, 0, sizeof(v));
  v.f32_val = 2.0f;
  f32c = NULL;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_FLOAT32, NULL, &f32c));
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(f32c, v));
  v.f32_val = 1.0f;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(f32c, v));
  v.f32_val = 3.0f;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(f32c, v));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&f32c));

  memset(&v, 0, sizeof(v));
  v.f64_val = 2.0;
  f64c = NULL;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_FLOAT64, NULL, &f64c));
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(f64c, v));
  v.f64_val = 1.0;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(f64c, v));
  v.f64_val = 3.0;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(f64c, v));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&f64c));

  /* POINTER with NULL and non-NULL initial + dtor + dtor error */
  memset(&fctx, 0, sizeof(fctx));
  g_active_fault_ctx = &fctx;
  memset(&fcfg, 0, sizeof(fcfg));
  fcfg.destructor_fn = fault_ptr_dtor_cb;
  memset(&v, 0, sizeof(v));
  v.ptr_val = NULL;
  ptrc = NULL;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_POINTER, &fcfg, &ptrc));
  ASSERT_EQ(CFC_OK, cfc_form_control_reset(ptrc));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&ptrc));

  v.ptr_val = &dummy_a;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_POINTER, &fcfg, &ptrc));
  /* Reset while current == initial -> does NOT invoke dtor on initial */
  ASSERT_EQ(CFC_OK, cfc_form_control_reset(ptrc));
  ASSERT_EQ(0, fctx.dtor_count);
  v.ptr_val = &dummy_b;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ptrc, v));
  ASSERT_EQ(0, fctx.dtor_count);
  /* Second set_value frees dummy_b via dtor; test dtor error then success */
  fctx.dtor_err = CFC_ERR_IO;
  v.ptr_val = &dummy_c;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_set_value(ptrc, v));
  fctx.dtor_err = CFC_OK;
  /* Reset when current != initial invokes dtor; test dtor error on reset */
  v.ptr_val = &dummy_b;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ptrc, v));
  fctx.dtor_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_reset(ptrc));
  fctx.dtor_err = CFC_OK;
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&ptrc));
  /* POINTER without dtor */
  v.ptr_val = &dummy_a;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_POINTER, NULL, &ptrc));
  v.ptr_val = &dummy_b;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ptrc, v));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&ptrc));
  g_active_fault_ctx = NULL;

  /* 3. Fault allocator free_fn, equality_fn, validator_fn, CVA & async edges */
  memset(&fctx, 0, sizeof(fctx));
  memset(&uiq, 0, sizeof(uiq));
  memset(&actx, 0, sizeof(actx));
  bad_alloc.ctx = &fctx;
  bad_alloc.malloc_fn = fault_malloc_cb;
  bad_alloc.realloc_fn = fault_realloc_cb;
  bad_alloc.free_fn = fault_free_cb;
  memset(&fcfg, 0, sizeof(fcfg));
  fcfg.allocator = &bad_alloc;
  fcfg.equality_fn = fault_eq_cb;
  fcfg.ui_dispatcher.ui_ctx = &uiq;
  fcfg.ui_dispatcher.dispatch_fn = mock_post_to_ui;
  memset(&v, 0, sizeof(v));
  v.i32_val = 10;
  ctrl = NULL;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_INT32, &fcfg, &ctrl));

  /* equality_fn returning error */
  v.i32_val = -999;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_set_value(ctrl, v));

  /* free_fn returning error when freeing old_err */
  ASSERT_EQ(CFC_OK, cfc_form_control_set_error(ctrl, "first_err"));
  fctx.free_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_set_error(ctrl, "second_err"));
  fctx.free_err = CFC_OK;

  /* Validator error, empty validator error msg, validate with non-NULL &st */
  ASSERT_EQ(CFC_OK, cfc_form_control_add_validator(
                        ctrl, fault_sync_validator_cb, &fctx));
  ASSERT_EQ(CFC_OK, cfc_form_control_validate(ctrl, &st));
  ASSERT_EQ(CFC_FORM_VALID, st);
  fctx.val_empty_msg = CFC_TRUE;
  ASSERT_EQ(CFC_OK, cfc_form_control_validate(ctrl, &st));
  ASSERT_EQ(CFC_FORM_INVALID, st);
  ASSERT_EQ(CFC_OK, cfc_form_control_get_error(ctrl, &msg));
  ASSERT_STR_EQ("Validation failed", msg);
  fctx.val_empty_msg = CFC_FALSE;
  fctx.val_null_msg = CFC_TRUE;
  ASSERT_EQ(CFC_OK, cfc_form_control_validate(ctrl, &st));
  ASSERT_EQ(CFC_FORM_INVALID, st);
  fctx.val_null_msg = CFC_FALSE;
  fctx.val_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_validate(ctrl, &st));
  fctx.val_err = CFC_OK;

  /* Async completion: NULL & empty error_msg on failure, NULL error_msg on
   * success via UI queue, and while control is DISABLED */
  ASSERT_EQ(CFC_OK, cfc_form_control_set_async_validator(
                        ctrl, mock_async_validator, &actx));
  ASSERT_EQ(CFC_OK, cfc_form_control_validate(ctrl, &st));
  ASSERT_EQ(CFC_FORM_PENDING, st);
  ASSERT_EQ(CFC_OK, cfc_form_control_complete_async_validation(
                        ctrl, actx.last_ticket, CFC_FALSE, ""));
  ASSERT_EQ(CFC_OK, uiq.fn(uiq.arg));
  ASSERT_EQ(CFC_OK, cfc_form_control_get_error(ctrl, &msg));
  ASSERT_STR_EQ("Async validation failed", msg);

  ASSERT_EQ(CFC_OK, cfc_form_control_validate(ctrl, NULL));
  ASSERT_EQ(CFC_OK, cfc_form_control_complete_async_validation(
                        ctrl, actx.last_ticket, CFC_FALSE, NULL));
  ASSERT_EQ(CFC_OK, uiq.fn(uiq.arg));
  {
    /* Direct async completion without ui_dispatcher with empty error_msg "" */
    cfc_form_control_t *direct_c;
    direct_c = NULL;
    ASSERT_EQ(CFC_OK, cfc_form_control_create(v, CFC_SIGNAL_TYPE_INT32, NULL,
                                              &direct_c));
    ASSERT_EQ(CFC_OK, cfc_form_control_set_async_validator(
                          direct_c, mock_async_validator, &actx));
    ASSERT_EQ(CFC_OK, cfc_form_control_validate(direct_c, NULL));
    ASSERT_EQ(CFC_OK, cfc_form_control_complete_async_validation(
                          direct_c, actx.last_ticket, CFC_FALSE, ""));
    ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&direct_c));
  }

  ASSERT_EQ(CFC_OK, cfc_form_control_validate(ctrl, NULL));
  ASSERT_EQ(CFC_OK, cfc_form_control_disable(ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_control_complete_async_validation(
                        ctrl, actx.last_ticket, CFC_TRUE, NULL));
  ASSERT_EQ(CFC_OK, uiq.fn(uiq.arg));
  ASSERT_EQ(CFC_OK, cfc_form_control_enable(ctrl));
  /* enable when already enabled */
  ASSERT_EQ(CFC_OK, cfc_form_control_enable(ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_control_set_async_validator(ctrl, NULL, NULL));

  /* Minimal CVA (no disabled/change/touch callbacks) + bind while disabled +
   * full CVA error paths on set_value / on_change / unbind */
  min_writes = 0;
  memset(&min_cva, 0, sizeof(min_cva));
  min_cva.widget = &min_writes;
  min_cva.write_value_fn = min_cva_write_cb;
  ASSERT_EQ(CFC_OK, cfc_form_control_disable(ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_control_bind_cva(ctrl, &min_cva));
  ASSERT_EQ(CFC_OK, cfc_form_control_disable(ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_control_enable(ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_control_bind_cva(ctrl, NULL));

  /* Re-entrant write_value_fn calling set_value while in_cva_update == TRUE */
  memset(&min_cva, 0, sizeof(min_cva));
  min_cva.widget = ctrl;
  min_cva.write_value_fn = reentrant_cva_write_cb;
  ASSERT_EQ(CFC_OK, cfc_form_control_bind_cva(ctrl, &min_cva));
  ASSERT_EQ(CFC_OK, cfc_form_control_bind_cva(ctrl, NULL));

  memset(&w, 0, sizeof(w));
  memset(&full_cva, 0, sizeof(full_cva));
  full_cva.widget = &w;
  full_cva.write_value_fn = int_cva_write_cb;
  full_cva.register_on_change_fn = unreg_fail_reg_change_cb;
  full_cva.register_on_touched_fn = mock_cva_reg_touch;
  full_cva.set_disabled_state_fn = mock_cva_set_disabled;
  ASSERT_EQ(CFC_OK, cfc_form_control_disable(ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_control_bind_cva(ctrl, &full_cva));
  ASSERT_EQ(CFC_TRUE, w.is_disabled);
  ASSERT_EQ(CFC_OK, cfc_form_control_enable(ctrl));
  w.write_err = CFC_ERR_IO;
  v.i32_val = 77;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_set_value(ctrl, v));
  w.write_err = CFC_OK;
  fctx.val_err = CFC_ERR_IO;
  v.i32_val = 88;
  ASSERT_EQ(CFC_ERR_IO, w.on_change(v, w.change_ud));
  fctx.val_err = CFC_OK;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_bind_cva(ctrl, NULL));

  /* set_debounce_ms edge cases */
  ASSERT_EQ(CFC_OK, cfc_form_control_set_debounce_ms(ctrl, 0u));
  ASSERT_EQ(CFC_OK, cfc_form_control_set_debounce_ms(ctrl, 100u));
  v.i32_val = 99;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ctrl, v));
  ASSERT_EQ(CFC_OK, cfc_form_control_set_debounce_ms(ctrl, 50u));
  ASSERT_EQ(CFC_OK, cfc_form_control_set_debounce_ms(ctrl, 0u));

  /* 4. FormGroup, FormArray & Wizard NULL guards, array cycle, disabled wizard
   * page, non-owning wizard, and error percolation through validate_all */
  memset(&ccfg, 0, sizeof(ccfg));
  ccfg.allocator = &bad_alloc;
  bad_alloc.free_fn = NULL;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_create(&ccfg, &grp));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_create(&ccfg, &arr));
  memset(&wcfg, 0, sizeof(wcfg));
  wcfg.allocator = &bad_alloc;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_create(&wcfg, &wiz));
  bad_alloc.free_fn = fault_free_cb;

  grp = NULL;
  subg = NULL;
  arr = NULL;
  ASSERT_EQ(CFC_OK, cfc_form_group_create(NULL, &grp));
  ASSERT_EQ(CFC_OK, cfc_form_group_create(NULL, &subg));
  ASSERT_EQ(CFC_OK, cfc_form_array_create(NULL, &arr));

  /* Cycle through FormArray: grp -> arr -> subg, then trying subg -> grp! */
  ASSERT_EQ(CFC_OK, cfc_form_node_from_group(subg, &node));
  ASSERT_EQ(CFC_OK, cfc_form_array_push(arr, node));
  ASSERT_EQ(CFC_OK, cfc_form_node_from_array(arr, &node));
  ASSERT_EQ(CFC_OK, cfc_form_group_add_node(grp, "arr", node));
  ASSERT_EQ(CFC_OK, cfc_form_node_from_group(grp, &node));
  ASSERT_EQ(CFC_ERR_CYCLE, cfc_form_group_add_node(subg, "cycle", node));

  /* NULL / invalid parameter guards across FormGroup, FormArray, Wizard */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_create(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_destroy(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_add_node(NULL, "a", node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_add_node(grp, NULL, node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_add_node(grp, "", node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_add_control(grp, "x", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_remove(NULL, "a"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_remove(grp, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_remove(grp, ""));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_node(NULL, "a", &node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_node(grp, NULL, &node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_node(grp, "a", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_control(NULL, "a", &ptrc));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_control(grp, NULL, &ptrc));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_control(grp, "a", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_status(NULL, &st));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_status(grp, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_is_valid(NULL, &ok));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_is_valid(grp, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_validate_all(NULL, &st));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_mark_all_as_touched(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_reset(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_status_signal(NULL, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_status_signal(grp, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_is_valid_signal(NULL, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_is_valid_signal(grp, NULL));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_create(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_destroy(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_insert_at(NULL, 0u, node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_insert_at(arr, 99u, node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_push(NULL, node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_remove_at(NULL, 0u));
  ASSERT_EQ(CFC_ERR_NOT_FOUND, cfc_form_array_remove_at(arr, 99u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_clear(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_get_node(NULL, 0u, &node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_get_node(arr, 0u, NULL));
  ASSERT_EQ(CFC_ERR_NOT_FOUND, cfc_form_array_get_node(arr, 99u, &node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_count(NULL, &cnt));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_count(arr, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_get_status(NULL, &st));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_get_status(arr, NULL));
  ASSERT_EQ(CFC_OK, cfc_form_array_get_status(arr, &st));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_validate_all(NULL, &st));
  ASSERT_EQ(CFC_OK, cfc_form_array_validate_all(arr, &st));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_mark_all_as_touched(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_reset(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_get_status_signal(NULL, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_get_status_signal(arr, NULL));

  /* Attach ctrl into subg (inside arr inside grp) and test validator error
   * percolation through array_validate_all / group_validate_all / wizard_next!
   */
  ASSERT_EQ(CFC_OK, cfc_form_group_add_control(subg, "c", ctrl));
  wiz = NULL;
  /* Non-owning wizard (`config == NULL` -> `owns_groups == CFC_FALSE`) */
  ASSERT_EQ(CFC_OK, cfc_wizard_create(NULL, &wiz));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_create(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_destroy(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_add_page(NULL, "p", grp));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_add_page(wiz, NULL, grp));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_add_page(wiz, "", grp));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_add_page(wiz, "p", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_page_count(NULL, &cnt));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_page_count(wiz, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_current_page(NULL, NULL, NULL, NULL));
  ASSERT_EQ(CFC_ERR_NOT_FOUND,
            cfc_wizard_get_current_page(wiz, NULL, NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_is_complete(NULL, &ok));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_is_complete(wiz, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_next(NULL));
  ASSERT_EQ(CFC_ERR_EMPTY_STACK, cfc_wizard_next(wiz));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_prev(NULL));
  ASSERT_EQ(CFC_ERR_EMPTY_STACK, cfc_wizard_prev(wiz));
  ASSERT_EQ(CFC_OK, cfc_wizard_reset(wiz));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_go_to_index(NULL, 0u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_reset(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_current_index_signal(NULL, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_current_index_signal(wiz, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_can_next_signal(NULL, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_can_next_signal(wiz, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_can_prev_signal(NULL, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_can_prev_signal(wiz, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_is_complete_signal(NULL, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_is_complete_signal(wiz, NULL));

  ASSERT_EQ(CFC_OK, cfc_wizard_add_page(wiz, "p0", grp));
  ASSERT_EQ(CFC_OK, cfc_wizard_get_current_page(wiz, NULL, NULL, NULL));

  /* Validator error percolating out of array, group, and wizard_next */
  fctx.val_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_array_validate_all(arr, &st));
  ASSERT_EQ(CFC_ERR_IO, cfc_form_group_validate_all(grp, &st));
  ASSERT_EQ(CFC_ERR_IO, cfc_wizard_next(wiz));
  fctx.val_err = CFC_OK;

#ifdef CFC_TESTING
  /* OOM inside mark_all_as_touched on array, group, and wizard_next */
  fctx.val_null_msg = CFC_TRUE;
  ASSERT_EQ(CFC_OK, cfc_form_control_validate(ctrl, NULL));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 0));
  ASSERT_EQ(CFC_ERR_NOMEM, cfc_form_array_mark_all_as_touched(arr));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
  ASSERT_EQ(CFC_OK, cfc_form_control_reset(ctrl));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 0));
  ASSERT_EQ(CFC_ERR_NOMEM, cfc_form_group_mark_all_as_touched(subg));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
  ASSERT_EQ(CFC_OK, cfc_form_control_reset(ctrl));
  fctx.val_null_msg = CFC_TRUE;
  ASSERT_EQ(CFC_OK, cfc_form_control_validate(ctrl, NULL));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 1));
  ASSERT_EQ(CFC_ERR_NOMEM, cfc_wizard_next(wiz));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
  fctx.val_null_msg = CFC_FALSE;
  ASSERT_EQ(CFC_OK, cfc_form_control_validate(ctrl, NULL));
#endif

  /* Disabled page group advances cleanly in wizard! */
  ASSERT_EQ(CFC_OK, cfc_form_control_disable(ctrl));
  ASSERT_EQ(CFC_OK, cfc_wizard_next(wiz));
  ASSERT_EQ(CFC_OK, cfc_wizard_is_complete(wiz, &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_OK, cfc_form_control_enable(ctrl));

  /* Destroy non-owning wizard & containers cleanly */
  ASSERT_EQ(CFC_OK, cfc_wizard_destroy(&wiz));
  ASSERT_EQ(CFC_OK, cfc_form_group_destroy(&grp));
  ASSERT_EQ(CFC_OK, cfc_form_array_destroy(&arr));
  ASSERT_EQ(CFC_OK, cfc_form_group_destroy(&subg));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&ctrl));

#ifndef CFC_NO_ROOM
  /* 5. Exhaustive c_orm column/group nullable, relation & non-control edges */
  {
    c_orm_table_meta_t custom_meta;
    c_orm_column_meta_t cols[6];
    c_orm_relation_meta_t rels[3];
    cfc_validator_orm_column_args_t cargs;
    cfc_form_control_t *cs;
    cfc_form_control_t *cb;
    cfc_form_group_t *og;
    cfc_form_group_t *child_g;

    ASSERT_EQ(CFC_OK, init_emp_orm_meta());
    memset(cols, 0, sizeof(cols));
    cols[0] = g_emp_cols[1]; /* non-nullable INT32 "company_id" */
    cols[1] = g_emp_cols[3]; /* nullable CHAR_FIXED "code" */
    cols[2] = g_emp_cols[5]; /* INT64 "salary", make nullable */
    cols[2].is_nullable = true;
    cols[3] = g_emp_cols[7]; /* DOUBLE "bonus", make nullable */
    cols[3].is_nullable = true;
    cols[4] = g_emp_cols[8]; /* BOOL "active", make nullable */
    cols[4].is_nullable = true;
    cols[5].name = "blob_col";
    cols[5].type = C_ORM_TYPE_BLOB;
    cols[5].is_nullable = true;

    memset(rels, 0, sizeof(rels));
    rels[0].type = C_ORM_RELATION_ONE_TO_MANY;
    rels[0].foreign_key = "company_id";
    rels[1] = g_emp_rels[0]; /* BELONGS_TO "company_id" */

    memset(&custom_meta, 0, sizeof(custom_meta));
    custom_meta.name = "emp_custom";
    custom_meta.columns = cols;
    custom_meta.num_columns = 6u;
    custom_meta.relations = rels;
    custom_meta.num_relations = 2u;
    custom_meta.struct_size = 0u;

    memset(&v, 0, sizeof(v));
    cs = NULL;
    cb = NULL;
    ASSERT_EQ(CFC_OK,
              cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &cs));
    ASSERT_EQ(CFC_OK,
              cfc_form_control_create(v, CFC_SIGNAL_TYPE_BOOL, NULL, &cb));

    cargs.meta = &custom_meta;
    cargs.column_name = NULL;
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_validator_orm_column(cs, v, &cargs, &ok, &msg));
    cargs.column_name = "code";
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_validator_orm_column(cs, v, &cargs, &ok, &msg));
    og = NULL;
    ASSERT_EQ(CFC_OK, cfc_form_group_create(NULL, &og));
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_form_group_validate_orm_meta(og, &custom_meta, &ok));

    custom_meta.struct_size = sizeof(orm_employee_form_t);
    /* NULL & empty string on nullable text column, plus FK column itself */
    v.str_val = NULL;
    ASSERT_EQ(CFC_OK, cfc_validator_orm_column(cs, v, &cargs, &ok, &msg));
    ASSERT_EQ(CFC_TRUE, ok);
    v.str_val = (char *)(size_t)("");
    ASSERT_EQ(CFC_OK, cfc_validator_orm_column(cs, v, &cargs, &ok, &msg));
    ASSERT_EQ(CFC_TRUE, ok);
    cargs.column_name = "company_id";
    v.str_val = (char *)(size_t)("5");
    ASSERT_EQ(CFC_OK, cfc_validator_orm_column(cs, v, &cargs, &ok, &msg));
    ASSERT_EQ(CFC_TRUE, ok);
    cargs.column_name = "code";
    /* NULL string & valid string on nullable INT64 column */
    cargs.column_name = "salary";
    v.str_val = NULL;
    ASSERT_EQ(CFC_OK, cfc_validator_orm_column(cs, v, &cargs, &ok, &msg));
    ASSERT_EQ(CFC_FALSE, ok);
    v.str_val = (char *)(size_t)("42");
    ASSERT_EQ(CFC_OK, cfc_validator_orm_column(cs, v, &cargs, &ok, &msg));
    ASSERT_EQ(CFC_TRUE, ok);
    /* NULL string & valid string on nullable DOUBLE column */
    cargs.column_name = "bonus";
    v.str_val = NULL;
    ASSERT_EQ(CFC_OK, cfc_validator_orm_column(cs, v, &cargs, &ok, &msg));
    ASSERT_EQ(CFC_FALSE, ok);
    v.str_val = (char *)(size_t)("42.5");
    ASSERT_EQ(CFC_OK, cfc_validator_orm_column(cs, v, &cargs, &ok, &msg));
    ASSERT_EQ(CFC_TRUE, ok);
    /* Nullable BOOL column & BLOB column */
    cargs.column_name = "active";
    v.bool_val = CFC_FALSE;
    ASSERT_EQ(CFC_OK, cfc_validator_orm_column(cb, v, &cargs, &ok, &msg));
    ASSERT_EQ(CFC_TRUE, ok);
    cargs.column_name = "blob_col";
    ASSERT_EQ(CFC_OK, cfc_validator_orm_column(cs, v, &cargs, &ok, &msg));
    ASSERT_EQ(CFC_TRUE, ok);

    /* validate_orm_meta with missing FK control (company_id absent from group,
     * c_orm_validate fails BELONGS_TO), validator error, OOM on set_error,
     * valid schema with extra invalid control, & non-control entry */
    v.str_val = (char *)(size_t)("123456"); /* exceeds code fixed_length 5 */
    ASSERT_EQ(CFC_OK, cfc_form_control_set_value(cs, v));
    ASSERT_EQ(CFC_OK, cfc_form_group_add_control(og, "code", cs));
#ifdef CFC_TESTING
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 1));
    ASSERT_EQ(CFC_ERR_NOMEM,
              cfc_form_group_validate_orm_meta(og, &custom_meta, &ok));
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
#endif
    ASSERT_EQ(CFC_OK, cfc_form_group_validate_orm_meta(og, &custom_meta, &ok));
    ASSERT_EQ(CFC_FALSE, ok);

    {
      cfc_form_control_t *cfk;
      cfc_form_control_t *cextra;
      memset(&v, 0, sizeof(v));
      v.i32_val = 0;
      cfk = NULL;
      ASSERT_EQ(CFC_OK,
                cfc_form_control_create(v, CFC_SIGNAL_TYPE_INT32, NULL, &cfk));
      ASSERT_EQ(CFC_OK, cfc_form_group_add_control(og, "company_id", cfk));
      v.str_val = (char *)(size_t)("123");
      ASSERT_EQ(CFC_OK, cfc_form_control_set_value(cs, v));
#ifdef CFC_TESTING
      /* OOM when setting BELONGS_TO FK error on company_id */
      ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 1));
      ASSERT_EQ(CFC_ERR_NOMEM,
                cfc_form_group_validate_orm_meta(og, &custom_meta, &ok));
      ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
#endif
      v.i32_val = 3;
      ASSERT_EQ(CFC_OK, cfc_form_control_set_value(cfk, v));

      /* Extra non-schema control that fails validator OR is disabled */
      memset(&fctx, 0, sizeof(fctx));
      cextra = NULL;
      ASSERT_EQ(CFC_OK, cfc_form_control_create(v, CFC_SIGNAL_TYPE_INT32, NULL,
                                                &cextra));
      ASSERT_EQ(CFC_OK, cfc_form_control_add_validator(
                            cextra, fault_sync_validator_cb, &fctx));
      ASSERT_EQ(CFC_OK, cfc_form_group_add_control(og, "extra_ui", cextra));
      fctx.val_err = CFC_ERR_IO;
      ASSERT_EQ(CFC_ERR_IO,
                cfc_form_group_validate_orm_meta(og, &custom_meta, &ok));
      fctx.val_err = CFC_OK;
      fctx.val_null_msg = CFC_TRUE;
      ASSERT_EQ(CFC_OK,
                cfc_form_group_validate_orm_meta(og, &custom_meta, &ok));
      ASSERT_EQ(CFC_FALSE, ok);
      fctx.val_null_msg = CFC_FALSE;

      ASSERT_EQ(CFC_OK, cfc_form_group_remove(og, "extra_ui"));
      ASSERT_EQ(CFC_OK, cfc_form_group_remove(og, "company_id"));
      ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&cextra));
      ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&cfk));
    }

    child_g = NULL;
    ASSERT_EQ(CFC_OK, cfc_form_group_create(NULL, &child_g));
    ASSERT_EQ(CFC_OK, cfc_form_node_from_group(child_g, &node));
    ASSERT_EQ(CFC_OK, cfc_form_group_add_node(og, "salary", node));
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_form_group_validate_orm_meta(og, &custom_meta, &ok));

    ASSERT_EQ(CFC_OK, cfc_form_group_destroy(&og));
    ASSERT_EQ(CFC_OK, cfc_form_group_destroy(&child_g));
    ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&cb));
    ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&cs));
  }
#endif

  PASS();
}

/**
 * @brief Custom pointer equality comparator always reporting unequal so
 * in-place pointer mutations re-emit through `set_value`.
 */
static CFC_NO_DISCARD cfc_error_e always_unequal_ptr_eq(cfc_signal_payload_u a,
                                                        cfc_signal_payload_u b,
                                                        cfc_bool_e *out_equal) {
  *out_equal = (cfc_bool_e)((int)CFC_FALSE + (((a.ptr_val == b.ptr_val)) * 0));
  return CFC_OK;
}

/**
 * @brief CVA `register_on_change_fn` tracking unregistrations (`cb == NULL`).
 */
static CFC_NO_DISCARD cfc_error_e track_unreg_change_cb(void *widget,
                                                        cfc_cva_change_cb cb,
                                                        void *userdata) {
  int *unreg_cnt;
  unreg_cnt = (int *)widget;
  if (cb == NULL && userdata == NULL) {
    *unreg_cnt += 1;
  }
  return CFC_OK;
}

/**
 * @brief CVA `register_on_touched_fn` failing on registration (`cb != NULL`)
 * and incrementing counter if unregistration (`cb == NULL`) is ever called.
 */
static CFC_NO_DISCARD cfc_error_e fail_reg_touch_cb(void *widget,
                                                    cfc_cva_touch_cb cb,
                                                    void *userdata) {
  int *unreg_cnt;
  unreg_cnt = (int *)widget;
  if (cb == NULL && userdata == NULL) {
    *unreg_cnt += 100;
    return CFC_OK;
  }
  return CFC_ERR_IO;
}

/**
 * @brief CVA `write_value_fn` configured to fail when `*unreg_cnt < 0`.
 */
static CFC_NO_DISCARD cfc_error_e
cond_fail_cva_write_cb(void *widget, cfc_signal_payload_u val) {
  int *unreg_cnt;
  unreg_cnt = (int *)widget;
  if (*unreg_cnt < 0) {
    return (cfc_error_e)((int)CFC_ERR_IO + ((val.i32_val == 0) * 0));
  }
  return CFC_OK;
}

TEST test_forms_cleanup_and_rollback_regressions(void) {
  cfc_form_control_t *ctrl;
  cfc_form_group_t *grp;
  cfc_wizard_t *wiz;
  cfc_signal_payload_u v;
  cfc_form_status_e st;
  cfc_form_control_config_t cfg;
  fault_ctrl_ctx_t fctx;
  async_val_ctx_t actx;
  cfc_cva_t cva;
  int unreg_cnt;
  int *p1;
  int *p2;

  /* 1. enable() propagates DISABLED -> VALID to parent FormGroup & Wizard */
  memset(&v, 0, sizeof(v));
  v.str_val = (char *)(size_t)("ok");
  ctrl = NULL;
  grp = NULL;
  wiz = NULL;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_group_create(NULL, &grp));
  ASSERT_EQ(CFC_OK, cfc_form_group_add_control(grp, "f", ctrl));
  ASSERT_EQ(CFC_OK, cfc_wizard_create(NULL, &wiz));
  ASSERT_EQ(CFC_OK, cfc_wizard_add_page(wiz, "step1", grp));

  ASSERT_EQ(CFC_OK, cfc_form_control_disable(ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_group_get_status(grp, &st));
  ASSERT_EQ(CFC_FORM_DISABLED, st);

  ASSERT_EQ(CFC_OK, cfc_form_control_enable(ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_group_get_status(grp, &st));
  ASSERT_EQ(CFC_FORM_VALID, st);

  /* 2. Failed async_validator_fn rolls back PENDING on ctrl & parent group */
  memset(&actx, 0, sizeof(actx));
  actx.start_err = CFC_ERR_NETWORK;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_async_validator(
                        ctrl, mock_async_validator, &actx));
  ASSERT_EQ(CFC_ERR_NETWORK, cfc_form_control_validate(ctrl, &st));
  ASSERT_EQ(CFC_OK, cfc_form_control_get_status(ctrl, &st));
  ASSERT_EQ(CFC_FORM_VALID, st);
  ASSERT_EQ(CFC_OK, cfc_form_group_get_status(grp, &st));
  ASSERT_EQ(CFC_FORM_VALID, st);
  ASSERT_EQ(CFC_OK, cfc_form_control_set_async_validator(ctrl, NULL, NULL));

  /* 3. Failed add_validator rolls back validator_count */
  memset(&fctx, 0, sizeof(fctx));
  fctx.val_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_add_validator(
                            ctrl, fault_sync_validator_cb, &fctx));
  ASSERT_EQ(0u, ctrl->validator_count);

  /* 4. bind_cva partial registration rollback only unregisters registered cb */
  unreg_cnt = -1;
  memset(&cva, 0, sizeof(cva));
  cva.widget = &unreg_cnt;
  cva.write_value_fn = cond_fail_cva_write_cb;
  cva.register_on_change_fn = track_unreg_change_cb;
  cva.register_on_touched_fn = fail_reg_touch_cb;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_bind_cva(ctrl, &cva));
  ASSERT_EQ(-1, unreg_cnt);

  unreg_cnt = 0;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_bind_cva(ctrl, &cva));
  ASSERT_EQ(1, unreg_cnt);

  ASSERT_EQ(CFC_OK, cfc_wizard_destroy(&wiz));
  ASSERT_EQ(CFC_OK, cfc_form_group_destroy(&grp));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&ctrl));

  /* 5. Self-pointer set_value with custom equality_fn & create rollback dtor */
  g_ptr_dtor_count = 0;
  p1 = (int *)malloc(sizeof(int));
  p2 = (int *)malloc(sizeof(int));
  ASSERT(p1 != NULL && p2 != NULL);
  *p1 = 10;
  *p2 = 20;

  memset(&cfg, 0, sizeof(cfg));
  cfg.destructor_fn = test_ptr_dtor;
  cfg.equality_fn = always_unequal_ptr_eq;

#ifdef CFC_TESTING
  /* Constructor signal OOM must NOT destroy caller's p1! */
  memset(&v, 0, sizeof(v));
  v.ptr_val = p1;
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(2, 1));
  ASSERT_EQ(CFC_ERR_NOMEM,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_POINTER, &cfg, &ctrl));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
  ASSERT_EQ(0, g_ptr_dtor_count);
#endif

  memset(&v, 0, sizeof(v));
  v.ptr_val = p1;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_POINTER, &cfg, &ctrl));
  v.ptr_val = p2;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ctrl, v));
  ASSERT_EQ(0, g_ptr_dtor_count);
  /* Re-setting p2 onto current_value == p2 (!= initial p1) must NOT free p2! */
  *p2 = 21;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ctrl, v));
  ASSERT_EQ(0, g_ptr_dtor_count);

  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&ctrl));
  ASSERT_EQ(2, g_ptr_dtor_count);

  /* Mid-loop child reset failure in array, group, and wizard refreshes status
   * & rewinds wizard signals via cleanup: */
  {
    cfc_form_control_t *rc0;
    cfc_form_control_t *rc1;
    cfc_form_array_t *rarr;
    cfc_form_group_t *rp0;
    cfc_form_group_t *rp1;
    cfc_wizard_t *rwiz;
    cfc_form_container_config_t ccfg;
    cfc_wizard_config_t wcfg;
    cfc_cva_t fail_cva;
    mock_cva_widget_t fail_w;
    cfc_form_status_e rst;
    cfc_form_node_t ntmp;
    size_t ridx;

    memset(&v, 0, sizeof(v));
    v.str_val = (char *)(size_t)("init_ok");
    ASSERT_EQ(CFC_OK,
              cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &rc0));
    ASSERT_EQ(CFC_OK, cfc_form_control_add_validator(
                          rc0, cfc_validator_required, NULL));
    ASSERT_EQ(CFC_OK,
              cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &rc1));

    memset(&fail_w, 0, sizeof(fail_w));
    memset(&fail_cva, 0, sizeof(fail_cva));
    fail_cva.widget = &fail_w;
    fail_cva.write_value_fn = mock_cva_write;
    ASSERT_EQ(CFC_OK, cfc_form_control_bind_cva(rc1, &fail_cva));

    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.owns_children = CFC_TRUE;
    ASSERT_EQ(CFC_OK, cfc_form_array_create(&ccfg, &rarr));
    ASSERT_EQ(CFC_OK, cfc_form_node_from_control(rc0, &ntmp));
    ASSERT_EQ(CFC_OK, cfc_form_array_push(rarr, ntmp));
    ASSERT_EQ(CFC_OK, cfc_form_node_from_control(rc1, &ntmp));
    ASSERT_EQ(CFC_OK, cfc_form_array_push(rarr, ntmp));

    ASSERT_EQ(CFC_OK, cfc_form_group_create(&ccfg, &rp0));
    ASSERT_EQ(CFC_OK, cfc_form_node_from_array(rarr, &ntmp));
    ASSERT_EQ(CFC_OK, cfc_form_group_add_node(rp0, "items", ntmp));
    ASSERT_EQ(CFC_OK, cfc_form_group_create(&ccfg, &rp1));

    memset(&wcfg, 0, sizeof(wcfg));
    wcfg.owns_groups = CFC_TRUE;
    ASSERT_EQ(CFC_OK, cfc_wizard_create(&wcfg, &rwiz));
    ASSERT_EQ(CFC_OK, cfc_wizard_add_page(rwiz, "p0", rp0));
    ASSERT_EQ(CFC_OK, cfc_wizard_add_page(rwiz, "p1", rp1));
    ASSERT_EQ(CFC_OK, cfc_wizard_next(rwiz));
    ridx = 0u;
    ASSERT_EQ(CFC_OK, cfc_wizard_get_current_page(rwiz, &ridx, NULL, NULL));
    ASSERT_EQ(1u, ridx);

    /* Make rc0 INVALID ("") before reset so rc0 resetting to "init_ok" flips
     * status back to VALID even when rc1 fails with CFC_ERR_IO! */
    v.str_val = (char *)(size_t)("");
    ASSERT_EQ(CFC_OK, cfc_form_control_set_value(rc0, v));
    ASSERT_EQ(CFC_OK, cfc_form_group_get_status(rp0, &rst));
    ASSERT_EQ(CFC_FORM_INVALID, rst);

    fail_w.write_err = CFC_ERR_IO;
    ASSERT_EQ(CFC_ERR_IO, cfc_wizard_reset(rwiz));
    ASSERT_EQ(CFC_OK, cfc_wizard_get_current_page(rwiz, &ridx, NULL, NULL));
    ASSERT_EQ(0u, ridx);
    ASSERT_EQ(CFC_OK, cfc_form_array_get_status(rarr, &rst));
    ASSERT_EQ(CFC_FORM_VALID, rst);
    ASSERT_EQ(CFC_OK, cfc_form_group_get_status(rp0, &rst));
    ASSERT_EQ(CFC_FORM_VALID, rst);

    /* Also hit group_reset directly with a second failing control entry */
    fail_w.write_err = CFC_OK;
    ASSERT_EQ(CFC_OK, cfc_wizard_destroy(&rwiz));
  }

  PASS();
}

SUITE(forms_suite) {
  RUN_TEST(test_builtin_validators_email_and_pattern);
  RUN_TEST(test_form_control_cva_debounce_and_async_tickets);
  RUN_TEST(test_form_group_array_aggregation_cycles_and_wizard);
#ifndef CFC_NO_ROOM
  RUN_TEST(test_form_orm_column_and_group_validation);
#endif
#ifdef CFC_TESTING
  RUN_TEST(test_forms_oom_sweeps);
#endif
  RUN_TEST(test_forms_exhaustive_branches);
  RUN_TEST(test_forms_cleanup_and_rollback_regressions);
}

#endif /* !CFC_NO_SIGNALS */

GREATEST_MAIN_DEFS();

int main(int argc, char **argv) {
  GREATEST_MAIN_BEGIN();
  RUN_SUITE(forms_suite);
  GREATEST_MAIN_END();
}
