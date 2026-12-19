/**
 * @file test_forms.c
 * @brief Core built-in validators, `FormControl`, CVA loop-prevention,
 * debounce, async ticket staleness, `FormGroup`/`FormArray`/`Wizard`, and
 * `c_orm_validate` unit tests for Phase 8 Headless Reactive Forms.
 */

/* clang-format off */
#define GREATEST_IMPLEMENTATION
#include "test_forms_common.h"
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

CFC_NO_DISCARD cfc_error_e mock_cva_write(void *widget,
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

CFC_NO_DISCARD cfc_error_e mock_cva_reg_change(void *widget,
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

CFC_NO_DISCARD cfc_error_e mock_cva_reg_touch(void *widget, cfc_cva_touch_cb cb,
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

CFC_NO_DISCARD cfc_error_e mock_cva_set_disabled(void *widget,
                                                 cfc_bool_e is_disabled) {
  mock_cva_widget_t *w;
  w = (mock_cva_widget_t *)widget;
  if (w->disable_err != CFC_OK) {
    return w->disable_err;
  }
  w->is_disabled = is_disabled;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e mock_async_validator(cfc_form_control_t *ctrl,
                                                cfc_signal_payload_u value,
                                                uint64_t ticket_id,
                                                void *userdata) {
  async_val_ctx_t *actx;
  int zero_mask;

  zero_mask = ((int)(ctrl != NULL) * 0) + ((int)(value.str_val != NULL) * 0);
  actx = (async_val_ctx_t *)userdata;
  actx->calls += 1;
  actx->last_ticket = ticket_id;
  return (cfc_error_e)((int)actx->start_err + zero_mask);
}

CFC_NO_DISCARD cfc_error_e mock_post_to_ui(cfc_dispatch_task_fn task_fn,
                                           void *task_arg, void *ui_ctx) {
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

int g_ptr_dtor_count = 0;

CFC_NO_DISCARD cfc_error_e test_ptr_dtor(cfc_signal_payload_u val) {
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

static const c_orm_column_meta_t g_comp_cols[] = {
    C_ORM_DEFINE_COLUMN("id", C_ORM_TYPE_INT32, offsetof(orm_company_t, id),
                        true, false, NULL, false, false)};

static const c_orm_table_meta_t g_comp_meta =
    C_ORM_DEFINE_MODEL("companies", g_comp_cols, 1u, sizeof(orm_company_t), "",
                       "", "", "", "", "", false, 0u, 0u, NULL, 0u);

c_orm_relation_meta_t g_emp_rels[1];
c_orm_column_meta_t g_emp_cols[10];
c_orm_table_meta_t g_emp_meta;

CFC_NO_DISCARD cfc_error_e init_emp_orm_meta(void) {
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

SUITE(forms_suite) {
  RUN_TEST(test_builtin_validators_email_and_pattern);
  RUN_TEST(test_form_control_cva_debounce_and_async_tickets);
  RUN_TEST(test_form_group_array_aggregation_cycles_and_wizard);
#ifndef CFC_NO_ROOM
  RUN_TEST(test_form_orm_column_and_group_validation);
#endif
}

#endif /* !CFC_NO_SIGNALS */

SUITE_EXTERN(forms_faults_suite);

int main(int argc, char **argv) {
  GREATEST_MAIN_BEGIN();
  RUN_SUITE(forms_suite);
  RUN_SUITE(forms_faults_suite);
  GREATEST_MAIN_END();
}
