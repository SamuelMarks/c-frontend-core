/**
 * @file signals_graph.c
 * @brief Reactive Signals DAG edge tracking, glitch-free topological DFS
 * propagation, cycle detection, isolated graph contexts, and batch/untracked
 * scopes.
 */

/* clang-format off */
#include <string.h>
#include "cfc/signals.h"
#include "cfc/string_safe.h"
#include "signals_internal.h"
/* clang-format on */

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

/** @brief Process-wide lazy default global signal graph pointer. */
static cfc_signal_graph_t *g_cfc_default_graph = NULL;

CFC_NO_DISCARD cfc_error_e cfc_resolve_node_alloc_destroy(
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

CFC_NO_DISCARD cfc_error_e cfc_payload_clone(const cfc_allocator_t *alloc,
                                             cfc_signal_type_e type,
                                             cfc_signal_payload_u src,
                                             cfc_signal_payload_u *out_dst) {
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

CFC_NO_DISCARD cfc_error_e cfc_sig_err_acc_destroy(cfc_error_e new_err,
                                                   cfc_error_e prev_err) {
  if (prev_err != CFC_OK) {
    return prev_err;
  }
  return new_err;
}

CFC_NO_DISCARD cfc_error_e cfc_sig_free_acc_destroy(
    const cfc_allocator_t *alloc, void **ptr_ref, cfc_error_e prev_err) {
  void *raw;
  raw = *ptr_ref;
  *ptr_ref = NULL;
  return cfc_sig_err_acc_destroy(cfc_alloc_free_ptr(alloc, raw), prev_err);
}

CFC_NO_DISCARD cfc_error_e cfc_sig_unlock_if_held_destroy(
    cfc_mutex_t *mutex, int is_locked, cfc_error_e prev_err) {
  if (is_locked != 0) {
    return cfc_sig_err_acc_destroy(cfc_mutex_unlock(mutex), prev_err);
  }
  return prev_err;
}

CFC_NO_DISCARD cfc_error_e cfc_sig_try_lock_destroy(cfc_mutex_t *mutex,
                                                    int *io_is_locked,
                                                    cfc_error_e prev_err) {
  cfc_error_e lock_rc;
  lock_rc = cfc_mutex_lock(mutex);
  if (lock_rc != CFC_OK) {
    return cfc_sig_err_acc_destroy(lock_rc, prev_err);
  }
  *io_is_locked = 1;
  return prev_err;
}

CFC_NO_DISCARD cfc_error_e cfc_payload_release_destroy(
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

CFC_NO_DISCARD cfc_error_e cfc_payload_equals(cfc_signal_type_e type,
                                              cfc_equality_fn equality_fn,
                                              cfc_signal_payload_u a,
                                              cfc_signal_payload_u b,
                                              cfc_bool_e *out_equal) {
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

CFC_NO_DISCARD cfc_error_e cfc_graph_register_node(cfc_signal_graph_t *graph,
                                                   cfc_graph_node_t *node) {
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

CFC_NO_DISCARD cfc_error_e cfc_graph_unregister_node_destroy(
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

CFC_NO_DISCARD cfc_error_e cfc_node_add_dependent(cfc_graph_node_t *dep,
                                                  cfc_graph_node_t *child) {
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

CFC_NO_DISCARD cfc_error_e cfc_eval_reactive_node(cfc_graph_node_t *node,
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

CFC_NO_DISCARD cfc_error_e cfc_graph_propagate(cfc_signal_graph_t *graph,
                                               cfc_graph_node_t *single_root,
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

CFC_NO_DISCARD cfc_error_e cfc_resolve_graph(cfc_signal_graph_t *graph,
                                             cfc_signal_graph_t **out_graph) {
  if (graph != NULL) {
    *out_graph = graph;
    return CFC_OK;
  }
  return cfc_signal_graph_get_default(out_graph);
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
