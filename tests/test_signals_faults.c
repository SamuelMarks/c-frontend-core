/**
 * @file test_signals_faults.c
 * @brief Fault-injection matrix, remaining edge branches, and cleanup /
 * re-entrancy regression tests for Phase 3 Reactive Signals & State Registry.
 */

/* clang-format off */
#include "test_signals_common.h"
/* clang-format on */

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

/** @brief Context pairing diamond DAG nodes with a zero-alloc greatest_spy_t.
 */
typedef struct sig_spy_diamond_ctx {
  /** @brief Root int32 signal A. */
  cfc_signal_t *sig_a;
  /** @brief Computed B = A * 2. */
  cfc_computed_t *comp_b;
  /** @brief Computed C = A + 10. */
  cfc_computed_t *comp_c;
  /** @brief Computed D = B + C. */
  cfc_computed_t *comp_d;
  /** @brief Call-sequence recorder verifying glitch-free topological order. */
  greatest_spy_t *spy;
} sig_spy_diamond_ctx_t;

/** @brief Spy-instrumented computed B = A * 2. */
static CFC_NO_DISCARD cfc_error_e
sig_spy_compute_b_cb(void *userdata, cfc_signal_payload_u *out_val) {
  sig_spy_diamond_ctx_t *ctx = (sig_spy_diamond_ctx_t *)userdata;
  int32_t a = 0;
  cfc_error_e rc = cfc_signal_int32_get(ctx->sig_a, &a);
  if (rc != CFC_OK) {
    return rc;
  }
  if (ctx->spy != NULL &&
      greatest_spy_record(ctx->spy, "B") != GREATEST_ERR_SUCCESS) {
    return CFC_ERR_IO;
  }
  out_val->i32_val = a * 2;
  return CFC_OK;
}

/** @brief Spy-instrumented computed C = A + 10. */
static CFC_NO_DISCARD cfc_error_e
sig_spy_compute_c_cb(void *userdata, cfc_signal_payload_u *out_val) {
  sig_spy_diamond_ctx_t *ctx = (sig_spy_diamond_ctx_t *)userdata;
  int32_t a = 0;
  cfc_error_e rc = cfc_signal_int32_get(ctx->sig_a, &a);
  if (rc != CFC_OK) {
    return rc;
  }
  if (ctx->spy != NULL &&
      greatest_spy_record(ctx->spy, "C") != GREATEST_ERR_SUCCESS) {
    return CFC_ERR_IO;
  }
  out_val->i32_val = a + 10;
  return CFC_OK;
}

/** @brief Spy-instrumented computed D = B + C. */
static CFC_NO_DISCARD cfc_error_e
sig_spy_compute_d_cb(void *userdata, cfc_signal_payload_u *out_val) {
  sig_spy_diamond_ctx_t *ctx = (sig_spy_diamond_ctx_t *)userdata;
  int32_t b = 0;
  int32_t c = 0;
  cfc_error_e rc = cfc_computed_int32_get(ctx->comp_b, &b);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_computed_int32_get(ctx->comp_c, &c);
  if (rc != CFC_OK) {
    return rc;
  }
  if (ctx->spy != NULL &&
      greatest_spy_record(ctx->spy, "D") != GREATEST_ERR_SUCCESS) {
    return CFC_ERR_IO;
  }
  out_val->i32_val = b + c;
  return CFC_OK;
}

/** @brief Spy-instrumented effect reading D once per topological flush. */
static CFC_NO_DISCARD cfc_error_e sig_spy_effect_cb(void *userdata) {
  sig_spy_diamond_ctx_t *ctx = (sig_spy_diamond_ctx_t *)userdata;
  int32_t d = 0;
  cfc_error_e rc = cfc_computed_int32_get(ctx->comp_d, &d);
  if (rc != CFC_OK) {
    return rc;
  }
  if (ctx->spy != NULL &&
      greatest_spy_record(ctx->spy, "EFFECT") != GREATEST_ERR_SUCCESS) {
    return CFC_ERR_IO;
  }
  return d >= 0 ? CFC_OK : CFC_ERR_VALIDATION;
}

/**
 * @brief Tracked greatest.h OOM sweep target over isolated cfc_signal_graph_t,
 * diamond computed DAG, effect propagation, and cfc_state_registry_t.
 */
static NO_DISCARD greatest_err_t
sweep_signals_greatest_oom_target(void *udata) {
  cfc_allocator_t alloc;
  cfc_signal_graph_t *g = NULL;
  cfc_state_registry_t *reg = NULL;
  cfc_signal_t *s_a = NULL;
  cfc_signal_t *s_str = NULL;
  cfc_signal_t *found = NULL;
  cfc_computed_t *c_b = NULL;
  cfc_computed_t *c_c = NULL;
  cfc_computed_t *c_d = NULL;
  cfc_effect_t *eff = NULL;
  sig_spy_diamond_ctx_t dctx;
  cfc_signal_payload_u p;
  cfc_signal_options_t sopts;
  cfc_error_e rc = CFC_OK;
  cfc_error_e cr = CFC_OK;

  memset(&dctx, 0, sizeof(dctx));
  dctx.spy = (greatest_spy_t *)udata;
  rc = cfc_greatest_oom_allocator_init(&alloc);
  if (rc != CFC_OK) {
    return cfc_greatest_oom_rc(rc);
  }
  rc = cfc_signal_graph_create(&alloc, CFC_SYNC_MULTI_THREADED, &g);
  if (rc != CFC_OK) {
    return cfc_greatest_oom_rc(rc);
  }

  memset(&sopts, 0, sizeof(sopts));
  sopts.alloc = &alloc;
  memset(&p, 0, sizeof(p));
  p.i32_val = 5;
  rc = cfc_signal_create_in_graph(g, p, CFC_SIGNAL_TYPE_INT32, &sopts, &s_a);
  if (rc == CFC_OK) {
    memset(&p, 0, sizeof(p));
    p.str_val = (char *)(size_t)("alpha");
    rc = cfc_signal_create_in_graph(g, p, CFC_SIGNAL_TYPE_STRING, &sopts,
                                    &s_str);
  }

  dctx.sig_a = s_a;
  if (rc == CFC_OK) {
    rc = cfc_computed_create_in_graph(g, sig_spy_compute_b_cb, &dctx,
                                      CFC_SIGNAL_TYPE_INT32, &sopts, &c_b);
    dctx.comp_b = c_b;
  }
  if (rc == CFC_OK) {
    rc = cfc_computed_create_in_graph(g, sig_spy_compute_c_cb, &dctx,
                                      CFC_SIGNAL_TYPE_INT32, &sopts, &c_c);
    dctx.comp_c = c_c;
  }
  if (rc == CFC_OK) {
    rc = cfc_computed_create_in_graph(g, sig_spy_compute_d_cb, &dctx,
                                      CFC_SIGNAL_TYPE_INT32, &sopts, &c_d);
    dctx.comp_d = c_d;
  }
  if (rc == CFC_OK) {
    rc = cfc_effect_create_in_graph(g, sig_spy_effect_cb, NULL, &dctx, NULL,
                                    &sopts, &eff);
  }
  if (rc == CFC_OK) {
    rc = cfc_signal_batch_begin(g);
    if (rc == CFC_OK) {
      rc = cfc_signal_int32_set(s_a, 12);
      if (rc == CFC_OK) {
        rc = cfc_signal_string_set(s_str, "beta-updated");
      }
      cr = cfc_signal_batch_end(g);
      rc = rc != CFC_OK ? rc : cr;
    }
  }
  if (rc == CFC_OK) {
    rc = cfc_state_registry_create(&alloc, CFC_SYNC_MULTI_THREADED, &reg);
    if (rc == CFC_OK) {
      rc = cfc_state_registry_register_signal(reg, "counter", s_a);
    }
    if (rc == CFC_OK) {
      rc = cfc_state_registry_register_signal(reg, "title", s_str);
    }
    if (rc == CFC_OK) {
      rc = cfc_state_registry_get_signal(reg, "counter", &found);
    }
    if (rc == CFC_OK) {
      rc = cfc_state_registry_unregister_signal(reg, "counter");
    }
  }

  cr = cfc_state_registry_destroy(&reg);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_effect_destroy(&eff);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_computed_destroy(&c_d);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_computed_destroy(&c_c);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_computed_destroy(&c_b);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_signal_destroy(&s_str);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_signal_destroy(&s_a);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_signal_graph_destroy(&g);
  rc = rc != CFC_OK ? rc : cr;
  return cfc_greatest_oom_rc(rc);
}

/** @brief Verifies glitch-free diamond spy order and sticky/single-shot OOM. */
TEST test_signals_greatest_oom_sweeps_and_spy(void) {
  greatest_spy_t spy;

  /* 1. Verify exact topological diamond evaluation sequence via greatest_spy */
  OOM_RESET();
  SPY_INIT(&spy);
  TRY(sweep_signals_greatest_oom_target(&spy));
  ASSERT_NO_LEAKS();
  ASSERT_SPY_CSV(&spy, "B,C,D,EFFECT,C,B,D,EFFECT");

  /* 2. Exhaustive sticky and single-shot OOM fault sweeps */
  ASSERT_OOM_SWEEP(sweep_signals_greatest_oom_target, NULL, 1);
  ASSERT_OOM_SWEEP(sweep_signals_greatest_oom_target, NULL, 0);
  PASS();
}

/** @brief Phase 3 signals fault-injection and branch-coverage suite. */
SUITE(signals_faults_suite) {
  RUN_TEST(test_signals_and_registry_fault_matrix);
  RUN_TEST(test_signals_remaining_edge_branches);
  RUN_TEST(test_signals_cleanup_and_reentrancy_regressions);
  RUN_TEST(test_signals_greatest_oom_sweeps_and_spy);
}
