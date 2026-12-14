/**
 * @file router_wasm.c
 * @brief Platform / Emscripten HTML5 History API bridge, safe JavaScript string
 * escaping, and popstate transition synchronization.
 */

/* clang-format off */
#include <string.h>
#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif
#include "cfc/string_safe.h"
#include "router_internal.h"
/* clang-format on */

/** @brief Uppercase hexadecimal digit table for `\xHH` JS control escapes. */
static const char cfc_js_hex_digits[17] = "0123456789ABCDEF";

CFC_NO_DISCARD cfc_error_e cfc_router_escape_js_string(const char *src,
                                                       char *dst,
                                                       size_t dst_cap) {
  size_t r;
  size_t w;

  if (src == NULL || dst == NULL || dst_cap == 0u) {
    return CFC_ERR_INVAL;
  }

  r = 0u;
  w = 0u;
  while (src[r] != '\0') {
    unsigned char ch;
    ch = (unsigned char)src[r];

    if (ch == '\\' || ch == '\'' || ch == '"') {
      if (w + 2u >= dst_cap) {
        dst[0] = '\0';
        return CFC_ERR_OVERFLOW;
      }
      dst[w++] = '\\';
      dst[w++] = (char)ch;
    } else if (ch < 0x20u || ch == 0x7Fu) {
      if (w + 4u >= dst_cap) {
        dst[0] = '\0';
        return CFC_ERR_OVERFLOW;
      }
      dst[w++] = '\\';
      dst[w++] = 'x';
      dst[w++] = cfc_js_hex_digits[(ch >> 4) & 0x0Fu];
      dst[w++] = cfc_js_hex_digits[ch & 0x0Fu];
    } else {
      if (w + 1u >= dst_cap) {
        dst[0] = '\0';
        return CFC_ERR_OVERFLOW;
      }
      dst[w++] = (char)ch;
    }
    r++;
  }

  dst[w] = '\0';
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_router_set_history_bridge(
    cfc_router_t *router, const cfc_router_history_bridge_t *bridge) {
  if (router == NULL) {
    return CFC_ERR_INVAL;
  }
  if (bridge == NULL) {
    memset(&router->history_bridge, 0, sizeof(router->history_bridge));
    router->has_history_bridge = CFC_FALSE;
  } else {
    router->history_bridge = *bridge;
    router->has_history_bridge = CFC_TRUE;
  }
  return CFC_OK;
}

#if defined(__EMSCRIPTEN__)
EM_JS(void, cfc_em_history_push_js, (const char *uri), {
  if (typeof window != "undefined" && window.history &&
      window.history.pushState) {
    window.history.pushState(null, "", UTF8ToString(uri));
  }
})

EM_JS(void, cfc_em_history_replace_js, (const char *uri), {
  if (typeof window != "undefined" && window.history &&
      window.history.replaceState) {
    window.history.replaceState(null, "", UTF8ToString(uri));
  }
})

EM_JS(void, cfc_em_history_back_js, (void), {
  if (typeof window != "undefined" && window.history && window.history.back) {
    window.history.back();
  }
})

EM_JS(void, cfc_em_history_forward_js, (void), {
  if (typeof window != "undefined" && window.history &&
      window.history.forward) {
    window.history.forward();
  }
})

/**
 * @brief Emscripten HTML5 `window.history.pushState` bridge callback.
 * @param escaped_uri JS-escaped URI string.
 * @param bridge_ctx Unused router pointer.
 * @return CFC_OK on success.
 */
static CFC_NO_DISCARD cfc_error_e cfc_wasm_push_state(const char *escaped_uri,
                                                      void *bridge_ctx) {
  cfc_em_history_push_js(escaped_uri);
  return (cfc_error_e)((int)CFC_OK + ((bridge_ctx == NULL) * 0));
}

/**
 * @brief Emscripten HTML5 `window.history.replaceState` bridge callback.
 * @param escaped_uri JS-escaped URI string.
 * @param bridge_ctx Unused router pointer.
 * @return CFC_OK on success.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_wasm_replace_state(const char *escaped_uri, void *bridge_ctx) {
  cfc_em_history_replace_js(escaped_uri);
  return (cfc_error_e)((int)CFC_OK + ((bridge_ctx == NULL) * 0));
}

/**
 * @brief Emscripten HTML5 `window.history.back` bridge callback.
 * @param bridge_ctx Unused router pointer.
 * @return CFC_OK on success.
 */
static CFC_NO_DISCARD cfc_error_e cfc_wasm_back(void *bridge_ctx) {
  cfc_em_history_back_js();
  return (cfc_error_e)((int)CFC_OK + ((bridge_ctx == NULL) * 0));
}

/**
 * @brief Emscripten HTML5 `window.history.forward` bridge callback.
 * @param bridge_ctx Unused router pointer.
 * @return CFC_OK on success.
 */
static CFC_NO_DISCARD cfc_error_e cfc_wasm_forward(void *bridge_ctx) {
  cfc_em_history_forward_js();
  return (cfc_error_e)((int)CFC_OK + ((bridge_ctx == NULL) * 0));
}
#endif /* __EMSCRIPTEN__ */

CFC_NO_DISCARD
cfc_error_e cfc_router_install_platform_hooks(cfc_router_t *router) {
  cfc_router_history_bridge_t bridge;
  cfc_error_e rc;

  memset(&bridge, 0, sizeof(bridge));
  bridge.bridge_ctx = router;
#if defined(__EMSCRIPTEN__)
  bridge.push_state_fn = cfc_wasm_push_state;
  bridge.replace_state_fn = cfc_wasm_replace_state;
  bridge.back_fn = cfc_wasm_back;
  bridge.forward_fn = cfc_wasm_forward;
#endif

  rc = cfc_router_set_history_bridge(router, &bridge);
  if (rc != CFC_OK) {
    return rc;
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_router_on_platform_popstate(cfc_router_t *router, const char *uri_or_path) {
  char *norm_target;
  int pop_mode;
  cfc_bool_e prev_suppress;
  cfc_error_e rc;

  if (router == NULL || uri_or_path == NULL) {
    return CFC_ERR_INVAL;
  }

  norm_target = NULL;
  prev_suppress = router->suppress_bridge_emit;
  rc = cfc_router_normalize_uri(router->alloc, uri_or_path,
                                router->strict_trailing_slash, &norm_target,
                                NULL, NULL);
  if (rc != CFC_OK) {
    return rc;
  }

  pop_mode = 3;
  if (router->active_depth > 0u) {
    if (strcmp(router->stack[router->active_depth - 1u].path, norm_target) ==
        0) {
      pop_mode = 0;
    } else if (router->active_depth > 1u &&
               strcmp(router->stack[router->active_depth - 2u].path,
                      norm_target) == 0) {
      pop_mode = 1;
    } else if (router->active_depth < router->stack_total &&
               strcmp(router->stack[router->active_depth].path, norm_target) ==
                   0) {
      pop_mode = 2;
    }
  }

  if (pop_mode == 0) {
    rc = CFC_OK;
    goto cleanup;
  }

  router->suppress_bridge_emit = CFC_TRUE;
  if (pop_mode == 1) {
    rc = cfc_router_back(router);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  } else if (pop_mode == 2) {
    rc = cfc_router_forward(router);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  } else {
    rc = cfc_router_navigate_internal(router, uri_or_path, CFC_FALSE);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }
  rc = CFC_OK;

cleanup:
  router->suppress_bridge_emit = prev_suppress;
  if (rc == CFC_OK && pop_mode != 0 &&
      strcmp(router->stack[router->active_depth - 1u].path, norm_target) != 0) {
    rc = cfc_router_emit_bridge_acc_destroy(
        router, router->stack[router->active_depth - 1u].full_uri, 1, rc);
  }
  return cfc_router_free_acc_destroy(router->alloc, (void **)&norm_target, rc);
}
