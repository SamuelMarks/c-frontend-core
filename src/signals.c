/**
 * @file signals.c
 * @brief Writable reactive signals, ergonomic typed signal wrappers, computed
 * derived signals, and reactive side-effects.
 */

/* clang-format off */
#include <string.h>
#include "cfc/signals.h"
#include "signals_internal.h"
/* clang-format on */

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
