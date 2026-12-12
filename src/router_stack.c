/**
 * @file router_stack.c
 * @brief View-agnostic router lifecycle, route registration, route guards,
 * back/forward navigation stack, and reactive route signals.
 */

/* clang-format off */
#include <string.h>
#include "cfc/string_safe.h"
#include "router_internal.h"
/* clang-format on */

/**
 * @brief Invokes mount_fn on view if both view and mount_fn are non-NULL.
 * @param router Non-NULL router handle.
 * @param view View pointer (may be NULL).
 * @return CFC_OK on success, or mount_fn error code.
 */
static CFC_NO_DISCARD cfc_error_e cfc_router_view_mount(cfc_router_t *router,
                                                        void *view) {
  cfc_error_e rc;
  if (view != NULL && router->view_ops.mount_fn != NULL) {
    rc = router->view_ops.mount_fn(router->view_ops.host_container, view,
                                   router->view_ops.adapter_ctx);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  return CFC_OK;
}

/**
 * @brief Invokes unmount_fn on view if both view and unmount_fn are non-NULL.
 * @param router Non-NULL router handle.
 * @param view View pointer (may be NULL).
 * @return CFC_OK on success, or unmount_fn error code.
 */
static CFC_NO_DISCARD cfc_error_e cfc_router_view_unmount(cfc_router_t *router,
                                                          void *view) {
  cfc_error_e rc;
  if (view != NULL && router->view_ops.unmount_fn != NULL) {
    rc = router->view_ops.unmount_fn(router->view_ops.host_container, view,
                                     router->view_ops.adapter_ctx);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  return CFC_OK;
}

/**
 * @brief Invokes unmount_fn on view during teardown and preserves prev_err.
 * @param router Non-NULL router handle.
 * @param view View pointer (may be NULL).
 * @param prev_err Previously accumulated error.
 * @return prev_err if non-OK, otherwise unmount result.
 */
static CFC_NO_DISCARD cfc_error_e cfc_router_view_unmount_acc_destroy(
    cfc_router_t *router, void *view, cfc_error_e prev_err) {
  return cfc_router_err_acc_destroy(cfc_router_view_unmount(router, view),
                                    prev_err);
}

/**
 * @brief Destroys a view pointer via destroy_fn and clears `*view_ptr = NULL`.
 * @param router Non-NULL router handle.
 * @param view_ptr Non-NULL pointer to view instance pointer.
 * @return CFC_OK on success, or destroy_fn error code.
 */
static CFC_NO_DISCARD cfc_error_e cfc_router_view_destroy(cfc_router_t *router,
                                                          void **view_ptr) {
  void *v;
  cfc_error_e rc;
  if (*view_ptr != NULL) {
    v = *view_ptr;
    *view_ptr = NULL;
    if (router->view_ops.destroy_fn != NULL) {
      rc = router->view_ops.destroy_fn(v, router->view_ops.adapter_ctx);
      if (rc != CFC_OK) {
        return rc;
      }
    }
  }
  return CFC_OK;
}

/**
 * @brief Invokes optional state destructor and preserves earliest error.
 * @param state Optional state pointer.
 * @param state_dtor Optional state destructor callback.
 * @param prev_err Existing accumulated error (`CFC_OK` if none yet).
 * @return `prev_err` if non-OK, else destructor result.
 */
static CFC_NO_DISCARD cfc_error_e cfc_router_state_cleanup_destroy(
    void *state, cfc_route_state_destructor_fn state_dtor,
    cfc_error_e prev_err) {
  if (state != NULL && state_dtor != NULL) {
    return cfc_router_err_acc_destroy(state_dtor(state), prev_err);
  }
  return prev_err;
}

/**
 * @brief Releases all owned resources of a history entry (view, state,
 * strings).
 * @param router Non-NULL router handle.
 * @param entry Non-NULL history entry to clean up.
 * @return CFC_OK on success, or first cleanup error encountered.
 */
static CFC_NO_DISCARD cfc_error_e cfc_router_entry_cleanup_destroy(
    cfc_router_t *router, cfc_history_entry_t *entry) {
  void *st;
  cfc_route_state_destructor_fn dtor;
  cfc_error_e err;

  err = cfc_router_view_destroy(router, &entry->view);
  st = entry->state;
  dtor = entry->state_destructor_fn;
  entry->state = NULL;
  entry->state_destructor_fn = NULL;
  err = cfc_router_state_cleanup_destroy(st, dtor, err);
  err = cfc_router_free_acc_destroy(router->alloc, (void **)&entry->full_uri,
                                    err);
  err = cfc_router_free_acc_destroy(router->alloc, (void **)&entry->path, err);
  return err;
}

/**
 * @brief Synchronizes the router's reactive signals with current stack state.
 * @param router Non-NULL router handle (must have `active_depth > 0`).
 * @return CFC_OK on success, or signal update error code.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_router_sync_signals(cfc_router_t *router) {
#ifndef CFC_NO_SIGNALS
  const char *cur_path;
  cfc_bool_e can_back;
  cfc_bool_e can_fwd;
  cfc_error_e rc;

  cur_path = router->stack[router->active_depth - 1u].path;
  can_back = (router->active_depth > 1u) ? CFC_TRUE : CFC_FALSE;
  can_fwd = (router->active_depth < router->stack_total) ? CFC_TRUE : CFC_FALSE;

  rc = cfc_signal_string_set(router->path_signal, cur_path);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_bool_set(router->can_go_back_signal, can_back);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_bool_set(router->can_go_forward_signal, can_fwd);
  if (rc != CFC_OK) {
    return rc;
  }
  return CFC_OK;
#else
  return (cfc_error_e)((int)CFC_OK + ((router == NULL) * 0));
#endif
}

/**
 * @brief Emits a platform history synchronization event when a bridge is
 * active.
 * @param router Non-NULL router handle.
 * @param full_uri URI string for push/replace operations (ignored for
 * back/fwd).
 * @param op 0 = push, 1 = replace, 2 = back, 3 = forward.
 * @return CFC_OK on success, or bridge callback error code.
 */
static CFC_NO_DISCARD cfc_error_e cfc_router_emit_bridge(cfc_router_t *router,
                                                         const char *full_uri,
                                                         int op) {
  cfc_error_e rc;

  if (router->has_history_bridge == CFC_FALSE ||
      router->suppress_bridge_emit == CFC_TRUE) {
    return CFC_OK;
  }

  if (op == 0 || op == 1) {
    CFC_NO_DISCARD cfc_error_e (*fn)(const char *, void *);

    fn = (op == 0) ? router->history_bridge.push_state_fn
                   : router->history_bridge.replace_state_fn;
    if (fn == NULL) {
      return CFC_OK;
    }
    {
      char escaped[1024];
      rc = cfc_router_escape_js_string(full_uri, escaped, sizeof(escaped));
      if (rc != CFC_OK) {
        return rc;
      }
      rc = fn(escaped, router->history_bridge.bridge_ctx);
      if (rc != CFC_OK) {
        return rc;
      }
      return CFC_OK;
    }
  }

  if (op == 2) {
    if (router->history_bridge.back_fn != NULL) {
      rc = router->history_bridge.back_fn(router->history_bridge.bridge_ctx);
      if (rc != CFC_OK) {
        return rc;
      }
    }
    return CFC_OK;
  }

  if (router->history_bridge.forward_fn != NULL) {
    rc = router->history_bridge.forward_fn(router->history_bridge.bridge_ctx);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  return CFC_OK;
}

/**
 * @brief Reconstructs a canonical full URI (`norm_path[?query][#raw_frag]`)
 * preserving query and fragment slices for history replay.
 * @param alloc Optional allocator pointer.
 * @param norm_path Normalized path string.
 * @param raw_uri Original input URI string (inspected for raw `'#fragment'`).
 * @param raw_query Extracted raw query string ("" if none).
 * @param out_full_uri Non-NULL output receiving heap-allocated canonical URI.
 * @return CFC_OK on success, or CFC_ERR_NOMEM on OOM.
 */
static CFC_NO_DISCARD cfc_error_e cfc_router_build_canonical_uri(
    const cfc_allocator_t *alloc, const char *norm_path, const char *raw_uri,
    const char *raw_query, char **out_full_uri) {
  const char *raw_hash;
  size_t p_len;
  size_t q_len;
  size_t f_len;
  size_t total;
  char *buf;
  size_t pos;
  cfc_error_e rc;

  raw_hash = strchr(raw_uri, '#');
  p_len = strlen(norm_path);
  q_len = strlen(raw_query);
  f_len = (raw_hash != NULL && raw_hash[1] != '\0') ? strlen(raw_hash + 1) : 0u;

  total =
      p_len + (q_len > 0 ? (1u + q_len) : 0u) + (f_len > 0 ? (1u + f_len) : 0u);
  rc = cfc_alloc_malloc(alloc, total + 1u, (void **)&buf);
  if (rc != CFC_OK) {
    return rc;
  }

  memcpy(buf, norm_path, p_len);
  pos = p_len;
  if (q_len > 0) {
    buf[pos++] = '?';
    memcpy(buf + pos, raw_query, q_len);
    pos += q_len;
  }
  if (f_len > 0) {
    buf[pos++] = '#';
    memcpy(buf + pos, raw_hash + 1, f_len);
    pos += f_len;
  }
  buf[pos] = '\0';
  *out_full_uri = buf;
  return CFC_OK;
}

/**
 * @brief Runs a slice of route guards against `(from_path, to_path)`.
 * @param guards Array of guard entries.
 * @param guard_count Number of guards in array.
 * @param from_path Current active path (or "").
 * @param to_path Candidate target normalized path.
 * @param out_action Output decision (`ALLOW`, `BLOCK`, or `REDIRECT`).
 * @param redirect_buf Buffer receiving redirect target URI.
 * @param redirect_cap Capacity of redirect_buf.
 * @return CFC_OK on success, or guard error code.
 */
static CFC_NO_DISCARD cfc_error_e cfc_router_run_guard_list(
    const cfc_route_guard_entry_t *guards, size_t guard_count,
    const char *from_path, const char *to_path, cfc_guard_action_e *out_action,
    char *redirect_buf, size_t redirect_cap) {
  size_t i;
  cfc_error_e rc;

  *out_action = CFC_GUARD_ALLOW;
  for (i = 0; i < guard_count; ++i) {
    cfc_guard_action_e act;
    act = CFC_GUARD_ALLOW;
    redirect_buf[0] = '\0';
    rc = guards[i].guard_fn(from_path, to_path, guards[i].userdata, &act,
                            redirect_buf, redirect_cap);
    if (rc != CFC_OK) {
      return rc;
    }
    if (act != CFC_GUARD_ALLOW) {
      *out_action = act;
      return CFC_OK;
    }
  }
  return CFC_OK;
}

/**
 * @brief Evaluates all can-deactivate and can-activate guards, following
 * redirects up to `router->max_redirect_hops`.
 * @param router Non-NULL router handle.
 * @param initial_uri Initial requested URI or path.
 * @param out_final_uri Non-NULL output receiving final approved URI string.
 * @return CFC_OK if allowed, CFC_ERR_GUARD_BLOCKED if blocked,
 * CFC_ERR_REDIRECT_LOOP if redirect limit exceeded, or another error code.
 */
static CFC_NO_DISCARD cfc_error_e cfc_router_evaluate_guards(
    cfc_router_t *router, const char *initial_uri, char **out_final_uri) {
  const char *from_path;
  char *candidate;
  size_t hops;
  cfc_error_e rc;
  cfc_error_e clean_rc;

  *out_final_uri = NULL;
  from_path = (router->active_depth > 0)
                  ? router->stack[router->active_depth - 1].path
                  : "";

  rc = cfc_strdup(router->alloc, initial_uri, &candidate);
  if (rc != CFC_OK) {
    return rc;
  }

  hops = 0;
  for (;;) {
    char *to_path;
    cfc_guard_action_e action;
    char redirect_buf[CFC_ROUTER_REDIRECT_BUF_CAP];

    to_path = NULL;
    rc = cfc_router_normalize_uri(router->alloc, candidate,
                                  router->strict_trailing_slash, &to_path, NULL,
                                  NULL);
    if (rc != CFC_OK) {
      return cfc_router_free_acc_destroy(router->alloc, (void **)&candidate,
                                         rc);
    }

    action = CFC_GUARD_ALLOW;
    if (router->active_depth > 0 && router->deactivate_guard_count > 0) {
      rc = cfc_router_run_guard_list(
          router->deactivate_guards, router->deactivate_guard_count, from_path,
          to_path, &action, redirect_buf, sizeof(redirect_buf));
      if (rc != CFC_OK) {
        return cfc_router_free_acc_destroy(
            router->alloc, (void **)&candidate,
            cfc_router_free_acc_destroy(router->alloc, (void **)&to_path, rc));
      }
    }

    if (action == CFC_GUARD_ALLOW && router->activate_guard_count > 0) {
      rc = cfc_router_run_guard_list(
          router->activate_guards, router->activate_guard_count, from_path,
          to_path, &action, redirect_buf, sizeof(redirect_buf));
      if (rc != CFC_OK) {
        return cfc_router_free_acc_destroy(
            router->alloc, (void **)&candidate,
            cfc_router_free_acc_destroy(router->alloc, (void **)&to_path, rc));
      }
    }

    clean_rc = cfc_alloc_free(router->alloc, (void **)&to_path);
    if (clean_rc != CFC_OK) {
      clean_rc = cfc_router_free_acc_destroy(router->alloc, (void **)&candidate,
                                             clean_rc);
      return clean_rc;
    }

    if (action == CFC_GUARD_ALLOW) {
      *out_final_uri = candidate;
      return CFC_OK;
    }

    clean_rc = cfc_alloc_free(router->alloc, (void **)&candidate);
    if (clean_rc != CFC_OK) {
      return clean_rc;
    }

    if (action == CFC_GUARD_BLOCK) {
      return CFC_ERR_GUARD_BLOCKED;
    }

    /* CFC_GUARD_REDIRECT */
    if (redirect_buf[0] == '\0') {
      return CFC_ERR_INVAL;
    }
    if (hops >= router->max_redirect_hops) {
      return CFC_ERR_REDIRECT_LOOP;
    }
    hops++;
    rc = cfc_strdup(router->alloc, redirect_buf, &candidate);
    if (rc != CFC_OK) {
      return rc;
    }
  }
}

/**
 * @brief Releases temporary URI slices allocated in
 * cfc_router_instantiate_route while preserving prev_err.
 * @param alloc Optional allocator pointer.
 * @param full_uri Pointer to canonical full_uri string pointer.
 * @param frag_str Pointer to fragment string pointer.
 * @param raw_query Pointer to raw query string pointer.
 * @param norm_path Pointer to normalized path string pointer.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered.
 */
static CFC_NO_DISCARD cfc_error_e cfc_router_inst_uris_cleanup_destroy(
    const cfc_allocator_t *alloc, char **full_uri, char **frag_str,
    char **raw_query, char **norm_path, cfc_error_e prev_err) {
  cfc_error_e err;
  err = cfc_router_free_acc_destroy(alloc, (void **)full_uri, prev_err);
  err = cfc_router_free_acc_destroy(alloc, (void **)frag_str, err);
  err = cfc_router_free_acc_destroy(alloc, (void **)raw_query, err);
  return cfc_router_free_acc_destroy(alloc, (void **)norm_path, err);
}

/**
 * @brief Matches a URI against registered routes and invokes the matched route
 * factory to build the view.
 * @param router Non-NULL router handle.
 * @param uri_or_path Non-NULL target URI or path.
 * @param state Optional state pointer exposed on the route request.
 * @param out_full_uri Optional pointer receiving canonical full URI.
 * @param out_norm_path Optional pointer receiving normalized path.
 * @param out_view Non-NULL pointer receiving instantiated view.
 * @return CFC_OK on match and factory success, CFC_ERR_NOT_FOUND if no route
 * matched, or another error code.
 */
static CFC_NO_DISCARD cfc_error_e cfc_router_instantiate_route(
    cfc_router_t *router, const char *uri_or_path, void *state,
    char **out_full_uri, char **out_norm_path, void **out_view) {
  char *norm_path;
  char *raw_query;
  char *frag_str;
  char *full_uri;
  size_t i;
  cfc_error_e rc;
  cfc_error_e clean_rc;

  norm_path = NULL;
  raw_query = NULL;
  frag_str = NULL;
  full_uri = NULL;

  rc = cfc_router_normalize_uri(router->alloc, uri_or_path,
                                router->strict_trailing_slash, &norm_path,
                                &raw_query, &frag_str);
  if (rc != CFC_OK) {
    return rc;
  }

  for (i = 0; i < router->route_count; ++i) {
    cfc_route_request_t req;
    cfc_bool_e matched;

    memset(&req, 0, sizeof(req));
    req.alloc = router->alloc;
    req.state = state;

    rc = cfc_router_match_pattern(router->alloc, router->routes[i].pattern,
                                  norm_path, router->strict_trailing_slash,
                                  &req, &matched);
    if (rc != CFC_OK) {
      return cfc_router_inst_uris_cleanup_destroy(
          router->alloc, &full_uri, &frag_str, &raw_query, &norm_path,
          cfc_router_err_acc_destroy(cfc_route_request_cleanup_free(&req), rc));
    }

    if (matched == CFC_TRUE) {
      void *created_view;
      char *saved_path;

      rc = cfc_router_parse_query(&req, raw_query);
      if (rc != CFC_OK) {
        return cfc_router_inst_uris_cleanup_destroy(
            router->alloc, &full_uri, &frag_str, &raw_query, &norm_path,
            cfc_router_err_acc_destroy(cfc_route_request_cleanup_free(&req),
                                       rc));
      }

      if (out_full_uri != NULL) {
        rc = cfc_router_build_canonical_uri(router->alloc, norm_path,
                                            uri_or_path, raw_query, &full_uri);
        if (rc != CFC_OK) {
          return cfc_router_inst_uris_cleanup_destroy(
              router->alloc, &full_uri, &frag_str, &raw_query, &norm_path,
              cfc_router_err_acc_destroy(cfc_route_request_cleanup_free(&req),
                                         rc));
        }
      }

      req.path = norm_path;
      norm_path = NULL;
      req.fragment = frag_str;
      frag_str = NULL;

      created_view = NULL;
      rc = router->routes[i].factory_fn(&req, router->routes[i].userdata,
                                        &created_view);
      if (rc != CFC_OK) {
        return cfc_router_inst_uris_cleanup_destroy(
            router->alloc, &full_uri, &frag_str, &raw_query, &norm_path,
            cfc_router_err_acc_destroy(cfc_route_request_cleanup_free(&req),
                                       rc));
      }

      saved_path = NULL;
      if (out_norm_path != NULL) {
        saved_path = req.path;
        req.path = NULL;
      }

      clean_rc = cfc_route_request_cleanup_free(&req);
      clean_rc = cfc_router_free_acc_destroy(router->alloc, (void **)&raw_query,
                                             clean_rc);
      if (clean_rc != CFC_OK) {
        cfc_error_e v_rc;
        v_rc = cfc_router_view_destroy(router, &created_view);
        clean_rc = cfc_router_err_acc_destroy(v_rc, clean_rc);
        clean_rc = cfc_router_free_acc_destroy(router->alloc,
                                               (void **)&saved_path, clean_rc);
        return cfc_router_inst_uris_cleanup_destroy(router->alloc, &full_uri,
                                                    &frag_str, &raw_query,
                                                    &norm_path, clean_rc);
      }

      if (out_norm_path != NULL) {
        *out_norm_path = saved_path;
      }
      if (out_full_uri != NULL) {
        *out_full_uri = full_uri;
      }
      *out_view = created_view;
      return CFC_OK;
    }

    clean_rc = cfc_route_request_cleanup_free(&req);
    if (clean_rc != CFC_OK) {
      return cfc_router_inst_uris_cleanup_destroy(router->alloc, &full_uri,
                                                  &frag_str, &raw_query,
                                                  &norm_path, clean_rc);
    }
  }

  return cfc_router_inst_uris_cleanup_destroy(router->alloc, &full_uri,
                                              &frag_str, &raw_query, &norm_path,
                                              CFC_ERR_NOT_FOUND);
}

/**
 * @brief Commits a prepared history entry onto the router stack (either
 * pushing and pruning forward history, or replacing the active entry).
 * @param router Non-NULL router handle.
 * @param full_uri Owned canonical URI string (consumed even on failure).
 * @param norm_path Owned normalized path string (consumed even on failure).
 * @param view Instantiated view pointer (destroyed on failure).
 * @param is_prebuilt Whether entry was created via push_view/replace_view.
 * @param state Custom state pointer (destroyed on failure if destructor set).
 * @param state_dtor Optional state destructor callback.
 * @param replace_current When CFC_TRUE, replaces active entry if stack > 0.
 * @return CFC_OK on success, or an error code.
 */
static CFC_NO_DISCARD cfc_error_e cfc_router_commit_entry(
    cfc_router_t *router, char *full_uri, char *norm_path, void *view,
    cfc_bool_e is_prebuilt, void *state,
    cfc_route_state_destructor_fn state_dtor, cfc_bool_e replace_current) {
  cfc_history_entry_t pending;
  size_t i;
  int bridge_op;
  const char *committed_uri;
  cfc_error_e rc;
  cfc_error_e clean_rc;

  pending.full_uri = full_uri;
  pending.path = norm_path;
  pending.view = view;
  pending.is_prebuilt = is_prebuilt;
  pending.state = state;
  pending.state_destructor_fn = state_dtor;

  if (replace_current == CFC_TRUE && router->active_depth > 0) {
    cfc_history_entry_t *active;
    active = &router->stack[router->active_depth - 1];

    rc = cfc_router_view_unmount(router, active->view);
    if (rc != CFC_OK) {
      clean_rc = cfc_router_entry_cleanup_destroy(router, &pending);
      return cfc_router_err_acc_destroy(clean_rc, rc);
    }

    clean_rc = cfc_router_entry_cleanup_destroy(router, active);
    if (clean_rc != CFC_OK) {
      cfc_error_e pend_rc;
      for (i = router->active_depth; i < router->stack_total; ++i) {
        router->stack[i - 1u] = router->stack[i];
      }
      router->active_depth--;
      router->stack_total--;
      pend_rc = cfc_router_entry_cleanup_destroy(router, &pending);
      return cfc_router_err_acc_destroy(pend_rc, clean_rc);
    }

    *active = pending;
    bridge_op = 1;
    committed_uri = active->full_uri;
  } else {
    /* Ensure stack capacity BEFORE mutating active view or pruning forward */
    if (router->active_depth >= router->stack_cap) {
      size_t new_cap;
      cfc_history_entry_t *new_stack;

      new_cap = (router->stack_cap == 0) ? 4u : (router->stack_cap * 2u);
      rc = cfc_alloc_realloc(router->alloc, router->stack,
                             new_cap * sizeof(cfc_history_entry_t),
                             (void **)&new_stack);
      if (rc != CFC_OK) {
        clean_rc = cfc_router_entry_cleanup_destroy(router, &pending);
        return cfc_router_err_acc_destroy(clean_rc, rc);
      }
      router->stack = new_stack;
      router->stack_cap = new_cap;
    }

    if (router->active_depth > 0) {
      cfc_history_entry_t *prev;
      prev = &router->stack[router->active_depth - 1];

      rc = cfc_router_view_unmount(router, prev->view);
      if (rc != CFC_OK) {
        clean_rc = cfc_router_entry_cleanup_destroy(router, &pending);
        return cfc_router_err_acc_destroy(clean_rc, rc);
      }

      if (router->retention == CFC_STACK_DESTROY_ON_PUSH &&
          prev->is_prebuilt == CFC_FALSE) {
        clean_rc = cfc_router_view_destroy(router, &prev->view);
        if (clean_rc != CFC_OK) {
          cfc_error_e pend_rc;
          pend_rc = cfc_router_entry_cleanup_destroy(router, &pending);
          return cfc_router_err_acc_destroy(pend_rc, clean_rc);
        }
      }
    }

    /* Prune any retained forward history branch */
    for (i = router->active_depth; i < router->stack_total; ++i) {
      clean_rc = cfc_router_entry_cleanup_destroy(router, &router->stack[i]);
      if (clean_rc != CFC_OK) {
        router->stack_total = router->active_depth;
        rc = cfc_router_entry_cleanup_destroy(router, &pending);
        return cfc_router_err_acc_destroy(rc, clean_rc);
      }
    }
    router->stack_total = router->active_depth;

    router->stack[router->stack_total] = pending;
    router->stack_total++;
    router->active_depth = router->stack_total;
    bridge_op = (replace_current == CFC_TRUE) ? 1 : 0;
    committed_uri = router->stack[router->active_depth - 1].full_uri;
  }

  rc = cfc_router_view_mount(router,
                             router->stack[router->active_depth - 1].view);
  if (rc != CFC_OK) {
    return rc;
  }

  rc = cfc_router_sync_signals(router);
  if (rc != CFC_OK) {
    return rc;
  }

  rc = cfc_router_emit_bridge(router, committed_uri, bridge_op);
  if (rc != CFC_OK) {
    return rc;
  }

  return CFC_OK;
}

/* ========================================================================== */
/* Public Router API                                                          */
/* ========================================================================== */

CFC_NO_DISCARD cfc_error_e cfc_router_create(const cfc_view_ops_t *view_ops,
                                             const cfc_router_options_t *opts,
                                             cfc_router_t **out_router) {
  const cfc_allocator_t *alloc;
  cfc_router_t *r;
  cfc_error_e rc;

  if (out_router == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_router = NULL;

  alloc = (opts != NULL) ? opts->alloc : NULL;
  rc = cfc_alloc_calloc(alloc, 1u, sizeof(cfc_router_t), (void **)&r);
  if (rc != CFC_OK) {
    return rc;
  }

  r->alloc = alloc;
  if (view_ops != NULL) {
    r->view_ops = *view_ops;
  }
  if (opts != NULL) {
    r->retention = opts->retention;
    r->strict_trailing_slash = opts->strict_trailing_slash;
    r->max_redirect_hops = (opts->max_redirect_hops > 0)
                               ? opts->max_redirect_hops
                               : CFC_ROUTER_DEFAULT_MAX_REDIRECTS;
  } else {
    r->retention = CFC_STACK_DESTROY_ON_PUSH;
    r->strict_trailing_slash = CFC_FALSE;
    r->max_redirect_hops = CFC_ROUTER_DEFAULT_MAX_REDIRECTS;
  }

#ifndef CFC_NO_SIGNALS
  {
    cfc_signal_graph_t *graph;
    cfc_signal_options_t sig_opts;
    cfc_signal_payload_u payload;
    cfc_error_e clean_rc;

    graph = (opts != NULL) ? opts->signal_graph : NULL;
    if (graph == NULL) {
      rc = cfc_signal_graph_get_default(&graph);
      if (rc != CFC_OK) {
        return cfc_router_free_acc_destroy(alloc, (void **)&r, rc);
      }
    }

    memset(&sig_opts, 0, sizeof(sig_opts));
    sig_opts.alloc = alloc;

    memset(&payload, 0, sizeof(payload));
    {
      union {
        const char *cstr;
        char *mstr;
      } empty_str;
      empty_str.cstr = "";
      payload.str_val = empty_str.mstr;
    }
    rc = cfc_signal_create_in_graph(graph, payload, CFC_SIGNAL_TYPE_STRING,
                                    &sig_opts, &r->path_signal);
    if (rc != CFC_OK) {
      clean_rc = cfc_router_destroy(&r);
      return cfc_router_err_acc_destroy(clean_rc, rc);
    }

    memset(&payload, 0, sizeof(payload));
    payload.bool_val = CFC_FALSE;
    rc = cfc_signal_create_in_graph(graph, payload, CFC_SIGNAL_TYPE_BOOL,
                                    &sig_opts, &r->can_go_back_signal);
    if (rc != CFC_OK) {
      clean_rc = cfc_router_destroy(&r);
      return cfc_router_err_acc_destroy(clean_rc, rc);
    }

    rc = cfc_signal_create_in_graph(graph, payload, CFC_SIGNAL_TYPE_BOOL,
                                    &sig_opts, &r->can_go_forward_signal);
    if (rc != CFC_OK) {
      clean_rc = cfc_router_destroy(&r);
      return cfc_router_err_acc_destroy(clean_rc, rc);
    }
  }
#endif

  *out_router = r;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_router_destroy(cfc_router_t **router) {
  cfc_router_t *r;
  const cfc_allocator_t *alloc;
  size_t i;
  cfc_error_e err;
  cfc_error_e rc;

  if (router == NULL) {
    return CFC_ERR_INVAL;
  }
  if (*router == NULL) {
    return CFC_OK;
  }

  r = *router;
  *router = NULL;
  alloc = r->alloc;
  err = CFC_OK;

  if (r->active_depth > 0) {
    err = cfc_router_view_unmount_acc_destroy(
        r, r->stack[r->active_depth - 1].view, err);
  }

  for (i = r->stack_total; i > 0; --i) {
    rc = cfc_router_entry_cleanup_destroy(r, &r->stack[i - 1]);
    err = cfc_router_err_acc_destroy(rc, err);
  }
  err = cfc_router_free_acc_destroy(alloc, (void **)&r->stack, err);

  for (i = 0; i < r->route_count; ++i) {
    err =
        cfc_router_free_acc_destroy(alloc, (void **)&r->routes[i].pattern, err);
  }
  err = cfc_router_free_acc_destroy(alloc, (void **)&r->routes, err);
  err = cfc_router_free_acc_destroy(alloc, (void **)&r->activate_guards, err);
  err = cfc_router_free_acc_destroy(alloc, (void **)&r->deactivate_guards, err);

#ifndef CFC_NO_SIGNALS
  rc = cfc_signal_destroy(&r->path_signal);
  err = cfc_router_err_acc_destroy(rc, err);
  rc = cfc_signal_destroy(&r->can_go_back_signal);
  err = cfc_router_err_acc_destroy(rc, err);
  rc = cfc_signal_destroy(&r->can_go_forward_signal);
  err = cfc_router_err_acc_destroy(rc, err);
#endif

  err = cfc_router_free_acc_destroy(alloc, (void **)&r, err);
  return err;
}

CFC_NO_DISCARD cfc_error_e cfc_router_register(cfc_router_t *router,
                                               const char *pattern,
                                               cfc_route_factory_fn factory_fn,
                                               void *userdata) {
  char *norm_pat;
  cfc_error_e rc;

  if (router == NULL || pattern == NULL || factory_fn == NULL) {
    return CFC_ERR_INVAL;
  }

  rc = cfc_router_normalize_uri(router->alloc, pattern,
                                router->strict_trailing_slash, &norm_pat, NULL,
                                NULL);
  if (rc != CFC_OK) {
    return rc;
  }

  if (router->route_count >= router->route_cap) {
    size_t new_cap;
    cfc_route_def_t *new_routes;

    new_cap = (router->route_cap == 0) ? 8u : (router->route_cap * 2u);
    rc = cfc_alloc_realloc(router->alloc, router->routes,
                           new_cap * sizeof(cfc_route_def_t),
                           (void **)&new_routes);
    if (rc != CFC_OK) {
      return cfc_router_free_acc_destroy(router->alloc, (void **)&norm_pat, rc);
    }
    router->routes = new_routes;
    router->route_cap = new_cap;
  }

  router->routes[router->route_count].pattern = norm_pat;
  router->routes[router->route_count].factory_fn = factory_fn;
  router->routes[router->route_count].userdata = userdata;
  router->route_count++;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_router_add_can_activate_guard(
    cfc_router_t *router, cfc_route_guard_fn guard_fn, void *userdata) {
  cfc_route_guard_entry_t *next_arr;
  cfc_error_e rc;

  if (router == NULL || guard_fn == NULL) {
    return CFC_ERR_INVAL;
  }

  rc = cfc_alloc_realloc(router->alloc, router->activate_guards,
                         (router->activate_guard_count + 1u) *
                             sizeof(cfc_route_guard_entry_t),
                         (void **)&next_arr);
  if (rc != CFC_OK) {
    return rc;
  }
  next_arr[router->activate_guard_count].guard_fn = guard_fn;
  next_arr[router->activate_guard_count].userdata = userdata;
  router->activate_guards = next_arr;
  router->activate_guard_count++;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_router_add_can_deactivate_guard(
    cfc_router_t *router, cfc_route_guard_fn guard_fn, void *userdata) {
  cfc_route_guard_entry_t *next_arr;
  cfc_error_e rc;

  if (router == NULL || guard_fn == NULL) {
    return CFC_ERR_INVAL;
  }

  rc = cfc_alloc_realloc(router->alloc, router->deactivate_guards,
                         (router->deactivate_guard_count + 1u) *
                             sizeof(cfc_route_guard_entry_t),
                         (void **)&next_arr);
  if (rc != CFC_OK) {
    return rc;
  }
  next_arr[router->deactivate_guard_count].guard_fn = guard_fn;
  next_arr[router->deactivate_guard_count].userdata = userdata;
  router->deactivate_guards = next_arr;
  router->deactivate_guard_count++;
  return CFC_OK;
}

/**
 * @brief Shared implementation for navigate, navigate_with_state, and replace.
 * @param router Non-NULL router handle.
 * @param path_or_uri Non-NULL target path or URI.
 * @param state Optional state pointer.
 * @param state_dtor Optional state destructor callback.
 * @param replace_current When CFC_TRUE, replaces active entry instead of push.
 * @return CFC_OK on success, or an error code.
 */
static CFC_NO_DISCARD cfc_error_e cfc_router_navigate_impl(
    cfc_router_t *router, const char *path_or_uri, void *state,
    cfc_route_state_destructor_fn state_dtor, cfc_bool_e replace_current) {
  char *approved_uri;
  char *full_uri;
  char *norm_path;
  void *view;
  cfc_error_e rc;
  cfc_error_e clean_rc;

  if (router == NULL || path_or_uri == NULL) {
    return cfc_router_state_cleanup_destroy(state, state_dtor, CFC_ERR_INVAL);
  }

  approved_uri = NULL;
  rc = cfc_router_evaluate_guards(router, path_or_uri, &approved_uri);
  if (rc != CFC_OK) {
    return cfc_router_state_cleanup_destroy(state, state_dtor, rc);
  }

  full_uri = NULL;
  norm_path = NULL;
  view = NULL;
  rc = cfc_router_instantiate_route(router, approved_uri, state, &full_uri,
                                    &norm_path, &view);
  if (rc != CFC_OK) {
    return cfc_router_state_cleanup_destroy(
        state, state_dtor,
        cfc_router_free_acc_destroy(router->alloc, (void **)&approved_uri, rc));
  }
  clean_rc = cfc_alloc_free(router->alloc, (void **)&approved_uri);
  if (clean_rc != CFC_OK) {
    cfc_history_entry_t tmp;
    tmp.full_uri = full_uri;
    tmp.path = norm_path;
    tmp.view = view;
    tmp.is_prebuilt = CFC_FALSE;
    tmp.state = state;
    tmp.state_destructor_fn = state_dtor;
    rc = cfc_router_entry_cleanup_destroy(router, &tmp);
    return cfc_router_err_acc_destroy(rc, clean_rc);
  }

  return cfc_router_commit_entry(router, full_uri, norm_path, view, CFC_FALSE,
                                 state, state_dtor, replace_current);
}

CFC_NO_DISCARD cfc_error_e cfc_router_navigate_internal(
    cfc_router_t *router, const char *uri_or_path, cfc_bool_e replace_current) {
  return cfc_router_navigate_impl(router, uri_or_path, NULL, NULL,
                                  replace_current);
}

CFC_NO_DISCARD cfc_error_e cfc_router_navigate(cfc_router_t *router,
                                               const char *path_or_uri) {
  return cfc_router_navigate_impl(router, path_or_uri, NULL, NULL, CFC_FALSE);
}

CFC_NO_DISCARD cfc_error_e cfc_router_navigate_with_state(
    cfc_router_t *router, const char *path_or_uri, void *state,
    cfc_route_state_destructor_fn state_destructor_fn) {
  return cfc_router_navigate_impl(router, path_or_uri, state,
                                  state_destructor_fn, CFC_FALSE);
}

CFC_NO_DISCARD cfc_error_e cfc_router_handle_deep_link(cfc_router_t *router,
                                                       const char *full_url) {
  return cfc_router_navigate_impl(router, full_url, NULL, NULL, CFC_FALSE);
}

CFC_NO_DISCARD cfc_error_e cfc_router_replace(cfc_router_t *router,
                                              const char *path_or_uri) {
  return cfc_router_navigate_impl(router, path_or_uri, NULL, NULL, CFC_TRUE);
}

/**
 * @brief Shared implementation for push_view and replace_view.
 * @param router Non-NULL router handle.
 * @param path Non-NULL path label.
 * @param prebuilt_view Prebuilt view pointer.
 * @param replace_current When CFC_TRUE, replaces active entry instead of push.
 * @return CFC_OK on success, or an error code.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_router_prebuilt_impl(cfc_router_t *router, const char *path,
                         void *prebuilt_view, cfc_bool_e replace_current) {
  char *norm_path;
  char *full_uri;
  cfc_error_e rc;
  cfc_error_e clean_rc;

  if (router == NULL || path == NULL) {
    return CFC_ERR_INVAL;
  }

  norm_path = NULL;
  rc = cfc_router_normalize_uri(router->alloc, path,
                                router->strict_trailing_slash, &norm_path, NULL,
                                NULL);
  if (rc != CFC_OK) {
    clean_rc = cfc_router_view_destroy(router, &prebuilt_view);
    return cfc_router_err_acc_destroy(clean_rc, rc);
  }

  rc = cfc_strdup(router->alloc, norm_path, &full_uri);
  if (rc != CFC_OK) {
    return cfc_router_err_acc_destroy(
        cfc_router_view_destroy(router, &prebuilt_view),
        cfc_router_free_acc_destroy(router->alloc, (void **)&norm_path, rc));
  }

  return cfc_router_commit_entry(router, full_uri, norm_path, prebuilt_view,
                                 CFC_TRUE, NULL, NULL, replace_current);
}

CFC_NO_DISCARD cfc_error_e cfc_router_push_view(cfc_router_t *router,
                                                const char *path,
                                                void *prebuilt_view) {
  return cfc_router_prebuilt_impl(router, path, prebuilt_view, CFC_FALSE);
}

CFC_NO_DISCARD cfc_error_e cfc_router_replace_view(cfc_router_t *router,
                                                   const char *path,
                                                   void *prebuilt_view) {
  return cfc_router_prebuilt_impl(router, path, prebuilt_view, CFC_TRUE);
}

/**
 * @brief Traverses backward (`step == -1`) or forward (`step == +1`) in the
 * existing history stack.
 * @param router Non-NULL router handle.
 * @param target_index Target 0-based index inside `router->stack`.
 * @param bridge_op 2 for back, 3 for forward.
 * @return CFC_OK on success, or an error code.
 */
static CFC_NO_DISCARD cfc_error_e cfc_router_step_history(cfc_router_t *router,
                                                          size_t target_index,
                                                          int bridge_op) {
  cfc_history_entry_t *cur;
  cfc_history_entry_t *target;
  cfc_guard_action_e action;
  char redirect_buf[CFC_ROUTER_REDIRECT_BUF_CAP];
  void *recreated_view;
  cfc_bool_e did_recreate;
  cfc_error_e rc;
  cfc_error_e clean_rc;

  cur = &router->stack[router->active_depth - 1];
  target = &router->stack[target_index];

  action = CFC_GUARD_ALLOW;
  if (router->deactivate_guard_count > 0) {
    rc = cfc_router_run_guard_list(
        router->deactivate_guards, router->deactivate_guard_count, cur->path,
        target->path, &action, redirect_buf, sizeof(redirect_buf));
    if (rc != CFC_OK) {
      return rc;
    }
  }
  if (action == CFC_GUARD_ALLOW && router->activate_guard_count > 0) {
    rc = cfc_router_run_guard_list(
        router->activate_guards, router->activate_guard_count, cur->path,
        target->path, &action, redirect_buf, sizeof(redirect_buf));
    if (rc != CFC_OK) {
      return rc;
    }
  }
  if (action == CFC_GUARD_BLOCK) {
    return CFC_ERR_GUARD_BLOCKED;
  }
  if (action == CFC_GUARD_REDIRECT) {
    if (redirect_buf[0] == '\0') {
      return CFC_ERR_INVAL;
    }
    rc = cfc_router_navigate(router, redirect_buf);
    if (rc != CFC_OK) {
      return rc;
    }
    return CFC_OK;
  }

  recreated_view = NULL;
  did_recreate = CFC_FALSE;
  if (target->view == NULL && target->is_prebuilt == CFC_FALSE) {
    rc = cfc_router_instantiate_route(router, target->full_uri, target->state,
                                      NULL, NULL, &recreated_view);
    if (rc != CFC_OK) {
      return rc;
    }
    did_recreate = CFC_TRUE;
  }

  rc = cfc_router_view_unmount(router, cur->view);
  if (rc != CFC_OK) {
    clean_rc = cfc_router_view_destroy(router, &recreated_view);
    return cfc_router_err_acc_destroy(clean_rc, rc);
  }

  if (router->retention == CFC_STACK_DESTROY_ON_PUSH &&
      cur->is_prebuilt == CFC_FALSE) {
    clean_rc = cfc_router_view_destroy(router, &cur->view);
    if (clean_rc != CFC_OK) {
      cfc_error_e rec_rc;
      rec_rc = cfc_router_view_destroy(router, &recreated_view);
      return cfc_router_err_acc_destroy(rec_rc, clean_rc);
    }
  }

  if (did_recreate == CFC_TRUE) {
    target->view = recreated_view;
  }
  router->active_depth = target_index + 1u;

  rc = cfc_router_view_mount(router, target->view);
  if (rc != CFC_OK) {
    return rc;
  }

  rc = cfc_router_sync_signals(router);
  if (rc != CFC_OK) {
    return rc;
  }

  rc = cfc_router_emit_bridge(router, target->full_uri, bridge_op);
  if (rc != CFC_OK) {
    return rc;
  }

  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_router_back(cfc_router_t *router) {
  if (router == NULL) {
    return CFC_ERR_INVAL;
  }
  if (router->active_depth <= 1u) {
    return CFC_ERR_EMPTY_STACK;
  }
  return cfc_router_step_history(router, router->active_depth - 2u, 2);
}

CFC_NO_DISCARD cfc_error_e cfc_router_forward(cfc_router_t *router) {
  if (router == NULL) {
    return CFC_ERR_INVAL;
  }
  if (router->active_depth >= router->stack_total) {
    return CFC_ERR_EMPTY_STACK;
  }
  return cfc_router_step_history(router, router->active_depth, 3);
}

CFC_NO_DISCARD cfc_error_e cfc_router_can_go_back(const cfc_router_t *router,
                                                  cfc_bool_e *out_can) {
  if (router == NULL || out_can == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_can = (router->active_depth > 1u) ? CFC_TRUE : CFC_FALSE;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_router_can_go_forward(const cfc_router_t *router,
                                                     cfc_bool_e *out_can) {
  if (router == NULL || out_can == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_can =
      (router->active_depth < router->stack_total) ? CFC_TRUE : CFC_FALSE;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_router_get_stack_depth(const cfc_router_t *router, size_t *out_depth) {
  if (router == NULL || out_depth == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_depth = router->active_depth;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_router_get_current_path(const cfc_router_t *router, const char **out_path) {
  if (router == NULL || out_path == NULL) {
    return CFC_ERR_INVAL;
  }
  if (router->active_depth == 0u) {
    *out_path = NULL;
    return CFC_ERR_NOT_FOUND;
  }
  *out_path = router->stack[router->active_depth - 1u].path;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_router_get_current_view(const cfc_router_t *router, void **out_view) {
  if (router == NULL || out_view == NULL) {
    return CFC_ERR_INVAL;
  }
  if (router->active_depth == 0u) {
    *out_view = NULL;
    return CFC_ERR_NOT_FOUND;
  }
  *out_view = router->stack[router->active_depth - 1u].view;
  return CFC_OK;
}

#ifndef CFC_NO_SIGNALS
CFC_NO_DISCARD
cfc_error_e cfc_router_get_path_signal(const cfc_router_t *router,
                                       cfc_signal_t **out_signal) {
  if (router == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_signal = router->path_signal;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_router_get_can_go_back_signal(
    const cfc_router_t *router, cfc_signal_t **out_signal) {
  if (router == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_signal = router->can_go_back_signal;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_router_get_can_go_forward_signal(
    const cfc_router_t *router, cfc_signal_t **out_signal) {
  if (router == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_signal = router->can_go_forward_signal;
  return CFC_OK;
}
#endif
