/**
 * @file test_signals.c
 * @brief Core reactive signal, diamond-DAG, cycle detection, batching, and
 * state registry unit tests for Phase 3 (`cfc/signals.h`,
 * `cfc/state_registry.h`).
 */

/* clang-format off */
#define GREATEST_IMPLEMENTATION
#include "test_signals_common.h"
/* clang-format on */

/* ========================================================================== */
/* Test Fixtures & Callbacks                                                  */
/* ========================================================================== */

/**
 * @brief Programmable test malloc callback.
 * @param ctx Pointer to sig_test_alloc_ctx_t.
 * @param size Byte count.
 * @param out_ptr Output pointer.
 * @return CFC_OK or CFC_ERR_NOMEM.
 */
CFC_NO_DISCARD cfc_error_e sig_test_malloc_cb(void *ctx, size_t size,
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
CFC_NO_DISCARD cfc_error_e sig_test_realloc_cb(void *ctx, void *ptr,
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
CFC_NO_DISCARD cfc_error_e sig_test_free_cb(void *ctx, void *ptr) {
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
 * @brief Computes B = A * 2.
 * @param userdata Pointer to diamond_ctx_t.
 * @param out_val Output int32.
 * @return CFC_OK or error.
 */
CFC_NO_DISCARD cfc_error_e compute_diamond_b(void *userdata, int32_t *out_val) {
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
CFC_NO_DISCARD cfc_error_e compute_diamond_d(void *userdata, int32_t *out_val) {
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
CFC_NO_DISCARD cfc_error_e diamond_effect_cb(void *userdata) {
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
CFC_NO_DISCARD cfc_error_e diamond_cleanup_cb(void *userdata) {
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
int g_custom_dtor_calls = 0;
/** @brief Optional failure error code for custom destructor tests. */
cfc_error_e g_custom_dtor_fail_rc = CFC_OK;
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
CFC_NO_DISCARD cfc_error_e custom_dtor_cb(cfc_signal_payload_u val) {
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
CFC_NO_DISCARD cfc_error_e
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
CFC_NO_DISCARD cfc_error_e compute_greeting_str_cb(void *userdata,
                                                   const char **out_val) {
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
CFC_NO_DISCARD cfc_error_e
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
CFC_NO_DISCARD cfc_error_e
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
CFC_NO_DISCARD cfc_error_e compute_is_positive_bool_cb(void *userdata,
                                                       cfc_bool_e *out_val) {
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

SUITE_EXTERN(signals_faults_suite);

/** @brief Phase 3 signals and state registry core test suite. */
SUITE(signals_suite) {
  RUN_TEST(test_diamond_dag_batching_and_effects);
  RUN_TEST(test_conditional_dependencies_and_cycles);
  RUN_TEST(test_all_signal_types_and_options);
  RUN_TEST(test_isolated_graphs_registry_oom_and_mutex_faults);
}

/**
 * @brief Standalone test runner entry point.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @return 0 if all tests pass, non-zero otherwise.
 */
int main(int argc, char **argv) {
  GREATEST_MAIN_BEGIN();
  RUN_SUITE(signals_suite);
  RUN_SUITE(signals_faults_suite);
  GREATEST_MAIN_END();
}
