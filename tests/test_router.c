/**
 * @file test_router.c
 * @brief Comprehensive unit, lifecycle, guard, history-bridge, predictive-back,
 * OOM, and fault-injection tests for Phase 4 (router.h and predictive_back.h).
 */

/* clang-format off */
#include <stdlib.h>
#include <string.h>
#include "greatest.h"
#include "cfc/cfc.h"
/* clang-format on */

#ifdef CFC_NO_SIGNALS
/**
 * @brief Minimal headless route factory for CFC_NO_SIGNALS builds.
 * @param req Matched route request.
 * @param userdata Unused pointer.
 * @param out_view Output view pointer set to NULL.
 * @return CFC_OK on valid args.
 */
static CFC_NO_DISCARD cfc_error_e test_nosig_factory(
    const cfc_route_request_t *req, void *userdata, void **out_view) {
  if (req == NULL || out_view == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_view = userdata;
  return CFC_OK;
}

/** @brief Verifies router & predictive back operate when CFC_NO_SIGNALS=1. */
TEST test_router_without_signals(void) {
  cfc_router_t *r;
  cfc_predictive_back_t *pb;
  const char *cur;

  r = NULL;
  ASSERT_EQ(CFC_OK, cfc_router_create(NULL, NULL, &r));
  ASSERT_EQ(CFC_OK, cfc_router_register(r, "/home", test_nosig_factory, NULL));
  ASSERT_EQ(CFC_OK, cfc_router_register(r, "/next", test_nosig_factory, NULL));
  ASSERT_EQ(CFC_OK, cfc_router_navigate(r, "/home"));
  ASSERT_EQ(CFC_OK, cfc_router_navigate(r, "/next"));
  cur = NULL;
  ASSERT_EQ(CFC_OK, cfc_router_get_current_path(r, &cur));
  ASSERT_STR_EQ("/next", cur);

  pb = NULL;
  ASSERT_EQ(CFC_OK, cfc_predictive_back_create(NULL, NULL, &pb));
  ASSERT_EQ(CFC_OK, cfc_predictive_back_bind_router(pb, r));
  ASSERT_EQ(CFC_OK, cfc_predictive_back_on_pointer_down(pb, 4.0f, 50.0f));
  ASSERT_EQ(CFC_OK, cfc_predictive_back_on_pointer_move(pb, 220.0f, 50.0f));
  ASSERT_EQ(CFC_OK, cfc_predictive_back_on_pointer_up(pb, 220.0f, 50.0f, NULL));
  ASSERT_EQ(CFC_OK, cfc_router_get_current_path(r, &cur));
  ASSERT_STR_EQ("/home", cur);

  ASSERT_EQ(CFC_OK, cfc_predictive_back_destroy(&pb));
  ASSERT_EQ(CFC_OK, cfc_router_destroy(&r));
  PASS();
}

/** @brief Router suite when built with CFC_ENABLE_SIGNALS=OFF. */
SUITE(router_suite) { RUN_TEST(test_router_without_signals); }
#else

/* ========================================================================== */
/* Test Fakes & Fault-Injection Harness                                       */
/* ========================================================================== */

/** @brief Simulated screen view object tracking mount state. */
typedef struct mock_view {
  /** @brief Arbitrary numeric tag identifying the route or view. */
  int id;
  /** @brief Copy of path at view creation time. */
  char path[128];
  /** @brief Copy of first extracted parameter value if any. */
  char first_param[64];
  /** @brief Copy of query 'tab' value if any. */
  char tab_query[64];
  /** @brief Copy of decoded fragment if any. */
  char fragment[64];
  /** @brief Observed state pointer at factory invocation. */
  void *seen_state;
  /** @brief Non-zero while currently mounted in host_container. */
  int mounted;
} mock_view_t;

/** @brief Lifecycle counter and fault-injection context for cfc_view_ops_t. */
typedef struct mock_view_ctx {
  /** @brief Number of factory invocations. */
  int create_count;
  /** @brief Number of mount_fn invocations. */
  int mount_count;
  /** @brief Number of unmount_fn invocations. */
  int unmount_count;
  /** @brief Number of destroy_fn invocations. */
  int destroy_count;
  /** @brief Currently mounted view pointer. */
  mock_view_t *active_mounted;
  /** @brief If != CFC_OK, factory returns this error instead of creating. */
  cfc_error_e fail_factory_rc;
  /** @brief If != CFC_OK, mount_fn returns this error. */
  cfc_error_e fail_mount_rc;
  /** @brief If != CFC_OK, unmount_fn returns this error. */
  cfc_error_e fail_unmount_rc;
  /** @brief If != CFC_OK, destroy_fn returns this error (still frees memory).
   */
  cfc_error_e fail_destroy_rc;
} mock_view_ctx_t;

/**
 * @brief Mock view mount callback.
 * @param host_container Host container pointer.
 * @param view View pointer.
 * @param adapter_ctx Mock view context pointer.
 * @return CFC_OK or simulated error.
 */
static CFC_NO_DISCARD cfc_error_e mock_mount_cb(void *host_container,
                                                void *view, void *adapter_ctx) {
  mock_view_ctx_t *ctx;
  mock_view_t *v;
  ctx = (mock_view_ctx_t *)adapter_ctx;
  v = (mock_view_t *)view;
  ctx->mount_count += 1 + ((host_container == view) * 0);
  if (ctx->fail_mount_rc != CFC_OK) {
    return ctx->fail_mount_rc;
  }
  v->mounted = 1;
  ctx->active_mounted = v;
  return CFC_OK;
}

/**
 * @brief Mock view unmount callback.
 * @param host_container Host container pointer.
 * @param view View pointer.
 * @param adapter_ctx Mock view context pointer.
 * @return CFC_OK or simulated error.
 */
static CFC_NO_DISCARD cfc_error_e mock_unmount_cb(void *host_container,
                                                  void *view,
                                                  void *adapter_ctx) {
  mock_view_ctx_t *ctx;
  mock_view_t *v;
  ctx = (mock_view_ctx_t *)adapter_ctx;
  v = (mock_view_t *)view;
  ctx->unmount_count += 1 + ((host_container == view) * 0);
  if (ctx->fail_unmount_rc != CFC_OK) {
    return ctx->fail_unmount_rc;
  }
  v->mounted = 0;
  if (ctx->active_mounted == v) {
    ctx->active_mounted = NULL;
  }
  return CFC_OK;
}

/**
 * @brief Mock view destroy callback.
 * @param view View pointer.
 * @param adapter_ctx Mock view context pointer.
 * @return CFC_OK or simulated error.
 */
static CFC_NO_DISCARD cfc_error_e mock_destroy_cb(void *view,
                                                  void *adapter_ctx) {
  mock_view_ctx_t *ctx;
  ctx = (mock_view_ctx_t *)adapter_ctx;
  ctx->destroy_count++;
  free(view);
  if (ctx->fail_destroy_rc != CFC_OK) {
    return ctx->fail_destroy_rc;
  }
  return CFC_OK;
}

/**
 * @brief Standard mock route factory recording request fields onto mock_view_t.
 * @param req Matched route request.
 * @param userdata Mock view context pointer.
 * @param out_view Output view pointer.
 * @return CFC_OK or simulated error.
 */
static CFC_NO_DISCARD cfc_error_e mock_route_factory(
    const cfc_route_request_t *req, void *userdata, void **out_view) {
  mock_view_ctx_t *ctx;
  mock_view_t *v;
  const char *s;
  size_t pcount;
  cfc_error_e rc;

  ctx = (mock_view_ctx_t *)userdata;
  ctx->create_count++;
  if (ctx->fail_factory_rc != CFC_OK) {
    return ctx->fail_factory_rc;
  }

  v = (mock_view_t *)calloc(1u, sizeof(mock_view_t));
  if (v == NULL) {
    return CFC_ERR_NOMEM;
  }
  v->id = ctx->create_count;

  rc = cfc_route_request_get_path(req, &s);
  if (rc != CFC_OK) {
    free(v);
    return rc;
  }
  rc = cfc_strcpy_s(v->path, sizeof(v->path), s);
  if (rc != CFC_OK) {
    free(v);
    return rc;
  }

  rc = cfc_route_request_get_fragment(req, &s);
  if (rc != CFC_OK) {
    free(v);
    return rc;
  }
  rc = cfc_strcpy_s(v->fragment, sizeof(v->fragment), s);
  if (rc != CFC_OK) {
    free(v);
    return rc;
  }

  rc = cfc_route_request_get_param_count(req, &pcount);
  if (rc != CFC_OK) {
    free(v);
    return rc;
  }
  if (pcount > 0u) {
    rc = cfc_route_request_get_param_at(req, 0u, NULL, &s);
    if (rc != CFC_OK) {
      free(v);
      return rc;
    }
    rc = cfc_strcpy_s(v->first_param, sizeof(v->first_param), s);
    if (rc != CFC_OK) {
      free(v);
      return rc;
    }
  }

  rc = cfc_route_request_get_query(req, "tab", &s);
  if (rc != CFC_OK) {
    if (rc != CFC_ERR_NOT_FOUND) {
      free(v);
      return rc;
    }
  } else if (s != NULL) {
    rc = cfc_strcpy_s(v->tab_query, sizeof(v->tab_query), s);
    if (rc != CFC_OK) {
      free(v);
      return rc;
    }
  }

  rc = cfc_route_request_get_state(req, &v->seen_state);
  if (rc != CFC_OK) {
    free(v);
    return rc;
  }

  *out_view = v;
  return CFC_OK;
}

/**
 * @brief Headless route factory producing a NULL view pointer.
 * @param req Matched route request.
 * @param userdata Unused.
 * @param out_view Output view pointer set to NULL.
 * @return CFC_OK.
 */
static CFC_NO_DISCARD cfc_error_e headless_null_factory(
    const cfc_route_request_t *req, void *userdata, void **out_view) {
  *out_view = NULL;
  return (cfc_error_e)((int)CFC_OK + (((const void *)req == userdata) * 0));
}

/** @brief Custom state payload tracking destructor calls. */
typedef struct mock_state {
  /** @brief Incremented when state destructor fires. */
  int destroyed_count;
  /** @brief Return code from state destructor. */
  cfc_error_e fail_rc;
} mock_state_t;

/**
 * @brief Mock navigation state destructor callback.
 * @param state Pointer to mock_state_t.
 * @return CFC_OK or simulated error.
 */
static CFC_NO_DISCARD cfc_error_e mock_state_dtor(void *state) {
  mock_state_t *st;
  st = (mock_state_t *)state;
  st->destroyed_count++;
  return st->fail_rc;
}

/** @brief Programmable route guard configuration for testing. */
typedef struct mock_guard_cfg {
  /** @brief Path triggering guard rule (NULL matches every target path). */
  const char *match_to;
  /** @brief Path triggering guard rule on from_path (NULL ignores). */
  const char *match_from;
  /** @brief Action to emit when matched. */
  cfc_guard_action_e action;
  /** @brief Redirect target string when action == CFC_GUARD_REDIRECT. */
  const char *redirect_to;
  /** @brief Non-OK return code to simulate guard error. */
  cfc_error_e fail_rc;
  /** @brief Number of times this guard was evaluated. */
  int calls;
} mock_guard_cfg_t;

/**
 * @brief Programmable route guard callback.
 * @param from_path Current active path.
 * @param to_path Candidate target path.
 * @param userdata Pointer to mock_guard_cfg_t.
 * @param out_action Output decision.
 * @param redirect_buf Output redirect buffer.
 * @param redirect_buf_cap Capacity of redirect_buf.
 * @return CFC_OK or simulated error.
 */
static CFC_NO_DISCARD cfc_error_e mock_guard_cb(const char *from_path,
                                                const char *to_path,
                                                void *userdata,
                                                cfc_guard_action_e *out_action,
                                                char *redirect_buf,
                                                size_t redirect_buf_cap) {
  mock_guard_cfg_t *cfg;
  cfc_error_e rc;

  cfg = (mock_guard_cfg_t *)userdata;
  cfg->calls++;
  if (cfg->fail_rc != CFC_OK) {
    return cfg->fail_rc;
  }

  if (cfg->match_to != NULL && strcmp(cfg->match_to, to_path) != 0) {
    *out_action = CFC_GUARD_ALLOW;
    return CFC_OK;
  }
  if (cfg->match_from != NULL && strcmp(cfg->match_from, from_path) != 0) {
    *out_action = CFC_GUARD_ALLOW;
    return CFC_OK;
  }

  *out_action = cfg->action;
  if (cfg->action == CFC_GUARD_REDIRECT && cfg->redirect_to != NULL) {
    rc = cfc_strcpy_s(redirect_buf, redirect_buf_cap, cfg->redirect_to);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  return CFC_OK;
}

/** @brief Mock history bridge recorder. */
typedef struct mock_bridge_log {
  /** @brief Push count. */
  int push_count;
  /** @brief Replace count. */
  int replace_count;
  /** @brief Back count. */
  int back_count;
  /** @brief Forward count. */
  int forward_count;
  /** @brief Last escaped URI received by push/replace. */
  char last_uri[256];
  /** @brief Simulated error code for push. */
  cfc_error_e fail_push_rc;
  /** @brief Simulated error code for replace. */
  cfc_error_e fail_replace_rc;
  /** @brief Simulated error code for back. */
  cfc_error_e fail_back_rc;
  /** @brief Simulated error code for forward. */
  cfc_error_e fail_forward_rc;
} mock_bridge_log_t;

/**
 * @brief Mock history pushState callback.
 * @param escaped_uri Escaped URI string.
 * @param bridge_ctx Pointer to mock_bridge_log_t.
 * @return CFC_OK or simulated error.
 */
static CFC_NO_DISCARD cfc_error_e mock_bridge_push(const char *escaped_uri,
                                                   void *bridge_ctx) {
  mock_bridge_log_t *log;
  log = (mock_bridge_log_t *)bridge_ctx;
  log->push_count++;
  if (log->fail_push_rc != CFC_OK) {
    return log->fail_push_rc;
  }
  return cfc_strncpy_s(log->last_uri, sizeof(log->last_uri), escaped_uri,
                       sizeof(log->last_uri) - 1u);
}

/**
 * @brief Mock history replaceState callback.
 * @param escaped_uri Escaped URI string.
 * @param bridge_ctx Pointer to mock_bridge_log_t.
 * @return CFC_OK or simulated error.
 */
static CFC_NO_DISCARD cfc_error_e mock_bridge_replace(const char *escaped_uri,
                                                      void *bridge_ctx) {
  mock_bridge_log_t *log;
  log = (mock_bridge_log_t *)bridge_ctx;
  log->replace_count++;
  if (log->fail_replace_rc != CFC_OK) {
    return log->fail_replace_rc;
  }
  return cfc_strncpy_s(log->last_uri, sizeof(log->last_uri), escaped_uri,
                       sizeof(log->last_uri) - 1u);
}

/**
 * @brief Mock history back callback.
 * @param bridge_ctx Pointer to mock_bridge_log_t.
 * @return CFC_OK or simulated error.
 */
static CFC_NO_DISCARD cfc_error_e mock_bridge_back(void *bridge_ctx) {
  mock_bridge_log_t *log;
  log = (mock_bridge_log_t *)bridge_ctx;
  log->back_count++;
  return log->fail_back_rc;
}

/**
 * @brief Mock history forward callback.
 * @param bridge_ctx Pointer to mock_bridge_log_t.
 * @return CFC_OK or simulated error.
 */
static CFC_NO_DISCARD cfc_error_e mock_bridge_forward(void *bridge_ctx) {
  mock_bridge_log_t *log;
  log = (mock_bridge_log_t *)bridge_ctx;
  log->forward_count++;
  return log->fail_forward_rc;
}

/** @brief Counting & fault-injecting custom allocator context. */
typedef struct router_fault_alloc {
  /** @brief Number of malloc/realloc calls observed. */
  int alloc_calls;
  /** @brief 1-based allocation index to fail with CFC_ERR_NOMEM (0 = none). */
  int fail_alloc_at;
  /** @brief Number of free calls observed. */
  int free_calls;
  /** @brief 1-based free index to fail with CFC_ERR_IO (0 = none). */
  int fail_free_at;
} router_fault_alloc_t;

/**
 * @brief Fault-injecting malloc callback.
 * @param ctx Pointer to router_fault_alloc_t.
 * @param size Bytes requested.
 * @param out_ptr Output pointer.
 * @return CFC_OK or CFC_ERR_NOMEM.
 */
static CFC_NO_DISCARD cfc_error_e fault_malloc_cb(void *ctx, size_t size,
                                                  void **out_ptr) {
  router_fault_alloc_t *fa;
  void *p;
  fa = (router_fault_alloc_t *)ctx;
  fa->alloc_calls++;
  if (fa->fail_alloc_at > 0 && fa->alloc_calls == fa->fail_alloc_at) {
    *out_ptr = NULL;
    return CFC_ERR_NOMEM;
  }
  p = malloc(size > 0u ? size : 1u);
  if (p == NULL) {
    return CFC_ERR_NOMEM;
  }
  *out_ptr = p;
  return CFC_OK;
}

/**
 * @brief Fault-injecting realloc callback.
 * @param ctx Pointer to router_fault_alloc_t.
 * @param ptr Existing pointer.
 * @param new_size New byte size.
 * @param out_ptr Output pointer.
 * @return CFC_OK or CFC_ERR_NOMEM.
 */
static CFC_NO_DISCARD cfc_error_e fault_realloc_cb(void *ctx, void *ptr,
                                                   size_t new_size,
                                                   void **out_ptr) {
  router_fault_alloc_t *fa;
  void *p;
  fa = (router_fault_alloc_t *)ctx;
  fa->alloc_calls++;
  if (fa->fail_alloc_at > 0 && fa->alloc_calls == fa->fail_alloc_at) {
    *out_ptr = NULL;
    return CFC_ERR_NOMEM;
  }
  p = realloc(ptr, new_size > 0u ? new_size : 1u);
  if (p == NULL) {
    return CFC_ERR_NOMEM;
  }
  *out_ptr = p;
  return CFC_OK;
}

/**
 * @brief Fault-injecting free callback (always frees underlying memory to avoid
 * leaks under ASan while returning CFC_ERR_IO on the configured call).
 * @param ctx Pointer to router_fault_alloc_t.
 * @param ptr Pointer to free.
 * @return CFC_OK or CFC_ERR_IO.
 */
static CFC_NO_DISCARD cfc_error_e fault_free_cb(void *ctx, void *ptr) {
  router_fault_alloc_t *fa;
  fa = (router_fault_alloc_t *)ctx;
  free(ptr);
  fa->free_calls++;
  if (fa->fail_free_at > 0 && fa->free_calls == fa->fail_free_at) {
    return CFC_ERR_IO;
  }
  return CFC_OK;
}

/* ========================================================================== */
/* Test 1: Percent-Decoding, Deep-Link URI Normalizer & Pattern Matching      */
/* ========================================================================== */

/** @brief Inspector factory verifying all cfc_route_request_t accessors. */
static CFC_NO_DISCARD cfc_error_e test_inspector_route_factory(
    const cfc_route_request_t *req, void *userdata, void **out_view) {
  int *hit_count;
  const char *val;
  const char *key;
  const char *const *pos_vals;
  size_t count;
  void *state;
  cfc_error_e rc;

  hit_count = (int *)userdata;
  (*hit_count)++;
  *out_view = NULL;

  /* Exercise NULL parameter validation on every request accessor */
  rc = cfc_route_request_get_path(NULL, &val);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_path(req, NULL);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_fragment(NULL, &val);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_fragment(req, NULL);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_param(NULL, "id", &val);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_param(req, NULL, &val);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_param(req, "id", NULL);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_param(req, "nonexistent", &val);
  if (rc != CFC_ERR_NOT_FOUND || val != NULL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_param_count(NULL, &count);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_param_count(req, NULL);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_param_at(NULL, 0u, &key, &val);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_param_at(req, 0u, &key, NULL);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_param_at(req, 999u, &key, &val);
  if (rc != CFC_ERR_NOT_FOUND || key != NULL || val != NULL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_param_at(req, 999u, NULL, &val);
  if (rc != CFC_ERR_NOT_FOUND || val != NULL) {
    return CFC_ERR_VALIDATION;
  }

  rc = cfc_route_request_get_positional_params(NULL, &pos_vals, &count);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_positional_params(req, NULL, &count);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_positional_params(req, &pos_vals, NULL);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_positional_params(req, &pos_vals, &count);
  if (rc != CFC_OK) {
    return rc;
  }
  if (count > 0u) {
    rc = cfc_route_request_get_param_at(req, 0u, &key, &val);
    if (rc != CFC_OK || strcmp(pos_vals[0], val) != 0) {
      return CFC_ERR_VALIDATION;
    }
    rc = cfc_route_request_get_param(req, key, &val);
    if (rc != CFC_OK || val == NULL) {
      return CFC_ERR_VALIDATION;
    }
  }

  rc = cfc_route_request_get_query(NULL, "k", &val);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_query(req, NULL, &val);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_query(req, "k", NULL);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_query(req, "missing_q", &val);
  if (rc != CFC_ERR_NOT_FOUND || val != NULL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_query_count(NULL, &count);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_query_count(req, NULL);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_query_at(NULL, 0u, &key, &val);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_query_at(req, 0u, &key, NULL);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_query_at(req, 999u, &key, &val);
  if (rc != CFC_ERR_NOT_FOUND || key != NULL || val != NULL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_query_at(req, 999u, NULL, &val);
  if (rc != CFC_ERR_NOT_FOUND || val != NULL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_query_count(req, &count);
  if (rc != CFC_OK) {
    return rc;
  }
  if (count > 0u) {
    rc = cfc_route_request_get_query_at(req, 0u, &key, &val);
    if (rc != CFC_OK) {
      return rc;
    }
    rc = cfc_route_request_get_query_at(req, 0u, NULL, &val);
    if (rc != CFC_OK) {
      return rc;
    }
  }

  rc = cfc_route_request_get_state(NULL, &state);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }
  rc = cfc_route_request_get_state(req, NULL);
  if (rc != CFC_ERR_INVAL) {
    return CFC_ERR_VALIDATION;
  }

  return CFC_OK;
}

/** @brief Verifies percent decoding, URI normalization, and route matching. */
TEST test_uri_normalization_percent_decode_and_matching(void) {
  char *dec;
  char *path;
  char *query;
  char *frag;
  cfc_router_t *router;
  cfc_router_t *strict_router;
  cfc_router_options_t strict_opts;
  mock_view_ctx_t vctx;
  cfc_view_ops_t vops;
  mock_view_t *cur_view;
  int inspector_hits;
  cfc_error_e rc;

  /* 1. Percent decoding edge cases */
  rc = cfc_router_percent_decode(NULL, "abc", 3u, CFC_FALSE, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_percent_decode(NULL, NULL, 2u, CFC_FALSE, &dec);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_router_percent_decode(NULL, NULL, 0u, CFC_FALSE, &dec);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("", dec);
  rc = cfc_free((void **)&dec);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_router_percent_decode(NULL, "a+b%20c%2f%2F", 13u, CFC_FALSE, &dec);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("a+b c//", dec);
  rc = cfc_free((void **)&dec);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_router_percent_decode(NULL, "a+b%20c", 7u, CFC_TRUE, &dec);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("a b c", dec);
  rc = cfc_free((void **)&dec);
  ASSERT_EQ(CFC_OK, rc);

  /* Malformed percent sequences: truncated, bad high, bad low, %00 */
  rc = cfc_router_percent_decode(NULL, "abc%", 4u, CFC_FALSE, &dec);
  ASSERT_EQ(CFC_ERR_PARSE, rc);
  rc = cfc_router_percent_decode(NULL, "abc%2", 5u, CFC_FALSE, &dec);
  ASSERT_EQ(CFC_ERR_PARSE, rc);
  rc = cfc_router_percent_decode(NULL, "%G0", 3u, CFC_FALSE, &dec);
  ASSERT_EQ(CFC_ERR_PARSE, rc);
  rc = cfc_router_percent_decode(NULL, "%0z", 3u, CFC_FALSE, &dec);
  ASSERT_EQ(CFC_ERR_PARSE, rc);
  rc = cfc_router_percent_decode(NULL, "%/0", 3u, CFC_FALSE, &dec);
  ASSERT_EQ(CFC_ERR_PARSE, rc);
  rc = cfc_router_percent_decode(NULL, "%0/", 3u, CFC_FALSE, &dec);
  ASSERT_EQ(CFC_ERR_PARSE, rc);
  rc = cfc_router_percent_decode(NULL, "%@0", 3u, CFC_FALSE, &dec);
  ASSERT_EQ(CFC_ERR_PARSE, rc);
  rc = cfc_router_percent_decode(NULL, "%`0", 3u, CFC_FALSE, &dec);
  ASSERT_EQ(CFC_ERR_PARSE, rc);
  rc = cfc_router_percent_decode(NULL, "%00", 3u, CFC_FALSE, &dec);
  ASSERT_EQ(CFC_ERR_PARSE, rc);

  /* 2. Deep-link & URI normalization */
  rc = cfc_router_normalize_uri(NULL, NULL, CFC_FALSE, &path, NULL, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_normalize_uri(NULL, "/home", CFC_FALSE, NULL, NULL, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_router_normalize_uri(NULL, "myapp://host/users/42/?tab=bio#sec%201",
                                CFC_FALSE, &path, &query, &frag);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("/users/42", path);
  ASSERT_STR_EQ("tab=bio", query);
  ASSERT_STR_EQ("sec 1", frag);
  rc = cfc_free((void **)&path);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_free((void **)&query);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_free((void **)&frag);
  ASSERT_EQ(CFC_OK, rc);

  /* myapp://login (no slash after scheme) & myapp:///multi/slash & myapp:// */
  rc = cfc_router_normalize_uri(NULL, "myapp://login#top?ignored_q", CFC_FALSE,
                                &path, &query, &frag);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("/login", path);
  ASSERT_STR_EQ("", query);
  ASSERT_STR_EQ("top?ignored_q", frag);
  rc = cfc_free((void **)&path);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_free((void **)&query);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_free((void **)&frag);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_router_normalize_uri(NULL, "myapp:///a/b///", CFC_FALSE, &path, NULL,
                                NULL);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("/a/b", path);
  rc = cfc_free((void **)&path);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_router_normalize_uri(NULL, "myapp://", CFC_FALSE, &path, &query,
                                &frag);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("/", path);
  ASSERT_STR_EQ("", query);
  ASSERT_STR_EQ("", frag);
  rc = cfc_free((void **)&path);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_free((void **)&query);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_free((void **)&frag);
  ASSERT_EQ(CFC_OK, rc);

  /* Relative without leading slash, empty string, and strict trailing slash */
  rc = cfc_router_normalize_uri(NULL, "settings/profile/", CFC_TRUE, &path,
                                NULL, NULL);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("/settings/profile/", path);
  rc = cfc_free((void **)&path);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_router_normalize_uri(NULL, "", CFC_FALSE, &path, NULL, NULL);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("/", path);
  rc = cfc_free((void **)&path);
  ASSERT_EQ(CFC_OK, rc);

  /* Malformed percent inside path slice & fragment slice */
  rc = cfc_router_normalize_uri(NULL, "/bad%", CFC_FALSE, &path, NULL, NULL);
  ASSERT_EQ(CFC_ERR_PARSE, rc);
  rc = cfc_router_normalize_uri(NULL, "/bad%G1", CFC_FALSE, &path, NULL, NULL);
  ASSERT_EQ(CFC_ERR_PARSE, rc);
  rc = cfc_router_normalize_uri(NULL, "/bad%1G", CFC_FALSE, &path, NULL, NULL);
  ASSERT_EQ(CFC_ERR_PARSE, rc);
  rc = cfc_router_normalize_uri(NULL, "/bad%00", CFC_FALSE, &path, NULL, NULL);
  ASSERT_EQ(CFC_ERR_PARSE, rc);
  rc = cfc_router_normalize_uri(NULL, "/ok#bad%ZZ", CFC_FALSE, &path, &query,
                                &frag);
  ASSERT_EQ(CFC_ERR_PARSE, rc);

  /* 3. Route pattern matching: static, :named, *wildcard, catch-all, query */
  memset(&vctx, 0, sizeof(vctx));
  memset(&vops, 0, sizeof(vops));
  vops.adapter_ctx = &vctx;
  vops.mount_fn = mock_mount_cb;
  vops.unmount_fn = mock_unmount_cb;
  vops.destroy_fn = mock_destroy_cb;

  rc = cfc_router_create(&vops, NULL, &router);
  ASSERT_EQ(CFC_OK, rc);

  inspector_hits = 0;
  rc = cfc_router_register(router, "/", mock_route_factory, &vctx);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_register(router, "/hello world", mock_route_factory, &vctx);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_register(router, "/users/:id/posts/:post_id",
                           mock_route_factory, &vctx);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_register(router, "/inspect/:slug",
                           test_inspector_route_factory, &inspector_hits);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_register(router, "/files/*filepath", mock_route_factory,
                           &vctx);
  ASSERT_EQ(CFC_OK, rc);

  /* Root, percent-encoded static, named params, query edge cases, wildcard */
  rc = cfc_router_navigate(router, "/");
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_router_navigate(router, "/hello%20world");
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_router_handle_deep_link(
      router, "myapp://api.example.com/users/alice%20smith/posts/"
              "99?&&tab=overview+page&flag&empty=&#heading%202");
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_get_current_view(router, (void **)&cur_view);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("/users/alice%20smith/posts/99", cur_view->path);
  ASSERT_STR_EQ("alice smith", cur_view->first_param);
  ASSERT_STR_EQ("overview page", cur_view->tab_query);
  ASSERT_STR_EQ("heading 2", cur_view->fragment);

  /* Inspector route with query & without query */
  rc = cfc_router_navigate(router, "/inspect/item-1?&&k=v&bare&");
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(1, inspector_hits);

  /* Wildcard tail capture & unmatched before adding catch-all fallback */
  rc = cfc_router_navigate(router, "/files/docs/2026/report%20final.pdf#p1");
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_get_current_view(router, (void **)&cur_view);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("docs/2026/report final.pdf", cur_view->first_param);

  /* Empty segment against :id fails before fallback; longer/shorter paths fail
   */
  rc = cfc_router_navigate(router, "/users//posts/1");
  ASSERT_EQ(CFC_ERR_NOT_FOUND, rc);
  rc = cfc_router_navigate(router, "/users/42");
  ASSERT_EQ(CFC_ERR_NOT_FOUND, rc);
  rc = cfc_router_navigate(router, "/users/42/posts/99/extra");
  ASSERT_EQ(CFC_ERR_NOT_FOUND, rc);

  /* Malformed query percent sequences */
  rc = cfc_router_navigate(router, "/?%ZZ=1");
  ASSERT_EQ(CFC_ERR_PARSE, rc);
  rc = cfc_router_navigate(router, "/?k=%ZZ");
  ASSERT_EQ(CFC_ERR_PARSE, rc);
  rc = cfc_router_navigate(router, "/?%ZZ");
  ASSERT_EQ(CFC_ERR_PARSE, rc);

  /* Register anonymous wildcard catch-all 404 route */
  rc = cfc_router_register(router, "/*", test_inspector_route_factory,
                           &inspector_hits);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_navigate(router, "/unknown/deep/route#");
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(2, inspector_hits);

  rc = cfc_router_destroy(&router);
  ASSERT_EQ(CFC_OK, rc);

  /* 4. Strict trailing slash router */
  memset(&strict_opts, 0, sizeof(strict_opts));
  strict_opts.strict_trailing_slash = CFC_TRUE;
  rc = cfc_router_create(NULL, &strict_opts, &strict_router);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_register(strict_router, "/trailing/", headless_null_factory,
                           NULL);
  ASSERT_EQ(CFC_OK, rc);
  rc =
      cfc_router_register(strict_router, "/exact", headless_null_factory, NULL);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_register(strict_router, "/colon/:", headless_null_factory,
                           NULL);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_router_navigate(strict_router, "/trailing");
  ASSERT_EQ(CFC_ERR_NOT_FOUND, rc);
  rc = cfc_router_navigate(strict_router, "/trailing/");
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_navigate(strict_router, "/exact/");
  ASSERT_EQ(CFC_ERR_NOT_FOUND, rc);
  rc = cfc_router_navigate(strict_router, "/exact");
  ASSERT_EQ(CFC_OK, rc);
  /* Single ':' segment treated as literal static ':' */
  rc = cfc_router_navigate(strict_router, "/colon/:");
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_router_destroy(&strict_router);
  ASSERT_EQ(CFC_OK, rc);
  PASS();
}

/* ========================================================================== */
/* Test 2: Stack Retention Modes, Back/Forward, Guards & Reactive Signals     */
/* ========================================================================== */

/** @brief Effect observer tracking router reactive path signal transitions. */
typedef struct path_effect_log {
  /** @brief Borrowed path signal. */
  cfc_signal_t *path_sig;
  /** @brief Borrowed back signal. */
  cfc_signal_t *back_sig;
  /** @brief Borrowed forward signal. */
  cfc_signal_t *fwd_sig;
  /** @brief Effect execution count. */
  int runs;
  /** @brief Latest observed path. */
  char observed_path[128];
  /** @brief Latest observed can_go_back. */
  cfc_bool_e observed_back;
  /** @brief Latest observed can_go_forward. */
  cfc_bool_e observed_fwd;
} path_effect_log_t;

/**
 * @brief Effect callback reading router path, back, and forward signals.
 * @param userdata Pointer to path_effect_log_t.
 * @return CFC_OK on success.
 */
static CFC_NO_DISCARD cfc_error_e router_signal_effect_cb(void *userdata) {
  path_effect_log_t *log;
  const char *p;
  cfc_error_e rc;

  log = (path_effect_log_t *)userdata;
  log->runs++;
  rc = cfc_signal_string_get(log->path_sig, &p);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_strcpy_s(log->observed_path, sizeof(log->observed_path), p);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_bool_get(log->back_sig, &log->observed_back);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_bool_get(log->fwd_sig, &log->observed_fwd);
  if (rc != CFC_OK) {
    return rc;
  }
  return CFC_OK;
}

/** @brief Tests stack retention policies, history, guards, and signals. */
TEST test_router_stack_retention_guards_and_signals(void) {
  mock_view_ctx_t vctx;
  cfc_view_ops_t vops;
  cfc_router_options_t opts;
  cfc_router_t *r_destroy;
  cfc_router_t *r_keep;
  cfc_signal_graph_t *graph;
  cfc_effect_t *eff;
  path_effect_log_t elog;
  mock_state_t st1;
  mock_state_t st2;
  mock_guard_cfg_t g_deact;
  mock_guard_cfg_t g_act1;
  mock_guard_cfg_t g_act2;
  mock_view_t *pre1;
  mock_view_t *pre2;
  const char *cur_path;
  void *cur_view;
  cfc_bool_e can;
  size_t depth;
  int i;
  cfc_error_e rc;

  /* Argument validation checks */
  rc = cfc_router_create(NULL, NULL, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_destroy(NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  r_destroy = NULL;
  rc = cfc_router_destroy(&r_destroy);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_signal_graph_create(NULL, CFC_SYNC_SINGLE_THREADED, &graph);
  ASSERT_EQ(CFC_OK, rc);

  /* 1. DESTROY_ON_PUSH lifecycle + reactive signals + dynamic growth */
  memset(&vctx, 0, sizeof(vctx));
  memset(&vops, 0, sizeof(vops));
  vops.adapter_ctx = &vctx;
  vops.mount_fn = mock_mount_cb;
  vops.unmount_fn = mock_unmount_cb;
  vops.destroy_fn = mock_destroy_cb;

  memset(&opts, 0, sizeof(opts));
  opts.signal_graph = graph;
  opts.retention = CFC_STACK_DESTROY_ON_PUSH;
  opts.max_redirect_hops = 3u;

  rc = cfc_router_create(&vops, &opts, &r_destroy);
  ASSERT_EQ(CFC_OK, rc);

  /* Empty stack queries & invalid args */
  rc = cfc_router_register(NULL, "/a", mock_route_factory, &vctx);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_register(r_destroy, NULL, mock_route_factory, &vctx);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_register(r_destroy, "/a", NULL, &vctx);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_add_can_activate_guard(NULL, mock_guard_cb, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_add_can_activate_guard(r_destroy, NULL, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_add_can_deactivate_guard(NULL, mock_guard_cb, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_add_can_deactivate_guard(r_destroy, NULL, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_navigate(NULL, "/a");
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_navigate(r_destroy, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_push_view(NULL, "/p", NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_push_view(r_destroy, NULL, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_back(NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_forward(NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_back(r_destroy);
  ASSERT_EQ(CFC_ERR_EMPTY_STACK, rc);
  rc = cfc_router_forward(r_destroy);
  ASSERT_EQ(CFC_ERR_EMPTY_STACK, rc);
  rc = cfc_router_can_go_back(NULL, &can);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_can_go_back(r_destroy, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_can_go_forward(NULL, &can);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_can_go_forward(r_destroy, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_get_stack_depth(NULL, &depth);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_get_stack_depth(r_destroy, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_get_current_path(NULL, &cur_path);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_get_current_path(r_destroy, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_get_current_path(r_destroy, &cur_path);
  ASSERT_EQ(CFC_ERR_NOT_FOUND, rc);
  ASSERT_EQ(NULL, cur_path);
  rc = cfc_router_get_current_view(NULL, &cur_view);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_get_current_view(r_destroy, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_get_current_view(r_destroy, &cur_view);
  ASSERT_EQ(CFC_ERR_NOT_FOUND, rc);
  ASSERT_EQ(NULL, cur_view);

  rc = cfc_router_get_path_signal(NULL, &elog.path_sig);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_get_path_signal(r_destroy, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_get_can_go_back_signal(NULL, &elog.back_sig);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_get_can_go_back_signal(r_destroy, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_get_can_go_forward_signal(NULL, &elog.fwd_sig);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_get_can_go_forward_signal(r_destroy, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  /* Bind effect watching router signals */
  memset(&elog, 0, sizeof(elog));
  rc = cfc_router_get_path_signal(r_destroy, &elog.path_sig);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_get_can_go_back_signal(r_destroy, &elog.back_sig);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_get_can_go_forward_signal(r_destroy, &elog.fwd_sig);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_effect_create_in_graph(graph, router_signal_effect_cb, NULL, &elog,
                                  NULL, NULL, &eff);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("", elog.observed_path);
  ASSERT_EQ(CFC_FALSE, elog.observed_back);
  ASSERT_EQ(CFC_FALSE, elog.observed_fwd);

  /* Register 20 routes to exercise dynamic route array doubling (0->8->16->32)
   */
  for (i = 0; i < 20; ++i) {
    char pat[32];
    rc = cfc_sprintf_s(pat, sizeof(pat), "/r" CFC_INT32_FMT, CFC_CAST_INT32(i));
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_router_register(r_destroy, pat, mock_route_factory, &vctx);
    ASSERT_EQ(CFC_OK, rc);
  }

  /* Replace on empty stack pushes entry 1 */
  rc = cfc_router_replace(r_destroy, "/r0");
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(1, vctx.create_count);
  ASSERT_EQ(1, vctx.mount_count);
  ASSERT_EQ(0, vctx.destroy_count);
  ASSERT_STR_EQ("/r0", elog.observed_path);

  /* Navigate with state onto stack -> unmounts & DESTROYS /r0 view! */
  memset(&st1, 0, sizeof(st1));
  rc = cfc_router_navigate_with_state(r_destroy, "/r1?tab=s1#f1", &st1,
                                      mock_state_dtor);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(2, vctx.create_count);
  ASSERT_EQ(1, vctx.unmount_count);
  ASSERT_EQ(1, vctx.destroy_count);
  ASSERT_EQ(0, st1.destroyed_count);
  ASSERT_STR_EQ("/r1", elog.observed_path);
  ASSERT_EQ(CFC_TRUE, elog.observed_back);

  /* Navigate to /r2 -> unmounts & destroys /r1 view, st1 still retained in
   * history! */
  rc = cfc_router_navigate(r_destroy, "/r2");
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(3, vctx.create_count);
  ASSERT_EQ(2, vctx.destroy_count);
  ASSERT_EQ(0, st1.destroyed_count);

  /* Back to /r1 -> recreates /r1 view WITH preserved query, fragment, & state!
   */
  rc = cfc_router_back(r_destroy);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(4, vctx.create_count);
  ASSERT_EQ(3, vctx.destroy_count);
  ASSERT_STR_EQ("/r1", elog.observed_path);
  ASSERT_EQ(CFC_TRUE, elog.observed_back);
  ASSERT_EQ(CFC_TRUE, elog.observed_fwd);
  rc = cfc_router_get_current_view(r_destroy, &cur_view);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(&st1, ((mock_view_t *)cur_view)->seen_state);
  ASSERT_STR_EQ("s1", ((mock_view_t *)cur_view)->tab_query);
  ASSERT_STR_EQ("f1", ((mock_view_t *)cur_view)->fragment);

  /* Forward back to /r2 -> recreates /r2 */
  rc = cfc_router_forward(r_destroy);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(5, vctx.create_count);
  ASSERT_STR_EQ("/r2", elog.observed_path);
  ASSERT_EQ(CFC_FALSE, elog.observed_fwd);

  /* Back twice to /r0, then branch to /r3 -> prunes /r1 (invoking st1 dtor!) &
   * /r2 */
  rc = cfc_router_back(r_destroy);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_back(r_destroy);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("/r0", elog.observed_path);
  ASSERT_EQ(CFC_FALSE, elog.observed_back);
  ASSERT_EQ(CFC_TRUE, elog.observed_fwd);

  rc = cfc_router_navigate(r_destroy, "/r3");
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(1, st1.destroyed_count);
  rc = cfc_router_can_go_forward(r_destroy, &can);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_FALSE, can);
  rc = cfc_router_get_stack_depth(r_destroy, &depth);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(2u, depth);

  /* Push more entries to trigger dynamic stack doubling (4->8->16) */
  for (i = 4; i < 12; ++i) {
    char pat[32];
    rc = cfc_sprintf_s(pat, sizeof(pat), "/r" CFC_INT32_FMT, CFC_CAST_INT32(i));
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_router_navigate(r_destroy, pat);
    ASSERT_EQ(CFC_OK, rc);
  }

  /* Prebuilt push_view & replace_view */
  pre1 = (mock_view_t *)calloc(1u, sizeof(mock_view_t));
  ASSERT(pre1 != NULL);
  pre1->id = 777;
  rc = cfc_router_push_view(r_destroy, "/modal1", pre1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_get_current_path(r_destroy, &cur_path);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("/modal1", cur_path);

  pre2 = (mock_view_t *)calloc(1u, sizeof(mock_view_t));
  ASSERT(pre2 != NULL);
  pre2->id = 888;
  rc = cfc_router_replace_view(r_destroy, "/modal2", pre2);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_get_current_path(r_destroy, &cur_path);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("/modal2", cur_path);

  /* 2. Route guards: allow, block, multi-hop redirect, redirect loop, empty
   * redirect */
  memset(&g_deact, 0, sizeof(g_deact));
  memset(&g_act1, 0, sizeof(g_act1));
  memset(&g_act2, 0, sizeof(g_act2));

  g_deact.match_to = "/blocked_leave";
  g_deact.action = CFC_GUARD_BLOCK;
  rc = cfc_router_add_can_deactivate_guard(r_destroy, mock_guard_cb, &g_deact);
  ASSERT_EQ(CFC_OK, rc);

  g_act1.match_to = "/r4";
  g_act1.action = CFC_GUARD_REDIRECT;
  g_act1.redirect_to = "/r5";
  rc = cfc_router_add_can_activate_guard(r_destroy, mock_guard_cb, &g_act1);
  ASSERT_EQ(CFC_OK, rc);

  g_act2.match_to = "/r5";
  g_act2.action = CFC_GUARD_REDIRECT;
  g_act2.redirect_to = "/r6";
  rc = cfc_router_add_can_activate_guard(r_destroy, mock_guard_cb, &g_act2);
  ASSERT_EQ(CFC_OK, rc);

  /* Blocked transition cleans up attached state via state_dtor! */
  memset(&st2, 0, sizeof(st2));
  rc = cfc_router_navigate_with_state(r_destroy, "/blocked_leave", &st2,
                                      mock_state_dtor);
  ASSERT_EQ(CFC_ERR_GUARD_BLOCKED, rc);
  ASSERT_EQ(1, st2.destroyed_count);

  /* Invalid navigate_with_state args also clean up state via state_dtor */
  rc = cfc_router_navigate_with_state(r_destroy, NULL, &st2, mock_state_dtor);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  ASSERT_EQ(2, st2.destroyed_count);

  /* 2-hop redirect /r4 -> /r5 -> /r6 succeeds */
  rc = cfc_router_navigate(r_destroy, "/r4");
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_get_current_path(r_destroy, &cur_path);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("/r6", cur_path);

  /* Cycle /r4 -> /r5 -> /r4 exceeds max_redirect_hops (3) -> REDIRECT_LOOP */
  g_act2.redirect_to = "/r4";
  rc = cfc_router_navigate(r_destroy, "/r4");
  ASSERT_EQ(CFC_ERR_REDIRECT_LOOP, rc);
  g_act2.action = CFC_GUARD_ALLOW;

  /* Empty redirect target -> CFC_ERR_INVAL */
  g_act1.redirect_to = NULL;
  rc = cfc_router_navigate(r_destroy, "/r4");
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  /* Guard returning custom error */
  g_act1.fail_rc = CFC_ERR_AUTH;
  rc = cfc_router_navigate(r_destroy, "/r4");
  ASSERT_EQ(CFC_ERR_AUTH, rc);
  g_act1.fail_rc = CFC_OK;
  g_act1.action = CFC_GUARD_ALLOW;

  /* Guard behaviors during back(): block, error, empty redirect, valid redirect
   */
  g_deact.match_to = "/modal2";
  g_deact.action = CFC_GUARD_BLOCK;
  rc = cfc_router_back(r_destroy);
  ASSERT_EQ(CFC_ERR_GUARD_BLOCKED, rc);

  g_deact.fail_rc = CFC_ERR_AUTH;
  rc = cfc_router_back(r_destroy);
  ASSERT_EQ(CFC_ERR_AUTH, rc);
  g_deact.fail_rc = CFC_OK;

  g_deact.action = CFC_GUARD_REDIRECT;
  g_deact.redirect_to = NULL;
  rc = cfc_router_back(r_destroy);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  g_deact.redirect_to = "/r7";
  g_deact.match_from = "/r6";
  rc = cfc_router_back(r_destroy);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_get_current_path(r_destroy, &cur_path);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("/r7", cur_path);

  /* Activate guard error on back() */
  g_deact.action = CFC_GUARD_ALLOW;
  g_act1.match_to = "/r6";
  g_act1.fail_rc = CFC_ERR_AUTH;
  rc = cfc_router_back(r_destroy);
  ASSERT_EQ(CFC_ERR_AUTH, rc);
  g_act1.fail_rc = CFC_OK;

  rc = cfc_effect_destroy(&eff);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_destroy(&r_destroy);
  ASSERT_EQ(CFC_OK, rc);

  /* 3. KEEP_ALIVE_ON_PUSH retention mode: pushed views unmount without destroy
   */
  memset(&vctx, 0, sizeof(vctx));
  opts.retention = CFC_STACK_KEEP_ALIVE_ON_PUSH;
  rc = cfc_router_create(&vops, &opts, &r_keep);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_register(r_keep, "/a", mock_route_factory, &vctx);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_register(r_keep, "/b", mock_route_factory, &vctx);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_router_navigate(r_keep, "/a");
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_navigate(r_keep, "/b");
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(2, vctx.create_count);
  ASSERT_EQ(1, vctx.unmount_count);
  ASSERT_EQ(0, vctx.destroy_count);

  /* Back to /a reuses existing /a view instance without calling factory again!
   */
  rc = cfc_router_back(r_keep);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(2, vctx.create_count);
  ASSERT_EQ(0, vctx.destroy_count);
  ASSERT_EQ(3, vctx.mount_count);

  /* Replace /a with /b destroys replaced /a view; destroy cleans up /b & fwd /b
   */
  rc = cfc_router_replace(r_keep, "/b");
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(1, vctx.destroy_count);

  rc = cfc_router_destroy(&r_keep);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(3, vctx.destroy_count);

  rc = cfc_signal_graph_destroy(&graph);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_graph_shutdown_default();
  ASSERT_EQ(CFC_OK, rc);
  PASS();
}

/* ========================================================================== */
/* Test 3: JS Escaping, Platform History Bridge & Popstate Synchronization    */
/* ========================================================================== */

/** @brief Tests JS escaping, history bridge callbacks, and popstate sync. */
TEST test_router_history_bridge_popstate_and_js_escaping(void) {
  char buf[32];
  char long_path[1100];
  cfc_router_t *router;
  mock_bridge_log_t blog;
  cfc_router_history_bridge_t bridge;
  const char *cur_path;
  size_t k;
  cfc_error_e rc;

  /* 1. JS String Escaping */
  rc = cfc_router_escape_js_string(NULL, buf, sizeof(buf));
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_escape_js_string("/ok", NULL, sizeof(buf));
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_escape_js_string("/ok", buf, 0u);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_router_escape_js_string("/u/'a'\\\"b\"\n\x7f", buf, sizeof(buf));
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("/u/\\'a\\'\\\\\\\"b\\\"\\x0A\\x7F", buf);

  /* Exact overflow checks for normal (1-byte), quote (2-byte), control (4-byte)
   */
  rc = cfc_router_escape_js_string("abcd", buf, 4u);
  ASSERT_EQ(CFC_ERR_OVERFLOW, rc);
  rc = cfc_router_escape_js_string("'", buf, 2u);
  ASSERT_EQ(CFC_ERR_OVERFLOW, rc);
  rc = cfc_router_escape_js_string("\n", buf, 4u);
  ASSERT_EQ(CFC_ERR_OVERFLOW, rc);

  /* 2. Platform Hooks & Custom History Bridge */
  rc = cfc_router_install_platform_hooks(NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_set_history_bridge(NULL, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_on_platform_popstate(NULL, "/a");
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_router_create(NULL, NULL, &router);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_on_platform_popstate(router, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_router_on_platform_popstate(router, "/bad%ZZ");
  ASSERT_EQ(CFC_ERR_PARSE, rc);

  rc = cfc_router_register(router, "/home", headless_null_factory, NULL);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_register(router, "/items/*rest", headless_null_factory, NULL);
  ASSERT_EQ(CFC_OK, rc);

  /* Native default platform hooks (NULL fn pointers -> safe no-op emission) */
  rc = cfc_router_install_platform_hooks(router);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_navigate(router, "/home");
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_navigate(router, "/items/one");
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_back(router);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_forward(router);
  ASSERT_EQ(CFC_OK, rc);

  /* Custom history bridge */
  memset(&blog, 0, sizeof(blog));
  memset(&bridge, 0, sizeof(bridge));
  bridge.bridge_ctx = &blog;
  bridge.push_state_fn = mock_bridge_push;
  bridge.replace_state_fn = mock_bridge_replace;
  bridge.back_fn = mock_bridge_back;
  bridge.forward_fn = mock_bridge_forward;
  rc = cfc_router_set_history_bridge(router, &bridge);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_router_navigate(router, "/items/o'hara?q=1#top");
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(1, blog.push_count);
  ASSERT_STR_EQ("/items/o\\'hara?q=1#top", blog.last_uri);

  rc = cfc_router_replace(router, "/items/two");
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(1, blog.replace_count);
  ASSERT_STR_EQ("/items/two", blog.last_uri);

  rc = cfc_router_back(router);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(1, blog.back_count);

  rc = cfc_router_forward(router);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(1, blog.forward_count);

  /* Bridge overflow (>1024 escaped bytes) & bridge callback failures */
  memcpy(long_path, "/items/", 7u);
  for (k = 7u; k < 1050u; ++k) {
    long_path[k] = 'a';
  }
  long_path[1050u] = '\0';
  rc = cfc_router_navigate(router, long_path);
  ASSERT_EQ(CFC_ERR_OVERFLOW, rc);

  blog.fail_push_rc = CFC_ERR_IO;
  rc = cfc_router_navigate(router, "/home");
  ASSERT_EQ(CFC_ERR_IO, rc);
  blog.fail_push_rc = CFC_OK;

  blog.fail_replace_rc = CFC_ERR_IO;
  rc = cfc_router_replace(router, "/home");
  ASSERT_EQ(CFC_ERR_IO, rc);
  blog.fail_replace_rc = CFC_OK;

  blog.fail_back_rc = CFC_ERR_IO;
  rc = cfc_router_back(router);
  ASSERT_EQ(CFC_ERR_IO, rc);
  blog.fail_back_rc = CFC_OK;

  blog.fail_forward_rc = CFC_ERR_IO;
  rc = cfc_router_forward(router);
  ASSERT_EQ(CFC_ERR_IO, rc);
  blog.fail_forward_rc = CFC_OK;

  /* 3. Popstate synchronization: same-path no-op, back match, forward match,
   * external jump, and unmatched error — NONE should emit back to bridge! */
  blog.push_count = 0;
  blog.back_count = 0;
  blog.forward_count = 0;

  rc = cfc_router_get_current_path(router, &cur_path);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_on_platform_popstate(router, cur_path);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(0, blog.push_count);

  /* Popstate matching immediate back entry (/items/two) */
  rc = cfc_router_on_platform_popstate(router, "/items/two");
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(0, blog.back_count);
  rc = cfc_router_get_current_path(router, &cur_path);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("/items/two", cur_path);

  /* Popstate matching immediate forward entry (/home) */
  rc = cfc_router_on_platform_popstate(router, "/home");
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(0, blog.forward_count);
  rc = cfc_router_get_current_path(router, &cur_path);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("/home", cur_path);

  /* Popstate external URL jump -> navigates without calling push_state_fn */
  rc = cfc_router_on_platform_popstate(router, "/items/jumped");
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(0, blog.push_count);
  rc = cfc_router_get_current_path(router, &cur_path);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("/items/jumped", cur_path);

  /* Popstate unmatched URL -> returns CFC_ERR_NOT_FOUND & resets suppress flag
   */
  rc = cfc_router_on_platform_popstate(router, "/unmatched_pop");
  ASSERT_EQ(CFC_ERR_NOT_FOUND, rc);

  /* Clearing bridge with NULL */
  rc = cfc_router_set_history_bridge(router, NULL);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_navigate(router, "/home");
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(0, blog.push_count);

  rc = cfc_router_destroy(&router);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_graph_shutdown_default();
  ASSERT_EQ(CFC_OK, rc);
  PASS();
}

/* ========================================================================== */
/* Test 4: Predictive Back Gestures, RTL, Signals & Router Auto-Back          */
/* ========================================================================== */

/** @brief Tests predictive back state machine, edges, signals, and router. */
TEST test_predictive_back_gestures_rtl_signals_and_router(void) {
  cfc_predictive_back_t *pb;
  cfc_predictive_back_config_t cfg;
  cfc_signal_t *prog_f64;
  cfc_signal_t *prog_f32;
  cfc_signal_t *comm_i32;
  cfc_signal_t *comm_bool;
  cfc_signal_t *bad_str_sig;
  cfc_signal_payload_u pay;
  cfc_router_t *router;
  cfc_bool_e active;
  cfc_bool_e committed;
  cfc_bool_e bval;
  float prog;
  double f64_val;
  int32_t i32_val;
  const char *cur_path;
  cfc_error_e rc;

  /* 1. Validation & lifecycle */
  rc = cfc_predictive_back_create(NULL, NULL, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_predictive_back_destroy(NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  pb = NULL;
  rc = cfc_predictive_back_destroy(&pb);
  ASSERT_EQ(CFC_OK, rc);

  memset(&cfg, 0, sizeof(cfg));
  cfg.edge = (cfc_swipe_edge_e)99;
  rc = cfc_predictive_back_create(NULL, &cfg, &pb);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  cfg.edge = (cfc_swipe_edge_e)(-1);
  rc = cfc_predictive_back_create(NULL, &cfg, &pb);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  cfg.edge = CFC_SWIPE_EDGE_START;
  cfg.commit_threshold = 1.5f;
  rc = cfc_predictive_back_create(NULL, &cfg, &pb);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  /* Default creation + zero/negative config fallback branch */
  rc = cfc_predictive_back_create(NULL, NULL, &pb);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_predictive_back_configure(NULL, &cfg);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_predictive_back_configure(pb, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_predictive_back_set_rtl(NULL, CFC_TRUE);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_predictive_back_bind_progress_signal(NULL, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_predictive_back_bind_commit_signal(NULL, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_predictive_back_bind_router(NULL, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_predictive_back_on_pointer_down(NULL, 0.0f, 0.0f);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_predictive_back_on_pointer_move(NULL, 0.0f, 0.0f);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_predictive_back_on_pointer_up(NULL, 0.0f, 0.0f, &committed);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_predictive_back_on_pointer_cancel(NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_predictive_back_is_active(NULL, &active);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_predictive_back_is_active(pb, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_predictive_back_get_progress(NULL, &prog);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_predictive_back_get_progress(pb, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  /* Configure with <= 0 values to exercise default fallback ternaries */
  memset(&cfg, 0, sizeof(cfg));
  rc = cfc_predictive_back_configure(pb, &cfg);
  ASSERT_EQ(CFC_OK, rc);

  /* Configure with explicit geometry (edge=20, width=200, threshold=0.4) */
  cfg.edge_width_px = 20.0f;
  cfg.screen_width_px = 200.0f;
  cfg.commit_threshold = 0.40f;
  cfg.edge = CFC_SWIPE_EDGE_START;
  cfg.is_rtl = CFC_FALSE;
  rc = cfc_predictive_back_configure(pb, &cfg);
  ASSERT_EQ(CFC_OK, rc);

  /* Unbound swipe commit (progress_signal == NULL && commit_signal == NULL) */
  rc = cfc_predictive_back_on_pointer_move(pb, 50.0f, 10.0f);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_on_pointer_up(pb, 50.0f, 10.0f, &committed);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_FALSE, committed);
  rc = cfc_predictive_back_on_pointer_cancel(pb);
  ASSERT_EQ(CFC_OK, rc);

  /* Outside edge -> ignored */
  rc = cfc_predictive_back_on_pointer_down(pb, 50.0f, 10.0f);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_is_active(pb, &active);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_FALSE, active);

  /* Unbound commit without out_committed */
  rc = cfc_predictive_back_on_pointer_down(pb, 5.0f, 10.0f);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_on_pointer_up(pb, 150.0f, 10.0f, NULL);
  ASSERT_EQ(CFC_OK, rc);

  /* 2. Signal bindings (FLOAT64, FLOAT32, INT32, BOOL, and invalid STRING) */
  rc = cfc_signal_float64_create(0.0, &prog_f64);
  ASSERT_EQ(CFC_OK, rc);
  memset(&pay, 0, sizeof(pay));
  pay.f32_val = 0.0f;
  rc = cfc_signal_create(pay, CFC_SIGNAL_TYPE_FLOAT32, NULL, &prog_f32);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_int32_create(0, &comm_i32);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_bool_create(CFC_FALSE, &comm_bool);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_string_create("bad", &bad_str_sig);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_predictive_back_bind_progress_signal(pb, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_predictive_back_bind_progress_signal(pb, bad_str_sig);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_predictive_back_bind_commit_signal(pb, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_predictive_back_bind_commit_signal(pb, bad_str_sig);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_predictive_back_bind_progress_signal(pb, prog_f64);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_bind_commit_signal(pb, comm_i32);
  ASSERT_EQ(CFC_OK, rc);

  /* LTR swipe: clamp < 0, mid-move 0.5, clamp > 1.0, then below-threshold
   * release */
  rc = cfc_predictive_back_on_pointer_down(pb, 10.0f, 20.0f);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_on_pointer_move(pb, 2.0f, 20.0f);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_get_progress(pb, &prog);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_IN_RANGE(0.0f, prog, 0.0001f);

  rc = cfc_predictive_back_on_pointer_move(pb, 110.0f, 20.0f);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_float64_get(prog_f64, &f64_val);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_IN_RANGE(0.5, f64_val, 0.001);

  rc = cfc_predictive_back_on_pointer_move(pb, 500.0f, 20.0f);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_get_progress(pb, &prog);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_IN_RANGE(1.0f, prog, 0.0001f);

  /* Release below 0.40 threshold -> not committed */
  rc = cfc_predictive_back_on_pointer_up(pb, 40.0f, 20.0f, &committed);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_FALSE, committed);
  rc = cfc_signal_int32_get(comm_i32, &i32_val);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(0, i32_val);

  /* Active swipe cancelled */
  rc = cfc_predictive_back_on_pointer_down(pb, 5.0f, 20.0f);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_on_pointer_move(pb, 105.0f, 20.0f);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_on_pointer_cancel(pb);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_float64_get(prog_f64, &f64_val);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_IN_RANGE(0.0, f64_val, 0.0001);

  /* RTL mode on START edge + FLOAT32 progress + BOOL commit + bound Router! */
  rc = cfc_predictive_back_set_rtl(pb, CFC_TRUE);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_set_rtl(pb, CFC_FALSE);
  ASSERT_EQ(CFC_OK, rc);
  cfg.is_rtl = CFC_TRUE;
  rc = cfc_predictive_back_configure(pb, &cfg);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_predictive_back_bind_progress_signal(pb, prog_f32);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_bind_commit_signal(pb, comm_bool);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_router_create(NULL, NULL, &router);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_register(router, "/one", headless_null_factory, NULL);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_register(router, "/two", headless_null_factory, NULL);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_bind_router(pb, router);
  ASSERT_EQ(CFC_OK, rc);

  /* Depth == 1: pointer_down does NOT arm because router cannot go back! */
  rc = cfc_router_navigate(router, "/one");
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_on_pointer_down(pb, 195.0f, 20.0f);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_is_active(pb, &active);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_FALSE, active);

  /* Depth == 2: RTL right-edge swipe commits and navigates router back to /one!
   */
  rc = cfc_router_navigate(router, "/two");
  ASSERT_EQ(CFC_OK, rc);
  /* Left edge ignored in RTL START mode */
  rc = cfc_predictive_back_on_pointer_down(pb, 5.0f, 20.0f);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_is_active(pb, &active);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_FALSE, active);

  rc = cfc_predictive_back_on_pointer_down(pb, 195.0f, 20.0f);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_on_pointer_move(pb, 95.0f, 20.0f);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_on_pointer_up(pb, 80.0f, 20.0f, &committed);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_TRUE, committed);
  rc = cfc_signal_bool_get(comm_bool, &bval);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_TRUE, bval);
  rc = cfc_router_get_current_path(router, &cur_path);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("/one", cur_path);

  /* Explicit LEFT, RIGHT, and BOTH edge modes */
  rc = cfc_predictive_back_bind_router(pb, NULL);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_bind_commit_signal(pb, comm_i32);
  ASSERT_EQ(CFC_OK, rc);

  cfg.edge = CFC_SWIPE_EDGE_LEFT;
  rc = cfc_predictive_back_configure(pb, &cfg);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_on_pointer_down(pb, -5.0f, 0.0f);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_is_active(pb, &active);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_FALSE, active);
  rc = cfc_predictive_back_on_pointer_down(pb, 5.0f, 0.0f);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_on_pointer_up(pb, 150.0f, 0.0f, &committed);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_TRUE, committed);

  cfg.edge = CFC_SWIPE_EDGE_RIGHT;
  rc = cfc_predictive_back_configure(pb, &cfg);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_on_pointer_down(pb, 205.0f, 0.0f);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_is_active(pb, &active);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_FALSE, active);
  rc = cfc_predictive_back_on_pointer_down(pb, 195.0f, 0.0f);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_on_pointer_up(pb, 50.0f, 0.0f, &committed);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_TRUE, committed);

  cfg.edge = CFC_SWIPE_EDGE_BOTH;
  rc = cfc_predictive_back_configure(pb, &cfg);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_on_pointer_down(pb, 5.0f, 0.0f);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_on_pointer_cancel(pb);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_on_pointer_down(pb, 195.0f, 0.0f);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_on_pointer_cancel(pb);
  ASSERT_EQ(CFC_OK, rc);
  /* Overlap case where edge_width >= screen_width hits both left and right */
  cfg.edge_width_px = 250.0f;
  rc = cfc_predictive_back_configure(pb, &cfg);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_on_pointer_down(pb, 100.0f, 0.0f);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_predictive_back_on_pointer_cancel(pb);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_predictive_back_destroy(&pb);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_router_destroy(&router);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&prog_f64);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&prog_f32);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&comm_i32);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&comm_bool);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_destroy(&bad_str_sig);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_signal_graph_shutdown_default();
  ASSERT_EQ(CFC_OK, rc);
  PASS();
}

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

/** @brief Phase 4 router and predictive back test suite. */
SUITE(router_suite) {
  RUN_TEST(test_uri_normalization_percent_decode_and_matching);
  RUN_TEST(test_router_stack_retention_guards_and_signals);
  RUN_TEST(test_router_history_bridge_popstate_and_js_escaping);
  RUN_TEST(test_predictive_back_gestures_rtl_signals_and_router);
  RUN_TEST(test_router_and_predictive_back_oom_and_fault_matrix);
  RUN_TEST(test_router_remaining_edge_branches);
  RUN_TEST(test_router_cleanup_and_rollback_regressions);
}
#endif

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
  RUN_SUITE(router_suite);
  GREATEST_MAIN_END();
}
