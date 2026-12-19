/**
 * @file test_router_faults.c
 * @brief Exhaustive OOM, free-fail, view-ops, mutex fault-injection matrix,
 * remaining edge branches, and cleanup/rollback regressions for Phase 4
 * (`cfc/router.h` and `cfc/predictive_back.h`).
 */

/* clang-format off */
#include "test_router_common.h"
/* clang-format on */

#ifdef CFC_NO_SIGNALS
/** @brief Empty fault suite when built with `CFC_ENABLE_SIGNALS=OFF`. */
SUITE(router_faults_suite) {}
#else

/* ========================================================================== */
/* Test 5: Exhaustive OOM, Free-Fail, View-Ops & Mutex Fault-Injection Matrix */
/* ========================================================================== */

/** @brief Effect callback failing when router path_signal equals "/b". */
static CFC_NO_DISCARD cfc_error_e router_path_fail_on_b_eff_cb(void *userdata) {
  cfc_signal_t *psig;
  const char *val;
  cfc_error_e rc;

  psig = (cfc_signal_t *)userdata;
  val = NULL;
  rc = cfc_signal_string_get(psig, &val);
  if (rc != CFC_OK) {
    return rc;
  }
  if (val != NULL && strcmp(val, "/b") == 0) {
    return CFC_ERR_IO;
  }
  return CFC_OK;
}

/** @brief Sweeps OOM, free-failure, view-ops, and mutex fault branches. */
TEST test_router_and_predictive_back_oom_and_fault_matrix(void) {
  router_fault_alloc_t fa;
  cfc_allocator_t alloc;
  int step;
  cfc_error_e rc;

  memset(&fa, 0, sizeof(fa));
  alloc.ctx = &fa;
  alloc.malloc_fn = fault_malloc_cb;
  alloc.realloc_fn = fault_realloc_cb;
  alloc.free_fn = fault_free_cb;

  /* 1. Percent-decode & normalize_uri OOM + free-failure sweeps */
  fa.alloc_calls = 0;
  fa.fail_alloc_at = 1;
  {
    char *out_s;
    rc = cfc_router_percent_decode(&alloc, "abc", 3u, CFC_FALSE, &out_s);
    ASSERT_EQ(CFC_ERR_NOMEM, rc);
  }
  fa.fail_alloc_at = 0;

  /* Percent-decode parse errors when free_fn also fails */
  {
    const char *bad_inputs[4];
    int b;
    bad_inputs[0] = "a%";
    bad_inputs[1] = "%G0";
    bad_inputs[2] = "%0G";
    bad_inputs[3] = "%00";
    for (b = 0; b < 4; ++b) {
      char *out_s;
      fa.free_calls = 0;
      fa.fail_free_at = 1;
      rc = cfc_router_percent_decode(&alloc, bad_inputs[b],
                                     strlen(bad_inputs[b]), CFC_FALSE, &out_s);
      ASSERT_EQ(CFC_ERR_PARSE, rc);
      fa.fail_free_at = 0;
    }
  }

  /* normalize_uri OOM across path, present/empty query, present/empty fragment
   */
  for (step = 1; step <= 4; ++step) {
    char *p;
    char *q;
    char *f;
    fa.alloc_calls = 0;
    fa.fail_alloc_at = step;
    rc = cfc_router_normalize_uri(&alloc, "myapp://host/u/1?a=b#frag",
                                  CFC_FALSE, &p, &q, &f);
    if (rc == CFC_OK) {
      rc = cfc_alloc_free(&alloc, (void **)&p);
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_alloc_free(&alloc, (void **)&q);
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_alloc_free(&alloc, (void **)&f);
      ASSERT_EQ(CFC_OK, rc);
      break;
    }
    ASSERT_EQ(CFC_ERR_NOMEM, rc);
  }
  for (step = 1; step <= 4; ++step) {
    char *p;
    char *q;
    char *f;
    fa.alloc_calls = 0;
    fa.fail_alloc_at = step;
    rc = cfc_router_normalize_uri(&alloc, "/u/1", CFC_FALSE, &p, &q, &f);
    if (rc == CFC_OK) {
      rc = cfc_alloc_free(&alloc, (void **)&p);
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_alloc_free(&alloc, (void **)&q);
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_alloc_free(&alloc, (void **)&f);
      ASSERT_EQ(CFC_OK, rc);
      break;
    }
    ASSERT_EQ(CFC_ERR_NOMEM, rc);
  }
  fa.fail_alloc_at = 0;

  /* normalize_uri cleanup free failures */
  for (step = 1; step <= 2; ++step) {
    char *p;
    char *q;
    char *f;
    fa.alloc_calls = 0;
    fa.fail_alloc_at = 3;
    fa.free_calls = 0;
    fa.fail_free_at = step;
    rc = cfc_router_normalize_uri(&alloc, "/u/1?a=b#frag", CFC_FALSE, &p, &q,
                                  &f);
    ASSERT_EQ(CFC_ERR_NOMEM, rc);
  }
  fa.fail_alloc_at = 0;
  fa.fail_free_at = 0;

  /* 2. Full router create / register / guards / navigate / replace / back /
   * forward / push_view / popstate OOM sweep */
  for (step = 1; step <= 60; ++step) {
    cfc_signal_graph_t *g;
    cfc_router_options_t opts;
    cfc_router_t *r;
    mock_view_ctx_t vctx;
    cfc_view_ops_t vops;
    mock_guard_cfg_t g1;
    mock_guard_cfg_t g2;
    mock_state_t st;

    rc = cfc_signal_graph_create(NULL, CFC_SYNC_SINGLE_THREADED, &g);
    ASSERT_EQ(CFC_OK, rc);

    memset(&vctx, 0, sizeof(vctx));
    memset(&vops, 0, sizeof(vops));
    vops.adapter_ctx = &vctx;
    vops.mount_fn = mock_mount_cb;
    vops.unmount_fn = mock_unmount_cb;
    vops.destroy_fn = mock_destroy_cb;

    memset(&opts, 0, sizeof(opts));
    opts.alloc = &alloc;
    opts.signal_graph = g;
    opts.retention = CFC_STACK_DESTROY_ON_PUSH;

    memset(&g1, 0, sizeof(g1));
    g1.match_to = "/redir";
    g1.action = CFC_GUARD_REDIRECT;
    g1.redirect_to = "/users/42?tab=bio&flag#sec";
    memset(&g2, 0, sizeof(g2));
    g2.action = CFC_GUARD_ALLOW;
    memset(&st, 0, sizeof(st));

    fa.alloc_calls = 0;
    fa.fail_alloc_at = step;

    r = NULL;
    rc = cfc_router_create(&vops, &opts, &r);
    if (rc == CFC_OK) {
      rc = cfc_router_add_can_deactivate_guard(r, mock_guard_cb, &g2);
    }
    if (rc == CFC_OK) {
      rc = cfc_router_add_can_activate_guard(r, mock_guard_cb, &g1);
    }
    if (rc == CFC_OK) {
      rc =
          cfc_router_register(r, "/users/:id/other", mock_route_factory, &vctx);
    }
    if (rc == CFC_OK) {
      rc = cfc_router_register(r, "/users/:id", mock_route_factory, &vctx);
    }
    if (rc == CFC_OK) {
      rc = cfc_router_register(r, "/files/*path", mock_route_factory, &vctx);
    }
    if (rc == CFC_OK) {
      rc = cfc_router_navigate(r, "/redir");
    }
    if (rc == CFC_OK) {
      rc = cfc_router_navigate_with_state(r, "/files/a/b?k=v&only", &st,
                                          mock_state_dtor);
    }
    if (rc == CFC_OK) {
      rc = cfc_router_push_view(r, "/modal", NULL);
    }
    if (rc == CFC_OK) {
      rc = cfc_router_back(r);
    }
    if (rc == CFC_OK) {
      rc = cfc_router_back(r);
    }
    if (rc == CFC_OK) {
      rc = cfc_router_on_platform_popstate(r, "/files/a/b");
    }

    fa.fail_alloc_at = 0;
    if (r != NULL) {
      cfc_error_e d_rc;
      d_rc = cfc_router_destroy(&r);
      ASSERT_EQ(CFC_OK, d_rc);
    }
    {
      cfc_error_e g_rc;
      g_rc = cfc_signal_graph_destroy(&g);
      ASSERT_EQ(CFC_OK, g_rc);
    }

    if (rc == CFC_OK) {
      break;
    }
    ASSERT_EQ(CFC_ERR_NOMEM, rc);
  }

  /* 3. Predictive back OOM + create config error with free failure */
  fa.alloc_calls = 0;
  fa.fail_alloc_at = 1;
  {
    cfc_predictive_back_t *pb;
    rc = cfc_predictive_back_create(&alloc, NULL, &pb);
    ASSERT_EQ(CFC_ERR_NOMEM, rc);
  }
  fa.fail_alloc_at = 0;
  {
    cfc_predictive_back_t *pb;
    cfc_predictive_back_config_t bad_cfg;
    memset(&bad_cfg, 0, sizeof(bad_cfg));
    bad_cfg.commit_threshold = 2.0f;
    fa.free_calls = 0;
    fa.fail_free_at = 1;
    rc = cfc_predictive_back_create(&alloc, &bad_cfg, &pb);
    ASSERT_EQ(CFC_ERR_INVAL, rc);
    ASSERT_EQ(1, fa.free_calls);
    fa.fail_free_at = 0;
  }

  /* 4. View-ops (factory/mount/unmount/destroy) & state destructor errors */
  {
    mock_view_ctx_t vctx;
    cfc_view_ops_t vops;
    cfc_router_t *r;
    mock_view_t *pre;
    mock_state_t st;

    memset(&vctx, 0, sizeof(vctx));
    memset(&vops, 0, sizeof(vops));
    vops.adapter_ctx = &vctx;
    vops.mount_fn = mock_mount_cb;
    vops.unmount_fn = mock_unmount_cb;
    vops.destroy_fn = mock_destroy_cb;

    rc = cfc_router_create(&vops, NULL, &r);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_router_register(r, "/a", mock_route_factory, &vctx);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_router_register(r, "/b", mock_route_factory, &vctx);
    ASSERT_EQ(CFC_OK, rc);

    /* Factory failure */
    vctx.fail_factory_rc = CFC_ERR_DB;
    memset(&st, 0, sizeof(st));
    rc = cfc_router_navigate_with_state(r, "/a", &st, mock_state_dtor);
    ASSERT_EQ(CFC_ERR_DB, rc);
    ASSERT_EQ(1, st.destroyed_count);

    /* Factory failure + state destructor failure preserves primary error */
    st.fail_rc = CFC_ERR_CRYPTO;
    rc = cfc_router_navigate_with_state(r, "/a", &st, mock_state_dtor);
    ASSERT_EQ(CFC_ERR_DB, rc);
    st.fail_rc = CFC_OK;
    vctx.fail_factory_rc = CFC_OK;

    /* Invalid args + state destructor failure preserves primary error */
    st.fail_rc = CFC_ERR_CRYPTO;
    rc = cfc_router_navigate_with_state(r, NULL, &st, mock_state_dtor);
    ASSERT_EQ(CFC_ERR_INVAL, rc);
    st.fail_rc = CFC_OK;

    /* Mount failure on empty stack (active_depth == 0) */
    vctx.fail_mount_rc = CFC_ERR_IO;
    rc = cfc_router_navigate(r, "/a");
    ASSERT_EQ(CFC_ERR_IO, rc);
    vctx.fail_mount_rc = CFC_OK;

    /* Mount failure with active entry (remounts "/a") and on back() */
    rc = cfc_router_navigate(r, "/a");
    ASSERT_EQ(CFC_OK, rc);
    vctx.fail_mount_rc = CFC_ERR_IO;
    rc = cfc_router_navigate(r, "/b");
    ASSERT_EQ(CFC_ERR_IO, rc);
    vctx.fail_mount_rc = CFC_OK;

    /* Unmount failure on push, replace, back, and destroy */
    rc = cfc_router_navigate(r, "/b");
    ASSERT_EQ(CFC_OK, rc);
    vctx.fail_mount_rc = CFC_ERR_IO;
    rc = cfc_router_back(r);
    ASSERT_EQ(CFC_ERR_IO, rc);
    vctx.fail_mount_rc = CFC_OK;
    vctx.fail_unmount_rc = CFC_ERR_IO;
    rc = cfc_router_navigate(r, "/a");
    ASSERT_EQ(CFC_ERR_IO, rc);
    rc = cfc_router_replace(r, "/a");
    ASSERT_EQ(CFC_ERR_IO, rc);
    rc = cfc_router_back(r);
    ASSERT_EQ(CFC_ERR_IO, rc);
    vctx.fail_unmount_rc = CFC_OK;

    /* Destroy failure on push (DESTROY_ON_PUSH), replace, and back */
    vctx.fail_destroy_rc = CFC_ERR_IO;
    rc = cfc_router_navigate(r, "/a");
    ASSERT_EQ(CFC_ERR_IO, rc);
    vctx.fail_destroy_rc = CFC_OK;

    rc = cfc_router_navigate(r, "/b");
    ASSERT_EQ(CFC_OK, rc);
    vctx.fail_destroy_rc = CFC_ERR_IO;
    rc = cfc_router_replace(r, "/a");
    ASSERT_EQ(CFC_ERR_IO, rc);
    vctx.fail_destroy_rc = CFC_OK;

    rc = cfc_router_navigate(r, "/b");
    ASSERT_EQ(CFC_OK, rc);
    vctx.fail_destroy_rc = CFC_ERR_IO;
    rc = cfc_router_back(r);
    ASSERT_EQ(CFC_ERR_IO, rc);
    vctx.fail_destroy_rc = CFC_OK;

    /* Multi-entry forward branch prune error still cleans up ALL forward
     * entries without leaking trailing entries [i+1..stack_total-1]! */
    {
      mock_state_t st2;
      memset(&st, 0, sizeof(st));
      memset(&st2, 0, sizeof(st2));
      rc = cfc_router_navigate(r, "/a");
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_router_navigate_with_state(r, "/b", &st, mock_state_dtor);
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_router_navigate_with_state(r, "/a", &st2, mock_state_dtor);
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_router_back(r);
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_router_back(r);
      ASSERT_EQ(CFC_OK, rc);
      st.fail_rc = CFC_ERR_CRYPTO;
      rc = cfc_router_navigate(r, "/b");
      ASSERT_EQ(CFC_ERR_CRYPTO, rc);
      ASSERT_EQ(1, st.destroyed_count);
      ASSERT_EQ(1, st2.destroyed_count);
      st.fail_rc = CFC_OK;
    }

    /* Recreate failure on back() when factory fails */
    vctx.fail_factory_rc = CFC_ERR_DB;
    rc = cfc_router_back(r);
    ASSERT_EQ(CFC_ERR_DB, rc);
    vctx.fail_factory_rc = CFC_OK;

    /* push_view with malformed path %ZZ or NULL path cleans up prebuilt_view */
    pre = (mock_view_t *)calloc(1u, sizeof(mock_view_t));
    ASSERT(pre != NULL);
    rc = cfc_router_push_view(r, "/bad%ZZ", pre);
    ASSERT_EQ(CFC_ERR_PARSE, rc);

    pre = (mock_view_t *)calloc(1u, sizeof(mock_view_t));
    ASSERT(pre != NULL);
    rc = cfc_router_push_view(r, NULL, pre);
    ASSERT_EQ(CFC_ERR_INVAL, rc);

    /* Router destroy when unmount_fn and destroy_fn fail */
    rc = cfc_router_navigate(r, "/a");
    ASSERT_EQ(CFC_OK, rc);
    vctx.fail_unmount_rc = CFC_ERR_IO;
    vctx.fail_destroy_rc = CFC_ERR_CRYPTO;
    rc = cfc_router_destroy(&r);
    ASSERT_EQ(CFC_ERR_IO, rc);
  }

  /* path_signal effect error still synchronizes can_go_back_signal */
  {
    cfc_router_t *r_sig;
    cfc_signal_t *r_path_sig;
    cfc_signal_t *r_back_sig;
    cfc_effect_t *p_eff;
    cfc_bool_e back_val;

    ASSERT_EQ(CFC_OK, cfc_router_create(NULL, NULL, &r_sig));
    ASSERT_EQ(CFC_OK,
              cfc_router_register(r_sig, "/a", headless_null_factory, NULL));
    ASSERT_EQ(CFC_OK,
              cfc_router_register(r_sig, "/b", headless_null_factory, NULL));
    ASSERT_EQ(CFC_OK, cfc_router_get_path_signal(r_sig, &r_path_sig));
    ASSERT_EQ(CFC_OK, cfc_router_get_can_go_back_signal(r_sig, &r_back_sig));
    ASSERT_EQ(CFC_OK, cfc_router_navigate(r_sig, "/a"));
    p_eff = NULL;
    ASSERT_EQ(CFC_OK, cfc_effect_create(router_path_fail_on_b_eff_cb, NULL,
                                        r_path_sig, NULL, NULL, &p_eff));
    ASSERT_EQ(CFC_ERR_IO, cfc_router_navigate(r_sig, "/b"));
    back_val = CFC_FALSE;
    ASSERT_EQ(CFC_OK, cfc_signal_bool_get(r_back_sig, &back_val));
    ASSERT_EQ(CFC_TRUE, back_val);
    ASSERT_EQ(CFC_OK, cfc_effect_destroy(&p_eff));
    ASSERT_EQ(CFC_OK, cfc_router_destroy(&r_sig));
  }

#if defined(CFC_TESTING) && !defined(CFC_SINGLE_THREADED)
  /* 5. Mutex fault injection on router signals & predictive back signals */
  {
    cfc_router_t *r;
    cfc_predictive_back_t *pb;
    cfc_signal_t *psig;
    cfc_signal_t *csig;
    cfc_bool_e committed;
    int m;

    rc = cfc_router_create(NULL, NULL, &r);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_router_register(r, "/a", headless_null_factory, NULL);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_router_register(r, "/b", headless_null_factory, NULL);
    ASSERT_EQ(CFC_OK, rc);

    /* Fail signal_set LOCK 0, 1, 2 inside cfc_router_sync_signals */
    for (m = 0; m < 3; ++m) {
      rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, m);
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_router_navigate(r, (m == 0) ? "/a" : "/b");
      ASSERT_EQ(CFC_ERR_SYNC, rc);
      rc = cfc_mock_mutex_fail_reset();
      ASSERT_EQ(CFC_OK, rc);
    }

    /* Fail sync_signals during back() and forward() */
    rc = cfc_router_navigate(r, "/a");
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_router_navigate(r, "/b");
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_router_back(r);
    ASSERT_EQ(CFC_ERR_SYNC, rc);
    rc = cfc_mock_mutex_fail_reset();
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_router_forward(r);
    ASSERT_EQ(CFC_ERR_SYNC, rc);
    rc = cfc_mock_mutex_fail_reset();
    ASSERT_EQ(CFC_OK, rc);

    /* Predictive back signal_set failure on down, move, up (progress & commit),
     * cancel, and bound_router->back failure */
    rc = cfc_predictive_back_create(NULL, NULL, &pb);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_signal_float64_create(0.0, &psig);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_signal_int32_create(0, &csig);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_predictive_back_bind_progress_signal(pb, psig);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_predictive_back_bind_commit_signal(pb, csig);
    ASSERT_EQ(CFC_OK, rc);

    rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_predictive_back_on_pointer_down(pb, 5.0f, 0.0f);
    ASSERT_EQ(CFC_ERR_SYNC, rc);
    rc = cfc_mock_mutex_fail_reset();
    ASSERT_EQ(CFC_OK, rc);

    /* Re-arm since failed pointer_down rolled back is_active = CFC_FALSE */
    rc = cfc_predictive_back_on_pointer_down(pb, 5.0f, 0.0f);
    ASSERT_EQ(CFC_OK, rc);

    rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_predictive_back_on_pointer_move(pb, 50.0f, 0.0f);
    ASSERT_EQ(CFC_ERR_SYNC, rc);
    rc = cfc_mock_mutex_fail_reset();
    ASSERT_EQ(CFC_OK, rc);

    rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_predictive_back_on_pointer_cancel(pb);
    ASSERT_EQ(CFC_ERR_SYNC, rc);
    rc = cfc_mock_mutex_fail_reset();
    ASSERT_EQ(CFC_OK, rc);

    /* Re-arm and fail progress reset on pointer_up */
    rc = cfc_predictive_back_on_pointer_down(pb, 5.0f, 0.0f);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_predictive_back_on_pointer_up(pb, 300.0f, 0.0f, &committed);
    ASSERT_EQ(CFC_ERR_SYNC, rc);
    rc = cfc_mock_mutex_fail_reset();
    ASSERT_EQ(CFC_OK, rc);

    /* Re-arm and fail commit signal on pointer_up */
    rc = cfc_predictive_back_on_pointer_down(pb, 5.0f, 0.0f);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 1);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_predictive_back_on_pointer_up(pb, 300.0f, 0.0f, &committed);
    ASSERT_EQ(CFC_ERR_SYNC, rc);
    rc = cfc_mock_mutex_fail_reset();
    ASSERT_EQ(CFC_OK, rc);

    /* Re-arm with bound router whose back() fails due to guard block */
    {
      mock_guard_cfg_t block_all;
      memset(&block_all, 0, sizeof(block_all));
      block_all.action = CFC_GUARD_BLOCK;
      rc = cfc_router_navigate(r, "/a");
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_router_add_can_deactivate_guard(r, mock_guard_cb, &block_all);
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_predictive_back_bind_router(pb, r);
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_predictive_back_on_pointer_down(pb, 5.0f, 0.0f);
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_predictive_back_on_pointer_up(pb, 300.0f, 0.0f, &committed);
      ASSERT_EQ(CFC_ERR_GUARD_BLOCKED, rc);
    }

    rc = cfc_predictive_back_destroy(&pb);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_signal_destroy(&psig);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_signal_destroy(&csig);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_router_destroy(&r);
    ASSERT_EQ(CFC_OK, rc);
  }
#endif

  rc = cfc_signal_graph_shutdown_default();
  ASSERT_EQ(CFC_OK, rc);
  PASS();
}

/** @brief Exercises remaining edge and free-failure branches to 100%. */
TEST test_router_remaining_edge_branches(void) {
  char *path;
  cfc_predictive_back_t *pb;
  cfc_predictive_back_config_t bad_cfg;
  cfc_router_t *r;
  cfc_router_options_t opts;
  mock_view_ctx_t vctx;
  cfc_view_ops_t vops;
  mock_guard_cfg_t g_deact;
  mock_guard_cfg_t g_act;
  router_fault_alloc_t fa;
  cfc_allocator_t alloc;
  cfc_bool_e can;
  int dummy_view_a;
  int dummy_view_b;
  int dummy_state;
  int step;
  cfc_error_e rc;

  /* 1. predictive_back_configure invalid config branch */
  rc = cfc_predictive_back_create(NULL, NULL, &pb);
  ASSERT_EQ(CFC_OK, rc);
  memset(&bad_cfg, 0, sizeof(bad_cfg));
  bad_cfg.commit_threshold = 2.0f;
  rc = cfc_predictive_back_configure(pb, &bad_cfg);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_predictive_back_destroy(&pb);
  ASSERT_EQ(CFC_OK, rc);

  /* 2. normalize_uri scheme inside query & double-slash after host */
  rc = cfc_router_normalize_uri(NULL, "/cb?next=https://example.com/a",
                                CFC_FALSE, &path, NULL, NULL);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("/cb", path);
  rc = cfc_free((void **)&path);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_router_normalize_uri(NULL, "myapp://host///a/b", CFC_FALSE, &path,
                                NULL, NULL);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("/a/b", path);
  rc = cfc_free((void **)&path);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_router_normalize_uri(NULL, "myapp://host//", CFC_TRUE, &path, NULL,
                                NULL);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("/", path);
  rc = cfc_free((void **)&path);
  ASSERT_EQ(CFC_OK, rc);

  /* 3. Headless router (NULL view_ops callbacks) with non-NULL prebuilt views,
   * state without destructor, can_go_back T/F, and popstate on empty stack */
  memset(&opts, 0, sizeof(opts));
  opts.max_redirect_hops = 0u; /* tests 0 -> DEFAULT_MAX_REDIRECTS branch */
  rc = cfc_router_create(NULL, &opts, &r);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_register(r, "/s/:a/:b", test_inspector_route_factory,
                           &dummy_state);
  ASSERT_EQ(CFC_OK, rc);

  /* Popstate on empty stack (active_depth == 0) */
  dummy_state = 0;
  rc = cfc_router_on_platform_popstate(r, "/s/1/2");
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_router_can_go_back(r, &can);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_FALSE, can);

  dummy_view_a = 1;
  dummy_view_b = 2;
  rc = cfc_router_push_view(r, "/v_null", NULL);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_push_view(r, "/v1", &dummy_view_a);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_back(r);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_forward(r);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_can_go_back(r, &can);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_TRUE, can);

  rc = cfc_router_push_view(r, "/v2", &dummy_view_b);
  ASSERT_EQ(CFC_OK, rc);
  /* Back to prebuilt /v1 & forward to prebuilt /v2 in DESTROY_ON_PUSH mode */
  rc = cfc_router_back(r);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_forward(r);
  ASSERT_EQ(CFC_OK, rc);

  /* State without destructor (state != NULL && state_dtor == NULL) */
  rc = cfc_router_navigate_with_state(r, "/s/x/y", &dummy_state, NULL);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_navigate_with_state(r, "/missing", &dummy_state, NULL);
  ASSERT_EQ(CFC_ERR_NOT_FOUND, rc);

  rc = cfc_router_destroy(&r);
  ASSERT_EQ(CFC_OK, rc);

  /* 4. Guard edge branches & step_history mount/guard failures + popstate
   * back/forward guard failures */
  memset(&vctx, 0, sizeof(vctx));
  memset(&vops, 0, sizeof(vops));
  vops.adapter_ctx = &vctx;
  vops.mount_fn = mock_mount_cb;
  vops.unmount_fn = mock_unmount_cb;
  vops.destroy_fn = mock_destroy_cb;

  rc = cfc_router_create(&vops, NULL, &r);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_register(r, "/a", mock_route_factory, &vctx);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_register(r, "/b", mock_route_factory, &vctx);
  ASSERT_EQ(CFC_OK, rc);

  memset(&g_deact, 0, sizeof(g_deact));
  memset(&g_act, 0, sizeof(g_act));
  g_deact.action = CFC_GUARD_ALLOW;
  g_act.action = CFC_GUARD_ALLOW;
  rc = cfc_router_add_can_deactivate_guard(r, mock_guard_cb, &g_deact);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_add_can_activate_guard(r, mock_guard_cb, &g_act);
  ASSERT_EQ(CFC_OK, rc);

  /* Navigate while active_depth == 0 with deactivate guard registered */
  rc = cfc_router_navigate(r, "/a");
  ASSERT_EQ(CFC_OK, rc);

  /* Deactivate guard returning REDIRECT skips activate_guards on first hop */
  g_deact.match_to = "/trigger_deact_redir";
  g_deact.action = CFC_GUARD_REDIRECT;
  g_deact.redirect_to = "/b";
  rc = cfc_router_navigate(r, "/trigger_deact_redir");
  ASSERT_EQ(CFC_OK, rc);

  /* Deactivate guard error during navigate */
  g_deact.match_to = "/a";
  g_deact.fail_rc = CFC_ERR_AUTH;
  rc = cfc_router_navigate(r, "/a");
  ASSERT_EQ(CFC_ERR_AUTH, rc);
  g_deact.fail_rc = CFC_OK;
  g_deact.action = CFC_GUARD_ALLOW;

  /* Guard on back() redirecting to unmatched route -> CFC_ERR_NOT_FOUND */
  g_deact.match_to = "/a";
  g_deact.action = CFC_GUARD_REDIRECT;
  g_deact.redirect_to = "/unmatched_redir";
  rc = cfc_router_back(r);
  ASSERT_EQ(CFC_ERR_NOT_FOUND, rc);

  /* Popstate back failing due to guard block */
  g_deact.action = CFC_GUARD_BLOCK;
  rc = cfc_router_on_platform_popstate(r, "/a");
  ASSERT_EQ(CFC_ERR_GUARD_BLOCKED, rc);
  g_deact.action = CFC_GUARD_ALLOW;

  /* Step back to /a, test popstate forward blocked AND succeeding */
  rc = cfc_router_back(r);
  ASSERT_EQ(CFC_OK, rc);
  g_act.match_to = "/b";
  g_act.action = CFC_GUARD_BLOCK;
  rc = cfc_router_on_platform_popstate(r, "/b");
  ASSERT_EQ(CFC_ERR_GUARD_BLOCKED, rc);
  g_act.action = CFC_GUARD_ALLOW;
  rc = cfc_router_on_platform_popstate(r, "/b");
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_back(r);
  ASSERT_EQ(CFC_OK, rc);

  /* replace() destroy failure while forward entry exists (active_depth <
   * stack_total) */
  vctx.fail_destroy_rc = CFC_ERR_IO;
  rc = cfc_router_replace(r, "/b");
  ASSERT_EQ(CFC_ERR_IO, rc);
  vctx.fail_destroy_rc = CFC_OK;
  rc = cfc_router_navigate(r, "/a");
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_navigate(r, "/b");
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_back(r);
  ASSERT_EQ(CFC_OK, rc);

  /* mount_fn failing during forward() / back() */
  vctx.fail_mount_rc = CFC_ERR_IO;
  rc = cfc_router_forward(r);
  ASSERT_EQ(CFC_ERR_IO, rc);
  vctx.fail_mount_rc = CFC_OK;

  rc = cfc_router_destroy(&r);
  ASSERT_EQ(CFC_OK, rc);

#ifdef CFC_TESTING
  /* Default signal graph OOM when opts == NULL in cfc_router_create */
  rc = cfc_signal_graph_shutdown_default();
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mock_alloc_set(1, 1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_create(NULL, NULL, &r);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  rc = cfc_mock_alloc_reset();
  ASSERT_EQ(CFC_OK, rc);
#endif

  /* 5. Free-failure sweep across router lifecycle, guards, match, popstate */
  memset(&fa, 0, sizeof(fa));
  alloc.ctx = &fa;
  alloc.malloc_fn = fault_malloc_cb;
  alloc.realloc_fn = fault_realloc_cb;
  alloc.free_fn = fault_free_cb;

  for (step = 1; step <= 35; ++step) {
    cfc_signal_graph_t *g;
    cfc_router_options_t fopts;
    cfc_router_t *fr;
    mock_guard_cfg_t fg;
    cfc_error_e op_rc;

    rc = cfc_signal_graph_create(NULL, CFC_SYNC_SINGLE_THREADED, &g);
    ASSERT_EQ(CFC_OK, rc);
    memset(&fopts, 0, sizeof(fopts));
    fopts.alloc = &alloc;
    fopts.signal_graph = g;

    memset(&fg, 0, sizeof(fg));
    fg.match_to = "/redir";
    fg.action = CFC_GUARD_REDIRECT;
    fg.redirect_to = "/u/42?q=1#f";

    fa.alloc_calls = 0;
    fa.fail_alloc_at = 0;
    fa.free_calls = 0;
    fa.fail_free_at = step;

    fr = NULL;
    op_rc = cfc_router_create(NULL, &fopts, &fr);
    if (op_rc == CFC_OK) {
      op_rc = cfc_router_add_can_activate_guard(fr, mock_guard_cb, &fg);
    }
    if (op_rc == CFC_OK) {
      op_rc =
          cfc_router_register(fr, "/u/:id/miss", headless_null_factory, NULL);
    }
    if (op_rc == CFC_OK) {
      op_rc = cfc_router_register(fr, "/u/:id", headless_null_factory, NULL);
    }
    if (op_rc == CFC_OK) {
      op_rc = cfc_router_navigate(fr, "/redir");
    }
    if (op_rc == CFC_OK) {
      op_rc = cfc_router_on_platform_popstate(fr, "/u/42");
    }
    if (op_rc == CFC_OK) {
      op_rc = cfc_router_destroy(&fr);
    }

    fa.fail_free_at = 0;
    if (fr != NULL) {
      cfc_error_e d_rc;
      d_rc = cfc_router_destroy(&fr);
      ASSERT_EQ(CFC_OK, d_rc);
    }
    rc = cfc_signal_graph_destroy(&g);
    ASSERT_EQ(CFC_OK, rc);

    if (op_rc == CFC_OK) {
      break;
    }
    ASSERT_EQ(CFC_ERR_IO, op_rc);
  }

  rc = cfc_signal_graph_shutdown_default();
  ASSERT_EQ(CFC_OK, rc);
  PASS();
}

/**
 * @brief Creates a router and predictive_back tracker with stack-local
 * `cfc_allocator_t` descriptors to verify value-copied `custom_alloc`.
 * @param out_r Output router handle.
 * @param out_pb Output predictive-back handle.
 * @return CFC_OK on success.
 */
static CFC_NO_DISCARD cfc_error_e create_with_ephemeral_stack_alloc(
    cfc_router_t **out_r, cfc_predictive_back_t **out_pb) {
  cfc_allocator_t stack_alloc;
  cfc_router_options_t ropts;
  cfc_error_e rc;

  rc = cfc_allocator_get_default(&stack_alloc);
  if (rc != CFC_OK) {
    return rc;
  }
  memset(&ropts, 0, sizeof(ropts));
  ropts.alloc = &stack_alloc;
  rc = cfc_router_create(NULL, &ropts, out_r);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_predictive_back_create(&stack_alloc, NULL, out_pb);
  if (rc != CFC_OK) {
    return rc;
  }
  memset(&stack_alloc, 0, sizeof(stack_alloc));
  return CFC_OK;
}

/** @brief Regression tests for custom_alloc value-copying, incomplete vtable
 * rejection, percent_decode SIZE_MAX overflow, and popstate redirect sync. */
TEST test_router_cleanup_and_rollback_regressions(void) {
  cfc_error_e rc;
  cfc_allocator_t def_alloc;
  cfc_allocator_t bad_alloc;
  cfc_router_options_t ropts;
  cfc_router_t *r;
  cfc_predictive_back_t *pb;
  char *dec;
  mock_bridge_log_t blog;
  cfc_router_history_bridge_t bridge;
  mock_guard_cfg_t redir_guard;
  const char *cur_path;

  /* 1. SIZE_MAX overflow in cfc_router_percent_decode */
  dec = NULL;
  rc = cfc_router_percent_decode(NULL, "x", (size_t)-1, CFC_FALSE, &dec);
  ASSERT_EQ(CFC_ERR_OVERFLOW, rc);
  ASSERT(dec == NULL);

  /* 2. Incomplete custom allocator vtables rejected by create */
  rc = cfc_allocator_get_default(&def_alloc);
  ASSERT_EQ(CFC_OK, rc);

  bad_alloc = def_alloc;
  bad_alloc.malloc_fn = NULL;
  memset(&ropts, 0, sizeof(ropts));
  ropts.alloc = &bad_alloc;
  rc = cfc_router_create(NULL, &ropts, &r);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_predictive_back_create(&bad_alloc, NULL, &pb);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  bad_alloc = def_alloc;
  bad_alloc.realloc_fn = NULL;
  rc = cfc_router_create(NULL, &ropts, &r);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_predictive_back_create(&bad_alloc, NULL, &pb);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  bad_alloc = def_alloc;
  bad_alloc.free_fn = NULL;
  rc = cfc_router_create(NULL, &ropts, &r);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_predictive_back_create(&bad_alloc, NULL, &pb);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  /* 3. Ephemeral stack cfc_allocator_t survives scope exit */
  r = NULL;
  pb = NULL;
  rc = create_with_ephemeral_stack_alloc(&r, &pb);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_register(r, "/home", headless_null_factory, NULL);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_register(r, "/secret", headless_null_factory, NULL);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_register(r, "/login", headless_null_factory, NULL);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_navigate(r, "/home");
  ASSERT_EQ(CFC_OK, rc);

  /* 4. Popstate hitting a redirect guard emits replace_state_fn */
  memset(&blog, 0, sizeof(blog));
  memset(&bridge, 0, sizeof(bridge));
  bridge.bridge_ctx = &blog;
  bridge.push_state_fn = mock_bridge_push;
  bridge.replace_state_fn = mock_bridge_replace;
  rc = cfc_router_set_history_bridge(r, &bridge);
  ASSERT_EQ(CFC_OK, rc);

  memset(&redir_guard, 0, sizeof(redir_guard));
  redir_guard.match_to = "/secret";
  redir_guard.action = CFC_GUARD_REDIRECT;
  redir_guard.redirect_to = "/login";
  rc = cfc_router_add_can_activate_guard(r, mock_guard_cb, &redir_guard);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_router_on_platform_popstate(r, "/secret");
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(1, blog.replace_count);
  ASSERT_STR_EQ("/login", blog.last_uri);
  rc = cfc_router_get_current_path(r, &cur_path);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("/login", cur_path);

  rc = cfc_predictive_back_destroy(&pb);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_destroy(&r);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_graph_shutdown_default();
  ASSERT_EQ(CFC_OK, rc);
  PASS();
}

/** @brief View adapter spy context recording mount/unmount/destroy sequence. */
typedef struct router_spy_view_ctx {
  /** @brief Optional zero-allocation call-sequence spy. */
  greatest_spy_t *spy;
  /** @brief Dummy non-NULL view token address. */
  int token_a;
} router_spy_view_ctx_t;

/** @brief Spy-recording route factory returning a static non-heap token. */
static CFC_NO_DISCARD cfc_error_e router_spy_factory_cb(
    const cfc_route_request_t *req, void *userdata, void **out_view) {
  router_spy_view_ctx_t *ctx = (router_spy_view_ctx_t *)userdata;
  if (req == NULL || ctx == NULL || out_view == NULL) {
    return CFC_ERR_INVAL;
  }
  if (ctx->spy != NULL &&
      greatest_spy_record(ctx->spy, "CREATE") != GREATEST_ERR_SUCCESS) {
    return CFC_ERR_IO;
  }
  *out_view = &ctx->token_a;
  return CFC_OK;
}

/** @brief Spy-recording mount callback. */
static CFC_NO_DISCARD cfc_error_e router_spy_mount_cb(void *host, void *view,
                                                      void *adapter_ctx) {
  router_spy_view_ctx_t *ctx = (router_spy_view_ctx_t *)adapter_ctx;
  if (ctx == NULL || view == host) {
    return CFC_ERR_INVAL;
  }
  if (ctx->spy != NULL &&
      greatest_spy_record(ctx->spy, "MOUNT") != GREATEST_ERR_SUCCESS) {
    return CFC_ERR_IO;
  }
  return CFC_OK;
}

/** @brief Spy-recording unmount callback. */
static CFC_NO_DISCARD cfc_error_e router_spy_unmount_cb(void *host, void *view,
                                                        void *adapter_ctx) {
  router_spy_view_ctx_t *ctx = (router_spy_view_ctx_t *)adapter_ctx;
  if (ctx == NULL || view == host) {
    return CFC_ERR_INVAL;
  }
  if (ctx->spy != NULL &&
      greatest_spy_record(ctx->spy, "UNMOUNT") != GREATEST_ERR_SUCCESS) {
    return CFC_ERR_IO;
  }
  return CFC_OK;
}

/** @brief Spy-recording destroy callback. */
static CFC_NO_DISCARD cfc_error_e router_spy_destroy_cb(void *view,
                                                        void *adapter_ctx) {
  router_spy_view_ctx_t *ctx = (router_spy_view_ctx_t *)adapter_ctx;
  if (ctx == NULL || view == NULL) {
    return CFC_ERR_INVAL;
  }
  if (ctx->spy != NULL &&
      greatest_spy_record(ctx->spy, "DESTROY") != GREATEST_ERR_SUCCESS) {
    return CFC_ERR_IO;
  }
  return CFC_OK;
}

/**
 * @brief Tracked greatest.h OOM sweep target covering URI normalization,
 * isolated router navigation, redirect guards, back/forward, and predictive
 * back gesture commit with zero memory leaks.
 */
static NO_DISCARD greatest_err_t sweep_router_greatest_oom_target(void *udata) {
  cfc_allocator_t alloc;
  cfc_signal_graph_t *g = NULL;
  cfc_router_t *r = NULL;
  cfc_predictive_back_t *pb = NULL;
  cfc_router_options_t opts;
  cfc_view_ops_t vops;
  router_spy_view_ctx_t sctx;
  mock_guard_cfg_t redir;
  char *norm_p = NULL;
  char *norm_q = NULL;
  char *norm_f = NULL;
  cfc_bool_e committed = CFC_FALSE;
  cfc_error_e rc = CFC_OK;
  cfc_error_e cr = CFC_OK;

  memset(&sctx, 0, sizeof(sctx));
  sctx.spy = (greatest_spy_t *)udata;
  rc = cfc_greatest_oom_allocator_init(&alloc);
  if (rc != CFC_OK) {
    return cfc_greatest_oom_rc(rc);
  }

  rc = cfc_router_normalize_uri(&alloc, "app://host/users/42?tab=bio#top",
                                CFC_FALSE, &norm_p, &norm_q, &norm_f);
  cr = cfc_alloc_free(&alloc, (void **)&norm_p);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_alloc_free(&alloc, (void **)&norm_q);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_alloc_free(&alloc, (void **)&norm_f);
  rc = rc != CFC_OK ? rc : cr;
  if (rc != CFC_OK) {
    return cfc_greatest_oom_rc(rc);
  }

  rc = cfc_signal_graph_create(&alloc, CFC_SYNC_SINGLE_THREADED, &g);
  if (rc != CFC_OK) {
    return cfc_greatest_oom_rc(rc);
  }

  memset(&vops, 0, sizeof(vops));
  vops.adapter_ctx = &sctx;
  vops.mount_fn = router_spy_mount_cb;
  vops.unmount_fn = router_spy_unmount_cb;
  vops.destroy_fn = router_spy_destroy_cb;

  memset(&opts, 0, sizeof(opts));
  opts.alloc = &alloc;
  opts.signal_graph = g;
  opts.retention = CFC_STACK_DESTROY_ON_PUSH;

  rc = cfc_router_create(&vops, &opts, &r);
  if (rc == CFC_OK) {
    rc = cfc_router_register(r, "/home", router_spy_factory_cb, &sctx);
  }
  if (rc == CFC_OK) {
    rc = cfc_router_register(r, "/users/:id", router_spy_factory_cb, &sctx);
  }
  if (rc == CFC_OK) {
    memset(&redir, 0, sizeof(redir));
    redir.match_to = "/legacy";
    redir.action = CFC_GUARD_REDIRECT;
    redir.redirect_to = "/users/7?tab=profile#sec";
    rc = cfc_router_add_can_activate_guard(r, mock_guard_cb, &redir);
  }
  if (rc == CFC_OK) {
    rc = cfc_router_navigate(r, "/home");
  }
  if (rc == CFC_OK) {
    rc = cfc_router_navigate(r, "/legacy");
  }
  if (rc == CFC_OK) {
    rc = cfc_predictive_back_create(&alloc, NULL, &pb);
  }
  if (rc == CFC_OK) {
    rc = cfc_predictive_back_bind_router(pb, r);
  }
  if (rc == CFC_OK) {
    rc = cfc_predictive_back_on_pointer_down(pb, 4.0f, 100.0f);
  }
  if (rc == CFC_OK) {
    rc = cfc_predictive_back_on_pointer_move(pb, 200.0f, 100.0f);
  }
  if (rc == CFC_OK) {
    rc = cfc_predictive_back_on_pointer_up(pb, 220.0f, 100.0f, &committed);
  }
  if (rc == CFC_OK) {
    rc = cfc_router_forward(r);
  }

  cr = cfc_predictive_back_destroy(&pb);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_router_destroy(&r);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_signal_graph_destroy(&g);
  rc = rc != CFC_OK ? rc : cr;
  return cfc_greatest_oom_rc(rc);
}

/** @brief Verifies router view-lifecycle spy order, float sanity & OOM sweeps.
 */
TEST test_router_greatest_oom_sweeps_spy_and_float(void) {
  greatest_spy_t spy;
  cfc_predictive_back_t *pb = NULL;
  float prog = 0.0f;

  /* 1. Verify exact view mount/unmount/destroy sequence via greatest_spy_t */
  OOM_RESET();
  SPY_INIT(&spy);
  TRY(sweep_router_greatest_oom_target(&spy));
  ASSERT_NO_LEAKS();
  ASSERT_SPY_CSV(&spy, "CREATE,MOUNT,CREATE,UNMOUNT,MOUNT,DESTROY,CREATE,"
                       "UNMOUNT,MOUNT,DESTROY,CREATE,UNMOUNT,MOUNT,DESTROY,"
                       "UNMOUNT,DESTROY");

  /* 2. Verify predictive-back normalized float progress with ASSERT_FINITE */
  ASSERT_ENUM_EQ(CFC_OK, cfc_predictive_back_create(NULL, NULL, &pb),
                 cfc_greatest_error_str);
  ASSERT_ENUM_EQ(CFC_OK, cfc_predictive_back_on_pointer_down(pb, 2.0f, 50.0f),
                 cfc_greatest_error_str);
  ASSERT_ENUM_EQ(CFC_OK, cfc_predictive_back_on_pointer_move(pb, 182.0f, 50.0f),
                 cfc_greatest_error_str);
  ASSERT_ENUM_EQ(CFC_OK, cfc_predictive_back_get_progress(pb, &prog),
                 cfc_greatest_error_str);
  ASSERT_FINITE((double)prog);
  EXPECT_IN_RANGE(0.5, (double)prog, 0.05);
  ASSERT_ENUM_EQ(CFC_OK, cfc_predictive_back_destroy(&pb),
                 cfc_greatest_error_str);

  /* 3. Sticky and single-shot tracked OOM sweeps */
  ASSERT_OOM_SWEEP(sweep_router_greatest_oom_target, NULL, 1);
  ASSERT_OOM_SWEEP(sweep_router_greatest_oom_target, NULL, 0);
  PASS();
}

/** @brief Phase 4 router and predictive back fault-injection suite. */
SUITE(router_faults_suite) {
  RUN_TEST(test_router_and_predictive_back_oom_and_fault_matrix);
  RUN_TEST(test_router_remaining_edge_branches);
  RUN_TEST(test_router_cleanup_and_rollback_regressions);
  RUN_TEST(test_router_greatest_oom_sweeps_spy_and_float);
}
#endif /* !CFC_NO_SIGNALS */
