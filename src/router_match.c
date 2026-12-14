/**
 * @file router_match.c
 * @brief RFC 3986 percent-decoding, deep-link URI normalization, query string
 * parsing, segment route pattern matching, and route request accessors.
 */

/* clang-format off */
#include <string.h>
#include "cfc/string_safe.h"
#include "router_internal.h"
/* clang-format on */

CFC_NO_DISCARD cfc_error_e cfc_router_err_acc_destroy(cfc_error_e next_err,
                                                      cfc_error_e prev_err) {
  return (prev_err != CFC_OK) ? prev_err : next_err;
}

CFC_NO_DISCARD cfc_error_e cfc_router_free_acc_destroy(
    const cfc_allocator_t *alloc, void **ptr, cfc_error_e prev_err) {
  void *raw;
  raw = *ptr;
  *ptr = NULL;
  return cfc_router_err_acc_destroy(cfc_alloc_free_ptr(alloc, raw), prev_err);
}

/**
 * @brief Converts a single ASCII hexadecimal digit into its 4-bit value.
 * @param c Input hexadecimal character.
 * @param out_nibble Output pointer receiving value in `[0, 15]`.
 * @return CFC_OK on valid hex digit, or CFC_ERR_PARSE otherwise.
 */
static CFC_NO_DISCARD cfc_error_e cfc_hex_nibble(char c,
                                                 unsigned char *out_nibble) {
  if (c >= '0' && c <= '9') {
    *out_nibble = (unsigned char)(c - '0');
    return CFC_OK;
  }
  if (c >= 'a' && c <= 'f') {
    *out_nibble = (unsigned char)(10 + (c - 'a'));
    return CFC_OK;
  }
  if (c >= 'A' && c <= 'F') {
    *out_nibble = (unsigned char)(10 + (c - 'A'));
    return CFC_OK;
  }
  return CFC_ERR_PARSE;
}

/**
 * @brief Validates that every '%' escape inside a raw slice is a legal non-NUL
 * '%XX' sequence without decoding structural characters prematurely.
 * @param slice Pointer to character slice.
 * @param len Length in bytes of slice.
 * @return CFC_OK if valid, or CFC_ERR_PARSE on malformed or '%00' escape.
 */
static CFC_NO_DISCARD cfc_error_e cfc_validate_percent_slice(const char *slice,
                                                             size_t len) {
  size_t i;
  cfc_error_e rc;

  i = 0;
  while (i < len) {
    if (slice[i] == '%') {
      unsigned char hi;
      unsigned char lo;
      if (i + 2 >= len) {
        return CFC_ERR_PARSE;
      }
      rc = cfc_hex_nibble(slice[i + 1], &hi);
      if (rc != CFC_OK) {
        return rc;
      }
      rc = cfc_hex_nibble(slice[i + 2], &lo);
      if (rc != CFC_OK) {
        return rc;
      }
      if (((hi << 4) | lo) == 0) {
        return CFC_ERR_PARSE;
      }
      i += 3;
    } else {
      i++;
    }
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_router_percent_decode(
    const cfc_allocator_t *alloc, const char *input, size_t input_len,
    cfc_bool_e plus_as_space, char **out_decoded) {
  char *buf;
  size_t i;
  size_t w;
  cfc_error_e rc;

  if (out_decoded == NULL || (input_len > 0 && input == NULL)) {
    return CFC_ERR_INVAL;
  }
  *out_decoded = NULL;
  if (input_len == (size_t)-1) {
    return CFC_ERR_OVERFLOW;
  }

  buf = NULL;
  rc = cfc_alloc_malloc(alloc, input_len + 1, (void **)&buf);
  if (rc != CFC_OK) {
    return rc;
  }

  i = 0;
  w = 0;
  while (i < input_len) {
    if (input[i] == '%') {
      unsigned char hi;
      unsigned char lo;
      unsigned char val;
      if (i + 2 >= input_len) {
        rc = CFC_ERR_PARSE;
        goto cleanup;
      }
      rc = cfc_hex_nibble(input[i + 1], &hi);
      if (rc != CFC_OK) {
        goto cleanup;
      }
      rc = cfc_hex_nibble(input[i + 2], &lo);
      if (rc != CFC_OK) {
        goto cleanup;
      }
      val = (unsigned char)((hi << 4) | lo);
      if (val == 0) {
        rc = CFC_ERR_PARSE;
        goto cleanup;
      }
      buf[w++] = (char)val;
      i += 3;
    } else if (plus_as_space == CFC_TRUE && input[i] == '+') {
      buf[w++] = ' ';
      i++;
    } else {
      buf[w++] = input[i];
      i++;
    }
  }

  buf[w] = '\0';
  *out_decoded = buf;
  return CFC_OK;

cleanup:
  return cfc_router_free_acc_destroy(alloc, (void **)&buf, rc);
}

CFC_NO_DISCARD cfc_error_e
cfc_router_normalize_uri(const cfc_allocator_t *alloc, const char *uri_or_path,
                         cfc_bool_e strict_trailing_slash, char **out_path,
                         char **out_query, char **out_fragment) {
  const char *frag_mark;
  const char *query_mark;
  const char *path_limit;
  const char *scheme;
  const char *raw_path;
  size_t raw_path_len;
  cfc_bool_e prepend_slash;
  char *path_buf;
  char *query_buf;
  char *frag_buf;
  size_t path_len;
  cfc_error_e rc;
  cfc_error_e clean_rc;

  if (uri_or_path == NULL || out_path == NULL) {
    return CFC_ERR_INVAL;
  }

  *out_path = NULL;
  if (out_query != NULL) {
    *out_query = NULL;
  }
  if (out_fragment != NULL) {
    *out_fragment = NULL;
  }

  path_buf = NULL;
  query_buf = NULL;
  frag_buf = NULL;

  frag_mark = strchr(uri_or_path, '#');
  query_mark = strchr(uri_or_path, '?');
  if (query_mark != NULL && frag_mark != NULL && query_mark > frag_mark) {
    query_mark = NULL;
  }

  if (query_mark != NULL) {
    path_limit = query_mark;
  } else if (frag_mark != NULL) {
    path_limit = frag_mark;
  } else {
    path_limit = uri_or_path + strlen(uri_or_path);
  }

  scheme = strstr(uri_or_path, "://");
  if (scheme != NULL && scheme < path_limit) {
    const char *after_scheme;
    const char *slash;
    const char *p;

    after_scheme = scheme + 3;
    slash = NULL;
    for (p = after_scheme; p < path_limit; ++p) {
      if (*p == '/') {
        slash = p;
        break;
      }
    }
    if (slash != NULL) {
      while (slash + 1 < path_limit && slash[1] == '/') {
        slash++;
      }
      raw_path = slash;
      raw_path_len = (size_t)(path_limit - slash);
      prepend_slash = CFC_FALSE;
    } else {
      raw_path = after_scheme;
      raw_path_len = (size_t)(path_limit - after_scheme);
      prepend_slash = CFC_TRUE;
    }
  } else {
    if (uri_or_path < path_limit && uri_or_path[0] == '/') {
      raw_path = uri_or_path;
      raw_path_len = (size_t)(path_limit - uri_or_path);
      prepend_slash = CFC_FALSE;
    } else {
      raw_path = uri_or_path;
      raw_path_len = (size_t)(path_limit - uri_or_path);
      prepend_slash = CFC_TRUE;
    }
  }

  rc = cfc_validate_percent_slice(raw_path, raw_path_len);
  if (rc != CFC_OK) {
    return rc;
  }

  path_len = raw_path_len + (prepend_slash == CFC_TRUE ? 1u : 0u);
  rc = cfc_alloc_malloc(alloc, path_len + 1, (void **)&path_buf);
  if (rc != CFC_OK) {
    return rc;
  }

  if (prepend_slash == CFC_TRUE) {
    path_buf[0] = '/';
    if (raw_path_len > 0) {
      memcpy(path_buf + 1, raw_path, raw_path_len);
    }
  } else {
    memcpy(path_buf, raw_path, raw_path_len);
  }
  path_buf[path_len] = '\0';

  if (strict_trailing_slash == CFC_FALSE) {
    while (path_len > 1 && path_buf[path_len - 1] == '/') {
      path_len--;
      path_buf[path_len] = '\0';
    }
  }

  if (out_query != NULL) {
    if (query_mark != NULL) {
      const char *q_start;
      const char *q_end;
      q_start = query_mark + 1;
      q_end =
          (frag_mark != NULL) ? frag_mark : (uri_or_path + strlen(uri_or_path));
      rc = cfc_strndup(alloc, q_start, (size_t)(q_end - q_start), &query_buf);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    } else {
      rc = cfc_strdup(alloc, "", &query_buf);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    }
  }

  if (out_fragment != NULL) {
    if (frag_mark != NULL) {
      const char *f_start;
      f_start = frag_mark + 1;
      rc = cfc_router_percent_decode(alloc, f_start, strlen(f_start), CFC_FALSE,
                                     &frag_buf);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    } else {
      rc = cfc_strdup(alloc, "", &frag_buf);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    }
  }

  *out_path = path_buf;
  if (out_query != NULL) {
    *out_query = query_buf;
  }
  if (out_fragment != NULL) {
    *out_fragment = frag_buf;
  }
  return CFC_OK;

cleanup:
  clean_rc = cfc_router_free_acc_destroy(alloc, (void **)&frag_buf, rc);
  clean_rc = cfc_router_free_acc_destroy(alloc, (void **)&query_buf, clean_rc);
  return cfc_router_free_acc_destroy(alloc, (void **)&path_buf, clean_rc);
}

/**
 * @brief Appends a newly allocated key/value pair into a dynamic KV array.
 *
 * On failure, ownership of `key` and `val` remains with the caller so its
 * `cleanup:` block can release them without double-freeing.
 *
 * @param alloc Optional custom allocator.
 * @param arr_ptr Address of array pointer.
 * @param count_ptr Address of element count.
 * @param key Heap-allocated key string.
 * @param val Heap-allocated value string.
 * @return CFC_OK on success, or CFC_ERR_NOMEM on allocation failure.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_route_kv_append(const cfc_allocator_t *alloc, cfc_route_kv_t **arr_ptr,
                    size_t *count_ptr, char *key, char *val) {
  cfc_route_kv_t *next_arr;
  size_t next_count;
  cfc_error_e rc;

  next_count = (*count_ptr) + 1;
  rc = cfc_alloc_realloc(alloc, *arr_ptr, next_count * sizeof(cfc_route_kv_t),
                         (void **)&next_arr);
  if (rc != CFC_OK) {
    return rc;
  }

  next_arr[*count_ptr].key = key;
  next_arr[*count_ptr].val = val;
  *arr_ptr = next_arr;
  *count_ptr = next_count;
  return CFC_OK;
}

/**
 * @brief Appends a decoded route parameter into a route request and updates
 * its contiguous `param_values` positional array.
 * @param req Non-NULL route request handle.
 * @param key_slice Parameter name slice (without ':' or '*').
 * @param key_len Length of key_slice.
 * @param raw_val_slice Raw percent-encoded value slice from URL path.
 * @param raw_val_len Length of raw_val_slice.
 * @return CFC_OK on success, CFC_ERR_PARSE on invalid percent escape, or
 * CFC_ERR_NOMEM on OOM.
 */
static CFC_NO_DISCARD cfc_error_e cfc_route_request_add_param(
    cfc_route_request_t *req, const char *key_slice, size_t key_len,
    const char *raw_val_slice, size_t raw_val_len) {
  char *key_copy;
  char *val_decoded;
  const char **next_vals;
  size_t i;
  cfc_error_e rc;

  key_copy = NULL;
  val_decoded = NULL;

  rc = cfc_strndup(req->alloc, key_slice, key_len, &key_copy);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_router_percent_decode(req->alloc, raw_val_slice, raw_val_len,
                                 CFC_FALSE, &val_decoded);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_alloc_realloc(req->alloc, (void *)req->param_values,
                         (req->param_count + 1) * sizeof(const char *),
                         (void **)&next_vals);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  req->param_values = next_vals;

  /* Ownership of key_copy and val_decoded transfers on CFC_OK */
  rc = cfc_route_kv_append(req->alloc, &req->params, &req->param_count,
                           key_copy, val_decoded);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  key_copy = NULL;
  val_decoded = NULL;

  for (i = 0; i < req->param_count; ++i) {
    req->param_values[i] = req->params[i].val;
  }
  return CFC_OK;

cleanup:
  rc = cfc_router_free_acc_destroy(req->alloc, (void **)&val_decoded, rc);
  return cfc_router_free_acc_destroy(req->alloc, (void **)&key_copy, rc);
}

CFC_NO_DISCARD cfc_error_e
cfc_route_request_cleanup_free(cfc_route_request_t *req) {
  size_t i;
  cfc_error_e err;

  err = CFC_OK;
  err = cfc_router_free_acc_destroy(req->alloc, (void **)&req->path, err);
  err = cfc_router_free_acc_destroy(req->alloc, (void **)&req->fragment, err);

  for (i = 0; i < req->param_count; ++i) {
    err = cfc_router_free_acc_destroy(req->alloc, (void **)&req->params[i].key,
                                      err);
    err = cfc_router_free_acc_destroy(req->alloc, (void **)&req->params[i].val,
                                      err);
  }
  err = cfc_router_free_acc_destroy(req->alloc, (void **)&req->params, err);
  err =
      cfc_router_free_acc_destroy(req->alloc, (void **)&req->param_values, err);
  req->param_count = 0;

  for (i = 0; i < req->query_count; ++i) {
    err = cfc_router_free_acc_destroy(req->alloc, (void **)&req->queries[i].key,
                                      err);
    err = cfc_router_free_acc_destroy(req->alloc, (void **)&req->queries[i].val,
                                      err);
  }
  err = cfc_router_free_acc_destroy(req->alloc, (void **)&req->queries, err);
  req->query_count = 0;

  return err;
}

CFC_NO_DISCARD cfc_error_e cfc_router_parse_query(cfc_route_request_t *req,
                                                  const char *raw_query) {
  const char *p;
  char *key_dec;
  char *val_dec;
  cfc_error_e rc;

  if (raw_query[0] == '\0') {
    return CFC_OK;
  }

  key_dec = NULL;
  val_dec = NULL;
  p = raw_query;
  while (*p != '\0') {
    const char *amp;
    const char *item_end;
    const char *eq;
    size_t item_len;

    while (*p == '&') {
      p++;
    }
    if (*p == '\0') {
      break;
    }

    amp = strchr(p, '&');
    item_end = (amp != NULL) ? amp : (p + strlen(p));
    item_len = (size_t)(item_end - p);

    eq = memchr(p, '=', item_len);

    if (eq != NULL) {
      rc = cfc_router_percent_decode(req->alloc, p, (size_t)(eq - p), CFC_TRUE,
                                     &key_dec);
      if (rc != CFC_OK) {
        goto cleanup;
      }
      rc = cfc_router_percent_decode(req->alloc, eq + 1,
                                     (size_t)(item_end - (eq + 1)), CFC_TRUE,
                                     &val_dec);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    } else {
      rc = cfc_router_percent_decode(req->alloc, p, item_len, CFC_TRUE,
                                     &key_dec);
      if (rc != CFC_OK) {
        goto cleanup;
      }
      rc = cfc_strdup(req->alloc, "", &val_dec);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    }

    rc = cfc_route_kv_append(req->alloc, &req->queries, &req->query_count,
                             key_dec, val_dec);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    key_dec = NULL;
    val_dec = NULL;

    p = item_end;
  }

  return CFC_OK;

cleanup:
  rc = cfc_router_free_acc_destroy(req->alloc, (void **)&val_dec, rc);
  return cfc_router_free_acc_destroy(req->alloc, (void **)&key_dec, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_router_match_pattern(
    const cfc_allocator_t *alloc, const char *pattern, const char *norm_path,
    cfc_bool_e strict_trailing_slash, cfc_route_request_t *req,
    cfc_bool_e *out_matched) {
  const char *pat_p;
  const char *path_p;
  size_t pat_total_len;
  size_t path_total_len;
  cfc_error_e rc;
  cfc_error_e clean_rc;

  *out_matched = CFC_FALSE;

  pat_total_len = strlen(pattern);
  path_total_len = strlen(norm_path);

  /* Skip leading '/' guaranteed by cfc_router_normalize_uri */
  pat_p = pattern + 1;
  path_p = norm_path + 1;

  while (*pat_p != '\0') {
    const char *pat_slash;
    const char *pat_end;
    size_t pat_seg_len;
    const char *path_slash;
    const char *path_end;
    size_t path_seg_len;

    pat_slash = strchr(pat_p, '/');
    pat_end = (pat_slash != NULL) ? pat_slash : (pattern + pat_total_len);
    pat_seg_len = (size_t)(pat_end - pat_p);

    if (pat_p[0] == '*') {
      const char *wild_name;
      size_t wild_name_len;

      if (pat_seg_len > 1) {
        wild_name = pat_p + 1;
        wild_name_len = pat_seg_len - 1;
      } else {
        wild_name = "*";
        wild_name_len = 1;
      }

      rc = cfc_route_request_add_param(req, wild_name, wild_name_len, path_p,
                                       strlen(path_p));
      if (rc != CFC_OK) {
        return rc;
      }
      *out_matched = CFC_TRUE;
      return CFC_OK;
    }

    if (*path_p == '\0') {
      return CFC_OK;
    }

    path_slash = strchr(path_p, '/');
    path_end = (path_slash != NULL) ? path_slash : (norm_path + path_total_len);
    path_seg_len = (size_t)(path_end - path_p);

    if (pat_seg_len > 1 && pat_p[0] == ':') {
      if (path_seg_len == 0) {
        return CFC_OK;
      }
      rc = cfc_route_request_add_param(req, pat_p + 1, pat_seg_len - 1, path_p,
                                       path_seg_len);
      if (rc != CFC_OK) {
        return rc;
      }
    } else {
      char *decoded_seg;
      cfc_bool_e seg_eq;

      rc = cfc_router_percent_decode(alloc, path_p, path_seg_len, CFC_FALSE,
                                     &decoded_seg);
      if (rc != CFC_OK) {
        return rc;
      }
      seg_eq = (strlen(decoded_seg) == pat_seg_len &&
                memcmp(decoded_seg, pat_p, pat_seg_len) == 0)
                   ? CFC_TRUE
                   : CFC_FALSE;
      clean_rc = cfc_alloc_free(alloc, (void **)&decoded_seg);
      if (clean_rc != CFC_OK) {
        return clean_rc;
      }
      if (seg_eq == CFC_FALSE) {
        return CFC_OK;
      }
    }

    if (pat_slash != NULL && path_slash != NULL) {
      pat_p = pat_slash + 1;
      path_p = path_slash + 1;
    } else if (pat_slash == NULL && path_slash == NULL) {
      pat_p = pat_end;
      path_p = path_end;
    } else {
      /* One ended at '/' while the other ended at '\0' */
      if (strict_trailing_slash == CFC_TRUE) {
        return CFC_OK;
      }
      pat_p = (pat_slash != NULL) ? (pat_slash + 1) : pat_end;
      path_p = (path_slash != NULL) ? (path_slash + 1) : path_end;
    }
  }

  if (*path_p != '\0') {
    return CFC_OK;
  }

  *out_matched = CFC_TRUE;
  return CFC_OK;
}

/* ========================================================================== */
/* Public Route Request Accessors                                             */
/* ========================================================================== */

CFC_NO_DISCARD cfc_error_e cfc_route_request_get_path(
    const cfc_route_request_t *req, const char **out_path) {
  if (req == NULL || out_path == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_path = req->path;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_route_request_get_fragment(
    const cfc_route_request_t *req, const char **out_fragment) {
  if (req == NULL || out_fragment == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_fragment = req->fragment;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_route_request_get_param(
    const cfc_route_request_t *req, const char *name, const char **out_val) {
  size_t i;
  if (req == NULL || name == NULL || out_val == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_val = NULL;
  for (i = 0; i < req->param_count; ++i) {
    if (strcmp(req->params[i].key, name) == 0) {
      *out_val = req->params[i].val;
      return CFC_OK;
    }
  }
  return CFC_ERR_NOT_FOUND;
}

CFC_NO_DISCARD cfc_error_e cfc_route_request_get_param_count(
    const cfc_route_request_t *req, size_t *out_count) {
  if (req == NULL || out_count == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_count = req->param_count;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_route_request_get_param_at(const cfc_route_request_t *req, size_t index,
                               const char **out_key, const char **out_val) {
  if (req == NULL || out_val == NULL) {
    return CFC_ERR_INVAL;
  }
  if (index >= req->param_count) {
    *out_val = NULL;
    if (out_key != NULL) {
      *out_key = NULL;
    }
    return CFC_ERR_NOT_FOUND;
  }
  if (out_key != NULL) {
    *out_key = req->params[index].key;
  }
  *out_val = req->params[index].val;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_route_request_get_positional_params(
    const cfc_route_request_t *req, const char *const **out_values,
    size_t *out_count) {
  if (req == NULL || out_values == NULL || out_count == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_values = (const char *const *)req->param_values;
  *out_count = req->param_count;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_route_request_get_query(
    const cfc_route_request_t *req, const char *name, const char **out_val) {
  size_t i;
  if (req == NULL || name == NULL || out_val == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_val = NULL;
  for (i = 0; i < req->query_count; ++i) {
    if (strcmp(req->queries[i].key, name) == 0) {
      *out_val = req->queries[i].val;
      return CFC_OK;
    }
  }
  return CFC_ERR_NOT_FOUND;
}

CFC_NO_DISCARD cfc_error_e cfc_route_request_get_query_count(
    const cfc_route_request_t *req, size_t *out_count) {
  if (req == NULL || out_count == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_count = req->query_count;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_route_request_get_query_at(const cfc_route_request_t *req, size_t index,
                               const char **out_key, const char **out_val) {
  if (req == NULL || out_val == NULL) {
    return CFC_ERR_INVAL;
  }
  if (index >= req->query_count) {
    *out_val = NULL;
    if (out_key != NULL) {
      *out_key = NULL;
    }
    return CFC_ERR_NOT_FOUND;
  }
  if (out_key != NULL) {
    *out_key = req->queries[index].key;
  }
  *out_val = req->queries[index].val;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_route_request_get_state(const cfc_route_request_t *req, void **out_state) {
  if (req == NULL || out_state == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_state = req->state;
  return CFC_OK;
}
