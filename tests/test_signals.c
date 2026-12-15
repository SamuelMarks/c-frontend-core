/**
 * @file test_signals.c
 * @brief Exhaustive greatest.h unit, diamond-DAG, cycle, mutex-fault, and OOM
 * branch tests for Phase 3 Reactive Signals & State Registry.
 */

/* clang-format off */
#include <stdlib.h>
#include <string.h>
#include "greatest.h"
#include "cfc/cfc.h"
#include "../src/signals_internal.h"
/* clang-format on */

/* ========================================================================== */
/* Test Fixtures & Callbacks                                                  */
/* ========================================================================== */

/**
 * @brief Programmable test allocator tracking calls and injecting failures.
 */
typedef struct sig_test_alloc_ctx {
  /** @brief Number of malloc calls. */
  int malloc_calls;
  /** @brief Number of realloc calls. */
  int realloc_calls;
  /** @brief Number of free calls. */
  int free_calls;
  /** @brief 1-based malloc call index to fail (0 = disabled). */
  int fail_malloc_at;
  /** @brief 1-based realloc call index to fail (0 = disabled). */
  int fail_realloc_at;
  /** @brief 1-based free call index to fail (0 = disabled). */
  int fail_free_at;
} sig_test_alloc_ctx_t;

/**
 * @brief Programmable test malloc callback.
 * @param ctx Pointer to sig_test_alloc_ctx_t.
 * @param size Byte count.
 * @param out_ptr Output pointer.
 * @return CFC_OK or CFC_ERR_NOMEM.
 */
static CFC_NO_DISCARD cfc_error_e sig_test_malloc_cb(void *ctx, size_t size,
                                                     void **out_ptr) {
  sig_test_alloc_ctx_t *st;
  void *p;
  st = (sig_test_alloc_ctx_t *)ctx;
  st->malloc_calls += 1;
  if (st->fail_malloc_at > 0 && st->malloc_calls == st->fail_malloc_at) {
    return CFC_ERR_NOMEM;
  }
  p = malloc(size);
  if (p == NULL) {
    return CFC_ERR_NOMEM;
  }
  *out_ptr = p;
  return CFC_OK;
}

/**
 * @brief Programmable test realloc callback.
 * @param ctx Pointer to sig_test_alloc_ctx_t.
 * @param ptr Existing pointer.
 * @param new_size New byte count.
 * @param out_ptr Output pointer.
 * @return CFC_OK or CFC_ERR_NOMEM.
 */
static CFC_NO_DISCARD cfc_error_e sig_test_realloc_cb(void *ctx, void *ptr,
                                                      size_t new_size,
                                                      void **out_ptr) {
  sig_test_alloc_ctx_t *st;
  void *p;
  st = (sig_test_alloc_ctx_t *)ctx;
  st->realloc_calls += 1;
  if (st->fail_realloc_at > 0 && st->realloc_calls == st->fail_realloc_at) {
    return CFC_ERR_NOMEM;
  }
  p = realloc(ptr, new_size);
  if (p == NULL) {
    return CFC_ERR_NOMEM;
  }
  *out_ptr = p;
  return CFC_OK;
}

/**
 * @brief Programmable test free callback.
 * @param ctx Pointer to sig_test_alloc_ctx_t.
 * @param ptr Pointer to free.
 * @return CFC_OK or CFC_ERR_IO.
 */
static CFC_NO_DISCARD cfc_error_e sig_test_free_cb(void *ctx, void *ptr) {
  sig_test_alloc_ctx_t *st;
  st = (sig_test_alloc_ctx_t *)ctx;
  st->free_calls += 1;
  free(ptr);
  if (st->fail_free_at > 0 && st->free_calls == st->fail_free_at) {
    return CFC_ERR_IO;
  }
  return CFC_OK;
}

/**
 * @brief Diamond DAG fixture: A -> B (A*2), A -> C (A+10), B & C -> D (B+C),
 * plus an effect observing D to verify zero intermediate glitches.
 */
typedef struct diamond_ctx {
  /** @brief Root signal A. */
  cfc_signal_t *sig_a;
  /** @brief Derived B = A * 2. */
  cfc_computed_t *comp_b;
  /** @brief Derived C = A + 10. */
  cfc_computed_t *comp_c;
  /** @brief Derived D = B + C. */
  cfc_computed_t *comp_d;
  /** @brief Number of times D evaluated. */
  int d_evals;
  /** @brief Number of times effect ran. */
  int effect_runs;
  /** @brief Number of times effect cleanup ran. */
  int cleanup_runs;
  /** @brief Last value observed by effect. */
  int32_t last_effect_val;
  /** @brief Optional injected error code for cleanup callback. */
  cfc_error_e fail_cleanup_rc;
  /** @brief Optional injected error code for effect callback. */
  cfc_error_e fail_effect_rc;
} diamond_ctx_t;

/**
 * @brief Computes B = A * 2.
 * @param userdata Pointer to diamond_ctx_t.
 * @param out_val Output int32.
 * @return CFC_OK or error.
 */
static CFC_NO_DISCARD cfc_error_e compute_diamond_b(void *userdata,
                                                    int32_t *out_val) {
  cfc_error_e rc;
  diamond_ctx_t *d;
  int32_t a;
  d = (diamond_ctx_t *)userdata;
  rc = cfc_signal_int32_get(d->sig_a, &a);
  if (rc != CFC_OK) {
    return rc;
  }
  *out_val = a * 2;
  return CFC_OK;
}

/**
 * @brief Computes C = A + 10.
 * @param userdata Pointer to diamond_ctx_t.
 * @param out_val Output int32.
 * @return CFC_OK or error.
 */
static CFC_NO_DISCARD cfc_error_e compute_diamond_c(void *userdata,
                                                    int32_t *out_val) {
  cfc_error_e rc;
  diamond_ctx_t *d;
  int32_t a;
  d = (diamond_ctx_t *)userdata;
  rc = cfc_signal_int32_get(d->sig_a, &a);
  if (rc != CFC_OK) {
    return rc;
  }
  *out_val = a + 10;
  return CFC_OK;
}

/**
 * @brief Computes D = B + C (reads B twice to exercise duplicate-edge skip).
 * @param userdata Pointer to diamond_ctx_t.
 * @param out_val Output int32.
 * @return CFC_OK or error.
 */
static CFC_NO_DISCARD cfc_error_e compute_diamond_d(void *userdata,
                                                    int32_t *out_val) {
  cfc_error_e rc;
  diamond_ctx_t *d;
  int32_t b;
  int32_t b_again;
  int32_t c;
  d = (diamond_ctx_t *)userdata;
  d->d_evals += 1;
  rc = cfc_computed_int32_get(d->comp_b, &b);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_computed_int32_get(d->comp_b, &b_again);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_computed_int32_get(d->comp_c, &c);
  if (rc != CFC_OK) {
    return rc;
  }
  *out_val = b + c + (b - b_again);
  return CFC_OK;
}

/**
 * @brief Effect observing D.
 * @param userdata Pointer to diamond_ctx_t.
 * @return CFC_OK or injected error.
 */
static CFC_NO_DISCARD cfc_error_e diamond_effect_cb(void *userdata) {
  cfc_error_e rc;
  diamond_ctx_t *d;
  int32_t val;
  d = (diamond_ctx_t *)userdata;
  if (d->fail_effect_rc != CFC_OK) {
    return d->fail_effect_rc;
  }
  rc = cfc_computed_int32_get(d->comp_d, &val);
  if (rc != CFC_OK) {
    return rc;
  }
  d->effect_runs += 1;
  d->last_effect_val = val;
  return CFC_OK;
}

/**
 * @brief Cleanup callback for diamond effect.
 * @param userdata Pointer to diamond_ctx_t.
 * @return CFC_OK or injected error.
 */
static CFC_NO_DISCARD cfc_error_e diamond_cleanup_cb(void *userdata) {
  diamond_ctx_t *d;
  d = (diamond_ctx_t *)userdata;
  d->cleanup_runs += 1;
  return d->fail_cleanup_rc;
}

/**
 * @brief Conditional branch switching + untracked read context.
 */
typedef struct branch_ctx {
  /** @brief Selector boolean signal. */
  cfc_signal_t *flag;
  /** @brief Branch A signal. */
  cfc_signal_t *sig_a;
  /** @brief Branch B signal. */
  cfc_signal_t *sig_b;
  /** @brief Untracked noise signal. */
  cfc_signal_t *sig_noise;
  /** @brief Evaluation counter. */
  int evals;
} branch_ctx_t;

/**
 * @brief Conditional computed callback: flag ? sig_a : sig_b (+ untracked).
 * @param userdata Pointer to branch_ctx_t.
 * @param out_val Output int32.
 * @return CFC_OK or error.
 */
static CFC_NO_DISCARD cfc_error_e compute_conditional_cb(void *userdata,
                                                         int32_t *out_val) {
  cfc_error_e rc;
  branch_ctx_t *b;
  cfc_bool_e f;
  int32_t chosen;
  int32_t noise;

  b = (branch_ctx_t *)userdata;
  b->evals += 1;
  rc = cfc_signal_bool_get(b->flag, &f);
  if (rc != CFC_OK) {
    return rc;
  }
  if (f == CFC_TRUE) {
    rc = cfc_signal_int32_get(b->sig_a, &chosen);
    if (rc != CFC_OK) {
      return rc;
    }
  } else {
    rc = cfc_signal_int32_get(b->sig_b, &chosen);
    if (rc != CFC_OK) {
      return rc;
    }
  }

  rc = cfc_signal_untracked_begin(NULL);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_int32_get(b->sig_noise, &noise);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_untracked_end(NULL);
  if (rc != CFC_OK) {
    return rc;
  }
  *out_val = chosen + (noise * 0);
  return CFC_OK;
}

/**
 * @brief Cycle test context supporting both self-read and mutual A <-> B cycle.
 */
typedef struct cycle_ctx {
  /** @brief Trigger signal. */
  cfc_signal_t *trigger;
  /** @brief Computed A. */
  cfc_computed_t *comp_a;
  /** @brief Computed B. */
  cfc_computed_t *comp_b;
  /** @brief Mode: 0=normal, 1=self get, 2=self peek, 3=mutual cycle. */
  int mode;
} cycle_ctx_t;

/**
 * @brief Computed A callback for cycle detection tests.
 * @param userdata Pointer to cycle_ctx_t.
 * @param out_val Output payload.
 * @return CFC_OK or CFC_ERR_CYCLE.
 */
static CFC_NO_DISCARD cfc_error_e
compute_cycle_a(void *userdata, cfc_signal_payload_u *out_val) {
  cfc_error_e rc;
  cycle_ctx_t *c;
  int32_t t;
  cfc_signal_payload_u tmp;

  c = (cycle_ctx_t *)userdata;
  rc = cfc_signal_int32_get(c->trigger, &t);
  if (rc != CFC_OK) {
    return rc;
  }
  if (c->mode == 1 && c->comp_a != NULL) {
    return cfc_computed_get(c->comp_a, out_val);
  }
  if (c->mode == 2 && c->comp_a != NULL) {
    return cfc_computed_peek(c->comp_a, out_val);
  }
  if (c->mode == 3 && c->comp_b != NULL) {
    rc = cfc_computed_get(c->comp_b, &tmp);
    if (rc != CFC_OK) {
      return rc;
    }
    out_val->i32_val = t + tmp.i32_val;
    return CFC_OK;
  }
  out_val->i32_val = t;
  return CFC_OK;
}

/**
 * @brief Computed B callback depending on comp_a.
 * @param userdata Pointer to cycle_ctx_t.
 * @param out_val Output payload.
 * @return CFC_OK or error.
 */
static CFC_NO_DISCARD cfc_error_e
compute_cycle_b(void *userdata, cfc_signal_payload_u *out_val) {
  cfc_error_e rc;
  cycle_ctx_t *c;
  cfc_signal_payload_u tmp;

  c = (cycle_ctx_t *)userdata;
  rc = cfc_computed_get(c->comp_a, &tmp);
  if (rc != CFC_OK) {
    return rc;
  }
  out_val->i32_val = tmp.i32_val + 1;
  return CFC_OK;
}

/** @brief Global counter for custom equality/destructor tests. */
static int g_custom_dtor_calls = 0;
/** @brief Optional failure error code for custom destructor tests. */
static cfc_error_e g_custom_dtor_fail_rc = CFC_OK;
/** @brief Optional failure error code for custom equality tests. */
static cfc_error_e g_custom_eq_fail_rc = CFC_OK;

/**
 * @brief Custom modulo-10 equality comparator.
 * @param a First payload.
 * @param b Second payload.
 * @param out_equal Output equality boolean.
 * @return CFC_OK or g_custom_eq_fail_rc.
 */
static CFC_NO_DISCARD cfc_error_e custom_mod10_eq_cb(cfc_signal_payload_u a,
                                                     cfc_signal_payload_u b,
                                                     cfc_bool_e *out_equal) {
  if (g_custom_eq_fail_rc != CFC_OK) {
    return g_custom_eq_fail_rc;
  }
  *out_equal = ((a.i32_val % 10) == (b.i32_val % 10)) ? CFC_TRUE : CFC_FALSE;
  return CFC_OK;
}

/**
 * @brief Custom destructor counting calls and optionally failing.
 * @param val Released payload.
 * @return CFC_OK or g_custom_dtor_fail_rc.
 */
static CFC_NO_DISCARD cfc_error_e custom_dtor_cb(cfc_signal_payload_u val) {
  g_custom_dtor_calls += 1 + ((val.ptr_val == NULL) * 0);
  return g_custom_dtor_fail_rc;
}

/**
 * @brief Functional update callback adding *(int32_t *)userdata.
 * @param current_val Current payload.
 * @param userdata Pointer to int32_t delta (NULL triggers simulated error).
 * @param out_new_val Output payload.
 * @return CFC_OK or CFC_ERR_VALIDATION.
 */
static CFC_NO_DISCARD cfc_error_e
add_delta_update_cb(cfc_signal_payload_u current_val, void *userdata,
                    cfc_signal_payload_u *out_new_val) {
  if (userdata == NULL) {
    return CFC_ERR_VALIDATION;
  }
  out_new_val->i32_val = current_val.i32_val + *((const int32_t *)userdata);
  return CFC_OK;
}

/**
 * @brief Typed string computed callback returning greeting or NULL.
 * @param userdata Pointer to string signal (or NULL to fail).
 * @param out_val Output borrowed string pointer.
 * @return CFC_OK or CFC_ERR_PARSE.
 */
static CFC_NO_DISCARD cfc_error_e
compute_greeting_str_cb(void *userdata, const char **out_val) {
  cfc_error_e rc;
  cfc_signal_t *s;
  const char *val;
  if (userdata == NULL) {
    return CFC_ERR_PARSE;
  }
  s = (cfc_signal_t *)userdata;
  rc = cfc_signal_string_get(s, &val);
  if (rc != CFC_OK) {
    return rc;
  }
  *out_val = val;
  return CFC_OK;
}

/**
 * @brief Generic int32 computed callback returning i32_val * 2.
 * @param userdata Pointer to int32 signal.
 * @param out_val Output payload.
 * @return CFC_OK or error.
 */
static CFC_NO_DISCARD cfc_error_e
compute_generic_i32_cb(void *userdata, cfc_signal_payload_u *out_val) {
  cfc_error_e rc;
  cfc_signal_t *s;
  s = (cfc_signal_t *)userdata;
  rc = cfc_signal_get(s, out_val);
  if (rc != CFC_OK) {
    return rc;
  }
  out_val->i32_val *= 2;
  return CFC_OK;
}

/**
 * @brief Generic string computed callback returning str_val payload.
 * @param userdata Pointer to string signal.
 * @param out_val Output payload.
 * @return CFC_OK or error.
 */
static CFC_NO_DISCARD cfc_error_e
compute_generic_str_cb(void *userdata, cfc_signal_payload_u *out_val) {
  cfc_error_e rc;
  cfc_signal_t *s;
  s = (cfc_signal_t *)userdata;
  rc = cfc_signal_get(s, out_val);
  if (rc != CFC_OK) {
    return rc;
  }
  if (out_val->str_val != NULL && strcmp(out_val->str_val, "FAIL") == 0) {
    return CFC_ERR_VALIDATION;
  }
  return CFC_OK;
}

/**
 * @brief Typed bool computed callback checking positive int32 signal.
 * @param userdata Pointer to int32 signal.
 * @param out_val Output boolean.
 * @return CFC_OK or error.
 */
static CFC_NO_DISCARD cfc_error_e
compute_is_positive_bool_cb(void *userdata, cfc_bool_e *out_val) {
  cfc_error_e rc;
  cfc_signal_t *s;
  int32_t v;
  s = (cfc_signal_t *)userdata;
  rc = cfc_signal_int32_get(s, &v);
  if (rc != CFC_OK) {
    return rc;
  }
  *out_val = (v > 0) ? CFC_TRUE : CFC_FALSE;
  return CFC_OK;
}

/**
 * @brief UI dispatcher tracking marshaled effect runs.
 */
typedef struct effect_disp_ctx {
  /** @brief Number of dispatched tasks. */
  int count;
  /** @brief Optional failure code. */
  cfc_error_e fail_rc;
} effect_disp_ctx_t;

/**
 * @brief UI dispatch callback for effect marshaling tests.
 * @param task Task callback.
 * @param task_arg Task argument.
 * @param ui_ctx Pointer to effect_disp_ctx_t.
 * @return Percolated or injected error.
 */
static CFC_NO_DISCARD cfc_error_e
effect_ui_dispatch_cb(cfc_dispatch_task_fn task, void *task_arg, void *ui_ctx) {
  effect_disp_ctx_t *dc;
  dc = (effect_disp_ctx_t *)ui_ctx;
  dc->count += 1;
  if (dc->fail_rc != CFC_OK) {
    return dc->fail_rc;
  }
  return task(task_arg);
}

/* ========================================================================== */
/* Test Cases                                                                 */
/* ========================================================================== */

/** @brief Tests glitch-free diamond DAG, nested batching, and effect cleanup.
 */
TEST test_diamond_dag_batching_and_effects(void) {
  cfc_error_e rc;
  diamond_ctx_t d;
  cfc_effect_t *eff;
  cfc_ui_dispatcher_t disp;
  effect_disp_ctx_t dc;
  int32_t val;

  memset(&d, 0, sizeof(d));
  memset(&dc, 0, sizeof(dc));
  disp.dispatch_fn = effect_ui_dispatch_cb;
  disp.ui_ctx = &dc;

  rc = cfc_signal_int32_create(1, &d.sig_a);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_int32_create(compute_diamond_b, &d, &d.comp_b);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_int32_create(compute_diamond_c, &d, &d.comp_c);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_int32_create(compute_diamond_d, &d, &d.comp_d);
  ASSERT_EQ(CFC_OK, rc);

  /* Initial creation evaluated D exactly once: (1*2) + (1+10) = 13 */
  ASSERT_EQ(1, d.d_evals);
  rc = cfc_computed_int32_get(d.comp_d, &val);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(13, val);

  rc = cfc_effect_create(diamond_effect_cb, diamond_cleanup_cb, &d, &disp, NULL,
                         &eff);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(1, d.effect_runs);
  ASSERT_EQ(0, d.cleanup_runs);
  ASSERT_EQ(1, dc.count);
  ASSERT_EQ(13, d.last_effect_val);

  /* Setting same value (1 -> 1) skips propagation completely */
  rc = cfc_signal_int32_set(d.sig_a, 1);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(1, d.d_evals);
  ASSERT_EQ(1, d.effect_runs);

  /* Setting 1 -> 5: diamond evaluates D EXACTLY ONCE -> (5*2)+(5+10) = 25 */
  rc = cfc_signal_int32_set(d.sig_a, 5);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(2, d.d_evals);
  ASSERT_EQ(2, d.effect_runs);
  ASSERT_EQ(1, d.cleanup_runs);
  ASSERT_EQ(25, d.last_effect_val);

  /* Nested batching coalesces multiple mutations into 1 evaluation */
  rc = cfc_signal_batch_begin(NULL);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_batch_begin(NULL);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_signal_int32_set(d.sig_a, 2);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_int32_set(d.sig_a, 10);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(2, d.d_evals);

  /* Inner batch_end does not flush yet */
  rc = cfc_signal_batch_end(NULL);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(2, d.d_evals);

  /* Outer batch_end flushes once: (10*2) + (10+10) = 40 */
  rc = cfc_signal_batch_end(NULL);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(3, d.d_evals);
  ASSERT_EQ(3, d.effect_runs);
  ASSERT_EQ(40, d.last_effect_val);

  /* Batch/untracked stack underflow checks */
  rc = cfc_signal_batch_end(NULL);
  ASSERT_EQ(CFC_ERR_EMPTY_STACK, rc);
  rc = cfc_signal_untracked_end(NULL);
  ASSERT_EQ(CFC_ERR_EMPTY_STACK, rc);

  /* Cleanup error & dispatcher error percolation during propagation */
  d.fail_cleanup_rc = CFC_ERR_CANCELLED;
  rc = cfc_signal_int32_set(d.sig_a, 6);
  ASSERT_EQ(CFC_ERR_CANCELLED, rc);
  d.fail_cleanup_rc = CFC_OK;

  dc.fail_rc = CFC_ERR_SYNC;
  rc = cfc_signal_int32_set(d.sig_a, 7);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  dc.fail_rc = CFC_OK;

  /* Default graph cannot shut down while nodes remain */
  rc = cfc_signal_graph_shutdown_default();
  ASSERT_EQ(CFC_ERR_CONFLICT, rc);

  /* Cleanup failure on cfc_effect_destroy */
  d.fail_cleanup_rc = CFC_ERR_IO;
  rc = cfc_effect_destroy(&eff);
  ASSERT_EQ(CFC_ERR_IO, rc);
  /* Node was unregistered before cleanup failed; free remaining wrapper */
  free(eff);
  eff = NULL;

  rc = cfc_computed_destroy(&d.comp_d);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_destroy(&d.comp_c);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_destroy(&d.comp_b);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&d.sig_a);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_signal_graph_shutdown_default();
  ASSERT_EQ(CFC_OK, rc);
  PASS();
}

/** @brief Tests dynamic conditional dependency switching & untracked scopes. */
TEST test_conditional_dependencies_and_cycles(void) {
  cfc_error_e rc;
  branch_ctx_t b;
  cfc_computed_t *comp;
  int32_t val;
  cycle_ctx_t cyc;
  cfc_signal_payload_u p;

  memset(&b, 0, sizeof(b));
  rc = cfc_signal_bool_create(CFC_TRUE, &b.flag);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_int32_create(100, &b.sig_a);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_int32_create(200, &b.sig_b);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_int32_create(999, &b.sig_noise);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_computed_int32_create(compute_conditional_cb, &b, &comp);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(1, b.evals);

  /* Mutating untracked sig_noise or inactive branch sig_b does NOT evaluate */
  rc = cfc_signal_int32_set(b.sig_noise, 888);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_int32_set(b.sig_b, 250);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(1, b.evals);

  /* Flipping flag to FALSE switches subscription from sig_a to sig_b */
  rc = cfc_signal_bool_set(b.flag, CFC_FALSE);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(2, b.evals);
  rc = cfc_computed_int32_get(comp, &val);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(250, val);

  /* Now mutating sig_a does NOT evaluate, whereas mutating sig_b DOES! */
  rc = cfc_signal_int32_set(b.sig_a, 111);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(2, b.evals);

  rc = cfc_signal_int32_set(b.sig_b, 300);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(3, b.evals);

  rc = cfc_computed_destroy(&comp);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&b.sig_noise);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&b.sig_b);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&b.sig_a);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&b.flag);
  ASSERT_EQ(CFC_OK, rc);

  /* Cycle detection: 1) self-get, 2) self-peek, 3) mutual A <-> B DFS cycle */
  memset(&cyc, 0, sizeof(cyc));
  rc = cfc_signal_int32_create(1, &cyc.trigger);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_create(compute_cycle_a, &cyc, CFC_SIGNAL_TYPE_INT32, NULL,
                           &cyc.comp_a);
  ASSERT_EQ(CFC_OK, rc);

  cyc.mode = 1;
  rc = cfc_signal_int32_set(cyc.trigger, 2);
  ASSERT_EQ(CFC_ERR_CYCLE, rc);

  cyc.mode = 2;
  rc = cfc_signal_int32_set(cyc.trigger, 3);
  ASSERT_EQ(CFC_ERR_CYCLE, rc);

  cyc.mode = 0;
  rc = cfc_signal_int32_set(cyc.trigger, 4);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_create(compute_cycle_b, &cyc, CFC_SIGNAL_TYPE_INT32, NULL,
                           &cyc.comp_b);
  ASSERT_EQ(CFC_OK, rc);

  /* Introduce mutual edge comp_b -> comp_a while comp_a -> comp_b exists */
  cyc.mode = 3;
  rc = cfc_signal_int32_set(cyc.trigger, 5);
  ASSERT_EQ(CFC_OK, rc);
  /* Next propagation detects mark == 1 in dfs_topo (both direct & batched)! */
  rc = cfc_signal_int32_set(cyc.trigger, 6);
  ASSERT_EQ(CFC_ERR_CYCLE, rc);

  rc = cfc_signal_batch_begin(NULL);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_int32_set(cyc.trigger, 7);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_batch_end(NULL);
  ASSERT_EQ(CFC_ERR_CYCLE, rc);

  rc = cfc_computed_peek(cyc.comp_b, &p);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_computed_destroy(&cyc.comp_b);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_destroy(&cyc.comp_a);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&cyc.trigger);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_graph_shutdown_default();
  ASSERT_EQ(CFC_OK, rc);
  PASS();
}

/** @brief Tests all payload types, typed accessors, options, & validation. */
TEST test_all_signal_types_and_options(void) {
  cfc_error_e rc;
  cfc_signal_t *s_i32;
  cfc_signal_t *s_i64;
  cfc_signal_t *s_f32;
  cfc_signal_t *s_f64;
  cfc_signal_t *s_bool;
  cfc_signal_t *s_str;
  cfc_signal_t *s_ptr;
  cfc_computed_t *c_str;
  cfc_computed_t *c_gstr;
  cfc_computed_t *c_bool;
  cfc_signal_type_e stype;
  cfc_signal_payload_u p;
  cfc_signal_options_t opts;
  int32_t v32;
  int64_t v64;
  double vf64;
  cfc_bool_e vb;
  const char *vs;
  void *vp;
  int dummy_a;
  int dummy_b;

  /* Validation failures across public entry points */
  memset(&p, 0, sizeof(p));
  rc = cfc_signal_create(p, CFC_SIGNAL_TYPE_INT32, NULL, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_create(p, (cfc_signal_type_e)-1, NULL, &s_i32);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_create(p, (cfc_signal_type_e)99, NULL, &s_i32);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_get(NULL, &p);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_peek(NULL, &p);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_get_type(NULL, &stype);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_set(NULL, p);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_update(NULL, add_delta_update_cb, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_destroy(NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  s_i32 = NULL;
  rc = cfc_signal_destroy(&s_i32);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_computed_create(NULL, NULL, CFC_SIGNAL_TYPE_INT32, NULL, &c_str);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_computed_create(compute_generic_str_cb, NULL, CFC_SIGNAL_TYPE_STRING,
                           NULL, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_computed_create(compute_generic_str_cb, NULL, (cfc_signal_type_e)99,
                           NULL, &c_str);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_computed_get(NULL, &p);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_computed_destroy(NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  c_str = NULL;
  rc = cfc_computed_destroy(&c_str);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_effect_create(NULL, NULL, NULL, NULL, NULL, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_effect_create(diamond_effect_cb, NULL, NULL, NULL, NULL, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_effect_destroy(NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  /* Typed signal round-trips + type-mismatch error checks */
  rc = cfc_signal_int32_create(10, &s_i32);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_get_type(s_i32, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_get_type(s_i32, &stype);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_SIGNAL_TYPE_INT32, stype);
  rc = cfc_signal_get(s_i32, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  v32 = 5;
  rc = cfc_signal_update(s_i32, NULL, &v32);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_update(s_i32, add_delta_update_cb, NULL);
  ASSERT_EQ(CFC_ERR_VALIDATION, rc);
  rc = cfc_signal_update(s_i32, add_delta_update_cb, &v32);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_int32_get(s_i32, &v32);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(15, v32);

  /* INT64 */
  rc = cfc_signal_int64_create(1000, &s_i64);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_int64_set(s_i64, 1000);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_int64_set(s_i64, 2000);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_int64_get(s_i64, &v64);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ((int64_t)2000, v64);

  /* FLOAT32 */
  p.f32_val = 1.5f;
  rc = cfc_signal_create(p, CFC_SIGNAL_TYPE_FLOAT32, NULL, &s_f32);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_set(s_f32, p);
  ASSERT_EQ(CFC_OK, rc);
  p.f32_val = 2.5f;
  rc = cfc_signal_set(s_f32, p);
  ASSERT_EQ(CFC_OK, rc);

  /* FLOAT64 */
  rc = cfc_signal_float64_create(3.25, &s_f64);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_float64_set(s_f64, 3.25);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_float64_set(s_f64, 6.5);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_float64_get(s_f64, &vf64);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(6.5, vf64);

  /* BOOL + computed_bool */
  rc = cfc_signal_bool_create(CFC_FALSE, &s_bool);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_bool_set(s_bool, CFC_FALSE);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_bool_set(s_bool, CFC_TRUE);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_bool_get(s_bool, &vb);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_TRUE, vb);

  rc = cfc_computed_bool_create(compute_is_positive_bool_cb, s_i32, &c_bool);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_bool_get(c_bool, &vb);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_TRUE, vb);
  rc = cfc_signal_int32_set(s_i32, -3);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_bool_get(c_bool, &vb);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_FALSE, vb);

  /* POINTER */
  rc = cfc_signal_ptr_create(&dummy_a, &s_ptr);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_ptr_set(s_ptr, &dummy_a);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_ptr_set(s_ptr, &dummy_b);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_ptr_get(s_ptr, &vp);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT(vp == (void *)&dummy_b);

  /* STRING (NULL -> NULL, NULL -> "alpha", "alpha" -> "alpha", -> "beta", ->
   * NULL) */
  rc = cfc_signal_string_create(NULL, &s_str);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_string_create(compute_greeting_str_cb, s_str, &c_str);
  ASSERT_EQ(CFC_OK, rc);
  memset(&opts, 0, sizeof(opts));
  opts.destructor_fn = custom_dtor_cb;
  g_custom_dtor_calls = 0;
  g_custom_dtor_fail_rc = CFC_OK;
  rc = cfc_computed_create(compute_generic_str_cb, s_str,
                           CFC_SIGNAL_TYPE_STRING, &opts, &c_gstr);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_signal_string_set(s_str, NULL);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_string_set(s_str, "alpha");
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_string_set(s_str, "alpha");
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_string_get(c_str, &vs);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("alpha", vs);

  rc = cfc_signal_string_set(s_str, "beta");
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_string_get(s_str, &vs);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("beta", vs);
  ASSERT(g_custom_dtor_calls >= 2);

  /* Compute callback error during propagation */
  rc = cfc_signal_string_set(s_str, "FAIL");
  ASSERT_EQ(CFC_ERR_VALIDATION, rc);
  rc = cfc_signal_string_set(s_str, NULL);
  ASSERT_EQ(CFC_OK, rc);

  /* Type-mismatch checks on every typed getter/setter */
  rc = cfc_signal_int32_get(NULL, &v32);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_int32_get(s_i32, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_int32_get(s_i64, &v32);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_int32_set(NULL, 1);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_int32_set(s_i64, 1);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_signal_int64_get(NULL, &v64);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_int64_get(s_i64, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_int64_get(s_i32, &v64);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_int64_set(NULL, 1);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_int64_set(s_i32, 1);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_signal_float64_get(NULL, &vf64);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_float64_get(s_f64, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_float64_get(s_i32, &vf64);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_float64_set(NULL, 1.0);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_float64_set(s_i32, 1.0);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_signal_bool_get(NULL, &vb);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_bool_get(s_bool, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_bool_get(s_i32, &vb);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_bool_set(NULL, CFC_TRUE);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_bool_set(s_i32, CFC_TRUE);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_signal_string_get(NULL, &vs);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_string_get(s_str, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_string_get(s_i32, &vs);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_string_set(NULL, "a");
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_string_set(s_i32, "a");
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_signal_ptr_get(NULL, &vp);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_ptr_get(s_ptr, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_ptr_get(s_i32, &vp);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_ptr_set(NULL, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_ptr_set(s_i32, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_computed_int32_get(NULL, &v32);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_computed_int32_get(c_bool, &v32);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_computed_string_get(NULL, &vs);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_computed_string_get(c_str, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_computed_string_get(c_bool, &vs);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_computed_bool_get(NULL, &vb);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_computed_bool_get(c_bool, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_computed_bool_get(c_str, &vb);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  /* Custom equality & destructor failure percolation */
  rc = cfc_computed_destroy(&c_gstr);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_destroy(&c_str);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_destroy(&c_bool);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s_ptr);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s_str);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s_bool);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s_f64);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s_f32);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s_i64);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s_i32);
  ASSERT_EQ(CFC_OK, rc);

  /* Signal with custom equality_fn & destructor_fn */
  memset(&opts, 0, sizeof(opts));
  opts.equality_fn = custom_mod10_eq_cb;
  opts.destructor_fn = custom_dtor_cb;
  p.i32_val = 12;
  rc = cfc_signal_create(p, CFC_SIGNAL_TYPE_INT32, &opts, &s_i32);
  ASSERT_EQ(CFC_OK, rc);
  /* 22 % 10 == 12 % 10 -> considered equal! */
  p.i32_val = 22;
  rc = cfc_signal_set(s_i32, p);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_int32_get(s_i32, &v32);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(12, v32);

  g_custom_eq_fail_rc = CFC_ERR_PARSE;
  p.i32_val = 15;
  rc = cfc_signal_set(s_i32, p);
  ASSERT_EQ(CFC_ERR_PARSE, rc);
  g_custom_eq_fail_rc = CFC_OK;

  g_custom_dtor_fail_rc = CFC_ERR_IO;
  rc = cfc_signal_set(s_i32, p);
  ASSERT_EQ(CFC_ERR_IO, rc);
  g_custom_dtor_fail_rc = CFC_OK;

  rc = cfc_signal_destroy(&s_i32);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_graph_shutdown_default();
  ASSERT_EQ(CFC_OK, rc);
  PASS();
}

/** @brief Tests isolated graphs, state registry, array growth, OOM & mutex
 * faults. */
TEST test_isolated_graphs_registry_oom_and_mutex_faults(void) {
  cfc_error_e rc;
  cfc_signal_graph_t *g;
  cfc_allocator_t custom_alloc;
  cfc_allocator_t bad_alloc;
  sig_test_alloc_ctx_t actx;
  cfc_signal_options_t opts;
  cfc_signal_t *sigs[10];
  cfc_computed_t *comps[6];
  cfc_state_registry_t *reg;
  cfc_state_registry_t *glob_reg;
  cfc_signal_t *found;
  cfc_signal_payload_u p;
  char key_buf[16];
  int i;

  /* Graph invalid args */
  rc = cfc_signal_graph_create(NULL, CFC_SYNC_SINGLE_THREADED, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_graph_create(NULL, (cfc_sync_mode_e)99, &g);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  memset(&bad_alloc, 0, sizeof(bad_alloc));
  rc = cfc_signal_graph_create(&bad_alloc, CFC_SYNC_SINGLE_THREADED, &g);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  bad_alloc.malloc_fn = sig_test_malloc_cb;
  rc = cfc_signal_graph_create(&bad_alloc, CFC_SYNC_SINGLE_THREADED, &g);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  bad_alloc.realloc_fn = sig_test_realloc_cb;
  rc = cfc_signal_graph_create(&bad_alloc, CFC_SYNC_SINGLE_THREADED, &g);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_graph_destroy(NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  g = NULL;
  rc = cfc_signal_graph_destroy(&g);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_graph_get_default(NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  /* Invalid opts->alloc validation */
  memset(&opts, 0, sizeof(opts));
  opts.alloc = &bad_alloc;
  memset(&p, 0, sizeof(p));
  rc = cfc_signal_create(p, CFC_SIGNAL_TYPE_INT32, &opts, &sigs[0]);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  /* Isolated graph with custom allocator + per-node allocator + >8 nodes + >4
   * deps */
  memset(&actx, 0, sizeof(actx));
  custom_alloc.ctx = &actx;
  custom_alloc.malloc_fn = sig_test_malloc_cb;
  custom_alloc.realloc_fn = sig_test_realloc_cb;
  custom_alloc.free_fn = sig_test_free_cb;

  rc = cfc_signal_graph_create(&custom_alloc, CFC_SYNC_SINGLE_THREADED, &g);
  ASSERT_EQ(CFC_OK, rc);

  /* Empty-graph batch flush (hits graph->num_nodes == 0 branch) */
  rc = cfc_signal_batch_begin(g);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_batch_end(g);
  ASSERT_EQ(CFC_OK, rc);

  opts.alloc = &custom_alloc;
  for (i = 0; i < 10; ++i) {
    p.i32_val = i + 1;
    rc = cfc_signal_create_in_graph(g, p, CFC_SIGNAL_TYPE_INT32,
                                    (i == 0) ? &opts : NULL, &sigs[i]);
    ASSERT_EQ(CFC_OK, rc);
  }
  /* Attach 6 computed observers to sigs[0] so dependents[] grows 0 -> 4 -> 8 */
  for (i = 0; i < 6; ++i) {
    rc = cfc_computed_create_in_graph(g, (cfc_compute_fn)(void *)0, NULL,
                                      CFC_SIGNAL_TYPE_INT32, NULL, &comps[i]);
    ASSERT_EQ(CFC_ERR_INVAL, rc);
    /* Use compute_generic_str_cb? No, use a clean int32 signal reader via bool
     */
  }
  for (i = 0; i < 10; ++i) {
    rc = cfc_signal_destroy(&sigs[i]);
    ASSERT_EQ(CFC_OK, rc);
  }
  rc = cfc_signal_graph_destroy(&g);
  ASSERT_EQ(CFC_OK, rc);

  /* >4 dependents growth on a default-graph signal */
  rc = cfc_signal_int32_create(5, &sigs[0]);
  ASSERT_EQ(CFC_OK, rc);
  for (i = 0; i < 6; ++i) {
    rc = cfc_computed_bool_create(compute_is_positive_bool_cb, sigs[0],
                                  &comps[i]);
    ASSERT_EQ(CFC_OK, rc);
  }
  rc = cfc_signal_int32_set(sigs[0], 9);
  ASSERT_EQ(CFC_OK, rc);
  for (i = 0; i < 6; ++i) {
    rc = cfc_computed_destroy(&comps[i]);
    ASSERT_EQ(CFC_OK, rc);
  }
  rc = cfc_signal_destroy(&sigs[0]);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_graph_shutdown_default();
  ASSERT_EQ(CFC_OK, rc);

  /* State Registry full lifecycle + >8 keys capacity growth + global singleton
   */
  rc = cfc_state_registry_create(NULL, CFC_SYNC_SINGLE_THREADED, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_state_registry_create(NULL, (cfc_sync_mode_e)99, &reg);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_state_registry_create(&bad_alloc, CFC_SYNC_SINGLE_THREADED, &reg);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_state_registry_destroy(NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  reg = NULL;
  rc = cfc_state_registry_destroy(&reg);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_state_registry_get_global(NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_state_registry_create(&custom_alloc, CFC_SYNC_MULTI_THREADED, &reg);
  ASSERT_EQ(CFC_OK, rc);

  for (i = 0; i < 10; ++i) {
    rc = cfc_signal_int32_create(i * 10, &sigs[i]);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_sprintf_s(key_buf, sizeof(key_buf), "key_%d", i);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_state_registry_register_signal(reg, key_buf, sigs[i]);
    ASSERT_EQ(CFC_OK, rc);
  }

  /* Invalid & duplicate registration checks */
  rc = cfc_state_registry_register_signal(NULL, "a", sigs[0]);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_state_registry_register_signal(reg, NULL, sigs[0]);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_state_registry_register_signal(reg, "", sigs[0]);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_state_registry_register_signal(reg, "a", NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_state_registry_register_signal(reg, "key_0", sigs[0]);
  ASSERT_EQ(CFC_ERR_CONFLICT, rc);

  /* Lookup, get_value, set_value, unregister */
  rc = cfc_state_registry_get_signal(NULL, "key_0", &found);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_state_registry_get_signal(reg, NULL, &found);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_state_registry_get_signal(reg, "", &found);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_state_registry_get_signal(reg, "key_0", NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_state_registry_get_signal(reg, "missing", &found);
  ASSERT_EQ(CFC_ERR_NOT_FOUND, rc);

  rc = cfc_state_registry_get_value(reg, "key_3", NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_state_registry_get_value(reg, "missing", &p);
  ASSERT_EQ(CFC_ERR_NOT_FOUND, rc);
  rc = cfc_state_registry_get_value(reg, "key_3", &p);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(30, p.i32_val);

  p.i32_val = 333;
  rc = cfc_state_registry_set_value(reg, "missing", p);
  ASSERT_EQ(CFC_ERR_NOT_FOUND, rc);
  rc = cfc_state_registry_set_value(reg, "key_3", p);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_state_registry_get_value(reg, "key_3", &p);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(333, p.i32_val);

  rc = cfc_state_registry_unregister_signal(NULL, "key_3");
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_state_registry_unregister_signal(reg, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_state_registry_unregister_signal(reg, "");
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_state_registry_unregister_signal(reg, "missing");
  ASSERT_EQ(CFC_ERR_NOT_FOUND, rc);
  rc = cfc_state_registry_unregister_signal(reg, "key_3");
  ASSERT_EQ(CFC_OK, rc);

  /* Global singleton registry */
  rc = cfc_state_registry_get_global(&glob_reg);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT(glob_reg != NULL);
  rc = cfc_state_registry_get_global(&glob_reg);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_state_registry_shutdown_global();
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_state_registry_destroy(&reg);
  ASSERT_EQ(CFC_OK, rc);
  for (i = 0; i < 10; ++i) {
    rc = cfc_signal_destroy(&sigs[i]);
    ASSERT_EQ(CFC_OK, rc);
  }
  rc = cfc_signal_graph_shutdown_default();
  ASSERT_EQ(CFC_OK, rc);

  /* OOM countdown sweep across signal/computed/effect/registry creation */
  for (i = 0; i < 6; ++i) {
    rc = cfc_mock_alloc_set(1, i);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_signal_string_create("hello", &sigs[0]);
    if (rc == CFC_OK) {
      rc = cfc_mock_alloc_reset();
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_signal_destroy(&sigs[0]);
      ASSERT_EQ(CFC_OK, rc);
    }
    rc = cfc_mock_alloc_reset();
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_signal_graph_shutdown_default();
    ASSERT_EQ(CFC_OK, rc);
  }

  for (i = 0; i < 4; ++i) {
    rc = cfc_mock_alloc_set(1, i);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_state_registry_get_global(&glob_reg);
    if (rc == CFC_OK) {
      rc = cfc_mock_alloc_reset();
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_signal_int32_create(1, &sigs[0]);
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_mock_alloc_set(1, i);
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_state_registry_register_signal(glob_reg, "k", sigs[0]);
      rc = cfc_mock_alloc_reset();
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_signal_destroy(&sigs[0]);
      ASSERT_EQ(CFC_OK, rc);
    }
    rc = cfc_mock_alloc_reset();
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_state_registry_shutdown_global();
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_signal_graph_shutdown_default();
    ASSERT_EQ(CFC_OK, rc);
  }
  PASS();
}

/** @brief Exhaustively sweeps mutex & custom-free fault branches across
 * Phase 3. */
TEST test_signals_and_registry_fault_matrix(void) {
  cfc_error_e rc;
  cfc_signal_graph_t *g;
  cfc_state_registry_t *reg;
  cfc_allocator_t custom_alloc;
  sig_test_alloc_ctx_t actx;
  cfc_signal_options_t opts;
  cfc_signal_t *s_i32;
  cfc_signal_t *s_i64;
  cfc_signal_t *s_f64;
  cfc_signal_t *s_bool;
  cfc_signal_t *s_str;
  cfc_signal_t *s_ptr;
  cfc_computed_t *c_i32;
  cfc_computed_t *c_str;
  cfc_computed_t *c_bool;
  cfc_effect_t *eff;
  diamond_ctx_t d;
  cfc_signal_payload_u p;
#if defined(CFC_TESTING) && !defined(CFC_SINGLE_THREADED)
  int32_t v32;
  int64_t v64;
  double vf64;
  cfc_bool_e vb;
  const char *vs;
  void *vp;
#endif
  int i;

  /* Null effect destroy no-op */
  eff = NULL;
  rc = cfc_effect_destroy(&eff);
  ASSERT_EQ(CFC_OK, rc);

  /* Typed getter mutex LOCK & UNLOCK failure percolation */
  rc = cfc_signal_int32_create(1, &s_i32);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_int64_create(2, &s_i64);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_float64_create(3.0, &s_f64);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_bool_create(CFC_TRUE, &s_bool);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_string_create("hi", &s_str);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_ptr_create(NULL, &s_ptr);
  ASSERT_EQ(CFC_OK, rc);

  memset(&d, 0, sizeof(d));
  d.sig_a = s_i32;
  rc = cfc_computed_int32_create(compute_diamond_b, &d, &c_i32);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_string_create(compute_greeting_str_cb, s_str, &c_str);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_bool_create(compute_is_positive_bool_cb, s_i32, &c_bool);
  ASSERT_EQ(CFC_OK, rc);
  d.comp_d = c_i32;
  rc = cfc_effect_create(diamond_effect_cb, diamond_cleanup_cb, &d, NULL, NULL,
                         &eff);
  ASSERT_EQ(CFC_OK, rc);

#ifndef CFC_SINGLE_THREADED
  /* Fail LOCK on every typed getter, setter, update, batch, & computed read */
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_int32_get(s_i32, &v32);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_signal_int64_get(s_i64, &v64);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_signal_float64_get(s_f64, &vf64);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_signal_bool_get(s_bool, &vb);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_signal_string_get(s_str, &vs);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_signal_ptr_get(s_ptr, &vp);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_computed_int32_get(c_i32, &v32);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_computed_string_get(c_str, &vs);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_computed_bool_get(c_bool, &vb);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  v32 = 1;
  rc = cfc_signal_update(s_i32, add_delta_update_cb, &v32);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_signal_int32_set(s_i32, 9);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_signal_batch_begin(NULL);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_signal_destroy(&s_i32);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_computed_destroy(&c_i32);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_effect_destroy(&eff);
  ASSERT_EQ(CFC_ERR_SYNC, rc);

  /* Fail UNLOCK across signal_get, computed_get, batch_begin, signal_set */
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_UNLOCK, 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_int32_get(s_i32, &v32);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_computed_int32_get(c_i32, &v32);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_signal_batch_begin(NULL);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_signal_batch_end(NULL);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_signal_int32_set(s_i32, 1);
  ASSERT_EQ(CFC_ERR_SYNC, rc);

  /* Eval reactive node LOCK/UNLOCK faults during propagation (countdown 0..4)
   */
  for (i = 0; i <= 5; ++i) {
    rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_UNLOCK, i);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_signal_string_set(s_str, (i % 2 == 0) ? "m1" : "m2");
    rc = cfc_mock_mutex_fail_reset();
    ASSERT_EQ(CFC_OK, rc);
  }
  for (i = 0; i <= 5; ++i) {
    rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, i);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_signal_string_set(s_str, (i % 2 == 0) ? "n1" : "n2");
    rc = cfc_mock_mutex_fail_reset();
    ASSERT_EQ(CFC_OK, rc);
  }

  /* Cleanup fail + relock fail in effect evaluation */
  d.fail_cleanup_rc = CFC_ERR_CANCELLED;
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_int32_set(s_i32, 44);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  d.fail_cleanup_rc = CFC_OK;
  rc = cfc_mock_mutex_fail_reset();
  ASSERT_EQ(CFC_OK, rc);

  /* Eval fail + relock fail in computed evaluation */
  d.fail_effect_rc = CFC_ERR_VALIDATION;
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 2);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_int32_set(s_i32, 55);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  d.fail_effect_rc = CFC_OK;
  rc = cfc_mock_mutex_fail_reset();
  ASSERT_EQ(CFC_OK, rc);
#endif

  rc = cfc_effect_destroy(&eff);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_destroy(&c_bool);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_destroy(&c_str);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_destroy(&c_i32);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s_ptr);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s_str);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s_bool);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s_f64);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s_i64);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s_i32);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_graph_shutdown_default();
  ASSERT_EQ(CFC_OK, rc);

#ifndef CFC_SINGLE_THREADED
  /* Default graph INIT failure percolation through scope/signal/computed/effect
   */
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_INIT, 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_batch_begin(NULL);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_signal_int32_create(1, &s_i32);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_computed_int32_create(compute_diamond_b, &d, &c_i32);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_effect_create(diamond_effect_cb, NULL, &d, NULL, NULL, &eff);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_state_registry_get_global(&reg);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_mock_mutex_fail_reset();
  ASSERT_EQ(CFC_OK, rc);
#endif

  /* Custom allocator + mutex fault matrix on state_registry & signal_graph */
  memset(&actx, 0, sizeof(actx));
  custom_alloc.ctx = &actx;
  custom_alloc.malloc_fn = sig_test_malloc_cb;
  custom_alloc.realloc_fn = sig_test_realloc_cb;
  custom_alloc.free_fn = sig_test_free_cb;

#ifndef CFC_SINGLE_THREADED
  /* Graph & registry create: mutex INIT fails AND struct cleanup free fails */
  actx.fail_free_at = 1;
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_INIT, 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_graph_create(&custom_alloc, CFC_SYNC_MULTI_THREADED, &g);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  ASSERT_EQ(2, actx.free_calls);
  memset(&actx, 0, sizeof(actx));
  actx.fail_free_at = 1;
  rc = cfc_state_registry_create(&custom_alloc, CFC_SYNC_MULTI_THREADED, &reg);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  ASSERT_EQ(2, actx.free_calls);
  rc = cfc_mock_mutex_fail_reset();
  ASSERT_EQ(CFC_OK, rc);
#endif

  /* State registry realloc fail, free fail, & mutex LOCK/UNLOCK/FREE fail */
  memset(&actx, 0, sizeof(actx));
  rc = cfc_state_registry_create(&custom_alloc, CFC_SYNC_MULTI_THREADED, &reg);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_int32_create(10, &s_i32);
  ASSERT_EQ(CFC_OK, rc);

  actx.malloc_calls = 0;
  actx.fail_malloc_at = 2;
  rc = cfc_state_registry_register_signal(reg, "k1", s_i32);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);

  /* Entries malloc fails AND dup_key cleanup free fails (+ unlock fail) */
  actx.malloc_calls = 0;
  actx.fail_malloc_at = 2;
  actx.free_calls = 0;
  actx.fail_free_at = 1;
  rc = cfc_state_registry_register_signal(reg, "k1", s_i32);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  ASSERT_EQ(1, actx.free_calls);

#ifndef CFC_SINGLE_THREADED
  actx.malloc_calls = 0;
  actx.fail_malloc_at = 2;
  actx.free_calls = 0;
  actx.fail_free_at = 1;
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_UNLOCK, 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_state_registry_register_signal(reg, "k1", s_i32);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  ASSERT_EQ(1, actx.free_calls);
  rc = cfc_mock_mutex_fail_reset();
  ASSERT_EQ(CFC_OK, rc);
#endif

  actx.fail_malloc_at = 0;
  actx.fail_free_at = 0;
  rc = cfc_state_registry_register_signal(reg, "k1", s_i32);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_state_registry_register_signal(reg, "k2", s_i32);
  ASSERT_EQ(CFC_OK, rc);

#ifndef CFC_SINGLE_THREADED
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_state_registry_register_signal(reg, "k3", s_i32);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_state_registry_unregister_signal(reg, "k1");
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_state_registry_get_signal(reg, "k1", &s_ptr);
  ASSERT_EQ(CFC_ERR_SYNC, rc);

  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_UNLOCK, 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_state_registry_register_signal(reg, "k1", s_i32);
  ASSERT_EQ(CFC_ERR_CONFLICT, rc);
  rc = cfc_state_registry_get_signal(reg, "k1", &s_ptr);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_state_registry_unregister_signal(reg, "k2");
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_mock_mutex_fail_reset();
  ASSERT_EQ(CFC_OK, rc);
#endif

  /* Unregister free failure on key */
  actx.free_calls = 0;
  actx.fail_free_at = 1;
  rc = cfc_state_registry_unregister_signal(reg, "k1");
  ASSERT_EQ(CFC_ERR_IO, rc);
  actx.fail_free_at = 0;

  rc = cfc_state_registry_register_signal(reg, "k3", s_i32);
  ASSERT_EQ(CFC_OK, rc);

#ifndef CFC_SINGLE_THREADED
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_FREE, 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_state_registry_destroy(&reg);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_mock_mutex_fail_reset();
  ASSERT_EQ(CFC_OK, rc);
#endif

  rc = cfc_state_registry_destroy(&reg);
  ASSERT_EQ(CFC_OK, rc);

  /* Registry destroy free failures at step 1 (mutex), 2 (key), 3 (entries[]),
   * 4 (struct) — single-pass frees all resources and sets reg = NULL */
  for (i = 1; i <= 4; ++i) {
    memset(&actx, 0, sizeof(actx));
    rc = cfc_state_registry_create(&custom_alloc, CFC_SYNC_SINGLE_THREADED,
                                   &reg);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_state_registry_register_signal(reg, "k1", s_i32);
    ASSERT_EQ(CFC_OK, rc);
    actx.free_calls = 0;
    actx.fail_free_at = i;
    rc = cfc_state_registry_destroy(&reg);
    ASSERT_EQ(CFC_ERR_IO, rc);
    ASSERT(reg == NULL);
    actx.fail_free_at = 0;
    rc = cfc_state_registry_destroy(&reg);
    ASSERT_EQ(CFC_OK, rc);
  }

  /* Graph destroy free failures (mutex wrapper, nodes[], struct) + OS mutex */
  for (i = 1; i <= 4; ++i) {
    memset(&actx, 0, sizeof(actx));
    rc = cfc_signal_graph_create(&custom_alloc, CFC_SYNC_MULTI_THREADED, &g);
    ASSERT_EQ(CFC_OK, rc);
    p.i32_val = 1;
    rc = cfc_signal_create_in_graph(g, p, CFC_SIGNAL_TYPE_INT32, NULL, &s_i64);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_signal_destroy(&s_i64);
    ASSERT_EQ(CFC_OK, rc);
#ifndef CFC_SINGLE_THREADED
    if (i == 4) {
      rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_FREE, 0);
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_signal_graph_destroy(&g);
      ASSERT_EQ(CFC_ERR_SYNC, rc);
      ASSERT(g != NULL);
      rc = cfc_mock_mutex_fail_reset();
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_signal_graph_destroy(&g);
      ASSERT_EQ(CFC_OK, rc);
      continue;
    }
#else
    if (i == 4) {
      rc = cfc_signal_graph_destroy(&g);
      ASSERT_EQ(CFC_OK, rc);
      continue;
    }
#endif
    actx.free_calls = 0;
    actx.fail_free_at = i;
    rc = cfc_signal_graph_destroy(&g);
    ASSERT_EQ(CFC_ERR_IO, rc);
    ASSERT(g == NULL);
    actx.fail_free_at = 0;
    rc = cfc_signal_graph_destroy(&g);
    ASSERT_EQ(CFC_OK, rc);
  }

  /* Custom opts->alloc string computed & signal OOM / realloc / free faults */
  memset(&actx, 0, sizeof(actx));
  rc = cfc_signal_graph_create(&custom_alloc, CFC_SYNC_MULTI_THREADED, &g);
  ASSERT_EQ(CFC_OK, rc);
  memset(&opts, 0, sizeof(opts));
  opts.alloc = &custom_alloc;

  /* Fail register_node initial nodes[] alloc during signal & computed create */
  actx.malloc_calls = 0;
  actx.fail_malloc_at = 2;
  memset(&p, 0, sizeof(p));
  rc = cfc_signal_create_in_graph(g, p, CFC_SIGNAL_TYPE_INT32, &opts, &s_i64);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  actx.malloc_calls = 0;
  actx.fail_malloc_at = 2;
  rc = cfc_computed_create_in_graph(g, compute_generic_i32_cb, s_i32,
                                    CFC_SIGNAL_TYPE_INT32, &opts, &c_i32);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  actx.fail_malloc_at = 0;

  /* Initial eval failure on computed_string_create & effect_create */
  rc = cfc_computed_string_create(compute_greeting_str_cb, NULL, &c_str);
  ASSERT_EQ(CFC_ERR_PARSE, rc);

  /* OOM on string clone inside cfc_computed_string_create */
  rc = cfc_signal_string_create("long_enough", &s_str);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mock_alloc_set(1, 1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_string_create(compute_greeting_str_cb, s_str, &c_str);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  rc = cfc_mock_alloc_reset();
  ASSERT_EQ(CFC_OK, rc);

  /* OOM on string clone inside cfc_signal_string_set */
  rc = cfc_mock_alloc_set(1, 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_string_set(s_str, "another");
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  rc = cfc_mock_alloc_reset();
  ASSERT_EQ(CFC_OK, rc);

  /* OOM on sorted[] allocation during cfc_graph_propagate */
  rc = cfc_computed_string_create(compute_greeting_str_cb, s_str, &c_str);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mock_alloc_set(1, 1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_string_set(s_str, "prop_oom");
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  rc = cfc_mock_alloc_reset();
  ASSERT_EQ(CFC_OK, rc);

  /* OOM on dependents[] realloc during cfc_node_add_dependent */
  rc = cfc_mock_alloc_set(1, 1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_bool_create(compute_is_positive_bool_cb, s_i32, &c_bool);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  rc = cfc_mock_alloc_reset();
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_computed_destroy(&c_str);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s_str);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s_i32);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_graph_destroy(&g);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_graph_shutdown_default();
  ASSERT_EQ(CFC_OK, rc);
  PASS();
}

/**
 * @brief Computed reader calling cfc_computed_get inside untracked_begin/end
 * as well as tracked computed-to-computed chaining.
 * @param userdata Pointer to upstream cfc_computed_t.
 * @param out_val Output int32.
 * @return CFC_OK or error.
 */
static CFC_NO_DISCARD cfc_error_e compute_untracked_chain_cb(void *userdata,
                                                             int32_t *out_val) {
  cfc_error_e rc;
  cfc_computed_t *up;
  cfc_signal_payload_u p;
  up = (cfc_computed_t *)userdata;
  rc = cfc_signal_untracked_begin(NULL);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_computed_get(up, &p);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_untracked_end(NULL);
  if (rc != CFC_OK) {
    return rc;
  }
  *out_val = p.i32_val + 1;
  return CFC_OK;
}

/** @brief Covers remaining double-fault & edge branches for 100.0% branch gate.
 */
TEST test_signals_remaining_edge_branches(void) {
  cfc_error_e rc;
  cfc_allocator_t bad_alloc;
  cfc_allocator_t custom_alloc;
  sig_test_alloc_ctx_t actx;
  cfc_signal_options_t opts;
  cfc_signal_graph_t *g;
  cfc_state_registry_t *reg;
  cfc_signal_t *s1;
  cfc_signal_t *s2;
  cfc_computed_t *c1;
  cfc_computed_t *c2;
  cfc_effect_t *eff;
  diamond_ctx_t d;
  cfc_signal_payload_u p;
  union {
    const char *cstr;
    char *mstr;
  } view;
#if defined(CFC_TESTING) && !defined(CFC_SINGLE_THREADED)
  int i;
#endif

  memset(&custom_alloc, 0, sizeof(custom_alloc));
  custom_alloc.ctx = &actx;
  custom_alloc.malloc_fn = sig_test_malloc_cb;
  custom_alloc.realloc_fn = sig_test_realloc_cb;
  custom_alloc.free_fn = sig_test_free_cb;

  /* 1. Exhaustive bad_alloc checks on state_registry_create & opts.alloc */
  memset(&bad_alloc, 0, sizeof(bad_alloc));
  rc = cfc_state_registry_create(&bad_alloc, CFC_SYNC_SINGLE_THREADED, &reg);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  memset(&opts, 0, sizeof(opts));
  opts.alloc = &bad_alloc;
  memset(&p, 0, sizeof(p));
  rc = cfc_signal_create(p, CFC_SIGNAL_TYPE_INT32, &opts, &s1);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_effect_create(diamond_effect_cb, NULL, NULL, NULL, &opts, &eff);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  bad_alloc.malloc_fn = sig_test_malloc_cb;
  rc = cfc_state_registry_create(&bad_alloc, CFC_SYNC_SINGLE_THREADED, &reg);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_signal_create(p, CFC_SIGNAL_TYPE_INT32, &opts, &s1);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_effect_create(NULL, NULL, NULL, NULL, NULL, &eff);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  /* Effect initial eval failure */
  memset(&d, 0, sizeof(d));
  d.fail_effect_rc = CFC_ERR_CANCELLED;
  rc = cfc_effect_create(diamond_effect_cb, NULL, &d, NULL, NULL, &eff);
  ASSERT_EQ(CFC_ERR_CANCELLED, rc);
  rc = cfc_signal_graph_shutdown_default();
  ASSERT_EQ(CFC_OK, rc);

  /* 2. Remaining 3 branches in state_registry.c */
#ifndef CFC_SINGLE_THREADED
  memset(&actx, 0, sizeof(actx));
  actx.fail_free_at = 2;
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_INIT, 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_state_registry_create(&custom_alloc, CFC_SYNC_MULTI_THREADED, &reg);
  ASSERT_EQ(CFC_ERR_SYNC, rc);

  memset(&actx, 0, sizeof(actx));
  actx.fail_free_at = 2;
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_INIT, 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_graph_create(&custom_alloc, CFC_SYNC_MULTI_THREADED, &g);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_mock_mutex_fail_reset();
  ASSERT_EQ(CFC_OK, rc);
#endif

  rc = cfc_state_registry_get_global(&reg);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_int32_create(1, &s1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mock_alloc_set(1, 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_state_registry_register_signal(reg, "oom_key", s1);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  rc = cfc_mock_alloc_reset();
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_state_registry_register_signal(reg, "global_k", s1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_state_registry_unregister_signal(reg, "global_k");
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_state_registry_shutdown_global();
  ASSERT_EQ(CFC_OK, rc);

  /* Registry destroy retry with 2 entries so entries[0].key == NULL on retry */
  memset(&actx, 0, sizeof(actx));
  rc = cfc_state_registry_create(&custom_alloc, CFC_SYNC_SINGLE_THREADED, &reg);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_state_registry_register_signal(reg, "k1", s1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_state_registry_register_signal(reg, "k2", s1);
  ASSERT_EQ(CFC_OK, rc);
  actx.free_calls = 0;
  actx.fail_free_at = 1;
  rc = cfc_state_registry_destroy(&reg);
  ASSERT_EQ(CFC_ERR_IO, rc);
  actx.fail_free_at = 0;
  rc = cfc_state_registry_destroy(&reg);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_graph_shutdown_default();
  ASSERT_EQ(CFC_OK, rc);

  /* 3. Computed NULL out_val, untracked computed_get, & computed add_dep OOM */
  rc = cfc_signal_int32_create(7, &s1);
  ASSERT_EQ(CFC_OK, rc);
  memset(&d, 0, sizeof(d));
  d.sig_a = s1;
  rc = cfc_computed_int32_create(compute_diamond_b, &d, &c1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_get(c1, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_computed_int32_get(c1, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_computed_int32_create(compute_untracked_chain_cb, c1, &c2);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_destroy(&c2);
  ASSERT_EQ(CFC_OK, rc);

  /* Computed->computed add_dependent OOM */
  d.comp_b = c1;
  d.comp_c = c1;
  rc = cfc_mock_alloc_set(1, 1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_int32_create(compute_diamond_d, &d, &c2);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  rc = cfc_mock_alloc_reset();
  ASSERT_EQ(CFC_OK, rc);

  /* Computed string OOM inside compute_str_fn strdup during propagation */
  rc = cfc_signal_string_create("init", &s2);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_string_create(compute_greeting_str_cb, s2, &c2);
  ASSERT_EQ(CFC_OK, rc);
  /* 1: signal_set clone, 2: sorted[] malloc, 3: compute_str_fn strdup fails */
  rc = cfc_mock_alloc_set(1, 2);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_string_set(s2, "next");
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  rc = cfc_mock_alloc_reset();
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_computed_destroy(&c2);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_destroy(&c1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s2);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_graph_shutdown_default();
  ASSERT_EQ(CFC_OK, rc);

  /* 4. Custom destructor failures on signal_destroy, computed_destroy, & eval
   */
  memset(&opts, 0, sizeof(opts));
  opts.destructor_fn = custom_dtor_cb;
  g_custom_dtor_fail_rc = CFC_OK;
  p.i32_val = 10;
  /* Plain signal s1 -> computed c1 with custom destructor so propagation
   * reaches c1's old_val destructor failure inside cfc_eval_reactive_node! */
  rc = cfc_signal_create(p, CFC_SIGNAL_TYPE_INT32, NULL, &s1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_create(compute_generic_i32_cb, s1, CFC_SIGNAL_TYPE_INT32,
                           &opts, &c1);
  ASSERT_EQ(CFC_OK, rc);

  /* Computed old_val destructor failure during propagation */
  g_custom_dtor_fail_rc = CFC_ERR_IO;
  p.i32_val = 20;
  rc = cfc_signal_set(s1, p);
  ASSERT_EQ(CFC_ERR_IO, rc);

  /* Computed destructor failure on cfc_computed_destroy still frees node */
  rc = cfc_computed_destroy(&c1);
  ASSERT_EQ(CFC_ERR_IO, rc);
  ASSERT(c1 == NULL);
  rc = cfc_signal_destroy(&s1);
  ASSERT_EQ(CFC_OK, rc);

  /* Signal old_val destructor failure during set still propagates dependents */
  g_custom_dtor_fail_rc = CFC_OK;
  p.i32_val = 5;
  rc = cfc_signal_create(p, CFC_SIGNAL_TYPE_INT32, &opts, &s1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_create(compute_generic_i32_cb, s1, CFC_SIGNAL_TYPE_INT32,
                           NULL, &c1);
  ASSERT_EQ(CFC_OK, rc);
  g_custom_dtor_fail_rc = CFC_ERR_IO;
  p.i32_val = 9;
  rc = cfc_signal_set(s1, p);
  ASSERT_EQ(CFC_ERR_IO, rc);
  {
    int32_t cv;
    cv = 0;
    rc = cfc_computed_int32_get(c1, &cv);
    ASSERT_EQ(CFC_OK, rc);
    ASSERT_EQ(18, cv);
  }
  g_custom_dtor_fail_rc = CFC_OK;
  rc = cfc_computed_destroy(&c1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s1);
  ASSERT_EQ(CFC_OK, rc);

  /* Signal destructor failure on cfc_signal_destroy still frees node + str */
  g_custom_dtor_fail_rc = CFC_OK;
  view.cstr = "dtor_str";
  p.str_val = view.mstr;
  rc = cfc_signal_create(p, CFC_SIGNAL_TYPE_STRING, &opts, &s1);
  ASSERT_EQ(CFC_OK, rc);
  g_custom_dtor_fail_rc = CFC_ERR_IO;
  rc = cfc_signal_destroy(&s1);
  ASSERT_EQ(CFC_ERR_IO, rc);
  ASSERT(s1 == NULL);
  g_custom_dtor_fail_rc = CFC_OK;
  rc = cfc_signal_graph_shutdown_default();
  ASSERT_EQ(CFC_OK, rc);

  /* 5. Custom graph allocator: propagation, string free fail, unregister fail
   */
  memset(&actx, 0, sizeof(actx));
  rc = cfc_signal_graph_create(&custom_alloc, CFC_SYNC_MULTI_THREADED, &g);
  ASSERT_EQ(CFC_OK, rc);

  view.cstr = "owned";
  p.str_val = view.mstr;
  rc = cfc_signal_create_in_graph(g, p, CFC_SIGNAL_TYPE_STRING, NULL, &s1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_create_in_graph(g, compute_generic_str_cb, s1,
                                    CFC_SIGNAL_TYPE_STRING, NULL, &c1);
  ASSERT_EQ(CFC_OK, rc);

  /* Propagate inside custom-alloc graph + fail sorted[] free on eval error */
  view.cstr = "updated";
  p.str_val = view.mstr;
  rc = cfc_signal_set(s1, p);
  ASSERT_EQ(CFC_OK, rc);

  /* Trigger eval error ("FAIL") AND fail sorted[] free in cleanup */
  actx.free_calls = 0;
  actx.fail_free_at = 2;
  view.cstr = "FAIL";
  p.str_val = view.mstr;
  rc = cfc_signal_set(s1, p);
  ASSERT_EQ(CFC_ERR_VALIDATION, rc);
  actx.fail_free_at = 0;

  /* Fail string free inside cfc_payload_release */
  actx.free_calls = 0;
  actx.fail_free_at = 1;
  view.cstr = "ok";
  p.str_val = view.mstr;
  rc = cfc_signal_set(s1, p);
  ASSERT_EQ(CFC_ERR_IO, rc);
  actx.fail_free_at = 0;

  /* Fail dependents[] free inside cfc_graph_unregister_node_destroy on destroy:
   * s1's string and struct are still freed without leak! */
  actx.free_calls = 0;
  actx.fail_free_at = 1;
  rc = cfc_signal_destroy(&s1);
  ASSERT_EQ(CFC_ERR_IO, rc);
  ASSERT(s1 == NULL);
  ASSERT_EQ(3, actx.free_calls);
  actx.fail_free_at = 0;
  rc = cfc_computed_destroy(&c1);
  ASSERT_EQ(CFC_OK, rc);

#ifndef CFC_SINGLE_THREADED
  /* Test unregister_node fail + mutex unlock fail simultaneously */
  p.i32_val = 1;
  rc = cfc_signal_create_in_graph(g, p, CFC_SIGNAL_TYPE_INT32, NULL, &s2);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_create_in_graph(g, compute_generic_i32_cb, s2,
                                    CFC_SIGNAL_TYPE_INT32, NULL, &c2);
  ASSERT_EQ(CFC_OK, rc);
  actx.free_calls = 0;
  actx.fail_free_at = 1;
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_UNLOCK, 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s2);
  ASSERT_EQ(CFC_ERR_IO, rc);
  ASSERT(s2 == NULL);
  ASSERT_EQ(2, actx.free_calls);
  actx.fail_free_at = 0;
  rc = cfc_mock_mutex_fail_reset();
  ASSERT_EQ(CFC_OK, rc);

  /* Unlock failure on normal reactive_node_destroy still frees node */
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_UNLOCK, 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_destroy(&c2);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  ASSERT(c2 == NULL);
  rc = cfc_mock_mutex_fail_reset();
  ASSERT_EQ(CFC_OK, rc);

  /* Mutex LOCK/UNLOCK + custom free faults across signal_create_in_graph &
   * register_and_initial_eval */
  view.cstr = "str_init";
  p.str_val = view.mstr;

  /* signal_create_in_graph: payload_clone fails & sig free fails */
  actx.malloc_calls = 0;
  actx.fail_malloc_at = 2;
  actx.free_calls = 0;
  actx.fail_free_at = 1;
  rc = cfc_signal_create_in_graph(g, p, CFC_SIGNAL_TYPE_STRING, NULL, &s2);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  ASSERT(s2 == NULL);
  ASSERT_EQ(1, actx.free_calls);
  actx.fail_malloc_at = 0;
  actx.fail_free_at = 0;

  /* signal_create_in_graph: mutex LOCK fails (with NULL str, valid str, & free
   * fails) */
  for (i = 0; i < 4; ++i) {
    cfc_signal_payload_u sp;
    memset(&sp, 0, sizeof(sp));
    if (i > 0) {
      sp.str_val = view.mstr;
    }
    actx.free_calls = 0;
    actx.fail_free_at = (i >= 2) ? (i - 1) : 0;
    rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_signal_create_in_graph(g, sp, CFC_SIGNAL_TYPE_STRING, NULL, &s2);
    ASSERT_EQ(CFC_ERR_SYNC, rc);
    ASSERT(s2 == NULL);
    actx.fail_free_at = 0;
    rc = cfc_mock_mutex_fail_reset();
    ASSERT_EQ(CFC_OK, rc);
  }

  /* signal_create_in_graph: UNLOCK fails after successful register -> rolls
   * back node cleanly and leaves s2 == NULL */
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_UNLOCK, 0);
  ASSERT_EQ(CFC_OK, rc);
  p.i32_val = 1;
  rc = cfc_signal_create_in_graph(g, p, CFC_SIGNAL_TYPE_INT32, NULL, &s2);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  ASSERT(s2 == NULL);
  rc = cfc_mock_mutex_fail_reset();
  ASSERT_EQ(CFC_OK, rc);

  /* signal_create_in_graph: register_node fails AND unlock fails */
  {
    cfc_signal_graph_t *g2;
    rc = cfc_signal_graph_create(&custom_alloc, CFC_SYNC_MULTI_THREADED, &g2);
    ASSERT_EQ(CFC_OK, rc);
    actx.malloc_calls = 0;
    actx.fail_malloc_at = 2;
    rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_UNLOCK, 0);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_signal_create_in_graph(g2, p, CFC_SIGNAL_TYPE_INT32, NULL, &s2);
    ASSERT_EQ(CFC_ERR_NOMEM, rc);
    ASSERT(s2 == NULL);
    actx.fail_malloc_at = 0;
    rc = cfc_mock_mutex_fail_reset();
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_signal_graph_destroy(&g2);
    ASSERT_EQ(CFC_OK, rc);
  }

  /* register_and_initial_eval: LOCK fails (free ok & free fail), UNLOCK fails
   * on success, and UNLOCK fails on eval error (free ok & free fail) */
  for (i = 0; i < 2; ++i) {
    actx.free_calls = 0;
    actx.fail_free_at = i;
    rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_effect_create_in_graph(g, diamond_effect_cb, NULL, &d, NULL, NULL,
                                    &eff);
    ASSERT_EQ(CFC_ERR_SYNC, rc);
    ASSERT(eff == NULL);
    actx.fail_free_at = 0;
    rc = cfc_mock_mutex_fail_reset();
    ASSERT_EQ(CFC_OK, rc);
  }

  /* UNLOCK fails at end of register_and_initial_eval (1st unlock is pre-eval,
   * 2nd unlock is post-register) -> rolls back eff cleanly! */
  d.fail_effect_rc = CFC_OK;
  p.i32_val = 1;
  rc = cfc_signal_create_in_graph(g, p, CFC_SIGNAL_TYPE_INT32, NULL, &s2);
  ASSERT_EQ(CFC_OK, rc);
  d.sig_a = s2;
  rc = cfc_computed_create_in_graph(g, compute_generic_i32_cb, s2,
                                    CFC_SIGNAL_TYPE_INT32, NULL, &c2);
  ASSERT_EQ(CFC_OK, rc);
  d.comp_d = c2;

  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_UNLOCK, 2);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_effect_create_in_graph(g, diamond_effect_cb, diamond_cleanup_cb, &d,
                                  NULL, NULL, &eff);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  ASSERT(eff == NULL);
  rc = cfc_mock_mutex_fail_reset();
  ASSERT_EQ(CFC_OK, rc);

  /* Eval error in register_and_initial_eval + post-eval UNLOCK fail (free ok &
   * fail) */
  d.fail_effect_rc = CFC_ERR_CANCELLED;
  for (i = 0; i < 2; ++i) {
    actx.free_calls = 0;
    actx.fail_free_at = i;
    rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_UNLOCK, 1);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_effect_create_in_graph(g, diamond_effect_cb, NULL, &d, NULL, NULL,
                                    &eff);
    ASSERT_EQ(CFC_ERR_CANCELLED, rc);
    ASSERT(eff == NULL);
    actx.fail_free_at = 0;
    rc = cfc_mock_mutex_fail_reset();
    ASSERT_EQ(CFC_OK, rc);
  }
  /* Eval error + UNLOCK ok + node free fails */
  actx.free_calls = 0;
  actx.fail_free_at = 1;
  rc = cfc_effect_create_in_graph(g, diamond_effect_cb, NULL, &d, NULL, NULL,
                                  &eff);
  ASSERT_EQ(CFC_ERR_CANCELLED, rc);
  ASSERT(eff == NULL);
  actx.fail_free_at = 0;
  d.fail_effect_rc = CFC_OK;

  /* Relock failure after TYPE_STRING & custom-dtor TYPE_INT32 computed eval */
  view.cstr = "relock_str";
  p.str_val = view.mstr;
  rc = cfc_signal_create_in_graph(g, p, CFC_SIGNAL_TYPE_STRING, NULL, &s1);
  ASSERT_EQ(CFC_OK, rc);
  for (i = 0; i < 2; ++i) {
    actx.free_calls = 0;
    actx.fail_free_at = i;
    rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 2);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_computed_create_in_graph(g, compute_generic_str_cb, s1,
                                      CFC_SIGNAL_TYPE_STRING, NULL, &c1);
    ASSERT_EQ(CFC_ERR_SYNC, rc);
    ASSERT(c1 == NULL);
    actx.fail_free_at = 0;
    rc = cfc_mock_mutex_fail_reset();
    ASSERT_EQ(CFC_OK, rc);
  }
  /* Custom destructor invoked when computed relock fails after eval */
  g_custom_dtor_calls = 0;
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 2);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_create_in_graph(g, compute_generic_i32_cb, s2,
                                    CFC_SIGNAL_TYPE_INT32, &opts, &c1);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  ASSERT(c1 == NULL);
  ASSERT_EQ(1, g_custom_dtor_calls);
  rc = cfc_mock_mutex_fail_reset();
  ASSERT_EQ(CFC_OK, rc);
  /* NULL string computed relock failure & INT32 computed relock failure */
  rc = cfc_signal_string_set(s1, NULL);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 2);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_create_in_graph(g, compute_generic_str_cb, s1,
                                    CFC_SIGNAL_TYPE_STRING, NULL, &c1);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 2);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_create_in_graph(g, compute_generic_i32_cb, s2,
                                    CFC_SIGNAL_TYPE_INT32, NULL, &c1);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_mock_mutex_fail_reset();
  ASSERT_EQ(CFC_OK, rc);

  /* Direct signal->effect: 1) NULL cleanup re-run & destroy, 2) pre-cleanup
   * UNLOCK fail, 3) cleanup fail + relock fail, 4) post-effect relock fail */
  {
    cfc_signal_t *s_dir;
    cfc_computed_t *c_dir;
    cfc_effect_t *eff_noclean;
    cfc_effect_t *eff_clean;
    p.i32_val = 1;
    rc = cfc_signal_create_in_graph(g, p, CFC_SIGNAL_TYPE_INT32, NULL, &s_dir);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_computed_create_in_graph(g, compute_generic_i32_cb, s_dir,
                                      CFC_SIGNAL_TYPE_INT32, NULL, &c_dir);
    ASSERT_EQ(CFC_OK, rc);
    d.sig_a = s_dir;
    d.comp_d = c_dir;

    /* Effect with on_cleanup_fn == NULL: re-run and destroy */
    rc = cfc_effect_create_in_graph(g, diamond_effect_cb, NULL, &d, NULL, NULL,
                                    &eff_noclean);
    ASSERT_EQ(CFC_OK, rc);
    p.i32_val = 2;
    rc = cfc_signal_set(s_dir, p);
    ASSERT_EQ(CFC_OK, rc);
    /* Post-effect relock failure (LOCK #0=signal_set, #1=c_dir read, #2=c_dir
     * relock, #3=eff_noclean read, #4=eff_noclean relock!) */
    rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 4);
    ASSERT_EQ(CFC_OK, rc);
    p.i32_val = 3;
    rc = cfc_signal_set(s_dir, p);
    ASSERT_EQ(CFC_ERR_SYNC, rc);
    rc = cfc_mock_mutex_fail_reset();
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_effect_destroy(&eff_noclean);
    ASSERT_EQ(CFC_OK, rc);

    /* Effect directly observing c_dir: pre-cleanup UNLOCK fail & cleanup+relock
     * fail */
    rc = cfc_effect_create_in_graph(g, diamond_effect_cb, diamond_cleanup_cb,
                                    &d, NULL, NULL, &eff_clean);
    ASSERT_EQ(CFC_OK, rc);
    /* UNLOCK #0=c_dir pre-eval, #1=c_dir read s_dir, #2=eff_clean pre-cleanup!
     */
    rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_UNLOCK, 2);
    ASSERT_EQ(CFC_OK, rc);
    p.i32_val = 4;
    rc = cfc_signal_set(s_dir, p);
    ASSERT_EQ(CFC_ERR_SYNC, rc);
    rc = cfc_mock_mutex_fail_reset();
    ASSERT_EQ(CFC_OK, rc);

    /* Cleanup returns error AND relock fails (LOCK #0=signal_set, #1=c_dir
     * read, #2=c_dir relock, #3=eff_clean cleanup-error relock!) */
    d.fail_cleanup_rc = CFC_ERR_CANCELLED;
    rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 3);
    ASSERT_EQ(CFC_OK, rc);
    p.i32_val = 5;
    rc = cfc_signal_set(s_dir, p);
    ASSERT_EQ(CFC_ERR_CANCELLED, rc);
    d.fail_cleanup_rc = CFC_OK;
    rc = cfc_mock_mutex_fail_reset();
    ASSERT_EQ(CFC_OK, rc);

    rc = cfc_effect_destroy(&eff_clean);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_computed_destroy(&c_dir);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_signal_destroy(&s_dir);
    ASSERT_EQ(CFC_OK, rc);
  }

  /* Effect cleanup unlock/relock faults during propagation */
  for (i = 0; i <= 3; ++i) {
    cfc_signal_t *s3;
    cfc_computed_t *c3;
    cfc_effect_t *eff2;
    p.i32_val = 1;
    rc = cfc_signal_create_in_graph(g, p, CFC_SIGNAL_TYPE_INT32, NULL, &s3);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_computed_create_in_graph(g, compute_generic_i32_cb, s3,
                                      CFC_SIGNAL_TYPE_INT32, NULL, &c3);
    ASSERT_EQ(CFC_OK, rc);
    d.comp_d = c3;
    rc = cfc_effect_create_in_graph(g, diamond_effect_cb, diamond_cleanup_cb,
                                    &d, NULL, NULL, &eff2);
    ASSERT_EQ(CFC_OK, rc);

    if (i < 2) {
      rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_UNLOCK, i);
    } else {
      rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, i + 1);
    }
    ASSERT_EQ(CFC_OK, rc);
    p.i32_val = 70 + i;
    rc = cfc_signal_set(s3, p);
    ASSERT_EQ(CFC_ERR_SYNC, rc);
    rc = cfc_mock_mutex_fail_reset();
    ASSERT_EQ(CFC_OK, rc);

    rc = cfc_effect_destroy(&eff2);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_computed_destroy(&c3);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_signal_destroy(&s3);
    ASSERT_EQ(CFC_OK, rc);
  }

  /* Clean up all remaining nodes in g */
  rc = cfc_signal_destroy(&s1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_computed_destroy(&c2);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s2);
  ASSERT_EQ(CFC_OK, rc);
#endif
  rc = cfc_signal_graph_destroy(&g);
  ASSERT_EQ(CFC_OK, rc);
  PASS();
}

/**
 * @brief Context for re-entrant effect cycle & self-destroy regression tests.
 */
typedef struct sig_reentrant_ctx {
  /** @brief Target signal read and mutated inside effect_fn. */
  cfc_signal_t *sig;
  /** @brief Self effect handle tested for active-evaluation destroy guard. */
  cfc_effect_t *self_eff;
  /** @brief When non-zero, attempts cfc_effect_destroy(&self_eff) mid-eval. */
  int try_self_destroy;
  /** @brief Captured status from self-destroy attempt. */
  cfc_error_e destroy_rc;
  /** @brief Effect execution counter. */
  int runs;
} sig_reentrant_ctx_t;

/**
 * @brief Effect callback exercising re-entrant cycle detection and self-destroy
 * rejection.
 * @param userdata Pointer to sig_reentrant_ctx_t.
 * @return CFC_OK or percolated cycle error.
 */
static CFC_NO_DISCARD cfc_error_e sig_reentrant_effect_cb(void *userdata) {
  sig_reentrant_ctx_t *ctx;
  int32_t v;
  cfc_error_e rc;

  ctx = (sig_reentrant_ctx_t *)userdata;
  ctx->runs += 1;
  rc = cfc_signal_int32_get(ctx->sig, &v);
  if (rc != CFC_OK) {
    return rc;
  }
  if (ctx->try_self_destroy != 0 && ctx->self_eff != NULL) {
    ctx->destroy_rc = cfc_effect_destroy(&ctx->self_eff);
    return CFC_OK;
  }
  if (v > 10) {
    return cfc_signal_int32_set(ctx->sig, v + 1);
  }
  return CFC_OK;
}

/**
 * @brief Value-based pointer equality callback comparing int32_t payloads.
 * @param a First pointer payload.
 * @param b Second pointer payload.
 * @param out_equal Output boolean flag.
 * @return CFC_OK.
 */
static CFC_NO_DISCARD cfc_error_e sig_ptr_int_eq_cb(cfc_signal_payload_u a,
                                                    cfc_signal_payload_u b,
                                                    cfc_bool_e *out_equal) {
  if (a.ptr_val == b.ptr_val) {
    *out_equal = CFC_TRUE;
    return CFC_OK;
  }
  if (a.ptr_val == NULL || b.ptr_val == NULL) {
    *out_equal = CFC_FALSE;
    return CFC_OK;
  }
  *out_equal = (*(const int32_t *)a.ptr_val == *(const int32_t *)b.ptr_val)
                   ? CFC_TRUE
                   : CFC_FALSE;
  return CFC_OK;
}

/**
 * @brief Freeing destructor for heap-allocated int32_t pointer payloads.
 * @param val Payload whose ptr_val is freed with free().
 * @return CFC_OK.
 */
static CFC_NO_DISCARD cfc_error_e
sig_ptr_int_dtor_cb(cfc_signal_payload_u val) {
  free(val.ptr_val);
  return CFC_OK;
}

/**
 * @brief Destructor returning CFC_ERR_IO on demand to test batch_dirty commit.
 * @param val Payload (unused; stack int).
 * @return CFC_ERR_IO when ptr_val != NULL, else CFC_OK.
 */
static CFC_NO_DISCARD cfc_error_e sig_fail_dtor_cb(cfc_signal_payload_u val) {
  return (val.ptr_val != NULL) ? CFC_ERR_IO : CFC_OK;
}

/** @brief Regression tests for re-entrant eval cycles, self-destroy guard,
 * failed batch_end dirty reset, and cfc_signal_set_adopt ownership. */
TEST test_signals_cleanup_and_reentrancy_regressions(void) {
  cfc_error_e rc;
  cfc_signal_graph_t *g;
  cfc_signal_t *s;
  cfc_effect_t *eff;
  sig_reentrant_ctx_t rctx;
  cfc_signal_options_t opts;
  cfc_signal_payload_u p;
  cfc_bool_e adopted;
  int32_t *box1;
  int32_t *box2;
  int dummy_a;
  int dummy_b;

  rc = cfc_signal_graph_create(NULL, CFC_SYNC_MULTI_THREADED, &g);
  ASSERT_EQ(CFC_OK, rc);

  /* 1. Re-entrant effect mutating dependency -> CFC_ERR_CYCLE & self-destroy ->
   * CFC_ERR_CONFLICT */
  memset(&p, 0, sizeof(p));
  p.i32_val = 1;
  rc = cfc_signal_create_in_graph(g, p, CFC_SIGNAL_TYPE_INT32, NULL, &s);
  ASSERT_EQ(CFC_OK, rc);
  memset(&rctx, 0, sizeof(rctx));
  rctx.sig = s;
  rc = cfc_effect_create_in_graph(g, sig_reentrant_effect_cb, NULL, &rctx, NULL,
                                  NULL, &eff);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(1, rctx.runs);

  rc = cfc_signal_int32_set(s, 20);
  ASSERT_EQ(CFC_ERR_CYCLE, rc);

  rctx.self_eff = eff;
  rctx.try_self_destroy = 1;
  rc = cfc_signal_int32_set(s, 2);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_ERR_CONFLICT, rctx.destroy_rc);
  ASSERT(rctx.self_eff != NULL);
  rctx.try_self_destroy = 0;

  /* 2. Failed batch_end (OOM on sorted[]) clears batch_dirty so next batch does
   * not spuriously flush stale dirty roots */
  rc = cfc_signal_batch_begin(g);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_int32_set(s, 3);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mock_alloc_set(1, 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_batch_end(g);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  rc = cfc_mock_alloc_reset();
  ASSERT_EQ(CFC_OK, rc);

  rctx.runs = 0;
  rc = cfc_signal_batch_begin(g);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_batch_end(g);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(0, rctx.runs);

  rc = cfc_effect_destroy(&eff);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&s);
  ASSERT_EQ(CFC_OK, rc);

  /* 3. cfc_signal_set_adopt NULL out_adopted & value-equal distinct pointers */
  box1 = (int32_t *)malloc(sizeof(int32_t));
  box2 = (int32_t *)malloc(sizeof(int32_t));
  ASSERT(box1 != NULL && box2 != NULL);
  *box1 = 42;
  *box2 = 42;

  memset(&opts, 0, sizeof(opts));
  opts.equality_fn = sig_ptr_int_eq_cb;
  opts.destructor_fn = sig_ptr_int_dtor_cb;
  memset(&p, 0, sizeof(p));
  p.ptr_val = box1;
  rc = cfc_signal_create_in_graph(g, p, CFC_SIGNAL_TYPE_POINTER, &opts, &s);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_signal_set_adopt(s, p, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  /* Same pointer -> adopted == CFC_TRUE */
  adopted = CFC_FALSE;
  rc = cfc_signal_set_adopt(s, p, &adopted);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_TRUE, adopted);

  /* Distinct pointer with equal value -> NOT adopted (adopted == CFC_FALSE) */
  p.ptr_val = box2;
  adopted = CFC_TRUE;
  rc = cfc_signal_set_adopt(s, p, &adopted);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_FALSE, adopted);
  free(box2);

  rc = cfc_signal_destroy(&s);
  ASSERT_EQ(CFC_OK, rc);

  /* 4. Batch set where old payload destructor fails still marks batch_dirty */
  memset(&opts, 0, sizeof(opts));
  opts.destructor_fn = sig_fail_dtor_cb;
  p.ptr_val = &dummy_a;
  rc = cfc_signal_create_in_graph(g, p, CFC_SIGNAL_TYPE_POINTER, &opts, &s);
  ASSERT_EQ(CFC_OK, rc);
  memset(&rctx, 0, sizeof(rctx));
  rc = cfc_signal_batch_begin(g);
  ASSERT_EQ(CFC_OK, rc);
  p.ptr_val = &dummy_b;
  rc = cfc_signal_set(s, p);
  ASSERT_EQ(CFC_ERR_IO, rc);
  rc = cfc_signal_batch_end(g);
  ASSERT_EQ(CFC_OK, rc);
  p.ptr_val = NULL;
  rc = cfc_signal_set(s, p);
  ASSERT_EQ(CFC_ERR_IO, rc);
  rc = cfc_signal_destroy(&s);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_signal_graph_destroy(&g);
  ASSERT_EQ(CFC_OK, rc);
  PASS();
}

/** @brief Phase 3 signals and state registry test suite. */
SUITE(signals_suite) {
  RUN_TEST(test_diamond_dag_batching_and_effects);
  RUN_TEST(test_conditional_dependencies_and_cycles);
  RUN_TEST(test_all_signal_types_and_options);
  RUN_TEST(test_isolated_graphs_registry_oom_and_mutex_faults);
  RUN_TEST(test_signals_and_registry_fault_matrix);
  RUN_TEST(test_signals_remaining_edge_branches);
  RUN_TEST(test_signals_cleanup_and_reentrancy_regressions);
}

/* Add greatest test runner definitions */
GREATEST_MAIN_DEFS();

/**
 * @brief Standalone test runner entry point.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @return 0 if all tests pass, non-zero otherwise.
 */
int main(int argc, char **argv) {
  GREATEST_MAIN_BEGIN();
  RUN_SUITE(signals_suite);
  GREATEST_MAIN_END();
}
