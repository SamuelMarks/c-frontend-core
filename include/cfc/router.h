/**
 * @file router.h
 * @brief View-agnostic navigation stack, deep-link URI normalizer, route
 * pattern matcher, route guards, reactive route signals, and HTML5 History
 * platform bridge.
 */

#ifndef CFC_ROUTER_H
#define CFC_ROUTER_H

/* clang-format off */
#include <stddef.h>
#include "cfc/export.h"
#include "cfc/types.h"
#include "cfc/error.h"
#include "cfc/memory.h"
#ifndef CFC_NO_SIGNALS
#include "cfc/signals.h"
#endif
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/** @brief Default maximum redirect hop count for route guards. */
#define CFC_ROUTER_DEFAULT_MAX_REDIRECTS 8

/** @brief Maximum buffer capacity passed to guard redirect targets. */
#define CFC_ROUTER_REDIRECT_BUF_CAP 512

/**
 * @brief Stack view retention policy controlling inactive screen lifetimes.
 */
typedef enum cfc_stack_retention {
  /**
   * @brief Unmounts and destroys the previous active view when pushing a new
   * entry, recreating it via its route factory upon back/forward navigation.
   */
  CFC_STACK_DESTROY_ON_PUSH = 0,
  /**
   * @brief Unmounts the previous active view when pushing a new entry while
   * keeping the view instance alive in history until popped, pruned, replaced,
   * or destroyed.
   */
  CFC_STACK_KEEP_ALIVE_ON_PUSH = 1
} cfc_stack_retention_e;

/**
 * @brief Route guard decision enumerator.
 */
typedef enum cfc_guard_action {
  /** @brief Allow the navigation transition to proceed. */
  CFC_GUARD_ALLOW = 0,
  /** @brief Block the navigation transition with CFC_ERR_GUARD_BLOCKED. */
  CFC_GUARD_BLOCK = 1,
  /** @brief Redirect the navigation transition to redirect_buf. */
  CFC_GUARD_REDIRECT = 2
} cfc_guard_action_e;

/**
 * @brief View lifecycle adapter vtable decoupling screen instances from any
 * specific widget or DOM toolkit.
 */
typedef struct cfc_view_ops {
  /** @brief Opaque host container handle (or NULL for headless stack mode). */
  void *host_container;
  /** @brief Opaque adapter context passed to mount/unmount/destroy hooks. */
  void *adapter_ctx;
  /**
   * @brief Optional callback invoked to attach a view to host_container.
   * @param host_container Host container pointer from cfc_view_ops_t.
   * @param view View instance pointer to mount.
   * @param adapter_ctx Adapter context pointer from cfc_view_ops_t.
   * @return CFC_OK on success, or an error code.
   */
  CFC_NO_DISCARD cfc_error_e (*mount_fn)(void *host_container, void *view,
                                         void *adapter_ctx);
  /**
   * @brief Optional callback invoked to detach a view from host_container.
   * @param host_container Host container pointer from cfc_view_ops_t.
   * @param view View instance pointer to unmount.
   * @param adapter_ctx Adapter context pointer from cfc_view_ops_t.
   * @return CFC_OK on success, or an error code.
   */
  CFC_NO_DISCARD cfc_error_e (*unmount_fn)(void *host_container, void *view,
                                           void *adapter_ctx);
  /**
   * @brief Optional callback invoked to release a view instance permanently.
   * @param view View instance pointer to destroy.
   * @param adapter_ctx Adapter context pointer from cfc_view_ops_t.
   * @return CFC_OK on success, or an error code.
   */
  CFC_NO_DISCARD cfc_error_e (*destroy_fn)(void *view, void *adapter_ctx);
} cfc_view_ops_t;

/**
 * @brief Injectable platform history synchronization vtable (used by
 * Emscripten HTML5 History hooks and cross-platform tests).
 */
typedef struct cfc_router_history_bridge {
  /** @brief Opaque bridge context pointer passed to all callbacks. */
  void *bridge_ctx;
  /**
   * @brief Optional callback pushing an escaped URI onto platform history.
   * @param escaped_uri JS-escaped NUL-terminated URI string.
   * @param bridge_ctx Opaque bridge context pointer.
   * @return CFC_OK on success, or an error code.
   */
  CFC_NO_DISCARD cfc_error_e (*push_state_fn)(const char *escaped_uri,
                                              void *bridge_ctx);
  /**
   * @brief Optional callback replacing the active platform history entry.
   * @param escaped_uri JS-escaped NUL-terminated URI string.
   * @param bridge_ctx Opaque bridge context pointer.
   * @return CFC_OK on success, or an error code.
   */
  CFC_NO_DISCARD cfc_error_e (*replace_state_fn)(const char *escaped_uri,
                                                 void *bridge_ctx);
  /**
   * @brief Optional callback stepping backward in platform history.
   * @param bridge_ctx Opaque bridge context pointer.
   * @return CFC_OK on success, or an error code.
   */
  CFC_NO_DISCARD cfc_error_e (*back_fn)(void *bridge_ctx);
  /**
   * @brief Optional callback stepping forward in platform history.
   * @param bridge_ctx Opaque bridge context pointer.
   * @return CFC_OK on success, or an error code.
   */
  CFC_NO_DISCARD cfc_error_e (*forward_fn)(void *bridge_ctx);
} cfc_router_history_bridge_t;

/**
 * @brief Route view factory callback instantiating a view for a matched route.
 * @param req Matched route request handle providing path, params, query,
 * fragment, and state accessors.
 * @param userdata Opaque user pointer registered with the route.
 * @param out_view Output pointer receiving the created view (may be NULL for
 * headless routes).
 * @return CFC_OK on success, or an error code aborting navigation.
 */
typedef CFC_NO_DISCARD
    cfc_error_e (*cfc_route_factory_fn)(const cfc_route_request_t *req,
                                        void *userdata, void **out_view);

/**
 * @brief Destructor callback releasing custom navigation state payloads.
 * @param state Opaque state pointer attached to a history entry.
 * @return CFC_OK on success, or an error code.
 */
typedef CFC_NO_DISCARD
    cfc_error_e (*cfc_route_state_destructor_fn)(void *state);

/**
 * @brief Route guard callback evaluating whether a transition may proceed.
 * @param from_path Current active normalized path (or "" if stack is empty).
 * @param to_path Candidate target normalized path.
 * @param userdata Opaque user pointer registered with the guard.
 * @param out_action Output decision (CFC_GUARD_ALLOW, BLOCK, or REDIRECT).
 * @param redirect_buf Writable buffer for redirect URI when action is
 * CFC_GUARD_REDIRECT.
 * @param redirect_buf_cap Capacity in bytes of redirect_buf.
 * @return CFC_OK on success, or an error code aborting navigation.
 */
typedef CFC_NO_DISCARD cfc_error_e (*cfc_route_guard_fn)(
    const char *from_path, const char *to_path, void *userdata,
    cfc_guard_action_e *out_action, char *redirect_buf,
    size_t redirect_buf_cap);

/**
 * @brief Configuration options for creating a router instance.
 */
typedef struct cfc_router_options {
  /** @brief Optional custom allocator (NULL uses active default allocator). */
  const cfc_allocator_t *alloc;
#ifndef CFC_NO_SIGNALS
  /** @brief Optional isolated signal graph for router signals (NULL = default).
   */
  cfc_signal_graph_t *signal_graph;
#endif
  /** @brief Inactive stack view retention strategy. */
  cfc_stack_retention_e retention;
  /** @brief If CFC_TRUE, trailing slashes are significant during matching. */
  cfc_bool_e strict_trailing_slash;
  /** @brief Maximum guard redirect hops before CFC_ERR_REDIRECT_LOOP (0 = 8).
   */
  size_t max_redirect_hops;
} cfc_router_options_t;

/* ========================================================================== */
/* URI Normalization, Percent-Decoding & Route Request Accessors              */
/* ========================================================================== */

/**
 * @brief Decodes an RFC 3986 percent-encoded substring.
 * @param alloc Optional allocator (NULL uses active default allocator).
 * @param input Source character slice (must be non-NULL when input_len > 0).
 * @param input_len Number of bytes in input to decode.
 * @param plus_as_space When CFC_TRUE, '+' decodes to ' ' (query-string rule).
 * @param out_decoded Non-NULL pointer receiving heap-allocated decoded string.
 * @return CFC_OK on success, CFC_ERR_PARSE on invalid '%XX' sequence or
 * embedded NUL (%00), CFC_ERR_NOMEM on allocation failure, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_router_percent_decode(
    const cfc_allocator_t *alloc, const char *input, size_t input_len,
    cfc_bool_e plus_as_space, char **out_decoded);

/**
 * @brief Normalizes a raw path or deep-link URI into canonical path, raw query,
 * and decoded fragment components.
 * @param alloc Optional allocator (NULL uses active default allocator).
 * @param uri_or_path Non-NULL path or deep link (e.g. "myapp://host/u/1?a=2#s"
 * or "myapp://login").
 * @param strict_trailing_slash Preserve trailing '/' when CFC_TRUE.
 * @param out_path Non-NULL pointer receiving normalized path (always starts
 * with '/').
 * @param out_query Optional pointer receiving raw query substring ("" if none).
 * @param out_fragment Optional pointer receiving decoded fragment ("" if none).
 * @return CFC_OK on success, CFC_ERR_PARSE on malformed percent encoding,
 * CFC_ERR_NOMEM on OOM, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_router_normalize_uri(const cfc_allocator_t *alloc, const char *uri_or_path,
                         cfc_bool_e strict_trailing_slash, char **out_path,
                         char **out_query, char **out_fragment);

/**
 * @brief Retrieves the normalized path (excluding query and fragment) from a
 * route request.
 * @param req Non-NULL route request handle.
 * @param out_path Non-NULL pointer receiving NUL-terminated path string.
 * @return CFC_OK on success, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_route_request_get_path(
    const cfc_route_request_t *req, const char **out_path);

/**
 * @brief Retrieves the percent-decoded URL fragment (without '#') from a route
 * request.
 * @param req Non-NULL route request handle.
 * @param out_fragment Non-NULL pointer receiving NUL-terminated fragment ("" if
 * none).
 * @return CFC_OK on success, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_route_request_get_fragment(
    const cfc_route_request_t *req, const char **out_fragment);

/**
 * @brief Looks up a percent-decoded route parameter by name.
 * @param req Non-NULL route request handle.
 * @param name Non-NULL parameter name (without leading ':' or '*').
 * @param out_val Non-NULL pointer receiving value (set to NULL on not found).
 * @return CFC_OK on success, CFC_ERR_NOT_FOUND if absent, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_route_request_get_param(
    const cfc_route_request_t *req, const char *name, const char **out_val);

/**
 * @brief Retrieves the number of extracted route parameters.
 * @param req Non-NULL route request handle.
 * @param out_count Non-NULL pointer receiving parameter count.
 * @return CFC_OK on success, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_route_request_get_param_count(
    const cfc_route_request_t *req, size_t *out_count);

/**
 * @brief Retrieves a route parameter name and value pair by zero-based index.
 * @param req Non-NULL route request handle.
 * @param index Zero-based parameter index (< count).
 * @param out_key Optional pointer receiving parameter name.
 * @param out_val Non-NULL pointer receiving parameter value.
 * @return CFC_OK on success, CFC_ERR_NOT_FOUND if index >= count, or
 * CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_route_request_get_param_at(const cfc_route_request_t *req, size_t index,
                               const char **out_key, const char **out_val);

/**
 * @brief Retrieves the contiguous positional array of parameter values for
 * downstream cmn_route_factory_fn adapters.
 * @param req Non-NULL route request handle.
 * @param out_values Non-NULL pointer receiving `const char *const *` array (may
 * be NULL when count == 0).
 * @param out_count Non-NULL pointer receiving parameter count.
 * @return CFC_OK on success, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_route_request_get_positional_params(
    const cfc_route_request_t *req, const char *const **out_values,
    size_t *out_count);

/**
 * @brief Looks up a percent-decoded query string parameter by key.
 * @param req Non-NULL route request handle.
 * @param name Non-NULL query key.
 * @param out_val Non-NULL pointer receiving query value (NULL on not found).
 * @return CFC_OK on success, CFC_ERR_NOT_FOUND if absent, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_route_request_get_query(
    const cfc_route_request_t *req, const char *name, const char **out_val);

/**
 * @brief Retrieves the number of parsed query parameters.
 * @param req Non-NULL route request handle.
 * @param out_count Non-NULL pointer receiving query parameter count.
 * @return CFC_OK on success, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_route_request_get_query_count(
    const cfc_route_request_t *req, size_t *out_count);

/**
 * @brief Retrieves a parsed query parameter key/value pair by zero-based index.
 * @param req Non-NULL route request handle.
 * @param index Zero-based query index (< count).
 * @param out_key Optional pointer receiving query key.
 * @param out_val Non-NULL pointer receiving query value.
 * @return CFC_OK on success, CFC_ERR_NOT_FOUND if index >= count, or
 * CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_route_request_get_query_at(const cfc_route_request_t *req, size_t index,
                               const char **out_key, const char **out_val);

/**
 * @brief Retrieves the custom state pointer attached to the navigation request.
 * @param req Non-NULL route request handle.
 * @param out_state Non-NULL pointer receiving the state pointer (or NULL).
 * @return CFC_OK on success, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_route_request_get_state(const cfc_route_request_t *req, void **out_state);

/* ========================================================================== */
/* Router Lifecycle, Registration, Guards & Navigation Stack                  */
/* ========================================================================== */

/**
 * @brief Creates a new view-agnostic navigation router instance.
 * @param view_ops Optional view lifecycle adapter vtable (NULL = headless).
 * @param opts Optional router configuration options (NULL = defaults).
 * @param out_router Non-NULL pointer receiving the allocated router handle.
 * @return CFC_OK on success, CFC_ERR_NOMEM on OOM, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_router_create(const cfc_view_ops_t *view_ops,
                  const cfc_router_options_t *opts, cfc_router_t **out_router);

/**
 * @brief Destroys a router instance, unmounting/destroying views, states, and
 * internal signals, and sets `*router = NULL`.
 * @param router Non-NULL pointer to router handle (no-op if `*router == NULL`).
 * @return CFC_OK on success, CFC_ERR_INVAL if router is NULL, or first cleanup
 * error encountered.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_router_destroy(cfc_router_t **router);

/**
 * @brief Registers a route pattern and its view factory callback.
 * @param router Non-NULL router handle.
 * @param pattern Non-NULL route pattern (e.g. "/users/:id" or wildcard tail).
 * @param factory_fn Non-NULL view factory callback.
 * @param userdata Opaque pointer passed to factory_fn.
 * @return CFC_OK on success, CFC_ERR_NOMEM on OOM, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_router_register(cfc_router_t *router, const char *pattern,
                    cfc_route_factory_fn factory_fn, void *userdata);

/**
 * @brief Appends a can-activate route guard evaluated before entering targets.
 * @param router Non-NULL router handle.
 * @param guard_fn Non-NULL guard callback.
 * @param userdata Opaque pointer passed to guard_fn.
 * @return CFC_OK on success, CFC_ERR_NOMEM on OOM, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_router_add_can_activate_guard(
    cfc_router_t *router, cfc_route_guard_fn guard_fn, void *userdata);

/**
 * @brief Appends a can-deactivate route guard evaluated before leaving the
 * active route.
 * @param router Non-NULL router handle.
 * @param guard_fn Non-NULL guard callback.
 * @param userdata Opaque pointer passed to guard_fn.
 * @return CFC_OK on success, CFC_ERR_NOMEM on OOM, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_router_add_can_deactivate_guard(
    cfc_router_t *router, cfc_route_guard_fn guard_fn, void *userdata);

/**
 * @brief Navigates to a path or URI, pushing a new history entry and pruning
 * any forward history branch.
 * @param router Non-NULL router handle.
 * @param path_or_uri Non-NULL path or URI string.
 * @return CFC_OK on success, CFC_ERR_NOT_FOUND if unmatched,
 * CFC_ERR_GUARD_BLOCKED if blocked, CFC_ERR_REDIRECT_LOOP if redirect limit
 * exceeded, or another error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_router_navigate(cfc_router_t *router, const char *path_or_uri);

/**
 * @brief Navigates to a path or URI with an attached custom state payload.
 * @param router Non-NULL router handle.
 * @param path_or_uri Non-NULL path or URI string.
 * @param state Optional opaque state pointer passed to the route factory and
 * stored in the history entry.
 * @param state_destructor_fn Optional destructor invoked when the entry is
 * pruned, replaced, or destroyed.
 * @return CFC_OK on success, or an error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_router_navigate_with_state(
    cfc_router_t *router, const char *path_or_uri, void *state,
    cfc_route_state_destructor_fn state_destructor_fn);

/**
 * @brief Normalizes and navigates to an external deep-link URL (e.g.
 * "myapp://host/users/42?tab=bio#sec" or "myapp://login").
 * @param router Non-NULL router handle.
 * @param full_url Non-NULL deep-link URL string.
 * @return CFC_OK on success, or an error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_router_handle_deep_link(cfc_router_t *router, const char *full_url);

/**
 * @brief Pushes a prebuilt view instance directly onto the navigation stack
 * without requiring a registered route factory (parity with ui_router_push).
 * @param router Non-NULL router handle.
 * @param path Non-NULL synthetic or canonical path label (e.g. "/modal").
 * @param prebuilt_view Prebuilt view pointer (may be NULL in headless mode).
 * @return CFC_OK on success, or an error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_router_push_view(cfc_router_t *router,
                                                           const char *path,
                                                           void *prebuilt_view);

/**
 * @brief Replaces the current active history entry in-place by matching a
 * registered route (or pushes if the stack is currently empty).
 * @param router Non-NULL router handle.
 * @param path_or_uri Non-NULL path or URI string.
 * @return CFC_OK on success, or an error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_router_replace(cfc_router_t *router, const char *path_or_uri);

/**
 * @brief Replaces the current active history entry in-place with a prebuilt
 * view (or pushes if the stack is currently empty).
 * @param router Non-NULL router handle.
 * @param path Non-NULL path label.
 * @param prebuilt_view Prebuilt view pointer.
 * @return CFC_OK on success, or an error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_router_replace_view(
    cfc_router_t *router, const char *path, void *prebuilt_view);

/**
 * @brief Navigates one step backward in the history stack while retaining
 * forward history until a new branch navigation occurs.
 * @param router Non-NULL router handle.
 * @return CFC_OK on success, CFC_ERR_EMPTY_STACK if no back entry exists, or
 * another error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_router_back(cfc_router_t *router);

/**
 * @brief Navigates one step forward in the retained forward history branch.
 * @param router Non-NULL router handle.
 * @return CFC_OK on success, CFC_ERR_EMPTY_STACK if no forward entry exists, or
 * another error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_router_forward(cfc_router_t *router);

/**
 * @brief Checks whether backward navigation is currently available.
 * @param router Non-NULL router handle.
 * @param out_can Non-NULL pointer receiving CFC_TRUE or CFC_FALSE.
 * @return CFC_OK on success, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_router_can_go_back(const cfc_router_t *router, cfc_bool_e *out_can);

/**
 * @brief Checks whether forward navigation is currently available.
 * @param router Non-NULL router handle.
 * @param out_can Non-NULL pointer receiving CFC_TRUE or CFC_FALSE.
 * @return CFC_OK on success, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_router_can_go_forward(const cfc_router_t *router, cfc_bool_e *out_can);

/**
 * @brief Retrieves the active back-stack depth up to and including the current
 * entry (0 if empty).
 * @param router Non-NULL router handle.
 * @param out_depth Non-NULL pointer receiving active stack depth.
 * @return CFC_OK on success, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_router_get_stack_depth(const cfc_router_t *router, size_t *out_depth);

/**
 * @brief Retrieves the active normalized route path.
 * @param router Non-NULL router handle.
 * @param out_path Non-NULL pointer receiving active path string (NULL on
 * empty).
 * @return CFC_OK on success, CFC_ERR_NOT_FOUND if stack is empty, or
 * CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_router_get_current_path(const cfc_router_t *router, const char **out_path);

/**
 * @brief Retrieves the currently mounted view instance pointer.
 * @param router Non-NULL router handle.
 * @param out_view Non-NULL pointer receiving active view (NULL on empty).
 * @return CFC_OK on success, CFC_ERR_NOT_FOUND if stack is empty, or
 * CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_router_get_current_view(const cfc_router_t *router, void **out_view);

#ifndef CFC_NO_SIGNALS
/**
 * @brief Retrieves the router's reactive STRING signal tracking the active
 * path ("" when stack is empty).
 * @param router Non-NULL router handle.
 * @param out_signal Non-NULL pointer receiving borrowed `cfc_signal_t *`.
 * @return CFC_OK on success, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_router_get_path_signal(
    const cfc_router_t *router, cfc_signal_t **out_signal);

/**
 * @brief Retrieves the router's reactive BOOL signal tracking can_go_back.
 * @param router Non-NULL router handle.
 * @param out_signal Non-NULL pointer receiving borrowed `cfc_signal_t *`.
 * @return CFC_OK on success, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_router_get_can_go_back_signal(
    const cfc_router_t *router, cfc_signal_t **out_signal);

/**
 * @brief Retrieves the router's reactive BOOL signal tracking can_go_forward.
 * @param router Non-NULL router handle.
 * @param out_signal Non-NULL pointer receiving borrowed `cfc_signal_t *`.
 * @return CFC_OK on success, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_router_get_can_go_forward_signal(
    const cfc_router_t *router, cfc_signal_t **out_signal);
#endif /* !CFC_NO_SIGNALS */

/* ========================================================================== */
/* Platform / Emscripten HTML5 History Synchronization Bridge                 */
/* ========================================================================== */

/**
 * @brief Escapes single quotes, backslashes, and ASCII control characters for
 * safe embedding inside JavaScript string literals (preventing JS injection).
 * @param src Non-NULL NUL-terminated input string.
 * @param dst Non-NULL output buffer.
 * @param dst_cap Capacity in bytes of dst (must be > 0).
 * @return CFC_OK on success, CFC_ERR_OVERFLOW if dst_cap is insufficient, or
 * CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_router_escape_js_string(const char *src, char *dst, size_t dst_cap);

/**
 * @brief Installs or clears a custom platform history synchronization bridge.
 * @param router Non-NULL router handle.
 * @param bridge Optional bridge vtable (copied by value; NULL clears bridge).
 * @return CFC_OK on success, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_router_set_history_bridge(
    cfc_router_t *router, const cfc_router_history_bridge_t *bridge);

/**
 * @brief Installs default platform history hooks (wires HTML5 `window.history`
 * and `popstate` listener on Emscripten; installs safe no-op bridge on native
 * targets).
 * @param router Non-NULL router handle.
 * @return CFC_OK on success, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_router_install_platform_hooks(cfc_router_t *router);

/**
 * @brief Drives router synchronization in response to an external platform
 * `popstate` or browser back/forward/URL change event without re-emitting
 * `pushState` back to the platform bridge.
 * @param router Non-NULL router handle.
 * @param uri_or_path Non-NULL target path or URI reported by the platform.
 * @return CFC_OK on success, or an error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_router_on_platform_popstate(cfc_router_t *router, const char *uri_or_path);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_ROUTER_H */
