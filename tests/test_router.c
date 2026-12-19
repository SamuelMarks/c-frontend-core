/**
 * @file test_router.c
 * @brief Core URI normalizer, stack retention, route guards, history bridge,
 * and predictive back gesture unit tests for Phase 4 (`cfc/router.h` and
 * `cfc/predictive_back.h`).
 */

/* clang-format off */
#define GREATEST_IMPLEMENTATION
#include "test_router_common.h"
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

/**
 * @brief Mock view mount callback.
 * @param host_container Host container pointer.
 * @param view View pointer.
 * @param adapter_ctx Mock view context pointer.
 * @return CFC_OK or simulated error.
 */
CFC_NO_DISCARD cfc_error_e mock_mount_cb(void *host_container, void *view,
                                         void *adapter_ctx) {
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
CFC_NO_DISCARD cfc_error_e mock_unmount_cb(void *host_container, void *view,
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
CFC_NO_DISCARD cfc_error_e mock_destroy_cb(void *view, void *adapter_ctx) {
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
CFC_NO_DISCARD cfc_error_e mock_route_factory(const cfc_route_request_t *req,
                                              void *userdata, void **out_view) {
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
CFC_NO_DISCARD cfc_error_e headless_null_factory(const cfc_route_request_t *req,
                                                 void *userdata,
                                                 void **out_view) {
  *out_view = NULL;
  return (cfc_error_e)((int)CFC_OK + (((const void *)req == userdata) * 0));
}

/**
 * @brief Mock navigation state destructor callback.
 * @param state Pointer to mock_state_t.
 * @return CFC_OK or simulated error.
 */
CFC_NO_DISCARD cfc_error_e mock_state_dtor(void *state) {
  mock_state_t *st;
  st = (mock_state_t *)state;
  st->destroyed_count++;
  return st->fail_rc;
}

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
CFC_NO_DISCARD cfc_error_e mock_guard_cb(const char *from_path,
                                         const char *to_path, void *userdata,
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

/**
 * @brief Mock history pushState callback.
 * @param escaped_uri Escaped URI string.
 * @param bridge_ctx Pointer to mock_bridge_log_t.
 * @return CFC_OK or simulated error.
 */
CFC_NO_DISCARD cfc_error_e mock_bridge_push(const char *escaped_uri,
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
CFC_NO_DISCARD cfc_error_e mock_bridge_replace(const char *escaped_uri,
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

/**
 * @brief Fault-injecting malloc callback.
 * @param ctx Pointer to router_fault_alloc_t.
 * @param size Bytes requested.
 * @param out_ptr Output pointer.
 * @return CFC_OK or CFC_ERR_NOMEM.
 */
CFC_NO_DISCARD cfc_error_e fault_malloc_cb(void *ctx, size_t size,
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
CFC_NO_DISCARD cfc_error_e fault_realloc_cb(void *ctx, void *ptr,
                                            size_t new_size, void **out_ptr) {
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
CFC_NO_DISCARD cfc_error_e fault_free_cb(void *ctx, void *ptr) {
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
CFC_NO_DISCARD cfc_error_e test_inspector_route_factory(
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

/** @brief Phase 4 router and predictive back core test suite. */
SUITE(router_suite) {
  RUN_TEST(test_uri_normalization_percent_decode_and_matching);
  RUN_TEST(test_router_stack_retention_guards_and_signals);
  RUN_TEST(test_router_history_bridge_popstate_and_js_escaping);
  RUN_TEST(test_predictive_back_gestures_rtl_signals_and_router);
}
#endif

SUITE_EXTERN(router_faults_suite);

/**
 * @brief Standalone test runner entry point.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @return 0 if all tests pass, non-zero otherwise.
 */
int main(int argc, char **argv) {
  GREATEST_MAIN_BEGIN();
  RUN_SUITE(router_suite);
  RUN_SUITE(router_faults_suite);
  GREATEST_MAIN_END();
}
