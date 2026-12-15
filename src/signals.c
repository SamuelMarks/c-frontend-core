/**
 * @file signals.c
 * @brief Glitch-free topological reactive Signals DAG, Computed derived
 * signals, Side-Effects, Batching, and isolated Graph contexts.
 */

/* clang-format off */
#include <string.h>
#include "cfc/signals.h"
#include "cfc/string_safe.h"
#include "signals_internal.h"
/* clang-format on */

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

/**
 * @brief Internal batch/untracked scope operation selector.
 */
typedef enum cfc_scope_op {
  /** @brief Increment batch_depth. */
  CFC_SCOPE_BATCH_BEGIN = 0,
  /** @brief Decrement batch_depth and flush dirty roots at 0. */
  CFC_SCOPE_BATCH_END = 1,
  /** @brief Increment untracked_depth. */
  CFC_SCOPE_UNTRACKED_BEGIN = 2,
  /** @brief Decrement untracked_depth. */
  CFC_SCOPE_UNTRACKED_END = 3
} cfc_scope_op_e;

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

/** @brief Process-wide lazy default global signal graph pointer. */
static cfc_signal_graph_t *g_cfc_default_graph = NULL;

/**
 * @brief Resolves the effective allocator for a node into `*out_alloc_ptr`
 * while preserving `prev_err`.
 * @param node Non-NULL graph node.
 * @param out_alloc_ptr Output receiving allocator pointer or NULL for default.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_resolve_node_alloc_destroy(
    const cfc_graph_node_t *node, const cfc_allocator_t **out_alloc_ptr,
    cfc_error_e prev_err) {
  if (node->has_node_alloc != 0) {
    *out_alloc_ptr = &node->node_alloc;
  } else if (node->graph->has_custom_alloc != 0) {
    *out_alloc_ptr = &node->graph->custom_alloc;
  } else {
    *out_alloc_ptr = NULL;
  }
  return prev_err;
}

/**
 * @brief Deep-copies a payload when type is CFC_SIGNAL_TYPE_STRING.
 * @param alloc Optional allocator pointer.
 * @param type Payload type tag.
 * @param src Source payload value.
 * @param out_dst Output destination payload.
 * @return CFC_OK on success, or CFC_ERR_NOMEM on string duplication OOM.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_payload_clone(const cfc_allocator_t *alloc, cfc_signal_type_e type,
                  cfc_signal_payload_u src, cfc_signal_payload_u *out_dst) {
  cfc_error_e rc;
  char *dup;
  memset(out_dst, 0, sizeof(*out_dst));
  if (type == CFC_SIGNAL_TYPE_STRING) {
    if (src.str_val != NULL) {
      rc = cfc_strdup(alloc, src.str_val, &dup);
      if (rc != CFC_OK) {
        return rc;
      }
      out_dst->str_val = dup;
    }
    return CFC_OK;
  }
  *out_dst = src;
  return CFC_OK;
}

/**
 * @brief Preserves the earliest non-OK `cfc_error_e` encountered during signal
 * cleanup.
 * @param new_err Newly observed cleanup error code.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` if non-OK, otherwise `new_err`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_sig_err_acc_destroy(cfc_error_e new_err, cfc_error_e prev_err) {
  if (prev_err != CFC_OK) {
    return prev_err;
  }
  return new_err;
}

/**
 * @brief Frees `*ptr_ref` via `alloc`, clears `*ptr_ref = NULL`, and preserves
 * `prev_err`.
 * @param alloc Optional allocator pointer (NULL uses default allocator).
 * @param ptr_ref Non-NULL address of pointer to free.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` if non-OK, otherwise result of `cfc_alloc_free_ptr`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_sig_free_acc_destroy(
    const cfc_allocator_t *alloc, void **ptr_ref, cfc_error_e prev_err) {
  void *raw;
  raw = *ptr_ref;
  *ptr_ref = NULL;
  return cfc_sig_err_acc_destroy(cfc_alloc_free_ptr(alloc, raw), prev_err);
}

/**
 * @brief Unlocks `mutex` when `is_locked` is non-zero, accumulating any unlock
 * error behind `prev_err`.
 * @param mutex Non-NULL mutex handle.
 * @param is_locked Non-zero when `mutex` is currently held by caller.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` if non-OK, otherwise result of `cfc_mutex_unlock`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_sig_unlock_if_held_destroy(
    cfc_mutex_t *mutex, int is_locked, cfc_error_e prev_err) {
  if (is_locked != 0) {
    return cfc_sig_err_acc_destroy(cfc_mutex_unlock(mutex), prev_err);
  }
  return prev_err;
}

/**
 * @brief Attempts to re-acquire `mutex` during error recovery, updating
 * `*io_is_locked = 1` on success while preserving `prev_err`.
 * @param mutex Non-NULL mutex handle.
 * @param io_is_locked Non-NULL lock-state flag updated to 1 on success.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` if non-OK, otherwise result of `cfc_mutex_lock`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_sig_try_lock_destroy(
    cfc_mutex_t *mutex, int *io_is_locked, cfc_error_e prev_err) {
  cfc_error_e lock_rc;
  lock_rc = cfc_mutex_lock(mutex);
  if (lock_rc != CFC_OK) {
    return cfc_sig_err_acc_destroy(lock_rc, prev_err);
  }
  *io_is_locked = 1;
  return prev_err;
}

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
static CFC_NO_DISCARD cfc_error_e cfc_payload_release_destroy(
    const cfc_allocator_t *alloc, cfc_signal_type_e type,
    cfc_destructor_fn destructor_fn, cfc_signal_payload_u val,
    cfc_error_e prev_err) {
  void *str_raw;

  if (type == CFC_SIGNAL_TYPE_STRING) {
    str_raw = (void *)val.str_val;
    if (destructor_fn != NULL) {
      return cfc_sig_free_acc_destroy(
          alloc, &str_raw,
          cfc_sig_err_acc_destroy(destructor_fn(val), prev_err));
    }
    return cfc_sig_free_acc_destroy(alloc, &str_raw, prev_err);
  }
  if (destructor_fn != NULL) {
    return cfc_sig_err_acc_destroy(destructor_fn(val), prev_err);
  }
  return prev_err;
}

/**
 * @brief Releases an owned payload using optional destructor_fn and string
 * free.
 * @param alloc Optional allocator pointer.
 * @param type Payload type tag.
 * @param destructor_fn Optional custom destructor callback.
 * @param val Payload value to release.
 * @return CFC_OK on success, or percolated destructor/free error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_payload_release(const cfc_allocator_t *alloc, cfc_signal_type_e type,
                    cfc_destructor_fn destructor_fn, cfc_signal_payload_u val) {
  return cfc_payload_release_destroy(alloc, type, destructor_fn, val, CFC_OK);
}

/**
 * @brief Compares two payloads using custom equality_fn or type-specific check.
 * @param type Validated payload type tag (0..6).
 * @param equality_fn Optional custom equality callback.
 * @param a First payload.
 * @param b Second payload.
 * @param out_equal Output boolean flag.
 * @return CFC_OK on success, or percolated equality_fn error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_payload_equals(
    cfc_signal_type_e type, cfc_equality_fn equality_fn, cfc_signal_payload_u a,
    cfc_signal_payload_u b, cfc_bool_e *out_equal) {
  if (equality_fn != NULL) {
    return equality_fn(a, b, out_equal);
  }
  switch (type) {
  case CFC_SIGNAL_TYPE_POINTER:
    *out_equal = (a.ptr_val == b.ptr_val) ? CFC_TRUE : CFC_FALSE;
    break;
  case CFC_SIGNAL_TYPE_INT32:
    *out_equal = (a.i32_val == b.i32_val) ? CFC_TRUE : CFC_FALSE;
    break;
  case CFC_SIGNAL_TYPE_INT64:
    *out_equal = (a.i64_val == b.i64_val) ? CFC_TRUE : CFC_FALSE;
    break;
  case CFC_SIGNAL_TYPE_FLOAT32:
    *out_equal = (a.f32_val == b.f32_val) ? CFC_TRUE : CFC_FALSE;
    break;
  case CFC_SIGNAL_TYPE_FLOAT64:
    *out_equal = (a.f64_val == b.f64_val) ? CFC_TRUE : CFC_FALSE;
    break;
  case CFC_SIGNAL_TYPE_BOOL:
    *out_equal = (a.bool_val == b.bool_val) ? CFC_TRUE : CFC_FALSE;
    break;
  default:
    if (a.str_val == b.str_val) {
      *out_equal = CFC_TRUE;
    } else if (a.str_val == NULL || b.str_val == NULL) {
      *out_equal = CFC_FALSE;
    } else {
      *out_equal = (strcmp(a.str_val, b.str_val) == 0) ? CFC_TRUE : CFC_FALSE;
    }
    break;
  }
  return CFC_OK;
}

/**
 * @brief Appends node to graph->nodes[] (caller must hold graph->mutex).
 * @param graph Non-NULL graph.
 * @param node Non-NULL node to register.
 * @return CFC_OK on success, or CFC_ERR_NOMEM on array growth failure.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_graph_register_node(cfc_signal_graph_t *graph, cfc_graph_node_t *node) {
  cfc_error_e rc;
  const cfc_allocator_t *galloc;
  size_t new_cap;
  void *new_arr;

  if (graph->num_nodes == graph->cap_nodes) {
    galloc = graph->has_custom_alloc ? &graph->custom_alloc : NULL;
    new_cap = (graph->cap_nodes == 0) ? CFC_GRAPH_INITIAL_CAP
                                      : (graph->cap_nodes * 2);
    rc = cfc_alloc_realloc(galloc, graph->nodes,
                           new_cap * sizeof(cfc_graph_node_t *), &new_arr);
    if (rc != CFC_OK) {
      return rc;
    }
    graph->nodes = (cfc_graph_node_t **)new_arr;
    graph->cap_nodes = new_cap;
  }
  graph->nodes[graph->num_nodes] = node;
  graph->num_nodes += 1;
  return CFC_OK;
}

/**
 * @brief Removes all incoming dependency edges pointing to `target` across
 * `graph` while preserving `prev_err`.
 * @param graph Non-NULL graph (caller holds `graph->mutex`).
 * @param target Node whose incoming dependency subscriptions should be cleared.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_clear_incoming_edges_destroy(
    cfc_signal_graph_t *graph, const cfc_graph_node_t *target,
    cfc_error_e prev_err) {
  size_t i;
  size_t j;
  size_t k;
  cfc_graph_node_t *other;

  for (i = 0; i < graph->num_nodes; ++i) {
    other = graph->nodes[i];
    if (other != target) {
      j = 0;
      while (j < other->num_dependents) {
        if (other->dependents[j] == target) {
          for (k = j; k + 1 < other->num_dependents; ++k) {
            other->dependents[k] = other->dependents[k + 1];
          }
          other->num_dependents -= 1;
        } else {
          j += 1;
        }
      }
    }
  }
  return prev_err;
}

/**
 * @brief Detaches a newly registered node (guaranteed to have no dependents)
 * during initial-eval rollback while preserving `prev_err`.
 * @param graph Non-NULL graph (caller holds `graph->mutex`).
 * @param node Non-NULL node to detach.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_detach_new_node_destroy(
    cfc_signal_graph_t *graph, const cfc_graph_node_t *node,
    cfc_error_e prev_err) {
  size_t i;
  prev_err = cfc_clear_incoming_edges_destroy(graph, node, prev_err);
  i = 0;
  while (graph->nodes[i] != node) {
    i += 1;
  }
  graph->num_nodes -= 1;
  graph->nodes[i] = graph->nodes[graph->num_nodes];
  return prev_err;
}

/**
 * @brief Unregisters `node` from `graph->nodes[]`, frees its `dependents`
 * array, and preserves `prev_err`.
 * @param graph Non-NULL graph.
 * @param node Non-NULL node to remove.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` if non-OK, otherwise free status.
 */
static CFC_NO_DISCARD cfc_error_e cfc_graph_unregister_node_destroy(
    cfc_signal_graph_t *graph, cfc_graph_node_t *node, cfc_error_e prev_err) {
  const cfc_allocator_t *nalloc;
  void *deps_buf;

  prev_err = cfc_detach_new_node_destroy(graph, node, prev_err);
  if (node->dependents != NULL) {
    prev_err = cfc_resolve_node_alloc_destroy(node, &nalloc, prev_err);
    deps_buf = (void *)node->dependents;
    node->dependents = NULL;
    node->num_dependents = 0;
    node->cap_dependents = 0;
    return cfc_sig_free_acc_destroy(nalloc, &deps_buf, prev_err);
  }
  return prev_err;
}

/**
 * @brief Adds child as a dependent of dep if not already subscribed.
 * @param dep Upstream dependency node (caller holds graph->mutex).
 * @param child Downstream evaluating computed or effect node.
 * @return CFC_OK on success, or CFC_ERR_NOMEM on array growth failure.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_node_add_dependent(cfc_graph_node_t *dep, cfc_graph_node_t *child) {
  cfc_error_e rc;
  const cfc_allocator_t *dalloc;
  size_t i;
  size_t new_cap;
  void *new_arr;

  for (i = 0; i < dep->num_dependents; ++i) {
    if (dep->dependents[i] == child) {
      return CFC_OK;
    }
  }
  if (dep->num_dependents == dep->cap_dependents) {
    rc = cfc_resolve_node_alloc_destroy(dep, &dalloc, CFC_OK);
    new_cap = (dep->cap_dependents == 0) ? CFC_NODE_DEPS_INITIAL_CAP
                                         : (dep->cap_dependents * 2);
    rc = cfc_sig_err_acc_destroy(
        cfc_alloc_realloc(dalloc, dep->dependents,
                          new_cap * sizeof(cfc_graph_node_t *), &new_arr),
        rc);
    if (rc != CFC_OK) {
      return rc;
    }
    dep->dependents = (cfc_graph_node_t **)new_arr;
    dep->cap_dependents = new_cap;
  }
  dep->dependents[dep->num_dependents] = child;
  dep->num_dependents += 1;
  return CFC_OK;
}

/**
 * @brief Recursive post-order DFS topological sort with cycle detection.
 * @param node Current node being visited.
 * @param sorted Output array receiving post-order schedule.
 * @param sorted_count In/out count of scheduled nodes.
 * @return CFC_OK on success, or CFC_ERR_CYCLE if a cycle is detected.
 */
static CFC_NO_DISCARD cfc_error_e cfc_dfs_topo(cfc_graph_node_t *node,
                                               cfc_graph_node_t **sorted,
                                               size_t *sorted_count) {
  cfc_error_e rc;
  size_t i;

  if (node->mark == 2) {
    return CFC_OK;
  }
  if (node->mark == 1) {
    return CFC_ERR_CYCLE;
  }
  node->mark = 1;
  for (i = 0; i < node->num_dependents; ++i) {
    rc = cfc_dfs_topo(node->dependents[i], sorted, sorted_count);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  node->mark = 2;
  sorted[*sorted_count] = node;
  *sorted_count += 1;
  return CFC_OK;
}

/**
 * @brief UI dispatcher task adapter invoking a reactive effect's effect_fn.
 * @param task_arg Pointer to cfc_effect_t.
 * @return Percolated cfc_error_e from effect_fn.
 */
static CFC_NO_DISCARD cfc_error_e cfc_effect_task_runner_cb(void *task_arg) {
  cfc_effect_t *eff;
  eff = (cfc_effect_t *)task_arg;
  return eff->effect_fn(eff->userdata);
}

/**
 * @brief Invokes a computed node's callback and clones any string result while
 * graph->mutex is unlocked.
 * @param comp Non-NULL computed node.
 * @param out_cloned Output receiving evaluated & cloned payload.
 * @return CFC_OK on success, or percolated compute/OOM error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_invoke_computed_unlocked(
    cfc_computed_t *comp, cfc_signal_payload_u *out_cloned) {
  cfc_error_e rc;
  const cfc_allocator_t *nalloc;
  cfc_signal_payload_u raw_val;
  const char *borrowed_str;

  rc = cfc_resolve_node_alloc_destroy(&comp->base, &nalloc, CFC_OK);
  memset(&raw_val, 0, sizeof(raw_val));
  memset(out_cloned, 0, sizeof(*out_cloned));

  if (comp->compute_fn != NULL) {
    rc =
        cfc_sig_err_acc_destroy(comp->compute_fn(comp->userdata, &raw_val), rc);
    if (rc != CFC_OK) {
      return rc;
    }
    return cfc_payload_clone(nalloc, comp->type, raw_val, out_cloned);
  }
  if (comp->compute_i32_fn != NULL) {
    return cfc_sig_err_acc_destroy(
        comp->compute_i32_fn(comp->userdata, &out_cloned->i32_val), rc);
  }
  if (comp->compute_str_fn != NULL) {
    borrowed_str = NULL;
    rc = cfc_sig_err_acc_destroy(
        comp->compute_str_fn(comp->userdata, &borrowed_str), rc);
    if (rc != CFC_OK) {
      return rc;
    }
    if (borrowed_str != NULL) {
      rc = cfc_strdup(nalloc, borrowed_str, &out_cloned->str_val);
      if (rc != CFC_OK) {
        return rc;
      }
    }
    return CFC_OK;
  }
  return cfc_sig_err_acc_destroy(
      comp->compute_bool_fn(comp->userdata, &out_cloned->bool_val), rc);
}

/**
 * @brief Evaluates a single COMPUTED or EFFECT node, dynamically re-recording
 * its upstream dependencies while tracking mutex ownership in `*io_is_locked`.
 * @param node Non-NULL COMPUTED or EFFECT node to evaluate.
 * @param io_is_locked Non-NULL mutex lock-state flag (1 on entry; updated to 0
 * if an unlock/relock step fails leaving `graph->mutex` unlocked).
 * @return CFC_OK on success, or percolated callback/OOM/cycle/sync error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_eval_reactive_node(cfc_graph_node_t *node,
                                                         int *io_is_locked) {
  cfc_error_e rc;
  cfc_signal_graph_t *graph;
  cfc_graph_node_t *prev_tracker;
  const cfc_allocator_t *nalloc;
  cfc_computed_t *comp;
  cfc_effect_t *eff;
  cfc_signal_payload_u cloned_val;
  cfc_signal_payload_u old_val;
  int had_old;
  int tracker_active;
  int need_relock;
  int has_cloned;

  if (node->is_evaluating != 0) {
    return CFC_ERR_CYCLE;
  }

  graph = node->graph;
  prev_tracker = NULL;
  tracker_active = 0;
  need_relock = 0;
  has_cloned = 0;
  memset(&cloned_val, 0, sizeof(cloned_val));

  if (node->kind == CFC_NODE_EFFECT) {
    eff = (cfc_effect_t *)node;
    if (eff->has_run != 0 && eff->on_cleanup_fn != NULL) {
      *io_is_locked = 0;
      rc = cfc_mutex_unlock(graph->mutex);
      if (rc != CFC_OK) {
        goto cleanup;
      }
      need_relock = 1;
      rc = eff->on_cleanup_fn(eff->userdata);
      if (rc != CFC_OK) {
        goto cleanup;
      }
      need_relock = 0;
      rc = cfc_mutex_lock(graph->mutex);
      if (rc != CFC_OK) {
        goto cleanup;
      }
      *io_is_locked = 1;
    }
  }

  rc = cfc_clear_incoming_edges_destroy(graph, node, CFC_OK);

  prev_tracker = graph->current_tracker;
  graph->current_tracker = node;
  node->is_evaluating = 1;
  tracker_active = 1;

  *io_is_locked = 0;
  rc = cfc_sig_err_acc_destroy(cfc_mutex_unlock(graph->mutex), rc);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  need_relock = 1;

  if (node->kind == CFC_NODE_COMPUTED) {
    comp = (cfc_computed_t *)node;
    rc = cfc_invoke_computed_unlocked(comp, &cloned_val);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    has_cloned = 1;
  } else {
    eff = (cfc_effect_t *)node;
    rc = cfc_ui_dispatch(eff->has_dispatcher ? &eff->dispatcher : NULL,
                         cfc_effect_task_runner_cb, eff);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }

  need_relock = 0;
  rc = cfc_mutex_lock(graph->mutex);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  *io_is_locked = 1;

  node->is_evaluating = 0;
  graph->current_tracker = prev_tracker;
  tracker_active = 0;

  if (node->kind == CFC_NODE_COMPUTED) {
    comp = (cfc_computed_t *)node;
    had_old = comp->has_cached_value;
    old_val = comp->cached_value;
    comp->cached_value = cloned_val;
    comp->has_cached_value = 1;
    has_cloned = 0;
    if (had_old != 0) {
      rc = cfc_resolve_node_alloc_destroy(node, &nalloc, CFC_OK);
      rc = cfc_sig_err_acc_destroy(
          cfc_payload_release(nalloc, comp->type, comp->destructor_fn, old_val),
          rc);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    }
  } else {
    eff = (cfc_effect_t *)node;
    eff->has_run = 1;
  }
  rc = CFC_OK;

cleanup:
  if (need_relock != 0) {
    rc = cfc_sig_try_lock_destroy(graph->mutex, io_is_locked, rc);
  }
  if (tracker_active != 0) {
    node->is_evaluating = 0;
    graph->current_tracker = prev_tracker;
  }
  if (has_cloned != 0) {
    comp = (cfc_computed_t *)node;
    rc = cfc_resolve_node_alloc_destroy(node, &nalloc, rc);
    rc = cfc_payload_release_destroy(nalloc, comp->type, comp->destructor_fn,
                                     cloned_val, rc);
  }
  return rc;
}

/**
 * @brief Propagates updates in glitch-free topological order from either a
 * single root node or all batch_dirty nodes in graph (caller holds mutex).
 * @param graph Non-NULL graph context.
 * @param single_root Single modified root node, or NULL to flush batch_dirty.
 * @param io_is_locked Non-NULL mutex lock-state flag (1 on entry).
 * @return CFC_OK on success, CFC_ERR_CYCLE on cycle, or percolated error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_graph_propagate(cfc_signal_graph_t *graph, cfc_graph_node_t *single_root,
                    int *io_is_locked) {
  cfc_error_e rc;
  const cfc_allocator_t *galloc;
  void *raw_sorted;
  cfc_graph_node_t **sorted;
  size_t sorted_count;
  size_t i;
  cfc_graph_node_t *n;

  if (graph->num_nodes == 0) {
    return CFC_OK;
  }

  for (i = 0; i < graph->num_nodes; ++i) {
    graph->nodes[i]->mark = 0;
  }

  galloc = graph->has_custom_alloc ? &graph->custom_alloc : NULL;
  raw_sorted = NULL;
  rc = cfc_alloc_malloc(galloc, graph->num_nodes * sizeof(cfc_graph_node_t *),
                        &raw_sorted);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  sorted = (cfc_graph_node_t **)raw_sorted;
  sorted_count = 0;

  if (single_root != NULL) {
    rc = cfc_dfs_topo(single_root, sorted, &sorted_count);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  } else {
    for (i = 0; i < graph->num_nodes; ++i) {
      if (graph->nodes[i]->batch_dirty != 0) {
        graph->nodes[i]->batch_dirty = 0;
        rc = cfc_dfs_topo(graph->nodes[i], sorted, &sorted_count);
        if (rc != CFC_OK) {
          goto cleanup;
        }
      }
    }
  }

  for (i = sorted_count; i > 0; --i) {
    n = sorted[i - 1];
    if (n->kind == CFC_NODE_COMPUTED || n->kind == CFC_NODE_EFFECT) {
      rc = cfc_eval_reactive_node(n, io_is_locked);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    }
  }
  rc = CFC_OK;

cleanup:
  if (single_root == NULL) {
    for (i = 0; i < graph->num_nodes; ++i) {
      graph->nodes[i]->batch_dirty = 0;
    }
  }
  return cfc_sig_free_acc_destroy(galloc, &raw_sorted, rc);
}

/**
 * @brief Resolves graph pointer, initializing the default global graph if NULL.
 * @param graph Explicit graph or NULL for default global graph.
 * @param out_graph Output pointer receiving non-NULL graph.
 * @return CFC_OK on success, or default graph initialization error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_resolve_graph(cfc_signal_graph_t *graph, cfc_signal_graph_t **out_graph) {
  if (graph != NULL) {
    *out_graph = graph;
    return CFC_OK;
  }
  return cfc_signal_graph_get_default(out_graph);
}

/**
 * @brief Validates cfc_signal_type_e and optional cfc_signal_options_t.
 * @param type Payload type discriminator.
 * @param opts Optional signal options struct.
 * @return CFC_OK if valid, or CFC_ERR_INVAL.
 */
static CFC_NO_DISCARD cfc_error_e cfc_validate_type_and_opts(
    cfc_signal_type_e type, const cfc_signal_options_t *opts) {
  if ((int)type < (int)CFC_SIGNAL_TYPE_POINTER ||
      (int)type > (int)CFC_SIGNAL_TYPE_STRING) {
    return CFC_ERR_INVAL;
  }
  if (opts != NULL && opts->alloc != NULL) {
    if (opts->alloc->malloc_fn == NULL || opts->alloc->realloc_fn == NULL ||
        opts->alloc->free_fn == NULL) {
      return CFC_ERR_INVAL;
    }
  }
  return CFC_OK;
}

/* ========================================================================== */
/* Public Graph, Batch & Untracked API                                        */
/* ========================================================================== */

CFC_NO_DISCARD cfc_error_e
cfc_signal_graph_create(const cfc_allocator_t *alloc, cfc_sync_mode_e sync_mode,
                        cfc_signal_graph_t **out_graph) {
  cfc_error_e rc;
  void *raw;
  cfc_signal_graph_t *graph;

  if (out_graph == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_graph = NULL;
  if (sync_mode != CFC_SYNC_SINGLE_THREADED &&
      sync_mode != CFC_SYNC_MULTI_THREADED) {
    return CFC_ERR_INVAL;
  }
  if (alloc != NULL) {
    if (alloc->malloc_fn == NULL || alloc->realloc_fn == NULL ||
        alloc->free_fn == NULL) {
      return CFC_ERR_INVAL;
    }
  }

  raw = NULL;
  rc = cfc_alloc_calloc(alloc, 1, sizeof(cfc_signal_graph_t), &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  graph = (cfc_signal_graph_t *)raw;
  graph->sync_mode = sync_mode;
  if (alloc != NULL) {
    graph->has_custom_alloc = 1;
    graph->custom_alloc = *alloc;
  }

  rc = cfc_mutex_create(sync_mode, alloc, &graph->mutex);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  *out_graph = graph;
  return CFC_OK;

cleanup:
  return cfc_sig_free_acc_destroy(alloc, &raw, rc);
}

CFC_NO_DISCARD cfc_error_e
cfc_signal_graph_destroy(cfc_signal_graph_t **graph) {
  cfc_error_e rc;
  cfc_signal_graph_t *inst;
  int has_alloc;
  cfc_allocator_t alloc_copy;
  const cfc_allocator_t *galloc;
  void *nodes_arr;
  void *raw_inst;

  if (graph == NULL) {
    return CFC_ERR_INVAL;
  }
  inst = *graph;
  if (inst == NULL) {
    return CFC_OK;
  }
  if (inst->num_nodes != 0) {
    return CFC_ERR_CONFLICT;
  }

  rc = cfc_mutex_destroy(&inst->mutex);
  if (inst->mutex != NULL) {
    return rc;
  }

  *graph = NULL;
  has_alloc = inst->has_custom_alloc;
  alloc_copy = inst->custom_alloc;
  galloc = has_alloc ? &alloc_copy : NULL;

  nodes_arr = inst->nodes;
  inst->nodes = NULL;
  inst->cap_nodes = 0;
  rc = cfc_sig_free_acc_destroy(galloc, &nodes_arr, rc);

  raw_inst = inst;
  return cfc_sig_free_acc_destroy(galloc, &raw_inst, rc);
}

CFC_NO_DISCARD cfc_error_e
cfc_signal_graph_get_default(cfc_signal_graph_t **out_graph) {
  cfc_error_e rc;
  if (out_graph == NULL) {
    return CFC_ERR_INVAL;
  }
  if (g_cfc_default_graph == NULL) {
    rc = cfc_signal_graph_create(NULL, CFC_SYNC_MULTI_THREADED,
                                 &g_cfc_default_graph);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  *out_graph = g_cfc_default_graph;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_signal_graph_shutdown_default(void) {
  return cfc_signal_graph_destroy(&g_cfc_default_graph);
}

/**
 * @brief Executes a batch or untracked scope transition under graph->mutex.
 * @param graph Target graph (or NULL for default global graph).
 * @param op Scope transition operation.
 * @return CFC_OK on success, CFC_ERR_EMPTY_STACK on underflow, or error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_signal_scope_transition(cfc_signal_graph_t *graph, cfc_scope_op_e op) {
  cfc_error_e rc;
  cfc_signal_graph_t *g;
  int is_locked;

  rc = cfc_resolve_graph(graph, &g);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_mutex_lock(g->mutex);
  if (rc != CFC_OK) {
    return rc;
  }
  is_locked = 1;

  rc = CFC_OK;
  if (op == CFC_SCOPE_BATCH_BEGIN) {
    g->batch_depth += 1;
  } else if (op == CFC_SCOPE_BATCH_END) {
    if (g->batch_depth == 0) {
      rc = CFC_ERR_EMPTY_STACK;
    } else {
      g->batch_depth -= 1;
      if (g->batch_depth == 0) {
        rc = cfc_graph_propagate(g, NULL, &is_locked);
        if (rc != CFC_OK) {
          goto cleanup;
        }
      }
    }
  } else if (op == CFC_SCOPE_UNTRACKED_BEGIN) {
    g->untracked_depth += 1;
  } else {
    if (g->untracked_depth == 0) {
      rc = CFC_ERR_EMPTY_STACK;
    } else {
      g->untracked_depth -= 1;
    }
  }

cleanup:
  return cfc_sig_unlock_if_held_destroy(g->mutex, is_locked, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_batch_begin(cfc_signal_graph_t *graph) {
  return cfc_signal_scope_transition(graph, CFC_SCOPE_BATCH_BEGIN);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_batch_end(cfc_signal_graph_t *graph) {
  return cfc_signal_scope_transition(graph, CFC_SCOPE_BATCH_END);
}

CFC_NO_DISCARD cfc_error_e
cfc_signal_untracked_begin(cfc_signal_graph_t *graph) {
  return cfc_signal_scope_transition(graph, CFC_SCOPE_UNTRACKED_BEGIN);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_untracked_end(cfc_signal_graph_t *graph) {
  return cfc_signal_scope_transition(graph, CFC_SCOPE_UNTRACKED_END);
}

/* ========================================================================== */
/* Writable Signal Implementation                                             */
/* ========================================================================== */

/**
 * @brief Shared helper resolving target graph and allocating a zeroed reactive
 * node struct using node/graph/default allocator precedence.
 * @param graph Explicit graph or NULL for default global graph.
 * @param opts Optional signal options (already validated).
 * @param struct_size sizeof concrete node struct.
 * @param kind Node category tag.
 * @param out_node Output pointer receiving allocated zeroed struct.
 * @return CFC_OK on success, or CFC_ERR_NOMEM / CFC_ERR_SYNC.
 */
static CFC_NO_DISCARD cfc_error_e cfc_alloc_graph_node(
    cfc_signal_graph_t *graph, const cfc_signal_options_t *opts,
    size_t struct_size, cfc_node_kind_e kind, void **out_node) {
  cfc_error_e rc;
  cfc_signal_graph_t *g;
  const cfc_allocator_t *nalloc;
  void *raw;
  cfc_graph_node_t *base;

  rc = cfc_resolve_graph(graph, &g);
  if (rc != CFC_OK) {
    return rc;
  }
  if (opts != NULL && opts->alloc != NULL) {
    nalloc = opts->alloc;
  } else if (g->has_custom_alloc != 0) {
    nalloc = &g->custom_alloc;
  } else {
    nalloc = NULL;
  }
  rc = cfc_alloc_calloc(nalloc, 1, struct_size, &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  base = (cfc_graph_node_t *)raw;
  base->graph = g;
  base->kind = kind;
  if (opts != NULL && opts->alloc != NULL) {
    base->has_node_alloc = 1;
    base->node_alloc = *opts->alloc;
  }
  *out_node = raw;
  return CFC_OK;
}

/**
 * @brief Releases payload or invokes effect cleanup disposer for `node` while
 * preserving `prev_err`.
 * @param nalloc Optional node allocator pointer.
 * @param node Non-NULL node being destroyed or rolled back.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_sig_release_node_payload_destroy(
    const cfc_allocator_t *nalloc, cfc_graph_node_t *node,
    cfc_error_e prev_err) {
  cfc_signal_t *sig;
  cfc_computed_t *comp;
  cfc_effect_t *eff;

  if (node->kind == CFC_NODE_SIGNAL) {
    sig = (cfc_signal_t *)node;
    return cfc_payload_release_destroy(nalloc, sig->type, sig->destructor_fn,
                                       sig->value, prev_err);
  }
  if (node->kind == CFC_NODE_COMPUTED) {
    comp = (cfc_computed_t *)node;
    if (comp->has_cached_value != 0) {
      return cfc_payload_release_destroy(nalloc, comp->type,
                                         comp->destructor_fn,
                                         comp->cached_value, prev_err);
    }
    return prev_err;
  }
  eff = (cfc_effect_t *)node;
  if (eff->has_run != 0 && eff->on_cleanup_fn != NULL) {
    return cfc_sig_err_acc_destroy(eff->on_cleanup_fn(eff->userdata), prev_err);
  }
  return prev_err;
}

/**
 * @brief Rolls back a newly allocated reactive node on creation failure,
 * unregistering it from `g` if registered, unlocking `g->mutex` if held,
 * releasing any cloned/cached payload, freeing `node`, and preserving
 * `prev_err`.
 * @param g Non-NULL owning graph.
 * @param node Non-NULL newly allocated signal, computed, or effect node.
 * @param is_registered Non-zero if `node` was appended to `g->nodes[]`.
 * @param is_locked Non-zero if caller currently holds `g->mutex`.
 * @param prev_err Primary creation failure code.
 * @return Earliest error encountered (`prev_err` when non-OK).
 */
static CFC_NO_DISCARD cfc_error_e cfc_sig_rollback_new_node_destroy(
    cfc_signal_graph_t *g, cfc_graph_node_t *node, int is_registered,
    int is_locked, cfc_error_e prev_err) {
  cfc_error_e rc;
  const cfc_allocator_t *nalloc;
  cfc_allocator_t nalloc_copy;
  int has_nalloc;
  void *raw_node;
  void *str_raw;
  cfc_signal_t *sig;

  has_nalloc = 0;
  if (node->has_node_alloc != 0) {
    has_nalloc = 1;
    nalloc_copy = node->node_alloc;
  } else if (g->has_custom_alloc != 0) {
    has_nalloc = 1;
    nalloc_copy = g->custom_alloc;
  } else {
    memset(&nalloc_copy, 0, sizeof(nalloc_copy));
  }
  nalloc = has_nalloc ? &nalloc_copy : NULL;

  rc = prev_err;
  if (is_registered != 0) {
    if (is_locked == 0) {
      rc = cfc_sig_try_lock_destroy(g->mutex, &is_locked, rc);
    }
    rc = cfc_graph_unregister_node_destroy(g, node, rc);
  }
  rc = cfc_sig_unlock_if_held_destroy(g->mutex, is_locked, rc);

  if (node->kind == CFC_NODE_SIGNAL) {
    sig = (cfc_signal_t *)node;
    if (sig->type == CFC_SIGNAL_TYPE_STRING) {
      str_raw = (void *)sig->value.str_val;
      rc = cfc_sig_free_acc_destroy(nalloc, &str_raw, rc);
    }
  } else {
    rc = cfc_sig_release_node_payload_destroy(nalloc, node, rc);
  }

  raw_node = (void *)node;
  return cfc_sig_free_acc_destroy(nalloc, &raw_node, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_create_in_graph(
    cfc_signal_graph_t *graph, cfc_signal_payload_u initial_val,
    cfc_signal_type_e type, const cfc_signal_options_t *opts,
    cfc_signal_t **out_sig) {
  cfc_error_e rc;
  cfc_signal_graph_t *g;
  const cfc_allocator_t *nalloc;
  void *raw;
  cfc_signal_t *sig;
  int is_locked;
  int is_registered;

  if (out_sig == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_sig = NULL;
  rc = cfc_validate_type_and_opts(type, opts);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_alloc_graph_node(graph, opts, sizeof(cfc_signal_t), CFC_NODE_SIGNAL,
                            &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  sig = (cfc_signal_t *)raw;
  g = sig->base.graph;
  rc = cfc_resolve_node_alloc_destroy(&sig->base, &nalloc, CFC_OK);
  sig->type = type;
  if (opts != NULL) {
    sig->equality_fn = opts->equality_fn;
    sig->destructor_fn = opts->destructor_fn;
  }

  is_locked = 0;
  is_registered = 0;

  rc = cfc_sig_err_acc_destroy(
      cfc_payload_clone(nalloc, type, initial_val, &sig->value), rc);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_mutex_lock(g->mutex);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  is_locked = 1;

  rc = cfc_graph_register_node(g, &sig->base);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  is_registered = 1;

  is_locked = 0;
  rc = cfc_mutex_unlock(g->mutex);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  *out_sig = sig;
  return CFC_OK;

cleanup:
  return cfc_sig_rollback_new_node_destroy(g, &sig->base, is_registered,
                                           is_locked, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_create(cfc_signal_payload_u initial_val,
                                             cfc_signal_type_e type,
                                             const cfc_signal_options_t *opts,
                                             cfc_signal_t **out_sig) {
  return cfc_signal_create_in_graph(NULL, initial_val, type, opts, out_sig);
}

/**
 * @brief Internal signal read helper supporting tracked and untracked reads.
 * @param sig Non-NULL signal handle.
 * @param track Non-zero to record dependency edge when tracker is active.
 * @param out_val Non-NULL output payload pointer.
 * @return CFC_OK on success, or error code.
 */
static CFC_NO_DISCARD cfc_error_e cfc_signal_read_internal(
    cfc_signal_t *sig, int track, cfc_signal_payload_u *out_val) {
  cfc_error_e rc;
  cfc_signal_graph_t *g;

  if (sig == NULL || out_val == NULL) {
    return CFC_ERR_INVAL;
  }
  g = sig->base.graph;
  rc = cfc_mutex_lock(g->mutex);
  if (rc != CFC_OK) {
    return rc;
  }
  if (track != 0 && g->current_tracker != NULL && g->untracked_depth == 0) {
    rc = cfc_node_add_dependent(&sig->base, g->current_tracker);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }
  *out_val = sig->value;
  rc = CFC_OK;

cleanup:
  return cfc_sig_unlock_if_held_destroy(g->mutex, 1, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_get(cfc_signal_t *sig,
                                          cfc_signal_payload_u *out_val) {
  return cfc_signal_read_internal(sig, 1, out_val);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_peek(cfc_signal_t *sig,
                                           cfc_signal_payload_u *out_val) {
  return cfc_signal_read_internal(sig, 0, out_val);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_get_type(const cfc_signal_t *sig,
                                               cfc_signal_type_e *out_type) {
  if (sig == NULL || out_type == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_type = sig->type;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_signal_set_adopt(cfc_signal_t *sig,
                                                cfc_signal_payload_u new_val,
                                                cfc_bool_e *out_adopted) {
  cfc_error_e rc;
  cfc_signal_graph_t *g;
  const cfc_allocator_t *nalloc;
  cfc_bool_e is_equal;
  cfc_signal_payload_u cloned;
  cfc_signal_payload_u old_val;
  cfc_error_e rel_rc;
  int is_locked;

  if (out_adopted == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_adopted = CFC_FALSE;
  if (sig == NULL) {
    return CFC_ERR_INVAL;
  }
  g = sig->base.graph;
  rc = cfc_resolve_node_alloc_destroy(&sig->base, &nalloc, CFC_OK);

  rc = cfc_sig_err_acc_destroy(cfc_mutex_lock(g->mutex), rc);
  if (rc != CFC_OK) {
    return rc;
  }
  is_locked = 1;
  rel_rc = CFC_OK;

  is_equal = CFC_FALSE;
  rc = cfc_payload_equals(sig->type, sig->equality_fn, sig->value, new_val,
                          &is_equal);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  if (is_equal == CFC_TRUE) {
    if (sig->type != CFC_SIGNAL_TYPE_POINTER ||
        sig->value.ptr_val == new_val.ptr_val) {
      *out_adopted = CFC_TRUE;
    }
  } else {
    rc = cfc_payload_clone(nalloc, sig->type, new_val, &cloned);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    old_val = sig->value;
    sig->value = cloned;
    *out_adopted = CFC_TRUE;
    if (g->batch_depth > 0) {
      sig->base.batch_dirty = 1;
    }
    rel_rc = cfc_payload_release_destroy(nalloc, sig->type, sig->destructor_fn,
                                         old_val, CFC_OK);
    if (g->batch_depth == 0) {
      rc = cfc_graph_propagate(g, &sig->base, &is_locked);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    }
  }

cleanup:
  rc = cfc_sig_err_acc_destroy(rc, rel_rc);
  return cfc_sig_unlock_if_held_destroy(g->mutex, is_locked, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_set(cfc_signal_t *sig,
                                          cfc_signal_payload_u new_val) {
  cfc_bool_e adopted;
  return cfc_signal_set_adopt(sig, new_val, &adopted);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_update(cfc_signal_t *sig,
                                             cfc_signal_update_fn update_fn,
                                             void *userdata) {
  cfc_error_e rc;
  cfc_signal_payload_u cur;
  cfc_signal_payload_u next;

  if (sig == NULL || update_fn == NULL) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_signal_peek(sig, &cur);
  if (rc != CFC_OK) {
    return rc;
  }
  memset(&next, 0, sizeof(next));
  rc = update_fn(cur, userdata, &next);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_signal_set(sig, next);
}

/**
 * @brief Shared tear-down logic for signal, computed, and effect nodes.
 * @param node Non-NULL node to unregister, release payload/cleanup, and free.
 * @param handle_ref Non-NULL caller handle pointer cleared to NULL once
 * `g->mutex` is locked and teardown commences.
 * @return CFC_OK on success, or earliest cleanup/destructor/sync/free error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_reactive_node_destroy(cfc_graph_node_t *node, void **handle_ref) {
  cfc_error_e rc;
  cfc_signal_graph_t *g;
  const cfc_allocator_t *nalloc;
  int has_nalloc;
  cfc_allocator_t nalloc_copy;
  void *raw_node;

  g = node->graph;
  rc = cfc_mutex_lock(g->mutex);
  if (rc != CFC_OK) {
    return rc;
  }
  if (node->is_evaluating != 0) {
    return cfc_sig_unlock_if_held_destroy(g->mutex, 1, CFC_ERR_CONFLICT);
  }
  *handle_ref = NULL;

  has_nalloc = 0;
  if (node->has_node_alloc != 0) {
    has_nalloc = 1;
    nalloc_copy = node->node_alloc;
  } else if (g->has_custom_alloc != 0) {
    has_nalloc = 1;
    nalloc_copy = g->custom_alloc;
  } else {
    memset(&nalloc_copy, 0, sizeof(nalloc_copy));
  }
  nalloc = has_nalloc ? &nalloc_copy : NULL;

  rc = cfc_graph_unregister_node_destroy(g, node, CFC_OK);
  rc = cfc_sig_unlock_if_held_destroy(g->mutex, 1, rc);
  rc = cfc_sig_release_node_payload_destroy(nalloc, node, rc);
  raw_node = (void *)node;
  return cfc_sig_free_acc_destroy(nalloc, &raw_node, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_destroy(cfc_signal_t **sig) {
  cfc_signal_t *inst;
  if (sig == NULL) {
    return CFC_ERR_INVAL;
  }
  inst = *sig;
  if (inst == NULL) {
    return CFC_OK;
  }
  return cfc_reactive_node_destroy(&inst->base, (void **)sig);
}

/* --- Ergonomic Typed Signal Helpers --- */

CFC_NO_DISCARD cfc_error_e cfc_signal_int32_create(int32_t initial_val,
                                                   cfc_signal_t **out_sig) {
  cfc_signal_payload_u p;
  memset(&p, 0, sizeof(p));
  p.i32_val = initial_val;
  return cfc_signal_create(p, CFC_SIGNAL_TYPE_INT32, NULL, out_sig);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_int32_get(cfc_signal_t *sig,
                                                int32_t *out_val) {
  cfc_error_e rc;
  cfc_signal_payload_u p;
  if (sig == NULL || out_val == NULL || sig->type != CFC_SIGNAL_TYPE_INT32) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_signal_get(sig, &p);
  if (rc != CFC_OK) {
    return rc;
  }
  *out_val = p.i32_val;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_signal_int32_set(cfc_signal_t *sig,
                                                int32_t new_val) {
  cfc_signal_payload_u p;
  if (sig == NULL || sig->type != CFC_SIGNAL_TYPE_INT32) {
    return CFC_ERR_INVAL;
  }
  memset(&p, 0, sizeof(p));
  p.i32_val = new_val;
  return cfc_signal_set(sig, p);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_int64_create(int64_t initial_val,
                                                   cfc_signal_t **out_sig) {
  cfc_signal_payload_u p;
  memset(&p, 0, sizeof(p));
  p.i64_val = initial_val;
  return cfc_signal_create(p, CFC_SIGNAL_TYPE_INT64, NULL, out_sig);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_int64_get(cfc_signal_t *sig,
                                                int64_t *out_val) {
  cfc_error_e rc;
  cfc_signal_payload_u p;
  if (sig == NULL || out_val == NULL || sig->type != CFC_SIGNAL_TYPE_INT64) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_signal_get(sig, &p);
  if (rc != CFC_OK) {
    return rc;
  }
  *out_val = p.i64_val;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_signal_int64_set(cfc_signal_t *sig,
                                                int64_t new_val) {
  cfc_signal_payload_u p;
  if (sig == NULL || sig->type != CFC_SIGNAL_TYPE_INT64) {
    return CFC_ERR_INVAL;
  }
  memset(&p, 0, sizeof(p));
  p.i64_val = new_val;
  return cfc_signal_set(sig, p);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_float64_create(double initial_val,
                                                     cfc_signal_t **out_sig) {
  cfc_signal_payload_u p;
  memset(&p, 0, sizeof(p));
  p.f64_val = initial_val;
  return cfc_signal_create(p, CFC_SIGNAL_TYPE_FLOAT64, NULL, out_sig);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_float64_get(cfc_signal_t *sig,
                                                  double *out_val) {
  cfc_error_e rc;
  cfc_signal_payload_u p;
  if (sig == NULL || out_val == NULL || sig->type != CFC_SIGNAL_TYPE_FLOAT64) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_signal_get(sig, &p);
  if (rc != CFC_OK) {
    return rc;
  }
  *out_val = p.f64_val;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_signal_float64_set(cfc_signal_t *sig,
                                                  double new_val) {
  cfc_signal_payload_u p;
  if (sig == NULL || sig->type != CFC_SIGNAL_TYPE_FLOAT64) {
    return CFC_ERR_INVAL;
  }
  memset(&p, 0, sizeof(p));
  p.f64_val = new_val;
  return cfc_signal_set(sig, p);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_bool_create(cfc_bool_e initial_val,
                                                  cfc_signal_t **out_sig) {
  cfc_signal_payload_u p;
  memset(&p, 0, sizeof(p));
  p.bool_val = initial_val;
  return cfc_signal_create(p, CFC_SIGNAL_TYPE_BOOL, NULL, out_sig);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_bool_get(cfc_signal_t *sig,
                                               cfc_bool_e *out_val) {
  cfc_error_e rc;
  cfc_signal_payload_u p;
  if (sig == NULL || out_val == NULL || sig->type != CFC_SIGNAL_TYPE_BOOL) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_signal_get(sig, &p);
  if (rc != CFC_OK) {
    return rc;
  }
  *out_val = p.bool_val;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_signal_bool_set(cfc_signal_t *sig,
                                               cfc_bool_e new_val) {
  cfc_signal_payload_u p;
  if (sig == NULL || sig->type != CFC_SIGNAL_TYPE_BOOL) {
    return CFC_ERR_INVAL;
  }
  memset(&p, 0, sizeof(p));
  p.bool_val = new_val;
  return cfc_signal_set(sig, p);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_string_create(const char *initial_val,
                                                    cfc_signal_t **out_sig) {
  cfc_signal_payload_u p;
  union {
    const char *cstr;
    char *mstr;
  } view;
  memset(&p, 0, sizeof(p));
  view.cstr = initial_val;
  p.str_val = view.mstr;
  return cfc_signal_create(p, CFC_SIGNAL_TYPE_STRING, NULL, out_sig);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_string_get(cfc_signal_t *sig,
                                                 const char **out_val) {
  cfc_error_e rc;
  cfc_signal_payload_u p;
  if (sig == NULL || out_val == NULL || sig->type != CFC_SIGNAL_TYPE_STRING) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_signal_get(sig, &p);
  if (rc != CFC_OK) {
    return rc;
  }
  *out_val = p.str_val;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_signal_string_set(cfc_signal_t *sig,
                                                 const char *new_val) {
  cfc_signal_payload_u p;
  union {
    const char *cstr;
    char *mstr;
  } view;
  if (sig == NULL || sig->type != CFC_SIGNAL_TYPE_STRING) {
    return CFC_ERR_INVAL;
  }
  memset(&p, 0, sizeof(p));
  view.cstr = new_val;
  p.str_val = view.mstr;
  return cfc_signal_set(sig, p);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_ptr_create(void *initial_val,
                                                 cfc_signal_t **out_sig) {
  cfc_signal_payload_u p;
  memset(&p, 0, sizeof(p));
  p.ptr_val = initial_val;
  return cfc_signal_create(p, CFC_SIGNAL_TYPE_POINTER, NULL, out_sig);
}

CFC_NO_DISCARD cfc_error_e cfc_signal_ptr_get(cfc_signal_t *sig,
                                              void **out_val) {
  cfc_error_e rc;
  cfc_signal_payload_u p;
  if (sig == NULL || out_val == NULL || sig->type != CFC_SIGNAL_TYPE_POINTER) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_signal_get(sig, &p);
  if (rc != CFC_OK) {
    return rc;
  }
  *out_val = p.ptr_val;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_signal_ptr_set(cfc_signal_t *sig,
                                              void *new_val) {
  cfc_signal_payload_u p;
  if (sig == NULL || sig->type != CFC_SIGNAL_TYPE_POINTER) {
    return CFC_ERR_INVAL;
  }
  memset(&p, 0, sizeof(p));
  p.ptr_val = new_val;
  return cfc_signal_set(sig, p);
}

/* ========================================================================== */
/* Computed & Effect Registration + Evaluation Helper                         */
/* ========================================================================== */

/**
 * @brief Registers a newly allocated computed or effect node in graph and
 * performs its initial dependency-tracking evaluation.
 * @param g Non-NULL owning graph.
 * @param node Non-NULL newly allocated computed or effect base node.
 * @return CFC_OK on success; on failure, unregisters and frees node cleanly.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_register_and_initial_eval(cfc_signal_graph_t *g, cfc_graph_node_t *node) {
  cfc_error_e rc;
  int is_locked;
  int is_registered;

  is_locked = 0;
  is_registered = 0;

  rc = cfc_mutex_lock(g->mutex);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  is_locked = 1;

  rc = cfc_graph_register_node(g, node);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  is_registered = 1;

  rc = cfc_eval_reactive_node(node, &is_locked);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  is_locked = 0;
  rc = cfc_mutex_unlock(g->mutex);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  return CFC_OK;

cleanup:
  return cfc_sig_rollback_new_node_destroy(g, node, is_registered, is_locked,
                                           rc);
}

/**
 * @brief Internal full computed constructor supporting generic & typed fns.
 * @param graph Optional graph (NULL = default).
 * @param type Payload type tag.
 * @param opts Optional signal options.
 * @param generic_fn Generic compute callback (or NULL).
 * @param i32_fn Typed int32 compute callback (or NULL).
 * @param str_fn Typed string compute callback (or NULL).
 * @param bool_fn Typed bool compute callback (or NULL).
 * @param userdata User pointer passed to callback.
 * @param out_comp Non-NULL output computed handle pointer.
 * @return CFC_OK on success, or error code.
 */
static CFC_NO_DISCARD cfc_error_e cfc_computed_create_full(
    cfc_signal_graph_t *graph, cfc_signal_type_e type,
    const cfc_signal_options_t *opts, cfc_compute_fn generic_fn,
    cfc_compute_int32_fn i32_fn, cfc_compute_string_fn str_fn,
    cfc_compute_bool_fn bool_fn, void *userdata, cfc_computed_t **out_comp) {
  cfc_error_e rc;
  void *raw;
  cfc_computed_t *comp;

  if (out_comp == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_comp = NULL;
  if (generic_fn == NULL && i32_fn == NULL && str_fn == NULL &&
      bool_fn == NULL) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_validate_type_and_opts(type, opts);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_alloc_graph_node(graph, opts, sizeof(cfc_computed_t),
                            CFC_NODE_COMPUTED, &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  comp = (cfc_computed_t *)raw;
  comp->type = type;
  comp->compute_fn = generic_fn;
  comp->compute_i32_fn = i32_fn;
  comp->compute_str_fn = str_fn;
  comp->compute_bool_fn = bool_fn;
  comp->userdata = userdata;
  if (opts != NULL) {
    comp->destructor_fn = opts->destructor_fn;
  }

  rc = cfc_register_and_initial_eval(comp->base.graph, &comp->base);
  if (rc != CFC_OK) {
    return rc;
  }
  *out_comp = comp;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_computed_create_in_graph(
    cfc_signal_graph_t *graph, cfc_compute_fn compute_fn, void *userdata,
    cfc_signal_type_e type, const cfc_signal_options_t *opts,
    cfc_computed_t **out_comp) {
  return cfc_computed_create_full(graph, type, opts, compute_fn, NULL, NULL,
                                  NULL, userdata, out_comp);
}

CFC_NO_DISCARD cfc_error_e cfc_computed_create(cfc_compute_fn compute_fn,
                                               void *userdata,
                                               cfc_signal_type_e type,
                                               const cfc_signal_options_t *opts,
                                               cfc_computed_t **out_comp) {
  return cfc_computed_create_full(NULL, type, opts, compute_fn, NULL, NULL,
                                  NULL, userdata, out_comp);
}

/**
 * @brief Internal computed read helper supporting tracked and untracked reads.
 * @param comp Non-NULL computed handle.
 * @param track Non-zero to record dependency edge when tracker is active.
 * @param out_val Non-NULL output payload pointer.
 * @return CFC_OK on success, CFC_ERR_CYCLE if actively evaluating, or error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_computed_read_internal(
    cfc_computed_t *comp, int track, cfc_signal_payload_u *out_val) {
  cfc_error_e rc;
  cfc_signal_graph_t *g;

  if (comp == NULL || out_val == NULL) {
    return CFC_ERR_INVAL;
  }
  g = comp->base.graph;
  rc = cfc_mutex_lock(g->mutex);
  if (rc != CFC_OK) {
    return rc;
  }
  if (comp->base.is_evaluating != 0) {
    rc = CFC_ERR_CYCLE;
    goto cleanup;
  }
  if (track != 0 && g->current_tracker != NULL && g->untracked_depth == 0) {
    rc = cfc_node_add_dependent(&comp->base, g->current_tracker);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }
  *out_val = comp->cached_value;
  rc = CFC_OK;

cleanup:
  return cfc_sig_unlock_if_held_destroy(g->mutex, 1, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_computed_get(cfc_computed_t *comp,
                                            cfc_signal_payload_u *out_val) {
  return cfc_computed_read_internal(comp, 1, out_val);
}

CFC_NO_DISCARD cfc_error_e cfc_computed_peek(cfc_computed_t *comp,
                                             cfc_signal_payload_u *out_val) {
  return cfc_computed_read_internal(comp, 0, out_val);
}

CFC_NO_DISCARD cfc_error_e
cfc_computed_int32_create(cfc_compute_int32_fn compute_fn, void *userdata,
                          cfc_computed_t **out_comp) {
  return cfc_computed_create_full(NULL, CFC_SIGNAL_TYPE_INT32, NULL, NULL,
                                  compute_fn, NULL, NULL, userdata, out_comp);
}

CFC_NO_DISCARD cfc_error_e cfc_computed_int32_get(cfc_computed_t *comp,
                                                  int32_t *out_val) {
  cfc_error_e rc;
  cfc_signal_payload_u p;
  if (comp == NULL || out_val == NULL || comp->type != CFC_SIGNAL_TYPE_INT32) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_computed_get(comp, &p);
  if (rc != CFC_OK) {
    return rc;
  }
  *out_val = p.i32_val;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_computed_string_create(cfc_compute_string_fn compute_fn, void *userdata,
                           cfc_computed_t **out_comp) {
  return cfc_computed_create_full(NULL, CFC_SIGNAL_TYPE_STRING, NULL, NULL,
                                  NULL, compute_fn, NULL, userdata, out_comp);
}

CFC_NO_DISCARD cfc_error_e cfc_computed_string_get(cfc_computed_t *comp,
                                                   const char **out_val) {
  cfc_error_e rc;
  cfc_signal_payload_u p;
  if (comp == NULL || out_val == NULL || comp->type != CFC_SIGNAL_TYPE_STRING) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_computed_get(comp, &p);
  if (rc != CFC_OK) {
    return rc;
  }
  *out_val = p.str_val;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_computed_bool_create(
    cfc_compute_bool_fn compute_fn, void *userdata, cfc_computed_t **out_comp) {
  return cfc_computed_create_full(NULL, CFC_SIGNAL_TYPE_BOOL, NULL, NULL, NULL,
                                  NULL, compute_fn, userdata, out_comp);
}

CFC_NO_DISCARD cfc_error_e cfc_computed_bool_get(cfc_computed_t *comp,
                                                 cfc_bool_e *out_val) {
  cfc_error_e rc;
  cfc_signal_payload_u p;
  if (comp == NULL || out_val == NULL || comp->type != CFC_SIGNAL_TYPE_BOOL) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_computed_get(comp, &p);
  if (rc != CFC_OK) {
    return rc;
  }
  *out_val = p.bool_val;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_computed_destroy(cfc_computed_t **comp) {
  cfc_computed_t *inst;
  if (comp == NULL) {
    return CFC_ERR_INVAL;
  }
  inst = *comp;
  if (inst == NULL) {
    return CFC_OK;
  }
  return cfc_reactive_node_destroy(&inst->base, (void **)comp);
}

/* ========================================================================== */
/* Reactive Effects Implementation                                            */
/* ========================================================================== */

CFC_NO_DISCARD cfc_error_e cfc_effect_create_in_graph(
    cfc_signal_graph_t *graph, cfc_effect_fn effect_fn,
    cfc_effect_cleanup_fn on_cleanup_fn, void *userdata,
    const cfc_ui_dispatcher_t *dispatcher, const cfc_signal_options_t *opts,
    cfc_effect_t **out_effect) {
  cfc_error_e rc;
  void *raw;
  cfc_effect_t *eff;

  if (out_effect == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_effect = NULL;
  if (effect_fn == NULL) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_validate_type_and_opts(CFC_SIGNAL_TYPE_INT32, opts);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_alloc_graph_node(graph, opts, sizeof(cfc_effect_t), CFC_NODE_EFFECT,
                            &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  eff = (cfc_effect_t *)raw;
  eff->effect_fn = effect_fn;
  eff->on_cleanup_fn = on_cleanup_fn;
  eff->userdata = userdata;
  if (dispatcher != NULL) {
    eff->has_dispatcher = 1;
    eff->dispatcher = *dispatcher;
  }

  rc = cfc_register_and_initial_eval(eff->base.graph, &eff->base);
  if (rc != CFC_OK) {
    return rc;
  }
  *out_effect = eff;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_effect_create(cfc_effect_fn effect_fn, cfc_effect_cleanup_fn on_cleanup_fn,
                  void *userdata, const cfc_ui_dispatcher_t *dispatcher,
                  const cfc_signal_options_t *opts, cfc_effect_t **out_effect) {
  return cfc_effect_create_in_graph(NULL, effect_fn, on_cleanup_fn, userdata,
                                    dispatcher, opts, out_effect);
}

CFC_NO_DISCARD cfc_error_e cfc_effect_destroy(cfc_effect_t **effect) {
  cfc_effect_t *inst;
  if (effect == NULL) {
    return CFC_ERR_INVAL;
  }
  inst = *effect;
  if (inst == NULL) {
    return CFC_OK;
  }
  return cfc_reactive_node_destroy(&inst->base, (void **)effect);
}
