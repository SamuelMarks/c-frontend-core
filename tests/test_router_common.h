/**
 * @file test_router_common.h
 * @brief Shared view fakes, history bridge recorders, route guards, and
 * fault-injection allocators for `test_router.c` and `test_router_faults.c`.
 */

#ifndef CFC_TEST_ROUTER_COMMON_H
#define CFC_TEST_ROUTER_COMMON_H

/* clang-format off */
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "greatest.h"
#include "cfc/cfc.h"
#include "test_oom_common.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

#ifndef CFC_NO_SIGNALS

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

/** @brief Custom state payload tracking destructor calls. */
typedef struct mock_state {
  /** @brief Incremented when state destructor fires. */
  int destroyed_count;
  /** @brief Return code from state destructor. */
  cfc_error_e fail_rc;
} mock_state_t;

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
 * @brief Mock view mount callback.
 * @param host_container Host container pointer.
 * @param view View pointer.
 * @param adapter_ctx Mock view context pointer.
 * @return CFC_OK or simulated error.
 */
CFC_NO_DISCARD cfc_error_e mock_mount_cb(void *host_container, void *view,
                                         void *adapter_ctx);

/**
 * @brief Mock view unmount callback.
 * @param host_container Host container pointer.
 * @param view View pointer.
 * @param adapter_ctx Mock view context pointer.
 * @return CFC_OK or simulated error.
 */
CFC_NO_DISCARD cfc_error_e mock_unmount_cb(void *host_container, void *view,
                                           void *adapter_ctx);

/**
 * @brief Mock view destroy callback.
 * @param view View pointer.
 * @param adapter_ctx Mock view context pointer.
 * @return CFC_OK or simulated error.
 */
CFC_NO_DISCARD cfc_error_e mock_destroy_cb(void *view, void *adapter_ctx);

/**
 * @brief Standard mock route factory recording request fields onto mock_view_t.
 * @param req Matched route request.
 * @param userdata Mock view context pointer.
 * @param out_view Output view pointer.
 * @return CFC_OK or simulated error.
 */
CFC_NO_DISCARD cfc_error_e mock_route_factory(const cfc_route_request_t *req,
                                              void *userdata, void **out_view);

/**
 * @brief Headless route factory producing a NULL view pointer.
 * @param req Matched route request.
 * @param userdata Unused.
 * @param out_view Output view pointer set to NULL.
 * @return CFC_OK.
 */
CFC_NO_DISCARD cfc_error_e headless_null_factory(const cfc_route_request_t *req,
                                                 void *userdata,
                                                 void **out_view);

/**
 * @brief Mock navigation state destructor callback.
 * @param state Pointer to mock_state_t.
 * @return CFC_OK or simulated error.
 */
CFC_NO_DISCARD cfc_error_e mock_state_dtor(void *state);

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
                                         size_t redirect_buf_cap);

/**
 * @brief Mock history pushState callback.
 * @param escaped_uri Escaped URI string.
 * @param bridge_ctx Pointer to mock_bridge_log_t.
 * @return CFC_OK or simulated error.
 */
CFC_NO_DISCARD cfc_error_e mock_bridge_push(const char *escaped_uri,
                                            void *bridge_ctx);

/**
 * @brief Mock history replaceState callback.
 * @param escaped_uri Escaped URI string.
 * @param bridge_ctx Pointer to mock_bridge_log_t.
 * @return CFC_OK or simulated error.
 */
CFC_NO_DISCARD cfc_error_e mock_bridge_replace(const char *escaped_uri,
                                               void *bridge_ctx);

/**
 * @brief Fault-injecting malloc callback.
 * @param ctx Pointer to router_fault_alloc_t.
 * @param size Bytes requested.
 * @param out_ptr Output pointer.
 * @return CFC_OK or CFC_ERR_NOMEM.
 */
CFC_NO_DISCARD cfc_error_e fault_malloc_cb(void *ctx, size_t size,
                                           void **out_ptr);

/**
 * @brief Fault-injecting realloc callback.
 * @param ctx Pointer to router_fault_alloc_t.
 * @param ptr Existing pointer.
 * @param new_size New byte size.
 * @param out_ptr Output pointer.
 * @return CFC_OK or CFC_ERR_NOMEM.
 */
CFC_NO_DISCARD cfc_error_e fault_realloc_cb(void *ctx, void *ptr,
                                            size_t new_size, void **out_ptr);

/**
 * @brief Fault-injecting free callback.
 * @param ctx Pointer to router_fault_alloc_t.
 * @param ptr Pointer to free.
 * @return CFC_OK or CFC_ERR_IO.
 */
CFC_NO_DISCARD cfc_error_e fault_free_cb(void *ctx, void *ptr);

/**
 * @brief Inspector factory verifying all cfc_route_request_t accessors.
 * @param req Matched route request.
 * @param userdata Hit counter pointer.
 * @param out_view Output view pointer.
 * @return CFC_OK or CFC_ERR_VALIDATION.
 */
CFC_NO_DISCARD cfc_error_e test_inspector_route_factory(
    const cfc_route_request_t *req, void *userdata, void **out_view);

#endif /* !CFC_NO_SIGNALS */

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_TEST_ROUTER_COMMON_H */
