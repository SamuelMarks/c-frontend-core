/**
 * @file router_internal.h
 * @brief Internal shared structures and helper prototypes for router_match.c,
 * router_stack.c, and router_wasm.c.
 */

#ifndef CFC_ROUTER_INTERNAL_H
#define CFC_ROUTER_INTERNAL_H

/* clang-format off */
#include <stddef.h>
#include "cfc/router.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Key/value string pair used for route parameters and query parameters.
 */
typedef struct cfc_route_kv {
  /** @brief Heap-allocated NUL-terminated parameter key. */
  char *key;
  /** @brief Heap-allocated NUL-terminated parameter value. */
  char *val;
} cfc_route_kv_t;

/**
 * @brief Concrete representation of an active route match request.
 */
struct cfc_route_request {
  /** @brief Allocator used to allocate request strings and arrays. */
  const cfc_allocator_t *alloc;
  /** @brief Normalized route path (excluding query and fragment). */
  char *path;
  /** @brief Decoded URL fragment ("" if absent). */
  char *fragment;
  /** @brief Extracted route parameter key/value pairs. */
  cfc_route_kv_t *params;
  /** @brief Contiguous positional array of parameter value pointers. */
  const char **param_values;
  /** @brief Number of extracted route parameters. */
  size_t param_count;
  /** @brief Parsed query parameter key/value pairs. */
  cfc_route_kv_t *queries;
  /** @brief Number of parsed query parameters. */
  size_t query_count;
  /** @brief Custom navigation state pointer associated with the transition. */
  void *state;
};

/**
 * @brief Registered route pattern record.
 */
typedef struct cfc_route_def {
  /** @brief Normalized pattern string (e.g. "/users/:id" or wildcard tail). */
  char *pattern;
  /** @brief View instantiation factory callback. */
  cfc_route_factory_fn factory_fn;
  /** @brief User data passed to factory_fn. */
  void *userdata;
} cfc_route_def_t;

/**
 * @brief Registered route guard callback record.
 */
typedef struct cfc_route_guard_entry {
  /** @brief Guard callback function pointer. */
  cfc_route_guard_fn guard_fn;
  /** @brief Opaque user context pointer passed to guard_fn. */
  void *userdata;
} cfc_route_guard_entry_t;

/**
 * @brief Navigation stack history entry supporting back/forward traversal.
 */
typedef struct cfc_history_entry {
  /** @brief Full normalized URI (path + optional `?query` + optional `#frag`).
   */
  char *full_uri;
  /** @brief Normalized path component (excluding query and fragment). */
  char *path;
  /** @brief Instantiated view pointer (NULL when destroyed on push or
   * headless). */
  void *view;
  /** @brief Whether this entry was created via prebuilt push_view/replace_view.
   */
  cfc_bool_e is_prebuilt;
  /** @brief Custom state pointer attached to this entry. */
  void *state;
  /** @brief Optional state destructor callback. */
  cfc_route_state_destructor_fn state_destructor_fn;
} cfc_history_entry_t;

/**
 * @brief Concrete view-agnostic router state structure.
 */
struct cfc_router {
  /** @brief Value-copied custom allocator vtable when `alloc != NULL`. */
  cfc_allocator_t custom_alloc;
  /** @brief Custom allocator pointer (`&custom_alloc`, or NULL for default). */
  const cfc_allocator_t *alloc;
  /** @brief View mount/unmount/destroy adapter callbacks. */
  cfc_view_ops_t view_ops;
  /** @brief Inactive stack view retention mode. */
  cfc_stack_retention_e retention;
  /** @brief Whether trailing slashes are treated as distinct during matching.
   */
  cfc_bool_e strict_trailing_slash;
  /** @brief Maximum redirect hops permitted per navigation call. */
  size_t max_redirect_hops;

  /** @brief Dynamic array of registered route definitions. */
  cfc_route_def_t *routes;
  /** @brief Number of registered routes. */
  size_t route_count;
  /** @brief Allocated capacity of routes array. */
  size_t route_cap;

  /** @brief Dynamic array of can-activate guards. */
  cfc_route_guard_entry_t *activate_guards;
  /** @brief Number of can-activate guards. */
  size_t activate_guard_count;

  /** @brief Dynamic array of can-deactivate guards. */
  cfc_route_guard_entry_t *deactivate_guards;
  /** @brief Number of can-deactivate guards. */
  size_t deactivate_guard_count;

  /** @brief Dynamic array of navigation history entries. */
  cfc_history_entry_t *stack;
  /** @brief Total entries in stack (including retained forward branch). */
  size_t stack_total;
  /** @brief Allocated capacity of stack array. */
  size_t stack_cap;
  /** @brief Active entry index + 1 (0 when stack is empty). */
  size_t active_depth;

#ifndef CFC_NO_SIGNALS
  /** @brief Reactive STRING signal tracking current path ("" when empty). */
  cfc_signal_t *path_signal;
  /** @brief Reactive BOOL signal tracking can_go_back. */
  cfc_signal_t *can_go_back_signal;
  /** @brief Reactive BOOL signal tracking can_go_forward. */
  cfc_signal_t *can_go_forward_signal;
#endif

  /** @brief Whether a platform history bridge is currently installed. */
  cfc_bool_e has_history_bridge;
  /** @brief Installed platform history bridge vtable. */
  cfc_router_history_bridge_t history_bridge;
  /** @brief Re-entrancy suppression flag while handling platform popstate. */
  cfc_bool_e suppress_bridge_emit;
};

/**
 * @brief Frees `*ptr` via `alloc` and preserves the earliest error code.
 * @param alloc Optional allocator pointer.
 * @param ptr Pointer to heap pointer (nullified).
 * @param prev_err Existing accumulated error (`CFC_OK` if none yet).
 * @return `prev_err` if non-OK, else free result.
 */
CFC_NO_DISCARD cfc_error_e cfc_router_free_acc_destroy(
    const cfc_allocator_t *alloc, void **ptr, cfc_error_e prev_err);

/**
 * @brief Accumulates a cleanup error without overwriting an earlier failure.
 * @param next_err Error returned by a cleanup step.
 * @param prev_err Existing accumulated error (`CFC_OK` if none yet).
 * @return `prev_err` if non-OK, else `next_err`.
 */
CFC_NO_DISCARD cfc_error_e cfc_router_err_acc_destroy(cfc_error_e next_err,
                                                      cfc_error_e prev_err);

/**
 * @brief Releases all owned fields inside a route request structure.
 * @param req Non-NULL route request structure to clean up in-place.
 * @return CFC_OK on success, or first allocator free error encountered.
 */
CFC_NO_DISCARD cfc_error_e
cfc_route_request_cleanup_free(cfc_route_request_t *req);

/**
 * @brief Parses a raw query string into key/value pairs on a route request.
 * @param req Non-NULL route request with req->alloc initialized.
 * @param raw_query Non-NULL raw query substring (without leading '?'; may be
 * "").
 * @return CFC_OK on success, CFC_ERR_PARSE on invalid percent encoding, or
 * CFC_ERR_NOMEM on OOM.
 */
CFC_NO_DISCARD cfc_error_e cfc_router_parse_query(cfc_route_request_t *req,
                                                  const char *raw_query);

/**
 * @brief Attempts to match a normalized pattern against a normalized path,
 * populating extracted route parameters in req when matched.
 * @param alloc Optional allocator pointer.
 * @param pattern Registered normalized route pattern.
 * @param norm_path Candidate normalized target path.
 * @param strict_trailing_slash Whether trailing '/' must match strictly.
 * @param req Non-NULL route request receiving extracted parameters on match.
 * @param out_matched Non-NULL output receiving CFC_TRUE if matched.
 * @return CFC_OK on success (including non-match), CFC_ERR_PARSE on malformed
 * percent-encoding, or CFC_ERR_NOMEM on OOM.
 */
CFC_NO_DISCARD cfc_error_e cfc_router_match_pattern(
    const cfc_allocator_t *alloc, const char *pattern, const char *norm_path,
    cfc_bool_e strict_trailing_slash, cfc_route_request_t *req,
    cfc_bool_e *out_matched);

/**
 * @brief Internal navigation entry point used by popstate synchronization.
 * @param router Non-NULL router handle.
 * @param uri_or_path Non-NULL target path or URI.
 * @param replace_current When CFC_TRUE, replaces active entry instead of push.
 * @return CFC_OK on success, or an error code.
 */
CFC_NO_DISCARD cfc_error_e cfc_router_navigate_internal(
    cfc_router_t *router, const char *uri_or_path, cfc_bool_e replace_current);

/**
 * @brief Emits a platform history bridge operation and accumulates any error
 * with `prev_err`.
 * @param router Non-NULL router handle.
 * @param full_uri Canonical URI string for push/replace operations.
 * @param op 0 = push, 1 = replace, 2 = back, 3 = forward.
 * @param prev_err Previously accumulated error (`CFC_OK` if none yet).
 * @return `prev_err` if non-OK, otherwise bridge emit result.
 */
CFC_NO_DISCARD cfc_error_e cfc_router_emit_bridge_acc_destroy(
    cfc_router_t *router, const char *full_uri, int op, cfc_error_e prev_err);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_ROUTER_INTERNAL_H */
