/**
 * @file form_validators.c
 * @brief Built-in synchronous, pattern/email, and `c-orm` column validators for
 * reactive forms.
 */

/* clang-format off */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#ifndef CFC_NO_ROOM
#include "c_orm_api.h"
#endif
#include "cfc/string_safe.h"
#include "form_internal.h"
/* clang-format on */

/** @brief Evaluates to non-zero when `c` is an ASCII `[A-Za-z0-9]` character.
 */
#define CFC_IS_ALNUM_ASCII(c)                                                  \
  (((c) >= 'A' && (c) <= 'Z') || ((c) >= 'a' && (c) <= 'z') ||                 \
   ((c) >= '0' && (c) <= '9'))

CFC_NO_DISCARD cfc_error_e cfc_form_err_acc_destroy(cfc_error_e next_err,
                                                    cfc_error_e prev_err) {
  return (prev_err != CFC_OK) ? prev_err : next_err;
}

CFC_NO_DISCARD cfc_error_e cfc_form_free_acc_destroy(
    const cfc_allocator_t *alloc, void **ptr, cfc_error_e prev_err) {
  cfc_error_e rc;

  if (*ptr == NULL) {
    return prev_err;
  }
  rc = cfc_alloc_free(alloc, ptr);
  return cfc_form_err_acc_destroy(rc, prev_err);
}

#ifndef CFC_NO_SIGNALS
CFC_NO_DISCARD cfc_error_e cfc_form_sig_i32_acc_destroy(cfc_signal_t *sig,
                                                        int32_t val,
                                                        cfc_error_e prev_err) {
  return cfc_form_err_acc_destroy(cfc_signal_int32_set(sig, val), prev_err);
}

CFC_NO_DISCARD cfc_error_e cfc_form_sig_bool_acc_destroy(cfc_signal_t *sig,
                                                         cfc_bool_e val,
                                                         cfc_error_e prev_err) {
  return cfc_form_err_acc_destroy(cfc_signal_bool_set(sig, val), prev_err);
}

CFC_NO_DISCARD cfc_error_e cfc_form_sig_str_acc_destroy(cfc_signal_t *sig,
                                                        const char *val,
                                                        cfc_error_e prev_err) {
  return cfc_form_err_acc_destroy(cfc_signal_string_set(sig, val), prev_err);
}
#endif

CFC_NO_DISCARD cfc_error_e cfc_form_parse_i64_destroy(const char *str,
                                                      int64_t *out_val,
                                                      cfc_bool_e *out_ok) {
  size_t i;
  cfc_bool_e neg;
  uint64_t acc;
  uint64_t lim;
  unsigned int d;

  *out_ok = CFC_FALSE;
  if (str[0] == '\0') {
    return CFC_OK;
  }
  i = 0u;
  neg = CFC_FALSE;
  if (str[0] == '-') {
    neg = CFC_TRUE;
    i = 1u;
  } else if (str[0] == '+') {
    i = 1u;
  }
  if (str[i] == '\0') {
    return CFC_OK;
  }
  lim = (neg == CFC_TRUE) ? (((uint64_t)1u) << 63)
                          : ((((uint64_t)1u) << 63) - (uint64_t)1u);
  acc = (uint64_t)0u;
  while (str[i] != '\0') {
    if (str[i] < '0' || str[i] > '9') {
      return CFC_OK;
    }
    d = (unsigned int)(str[i] - '0');
    if (acc > (lim - (uint64_t)d) / (uint64_t)10u) {
      return CFC_OK;
    }
    acc = (acc * (uint64_t)10u) + (uint64_t)d;
    i += 1u;
  }
  if (neg == CFC_TRUE) {
    if (acc == (((uint64_t)1u) << 63)) {
      *out_val =
          (-((int64_t)((((uint64_t)1u) << 63) - (uint64_t)1u))) - (int64_t)1;
    } else {
      *out_val = -(int64_t)acc;
    }
  } else {
    *out_val = (int64_t)acc;
  }
  *out_ok = CFC_TRUE;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_parse_f64_destroy(const char *str,
                                                      double *out_val,
                                                      cfc_bool_e *out_ok) {
  char *endp;
  double v;

  *out_ok = CFC_FALSE;
  if (str[0] == '\0') {
    return CFC_OK;
  }
  errno = 0;
  endp = NULL;
  v = strtod(str, &endp);
  if (errno == ERANGE || endp == str || *endp != '\0') {
    return CFC_OK;
  }
  *out_val = v;
  *out_ok = CFC_TRUE;
  return CFC_OK;
}

/**
 * @brief Assigns `*out_valid` and optional `*out_error_msg` cleanly.
 * @param is_valid Computed validity flag.
 * @param err_msg Error message when `is_valid == CFC_FALSE`.
 * @param out_valid Non-NULL output receiving `is_valid`.
 * @param out_error_msg Optional output receiving `err_msg` or NULL.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_val_result_destroy(cfc_bool_e is_valid, const char *err_msg,
                       cfc_bool_e *out_valid, const char **out_error_msg) {
  *out_valid = is_valid;
  if (out_error_msg != NULL) {
    *out_error_msg = (is_valid == CFC_TRUE) ? NULL : err_msg;
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_validator_required(cfc_form_control_t *ctrl,
                                                  cfc_signal_payload_u value,
                                                  void *userdata,
                                                  cfc_bool_e *out_valid,
                                                  const char **out_error_msg) {
  const char *msg;
  cfc_bool_e ok;

  if (ctrl == NULL || out_valid == NULL) {
    return CFC_ERR_INVAL;
  }
  msg = (userdata != NULL) ? (const char *)userdata : "This field is required";
  ok = CFC_TRUE;
  if (ctrl->value_type == CFC_SIGNAL_TYPE_STRING) {
    ok = (value.str_val != NULL && value.str_val[0] != '\0') ? CFC_TRUE
                                                             : CFC_FALSE;
  } else if (ctrl->value_type == CFC_SIGNAL_TYPE_BOOL) {
    ok = (value.bool_val == CFC_TRUE) ? CFC_TRUE : CFC_FALSE;
  } else if (ctrl->value_type == CFC_SIGNAL_TYPE_POINTER) {
    ok = (value.ptr_val != NULL) ? CFC_TRUE : CFC_FALSE;
  }
  return cfc_val_result_destroy(ok, msg, out_valid, out_error_msg);
}

CFC_NO_DISCARD cfc_error_e cfc_validator_min_length(
    cfc_form_control_t *ctrl, cfc_signal_payload_u value, void *userdata,
    cfc_bool_e *out_valid, const char **out_error_msg) {
  size_t min_len;
  size_t actual_len;
  cfc_bool_e ok;

  if (ctrl == NULL || userdata == NULL || out_valid == NULL ||
      ctrl->value_type != CFC_SIGNAL_TYPE_STRING) {
    return CFC_ERR_INVAL;
  }
  min_len = *(const size_t *)userdata;
  actual_len = (value.str_val != NULL) ? strlen(value.str_val) : 0u;
  ok = (actual_len >= min_len) ? CFC_TRUE : CFC_FALSE;
  return cfc_val_result_destroy(ok, "Value is shorter than minimum length",
                                out_valid, out_error_msg);
}

CFC_NO_DISCARD cfc_error_e cfc_validator_max_length(
    cfc_form_control_t *ctrl, cfc_signal_payload_u value, void *userdata,
    cfc_bool_e *out_valid, const char **out_error_msg) {
  size_t max_len;
  size_t actual_len;
  cfc_bool_e ok;

  if (ctrl == NULL || userdata == NULL || out_valid == NULL ||
      ctrl->value_type != CFC_SIGNAL_TYPE_STRING) {
    return CFC_ERR_INVAL;
  }
  max_len = *(const size_t *)userdata;
  actual_len = (value.str_val != NULL) ? strlen(value.str_val) : 0u;
  ok = (actual_len <= max_len) ? CFC_TRUE : CFC_FALSE;
  return cfc_val_result_destroy(ok, "Value exceeds maximum length", out_valid,
                                out_error_msg);
}

CFC_NO_DISCARD cfc_error_e cfc_validator_range_int32(
    cfc_form_control_t *ctrl, cfc_signal_payload_u value, void *userdata,
    cfc_bool_e *out_valid, const char **out_error_msg) {
  const cfc_validator_range_int32_args_t *args;
  int64_t v;
  cfc_bool_e ok;
  cfc_error_e rc;

  if (ctrl == NULL || userdata == NULL || out_valid == NULL) {
    return CFC_ERR_INVAL;
  }
  args = (const cfc_validator_range_int32_args_t *)userdata;
  if (args->min_val > args->max_val) {
    return CFC_ERR_INVAL;
  }

  if (ctrl->value_type == CFC_SIGNAL_TYPE_INT32) {
    v = (int64_t)value.i32_val;
  } else if (ctrl->value_type == CFC_SIGNAL_TYPE_INT64) {
    v = value.i64_val;
  } else if (ctrl->value_type == CFC_SIGNAL_TYPE_STRING) {
    if (value.str_val == NULL) {
      return cfc_val_result_destroy(CFC_FALSE, "Invalid integer value",
                                    out_valid, out_error_msg);
    }
    v = (int64_t)0;
    ok = CFC_FALSE;
    rc = cfc_form_parse_i64_destroy(value.str_val, &v, &ok);
    if (ok == CFC_FALSE) {
      return cfc_form_err_acc_destroy(
          cfc_val_result_destroy(CFC_FALSE, "Invalid integer value", out_valid,
                                 out_error_msg),
          rc);
    }
  } else {
    return CFC_ERR_INVAL;
  }

  ok = (v >= (int64_t)args->min_val && v <= (int64_t)args->max_val) ? CFC_TRUE
                                                                    : CFC_FALSE;
  return cfc_val_result_destroy(ok, "Integer value out of range", out_valid,
                                out_error_msg);
}

CFC_NO_DISCARD cfc_error_e cfc_validator_range_float64(
    cfc_form_control_t *ctrl, cfc_signal_payload_u value, void *userdata,
    cfc_bool_e *out_valid, const char **out_error_msg) {
  const cfc_validator_range_float64_args_t *args;
  double v;
  cfc_bool_e ok;
  cfc_error_e rc;

  if (ctrl == NULL || userdata == NULL || out_valid == NULL) {
    return CFC_ERR_INVAL;
  }
  args = (const cfc_validator_range_float64_args_t *)userdata;
  if (args->min_val > args->max_val) {
    return CFC_ERR_INVAL;
  }

  if (ctrl->value_type == CFC_SIGNAL_TYPE_FLOAT64) {
    v = value.f64_val;
  } else if (ctrl->value_type == CFC_SIGNAL_TYPE_FLOAT32) {
    v = (double)value.f32_val;
  } else if (ctrl->value_type == CFC_SIGNAL_TYPE_INT32) {
    v = (double)value.i32_val;
  } else if (ctrl->value_type == CFC_SIGNAL_TYPE_INT64) {
    v = (double)value.i64_val;
  } else if (ctrl->value_type == CFC_SIGNAL_TYPE_STRING) {
    if (value.str_val == NULL) {
      return cfc_val_result_destroy(CFC_FALSE, "Invalid numeric value",
                                    out_valid, out_error_msg);
    }
    v = 0.0;
    ok = CFC_FALSE;
    rc = cfc_form_parse_f64_destroy(value.str_val, &v, &ok);
    if (ok == CFC_FALSE) {
      return cfc_form_err_acc_destroy(
          cfc_val_result_destroy(CFC_FALSE, "Invalid numeric value", out_valid,
                                 out_error_msg),
          rc);
    }
  } else {
    return CFC_ERR_INVAL;
  }

  ok = (v >= args->min_val && v <= args->max_val) ? CFC_TRUE : CFC_FALSE;
  return cfc_val_result_destroy(ok, "Numeric value out of range", out_valid,
                                out_error_msg);
}

CFC_NO_DISCARD cfc_error_e cfc_validator_email(cfc_form_control_t *ctrl,
                                               cfc_signal_payload_u value,
                                               void *userdata,
                                               cfc_bool_e *out_valid,
                                               const char **out_error_msg) {
  const char *msg;
  const char *s;
  const char *at;
  size_t local_len;
  size_t dom_len;
  size_t i;
  size_t label_len;
  size_t dot_count;
  cfc_bool_e last_label_alpha;
  char ch;

  if (ctrl == NULL || out_valid == NULL ||
      ctrl->value_type != CFC_SIGNAL_TYPE_STRING) {
    return CFC_ERR_INVAL;
  }
  msg = (userdata != NULL) ? (const char *)userdata : "Invalid email address";
  s = value.str_val;
  if (s == NULL || s[0] == '\0') {
    return cfc_val_result_destroy(CFC_FALSE, msg, out_valid, out_error_msg);
  }

  at = strchr(s, '@');
  if (at == NULL || strchr(at + 1, '@') != NULL) {
    return cfc_val_result_destroy(CFC_FALSE, msg, out_valid, out_error_msg);
  }
  local_len = (size_t)(at - s);
  dom_len = strlen(at + 1);
  if (local_len == 0u || local_len > 64u || dom_len < 4u || dom_len > 253u) {
    return cfc_val_result_destroy(CFC_FALSE, msg, out_valid, out_error_msg);
  }
  if (s[0] == '.' || s[local_len - 1u] == '.') {
    return cfc_val_result_destroy(CFC_FALSE, msg, out_valid, out_error_msg);
  }
  for (i = 0u; i < local_len; ++i) {
    ch = s[i];
    if (ch == '.') {
      if (s[i + 1u] == '.') {
        return cfc_val_result_destroy(CFC_FALSE, msg, out_valid, out_error_msg);
      }
    } else if (!CFC_IS_ALNUM_ASCII(ch) &&
               strchr("!#$%&'*+-/=?^_`{|}~", (int)(unsigned char)ch) == NULL) {
      return cfc_val_result_destroy(CFC_FALSE, msg, out_valid, out_error_msg);
    }
  }

  s = at + 1;
  label_len = 0u;
  dot_count = 0u;
  last_label_alpha = CFC_TRUE;
  for (i = 0u; i < dom_len; ++i) {
    ch = s[i];
    if (ch == '.') {
      if (label_len == 0u || label_len > 63u || s[i - 1u] == '-') {
        return cfc_val_result_destroy(CFC_FALSE, msg, out_valid, out_error_msg);
      }
      dot_count += 1u;
      label_len = 0u;
      last_label_alpha = CFC_TRUE;
    } else {
      if (ch == '-') {
        if (label_len == 0u) {
          return cfc_val_result_destroy(CFC_FALSE, msg, out_valid,
                                        out_error_msg);
        }
        last_label_alpha = CFC_FALSE;
      } else if (CFC_IS_ALNUM_ASCII(ch)) {
        if (ch <= '9') {
          last_label_alpha = CFC_FALSE;
        }
      } else {
        return cfc_val_result_destroy(CFC_FALSE, msg, out_valid, out_error_msg);
      }
      label_len += 1u;
    }
  }
  if (dot_count == 0u || label_len < 2u || label_len > 63u ||
      s[dom_len - 1u] == '-' || last_label_alpha == CFC_FALSE) {
    return cfc_val_result_destroy(CFC_FALSE, msg, out_valid, out_error_msg);
  }
  return cfc_val_result_destroy(CFC_TRUE, msg, out_valid, out_error_msg);
}

/* ========================================================================== */
/* Portable C89 Pattern Matcher (`cfc_pattern_match`)                         */
/* ========================================================================== */

/**
 * @brief Parses and optionally matches one atom starting at `pat` (advancing
 * `*out_next_pat` past the atom, prior to any quantifier).
 * @param pat Non-NULL pattern pointer positioned at an atom (`*pat != '\0'`).
 * @param ch Candidate text character (`'\0'` checks syntax only without match).
 * @param out_next_pat Non-NULL output receiving pointer after atom.
 * @param out_char_matched Non-NULL output receiving `CFC_TRUE` if `ch != '\0'`
 * matched this atom.
 * @return `CFC_OK` on valid atom syntax, or `CFC_ERR_PARSE`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pat_eval_atom_destroy(const char *pat, char ch, const char **out_next_pat,
                          cfc_bool_e *out_char_matched) {
  const char *p;
  cfc_bool_e negate;
  cfc_bool_e hit;
  unsigned char lo;
  unsigned char hi;
  unsigned char uch;

  *out_char_matched = CFC_FALSE;
  uch = (unsigned char)ch;

  if (pat[0] == '[') {
    p = pat + 1;
    negate = CFC_FALSE;
    if (*p == '^') {
      negate = CFC_TRUE;
      p += 1;
    }
    if (*p == '\0' || *p == ']') {
      return CFC_ERR_PARSE;
    }
    hit = CFC_FALSE;
    while (*p != '\0' && *p != ']') {
      if (*p == '\\') {
        p += 1;
        if (*p == '\0') {
          return CFC_ERR_PARSE;
        }
        if (*p == 'd' || *p == 'w' || *p == 's') {
          if (ch != '\0') {
            if (*p == 'd' && ch >= '0' && ch <= '9') {
              hit = CFC_TRUE;
            } else if (*p == 'w' && (CFC_IS_ALNUM_ASCII(ch) || ch == '_')) {
              hit = CFC_TRUE;
            } else if (*p == 's' &&
                       (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n')) {
              hit = CFC_TRUE;
            }
          }
          p += 1;
          if (*p == '-' && p[1] != '\0' && p[1] != ']') {
            return CFC_ERR_PARSE;
          }
          continue;
        }
      }
      lo = (unsigned char)(*p);
      p += 1;
      if (*p == '-' && p[1] != '\0' && p[1] != ']') {
        p += 1;
        if (*p == '\\') {
          p += 1;
          if (*p == '\0' || *p == 'd' || *p == 'w' || *p == 's') {
            return CFC_ERR_PARSE;
          }
        }
        hi = (unsigned char)(*p);
        p += 1;
        if (lo > hi) {
          return CFC_ERR_PARSE;
        }
        if (ch != '\0' && uch >= lo && uch <= hi) {
          hit = CFC_TRUE;
        }
      } else {
        if (ch != '\0' && uch == lo) {
          hit = CFC_TRUE;
        }
      }
    }
    if (*p != ']') {
      return CFC_ERR_PARSE;
    }
    *out_next_pat = p + 1;
    if (ch != '\0') {
      *out_char_matched = (negate == CFC_TRUE)
                              ? ((hit == CFC_TRUE) ? CFC_FALSE : CFC_TRUE)
                              : hit;
    }
    return CFC_OK;
  }

  if (pat[0] == '\\') {
    if (pat[1] == '\0') {
      return CFC_ERR_PARSE;
    }
    *out_next_pat = pat + 2;
    if (ch == '\0') {
      return CFC_OK;
    }
    if (pat[1] == 'd') {
      *out_char_matched = (ch >= '0' && ch <= '9') ? CFC_TRUE : CFC_FALSE;
    } else if (pat[1] == 'w') {
      *out_char_matched =
          (CFC_IS_ALNUM_ASCII(ch) || ch == '_') ? CFC_TRUE : CFC_FALSE;
    } else if (pat[1] == 's') {
      *out_char_matched = (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n')
                              ? CFC_TRUE
                              : CFC_FALSE;
    } else {
      *out_char_matched = (ch == pat[1]) ? CFC_TRUE : CFC_FALSE;
    }
    return CFC_OK;
  }

  if (pat[0] == '*' || pat[0] == '+' || pat[0] == '?') {
    return CFC_ERR_PARSE;
  }

  *out_next_pat = pat + 1;
  if (ch != '\0') {
    if (pat[0] == '.') {
      *out_char_matched = CFC_TRUE;
    } else {
      *out_char_matched = (ch == pat[0]) ? CFC_TRUE : CFC_FALSE;
    }
  }
  return CFC_OK;
}

/**
 * @brief Validates the full syntax of `pattern` before executing matching.
 * @param pattern Non-NULL NUL-terminated pattern string.
 * @return `CFC_OK` if syntax is valid, or `CFC_ERR_PARSE`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pat_validate_syntax(const char *pattern) {
  const char *p;
  const char *next_p;
  cfc_bool_e dummy;
  cfc_error_e rc;

  p = pattern;
  if (*p == '^') {
    p += 1;
  }
  while (*p != '\0') {
    if (p[0] == '$' && p[1] == '\0') {
      return CFC_OK;
    }
    next_p = NULL;
    dummy = CFC_FALSE;
    rc = cfc_pat_eval_atom_destroy(p, '\0', &next_p, &dummy);
    if (rc != CFC_OK) {
      return rc;
    }
    if (*next_p == '*' || *next_p == '+' || *next_p == '?') {
      next_p += 1;
    }
    p = next_p;
  }
  return CFC_OK;
}

/**
 * @brief Matches pre-validated `pat` anchored at `txt`.
 * @param pat Pre-validated pattern suffix.
 * @param txt Candidate text suffix.
 * @param out_ok Non-NULL output receiving `CFC_TRUE` on match.
 * @return `CFC_OK` always (syntax was pre-validated).
 */
static CFC_NO_DISCARD cfc_error_e cfc_pat_match_here_destroy(
    const char *pat, const char *txt, cfc_bool_e *out_ok) {
  const char *after_atom;
  char quant;
  cfc_bool_e one_ok;
  const char *t;
  size_t max_rep;
  size_t rep;
  cfc_error_e rc;

  if (pat[0] == '\0') {
    *out_ok = CFC_TRUE;
    return CFC_OK;
  }
  if (pat[0] == '$' && pat[1] == '\0') {
    *out_ok = (txt[0] == '\0') ? CFC_TRUE : CFC_FALSE;
    return CFC_OK;
  }

  after_atom = NULL;
  one_ok = CFC_FALSE;
  rc = cfc_pat_eval_atom_destroy(pat, txt[0], &after_atom, &one_ok);

  quant = *after_atom;
  if (quant == '*' || quant == '+' || quant == '?') {
    if (quant == '+') {
      if (one_ok == CFC_FALSE) {
        *out_ok = CFC_FALSE;
        return rc;
      }
      txt += 1;
    }
    max_rep = 0u;
    if (quant == '?') {
      if (one_ok == CFC_TRUE) {
        max_rep = 1u;
      }
    } else {
      t = txt;
      while (*t != '\0') {
        one_ok = CFC_FALSE;
        rc = cfc_form_err_acc_destroy(
            cfc_pat_eval_atom_destroy(pat, *t, &after_atom, &one_ok), rc);
        if (one_ok == CFC_FALSE) {
          break;
        }
        max_rep += 1u;
        t += 1;
      }
    }
    rep = max_rep;
    for (;;) {
      one_ok = CFC_FALSE;
      rc = cfc_form_err_acc_destroy(
          cfc_pat_match_here_destroy(after_atom + 1, txt + rep, &one_ok), rc);
      if (one_ok == CFC_TRUE) {
        *out_ok = CFC_TRUE;
        return rc;
      }
      if (rep == 0u) {
        break;
      }
      rep -= 1u;
    }
    *out_ok = CFC_FALSE;
    return rc;
  }

  if (one_ok == CFC_TRUE) {
    return cfc_form_err_acc_destroy(
        cfc_pat_match_here_destroy(after_atom, txt + 1, out_ok), rc);
  }
  *out_ok = CFC_FALSE;
  return rc;
}

CFC_NO_DISCARD cfc_error_e cfc_pattern_match(const char *pattern,
                                             const char *text,
                                             cfc_bool_e *out_matched) {
  const char *t;
  cfc_bool_e ok;
  cfc_error_e rc;

  if (pattern == NULL || text == NULL || out_matched == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_matched = CFC_FALSE;

  rc = cfc_pat_validate_syntax(pattern);
  if (rc != CFC_OK) {
    return rc;
  }

  if (pattern[0] == '^') {
    return cfc_pat_match_here_destroy(pattern + 1, text, out_matched);
  }

  t = text;
  for (;;) {
    ok = CFC_FALSE;
    rc = cfc_pat_match_here_destroy(pattern, t, &ok);
    if (ok == CFC_TRUE) {
      *out_matched = CFC_TRUE;
      return rc;
    }
    if (*t == '\0') {
      break;
    }
    t += 1;
  }
  return rc;
}

CFC_NO_DISCARD cfc_error_e cfc_validator_pattern(cfc_form_control_t *ctrl,
                                                 cfc_signal_payload_u value,
                                                 void *userdata,
                                                 cfc_bool_e *out_valid,
                                                 const char **out_error_msg) {
  const char *pattern;
  cfc_bool_e matched;
  cfc_error_e rc;

  if (ctrl == NULL || userdata == NULL || out_valid == NULL ||
      ctrl->value_type != CFC_SIGNAL_TYPE_STRING) {
    return CFC_ERR_INVAL;
  }
  pattern = (const char *)userdata;
  if (value.str_val == NULL) {
    return cfc_val_result_destroy(CFC_FALSE,
                                  "Value does not match required pattern",
                                  out_valid, out_error_msg);
  }
  matched = CFC_FALSE;
  rc = cfc_pattern_match(pattern, value.str_val, &matched);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_val_result_destroy(matched,
                                "Value does not match required pattern",
                                out_valid, out_error_msg);
}

#ifndef CFC_NO_ROOM
CFC_NO_DISCARD cfc_error_e cfc_form_orm_populate_col_destroy(
    const cfc_form_control_t *ctrl, cfc_signal_payload_u value,
    const c_orm_column_meta_t *col, void *entity_buf, cfc_bool_e *out_col_valid,
    const char **out_msg) {
  void *fptr;
  const char *sval;
  size_t slen;
  int64_t iv;
  double dv;
  int32_t i32;
  float f32;
  unsigned char b8;
  cfc_bool_e parse_ok;
  cfc_error_e rc;

  *out_col_valid = CFC_TRUE;
  *out_msg = NULL;
  fptr = (void *)((char *)entity_buf + col->offset);

  if (col->type == C_ORM_TYPE_STRING || col->type == C_ORM_TYPE_CHAR_FIXED) {
    if (ctrl->value_type != CFC_SIGNAL_TYPE_STRING) {
      *out_col_valid = CFC_FALSE;
      *out_msg = "Expected string control for text column";
      return CFC_OK;
    }
    sval = value.str_val;
    if (sval == NULL || sval[0] == '\0') {
      if (!col->is_nullable) {
        *out_col_valid = CFC_FALSE;
        *out_msg = "Column cannot be empty";
      }
      return CFC_OK;
    }
    slen = strlen(sval);
    if (col->fixed_length > 0u && slen > col->fixed_length) {
      *out_col_valid = CFC_FALSE;
      *out_msg = "Text exceeds column fixed_length";
      return CFC_OK;
    }
    if (col->type == C_ORM_TYPE_CHAR_FIXED && col->fixed_length > 0u) {
      memcpy(fptr, sval, slen + 1u);
    } else {
      *(const char **)fptr = sval;
    }
    return CFC_OK;
  }

  if (col->type == C_ORM_TYPE_INT32 || col->type == C_ORM_TYPE_INT64) {
    if (ctrl->value_type == CFC_SIGNAL_TYPE_INT32) {
      iv = (int64_t)value.i32_val;
    } else if (ctrl->value_type == CFC_SIGNAL_TYPE_INT64) {
      iv = value.i64_val;
    } else if (ctrl->value_type == CFC_SIGNAL_TYPE_STRING &&
               value.str_val != NULL) {
      iv = (int64_t)0;
      parse_ok = CFC_FALSE;
      rc = cfc_form_parse_i64_destroy(value.str_val, &iv, &parse_ok);
      if (parse_ok == CFC_FALSE) {
        *out_col_valid = CFC_FALSE;
        *out_msg = "Invalid integer for column";
        return rc;
      }
    } else {
      *out_col_valid = CFC_FALSE;
      *out_msg = "Invalid integer for column";
      return CFC_OK;
    }
    if (!col->is_nullable) {
      if (col->type == C_ORM_TYPE_INT32) {
        i32 = (int32_t)iv;
        memcpy(fptr, &i32, sizeof(i32));
      } else {
        memcpy(fptr, &iv, sizeof(iv));
      }
    }
    return CFC_OK;
  }

  if (col->type == C_ORM_TYPE_FLOAT || col->type == C_ORM_TYPE_DOUBLE) {
    if (ctrl->value_type == CFC_SIGNAL_TYPE_FLOAT64) {
      dv = value.f64_val;
    } else if (ctrl->value_type == CFC_SIGNAL_TYPE_FLOAT32) {
      dv = (double)value.f32_val;
    } else if (ctrl->value_type == CFC_SIGNAL_TYPE_STRING &&
               value.str_val != NULL) {
      dv = 0.0;
      parse_ok = CFC_FALSE;
      rc = cfc_form_parse_f64_destroy(value.str_val, &dv, &parse_ok);
      if (parse_ok == CFC_FALSE) {
        *out_col_valid = CFC_FALSE;
        *out_msg = "Invalid number for column";
        return rc;
      }
    } else {
      *out_col_valid = CFC_FALSE;
      *out_msg = "Invalid number for column";
      return CFC_OK;
    }
    if (!col->is_nullable) {
      if (col->type == C_ORM_TYPE_FLOAT) {
        f32 = (float)dv;
        memcpy(fptr, &f32, sizeof(f32));
      } else {
        memcpy(fptr, &dv, sizeof(dv));
      }
    }
    return CFC_OK;
  }

  if (col->type == C_ORM_TYPE_BOOL) {
    if (ctrl->value_type != CFC_SIGNAL_TYPE_BOOL) {
      *out_col_valid = CFC_FALSE;
      *out_msg = "Expected boolean control for bool column";
      return CFC_OK;
    }
    if (!col->is_nullable) {
      b8 = (unsigned char)((value.bool_val == CFC_TRUE) ? 1u : 0u);
      memcpy(fptr, &b8, sizeof(b8));
    }
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_form_orm_check_valid_destroy(const c_orm_table_meta_t *meta,
                                 const void *entity_buf, cfc_bool_e *out_ok) {
  c_orm_error_t orm_rc;

  orm_rc = c_orm_validate(meta, entity_buf);
  if (orm_rc != C_ORM_OK) {
    *out_ok = CFC_FALSE;
    return (cfc_error_e)((int)CFC_OK + ((int)orm_rc * 0));
  }
  *out_ok = CFC_TRUE;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_validator_orm_column(
    cfc_form_control_t *ctrl, cfc_signal_payload_u value, void *userdata,
    cfc_bool_e *out_valid, const char **out_error_msg) {
  const cfc_validator_orm_column_args_t *args;
  const c_orm_column_meta_t *col;
  void *buf;
  size_t i;
  cfc_bool_e col_ok;
  const char *msg;
  cfc_error_e rc;

  if (ctrl == NULL || userdata == NULL || out_valid == NULL) {
    return CFC_ERR_INVAL;
  }
  args = (const cfc_validator_orm_column_args_t *)userdata;
  if (args->meta == NULL || args->column_name == NULL ||
      args->meta->struct_size == 0u) {
    return CFC_ERR_INVAL;
  }

  col = NULL;
  for (i = 0u; i < args->meta->num_columns; ++i) {
    if (strcmp(args->meta->columns[i].name, args->column_name) == 0) {
      col = &args->meta->columns[i];
      break;
    }
  }
  if (col == NULL) {
    return CFC_ERR_INVAL;
  }

  buf = NULL;
  rc = cfc_alloc_calloc(ctrl->alloc, 1u, args->meta->struct_size, &buf);
  if (rc != CFC_OK) {
    return rc;
  }

  for (i = 0u; i < args->meta->num_relations; ++i) {
    const c_orm_relation_meta_t *rel;
    size_t j;
    rel = &args->meta->relations[i];
    if (rel->type == C_ORM_RELATION_BELONGS_TO &&
        strcmp(rel->foreign_key, col->name) != 0) {
      for (j = 0u; j < args->meta->num_columns; ++j) {
        if (strcmp(args->meta->columns[j].name, rel->foreign_key) == 0) {
          int32_t dummy_fk;
          dummy_fk = 1;
          memcpy((char *)buf + args->meta->columns[j].offset, &dummy_fk,
                 sizeof(dummy_fk));
        }
      }
    }
  }

  col_ok = CFC_TRUE;
  msg = NULL;
  rc = cfc_form_orm_populate_col_destroy(ctrl, value, col, buf, &col_ok, &msg);
  if (col_ok == CFC_FALSE) {
    rc = cfc_form_err_acc_destroy(
        cfc_val_result_destroy(CFC_FALSE, msg, out_valid, out_error_msg), rc);
    goto cleanup;
  }

  rc = cfc_form_err_acc_destroy(
      cfc_form_orm_check_valid_destroy(args->meta, buf, &col_ok), rc);
  if (col_ok == CFC_FALSE) {
    rc = cfc_form_err_acc_destroy(
        cfc_val_result_destroy(CFC_FALSE, "Database schema constraint failed",
                               out_valid, out_error_msg),
        rc);
    goto cleanup;
  }

  rc = cfc_form_err_acc_destroy(
      cfc_val_result_destroy(CFC_TRUE, NULL, out_valid, out_error_msg), rc);

cleanup:
  return cfc_form_free_acc_destroy(ctrl->alloc, &buf, rc);
}
#endif
