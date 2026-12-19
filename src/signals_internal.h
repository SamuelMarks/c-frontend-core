/**
 * @file signals_internal.h
 * @brief Internal reactive DAG node structures, ownership handoff helpers, and
 * graph propagation primitives shared across signals_graph.c and signals.c.
 */

#ifndef CFC_SIGNALS_INTERNAL_H
#define CFC_SIGNALS_INTERNAL_H

/* clang-format off */
#include <stddef.h>
#include "cfc/signals.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

#ifndef CFC_NO_SIGNALS

#ifdef CFC_TESTING
/** @brief Exports internal signal helpers in test builds for white-box tests.
 */
#define CFC_SIGNALS_INTERNAL_API CFC_EXPORT
#else
/** @brief Keeps internal signal helpers hidden in production shared builds. */
#define CFC_SIGNALS_INTERNAL_API
#endif

/** @brief Initial node pointer capacity in a signal graph. */
#define CFC_GRAPH_INITIAL_CAP ((size_t)8)

/** @brief Initial outgoing dependents capacity per graph node. */
#define CFC_NODE_DEPS_INITIAL_CAP ((size_t)4)

/**
 * @brief Internal reactive DAG node category discriminator.
 */
typedef enum cfc_node_kind {
  /** @brief Writable root/source signal node. */
  CFC_NODE_SIGNAL = 0,
  /** @brief Derived cached computed signal node. */
  CFC_NODE_COMPUTED = 1,
  /** @brief Side-effect observer node. */
  CFC_NODE_EFFECT = 2
} cfc_node_kind_e;

/** @brief Forward declaration of base DAG node. */
typedef struct cfc_graph_node cfc_graph_node_t;

/**
 * @brief Common base header embedded at offset 0 of signal, computed, and
 * effect structs.
 */
struct cfc_graph_node {
  /** @brief Owning signal graph context. */
  cfc_signal_graph_t *graph;
  /** @brief Node kind (SIGNAL, COMPUTED, or EFFECT). */
  cfc_node_kind_e kind;
  /** @brief Non-zero when node uses custom_alloc instead of graph allocator. */
  int has_node_alloc;
  /** @brief Custom node allocator vtable when has_node_alloc != 0. */
  cfc_allocator_t node_alloc;
  /** @brief Dynamic array of downstream dependent nodes. */
  cfc_graph_node_t **dependents;
  /** @brief Number of active dependents in dependents[]. */
  size_t num_dependents;
  /** @brief Allocated capacity of dependents[]. */
  size_t cap_dependents;
  /** @brief Topological DFS visit mark (0=unvisited, 1=visiting, 2=visited). */
  int mark;
  /** @brief Non-zero while this computed/effect callback is actively running.
   */
  int is_evaluating;
  /** @brief Non-zero when mutated inside an active batch transaction. */
  int batch_dirty;
  /** @brief Ensures 8-byte alignment parity with `cfc_signal_payload_u` on
   * 32-bit targets. */
  double align_pad;
};

/**
 * @brief Concrete writable signal object.
 */
struct cfc_signal {
  /** @brief Base graph node (must be first field). */
  cfc_graph_node_t base;
  /** @brief Payload type tag. */
  cfc_signal_type_e type;
  /** @brief Current stored value (owned string when TYPE_STRING). */
  cfc_signal_payload_u value;
  /** @brief Optional custom equality function. */
  cfc_equality_fn equality_fn;
  /** @brief Optional custom destructor function. */
  cfc_destructor_fn destructor_fn;
};

/**
 * @brief Concrete computed derived signal object.
 */
struct cfc_computed {
  /** @brief Base graph node (must be first field). */
  cfc_graph_node_t base;
  /** @brief Payload type tag. */
  cfc_signal_type_e type;
  /** @brief Cached derived value (owned string when TYPE_STRING). */
  cfc_signal_payload_u cached_value;
  /** @brief Non-zero once cached_value holds an initialized payload. */
  int has_cached_value;
  /** @brief Generic compute callback (or NULL if typed callback used). */
  cfc_compute_fn compute_fn;
  /** @brief Typed int32 compute callback (or NULL). */
  cfc_compute_int32_fn compute_i32_fn;
  /** @brief Typed string compute callback (or NULL). */
  cfc_compute_string_fn compute_str_fn;
  /** @brief Typed bool compute callback (or NULL). */
  cfc_compute_bool_fn compute_bool_fn;
  /** @brief User context pointer passed to compute callback. */
  void *userdata;
  /** @brief Optional custom destructor for cached_value. */
  cfc_destructor_fn destructor_fn;
};

/**
 * @brief Concrete reactive side-effect object.
 */
struct cfc_effect {
  /** @brief Base graph node (must be first field). */
  cfc_graph_node_t base;
  /** @brief Effect execution callback. */
  cfc_effect_fn effect_fn;
  /** @brief Optional cleanup callback run before re-exec and on destroy. */
  cfc_effect_cleanup_fn on_cleanup_fn;
  /** @brief User context pointer passed to callbacks. */
  void *userdata;
  /** @brief Non-zero when dispatcher was configured at creation. */
  int has_dispatcher;
  /** @brief Optional UI dispatcher used to marshal effect_fn execution. */
  cfc_ui_dispatcher_t dispatcher;
  /** @brief Non-zero once effect_fn has completed at least one run. */
  int has_run;
};

/**
 * @brief Concrete isolated reactive dependency graph context.
 */
struct cfc_signal_graph {
  /** @brief Non-zero when custom_alloc was supplied at graph creation. */
  int has_custom_alloc;
  /** @brief Custom graph allocator vtable when has_custom_alloc != 0. */
  cfc_allocator_t custom_alloc;
  /** @brief Graph synchronization mode. */
  cfc_sync_mode_e sync_mode;
  /** @brief Graph synchronization mutex handle. */
  cfc_mutex_t *mutex;
  /** @brief Dynamic array of all live nodes registered in this graph. */
  cfc_graph_node_t **nodes;
  /** @brief Number of live nodes in nodes[]. */
  size_t num_nodes;
  /** @brief Allocated element capacity of nodes[]. */
  size_t cap_nodes;
  /** @brief Currently evaluating computed or effect node (or NULL). */
  cfc_graph_node_t *current_tracker;
  /** @brief Nesting depth of active cfc_signal_batch_begin scopes. */
  size_t batch_depth;
  /** @brief Nesting depth of active cfc_signal_untracked_begin scopes. */
  size_t untracked_depth;
};

/**
 * @brief Updates `sig` with `new_val` and reports whether `sig` adopted (or
 * already holds) ownership of `new_val`.
 *
 * Used by internal subsystems (`room_dao`, `data_source`) that allocate heap
 * objects managed by `sig->destructor_fn` so pre-adoption errors (such as graph
 * mutex lock failure) allow the caller to destroy `new_val` without risking a
 * double-free on post-adoption propagation failures.
 *
 * @param sig Non-NULL target signal handle.
 * @param new_val New payload value.
 * @param out_adopted Non-NULL output set to `CFC_TRUE` if `sig->value` now owns
 * (or already pointed to) `new_val`, or `CFC_FALSE` if `sig` never adopted it.
 * @return `CFC_OK` on success, or percolated lock/clone/destructor/DAG error.
 */
CFC_SIGNALS_INTERNAL_API CFC_NO_DISCARD cfc_error_e cfc_signal_set_adopt(
    cfc_signal_t *sig, cfc_signal_payload_u new_val, cfc_bool_e *out_adopted);

/**
 * @brief Resolves the effective allocator for a node into `*out_alloc_ptr`
 * while preserving `prev_err`.
 * @param node Non-NULL graph node.
 * @param out_alloc_ptr Output receiving allocator pointer or NULL for default.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err`.
 */
CFC_NO_DISCARD cfc_error_e cfc_resolve_node_alloc_destroy(
    const cfc_graph_node_t *node, const cfc_allocator_t **out_alloc_ptr,
    cfc_error_e prev_err);

/**
 * @brief Deep-copies a payload when type is CFC_SIGNAL_TYPE_STRING.
 * @param alloc Optional allocator pointer.
 * @param type Payload type tag.
 * @param src Source payload value.
 * @param out_dst Output destination payload.
 * @return CFC_OK on success, or CFC_ERR_NOMEM on string duplication OOM.
 */
CFC_NO_DISCARD cfc_error_e cfc_payload_clone(const cfc_allocator_t *alloc,
                                             cfc_signal_type_e type,
                                             cfc_signal_payload_u src,
                                             cfc_signal_payload_u *out_dst);

/**
 * @brief Preserves the earliest non-OK `cfc_error_e` encountered during signal
 * cleanup.
 * @param new_err Newly observed cleanup error code.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` if non-OK, otherwise `new_err`.
 */
CFC_NO_DISCARD cfc_error_e cfc_sig_err_acc_destroy(cfc_error_e new_err,
                                                   cfc_error_e prev_err);

/**
 * @brief Frees `*ptr_ref` via `alloc`, clears `*ptr_ref = NULL`, and preserves
 * `prev_err`.
 * @param alloc Optional allocator pointer (NULL uses default allocator).
 * @param ptr_ref Non-NULL address of pointer to free.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` if non-OK, otherwise result of `cfc_alloc_free_ptr`.
 */
CFC_NO_DISCARD cfc_error_e cfc_sig_free_acc_destroy(
    const cfc_allocator_t *alloc, void **ptr_ref, cfc_error_e prev_err);

/**
 * @brief Unlocks `mutex` when `is_locked` is non-zero, accumulating any unlock
 * error behind `prev_err`.
 * @param mutex Non-NULL mutex handle.
 * @param is_locked Non-zero when `mutex` is currently held by caller.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` if non-OK, otherwise result of `cfc_mutex_unlock`.
 */
CFC_NO_DISCARD cfc_error_e cfc_sig_unlock_if_held_destroy(cfc_mutex_t *mutex,
                                                          int is_locked,
                                                          cfc_error_e prev_err);

/**
 * @brief Attempts to re-acquire `mutex` during error recovery, updating
 * `*io_is_locked = 1` on success while preserving `prev_err`.
 * @param mutex Non-NULL mutex handle.
 * @param io_is_locked Non-NULL lock-state flag updated to 1 on success.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` if non-OK, otherwise result of `cfc_mutex_lock`.
 */
CFC_NO_DISCARD cfc_error_e cfc_sig_try_lock_destroy(cfc_mutex_t *mutex,
                                                    int *io_is_locked,
                                                    cfc_error_e prev_err);

/**
 * @brief Releases an owned payload using optional `destructor_fn` and string
 * free while preserving `prev_err`.
 * @param alloc Optional allocator pointer.
 * @param type Payload type tag.
 * @param destructor_fn Optional custom destructor callback.
 * @param val Payload value to release.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
CFC_NO_DISCARD cfc_error_e cfc_payload_release_destroy(
    const cfc_allocator_t *alloc, cfc_signal_type_e type,
    cfc_destructor_fn destructor_fn, cfc_signal_payload_u val,
    cfc_error_e prev_err);

/**
 * @brief Compares two payloads using custom equality_fn or type-specific check.
 * @param type Validated payload type tag (0..6).
 * @param equality_fn Optional custom equality callback.
 * @param a First payload.
 * @param b Second payload.
 * @param out_equal Output boolean flag.
 * @return CFC_OK on success, or percolated equality_fn error.
 */
CFC_NO_DISCARD cfc_error_e cfc_payload_equals(cfc_signal_type_e type,
                                              cfc_equality_fn equality_fn,
                                              cfc_signal_payload_u a,
                                              cfc_signal_payload_u b,
                                              cfc_bool_e *out_equal);

/**
 * @brief Appends node to graph->nodes[] (caller must hold graph->mutex).
 * @param graph Non-NULL graph.
 * @param node Non-NULL node to register.
 * @return CFC_OK on success, or CFC_ERR_NOMEM on array growth failure.
 */
CFC_NO_DISCARD cfc_error_e cfc_graph_register_node(cfc_signal_graph_t *graph,
                                                   cfc_graph_node_t *node);

/**
 * @brief Unregisters `node` from `graph->nodes[]`, frees its `dependents`
 * array, and preserves `prev_err`.
 * @param graph Non-NULL graph.
 * @param node Non-NULL node to remove.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` if non-OK, otherwise free status.
 */
CFC_NO_DISCARD cfc_error_e cfc_graph_unregister_node_destroy(
    cfc_signal_graph_t *graph, cfc_graph_node_t *node, cfc_error_e prev_err);

/**
 * @brief Adds child as a dependent of dep if not already subscribed.
 * @param dep Upstream dependency node (caller holds graph->mutex).
 * @param child Downstream evaluating computed or effect node.
 * @return CFC_OK on success, or CFC_ERR_NOMEM on array growth failure.
 */
CFC_NO_DISCARD cfc_error_e cfc_node_add_dependent(cfc_graph_node_t *dep,
                                                  cfc_graph_node_t *child);

/**
 * @brief Evaluates a single COMPUTED or EFFECT node, dynamically re-recording
 * its upstream dependencies while tracking mutex ownership in `*io_is_locked`.
 * @param node Non-NULL COMPUTED or EFFECT node to evaluate.
 * @param io_is_locked Non-NULL mutex lock-state flag (1 on entry; updated to 0
 * if an unlock/relock step fails leaving `graph->mutex` unlocked).
 * @return CFC_OK on success, or percolated callback/OOM/cycle/sync error.
 */
CFC_NO_DISCARD cfc_error_e cfc_eval_reactive_node(cfc_graph_node_t *node,
                                                  int *io_is_locked);

/**
 * @brief Propagates updates in glitch-free topological order from either a
 * single root node or all batch_dirty nodes in graph (caller holds mutex).
 * @param graph Non-NULL graph context.
 * @param single_root Single modified root node, or NULL to flush batch_dirty.
 * @param io_is_locked Non-NULL mutex lock-state flag (1 on entry).
 * @return CFC_OK on success, CFC_ERR_CYCLE on cycle, or percolated error.
 */
CFC_NO_DISCARD cfc_error_e cfc_graph_propagate(cfc_signal_graph_t *graph,
                                               cfc_graph_node_t *single_root,
                                               int *io_is_locked);

/**
 * @brief Resolves graph pointer, initializing the default global graph if NULL.
 * @param graph Explicit graph or NULL for default global graph.
 * @param out_graph Output pointer receiving non-NULL graph.
 * @return CFC_OK on success, or default graph initialization error.
 */
CFC_NO_DISCARD cfc_error_e cfc_resolve_graph(cfc_signal_graph_t *graph,
                                             cfc_signal_graph_t **out_graph);

#endif /* !CFC_NO_SIGNALS */

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_SIGNALS_INTERNAL_H */
