/**
 * @file form_validators.h
 * @brief Synchronous, asynchronous, built-in, pattern/email, and `c-orm`
 * metadata validators for reactive forms.
 */

#ifndef CFC_FORM_VALIDATORS_H
#define CFC_FORM_VALIDATORS_H

/* clang-format off */
#include <stddef.h>
#ifndef CFC_NO_ROOM
#include "c_orm_meta.h"
#endif
#include "cfc/error.h"
#include "cfc/export.h"
#include "cfc/signals.h"
#include "cfc/types.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Synchronous form validator callback signature.
 * @param ctrl Form control being validated.
 * @param value Candidate value payload to inspect.
 * @param userdata Opaque validator configuration pointer.
 * @param out_valid Non-NULL output receiving `CFC_TRUE` if valid, `CFC_FALSE`
 * if invalid.
 * @param out_error_msg Optional output receiving a borrowed human-readable
 * error string when `*out_valid == CFC_FALSE` (may be NULL).
 * @return `CFC_OK` on successful evaluation, or `CFC_ERR_INVAL` on bad
 * validator configuration.
 */
typedef CFC_NO_DISCARD_FN_PTR cfc_error_e (*cfc_validator_fn)(
    cfc_form_control_t *ctrl, cfc_signal_payload_u value, void *userdata,
    cfc_bool_e *out_valid, const char **out_error_msg);

/**
 * @brief Asynchronous form validator initiation callback signature.
 *
 * When registered on a `cfc_form_control_t`, the control transitions to
 * `CFC_FORM_PENDING` with a fresh monotonic `ticket_id` and invokes this
 * callback. Complete validation synchronously or asynchronously via
 * `cfc_form_control_complete_async_validation(ctrl, ticket_id, is_valid, msg)`;
 * completions bearing an older `ticket_id` are automatically ignored.
 *
 * @param ctrl Form control being validated.
 * @param value Candidate value payload to validate asynchronously.
 * @param ticket_id Monotonic validation ticket identifier for staleness
 * detection.
 * @param userdata Opaque validator context pointer.
 * @return `CFC_OK` if async check started (or completed synchronously), or
 * error code.
 */
typedef CFC_NO_DISCARD_FN_PTR
    cfc_error_e (*cfc_async_validator_fn)(cfc_form_control_t *ctrl,
                                          cfc_signal_payload_u value,
                                          uint64_t ticket_id, void *userdata);

/**
 * @brief Inclusive `int32_t` bounds configuration for
 * `cfc_validator_range_int32`.
 */
typedef struct cfc_validator_range_int32_args {
  /** @brief Minimum allowed inclusive integer value. */
  int32_t min_val;
  /** @brief Maximum allowed inclusive integer value. */
  int32_t max_val;
} cfc_validator_range_int32_args_t;

/**
 * @brief Inclusive `double` bounds configuration for
 * `cfc_validator_range_float64`.
 */
typedef struct cfc_validator_range_float64_args {
  /** @brief Minimum allowed inclusive floating-point value. */
  double min_val;
  /** @brief Maximum allowed inclusive floating-point value. */
  double max_val;
} cfc_validator_range_float64_args_t;

#ifndef CFC_NO_ROOM
/**
 * @brief Column metadata binding for `cfc_validator_orm_column`.
 */
typedef struct cfc_validator_orm_column_args {
  /** @brief Non-NULL `c-orm` table metadata descriptor. */
  const c_orm_table_meta_t *meta;
  /** @brief Non-NULL column name within `meta->columns`. */
  const char *column_name;
} cfc_validator_orm_column_args_t;
#endif

/**
 * @brief Built-in required validator: requires non-NULL/non-empty string for
 * `CFC_SIGNAL_TYPE_STRING`, `CFC_TRUE` for `CFC_SIGNAL_TYPE_BOOL` (required
 * checkbox), non-NULL pointer for `CFC_SIGNAL_TYPE_POINTER`, and accepts scalar
 * numbers.
 * @param ctrl Non-NULL form control handle.
 * @param value Candidate value payload.
 * @param userdata Optional custom `const char *` error message override (NULL
 * uses `"This field is required"`).
 * @param out_valid Non-NULL output receiving validity flag.
 * @param out_error_msg Optional output receiving error message.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_validator_required(
    cfc_form_control_t *ctrl, cfc_signal_payload_u value, void *userdata,
    cfc_bool_e *out_valid, const char **out_error_msg);

/**
 * @brief Built-in minimum string byte-length validator.
 * @param ctrl Non-NULL form control handle (`CFC_SIGNAL_TYPE_STRING`).
 * @param value Candidate string payload.
 * @param userdata Non-NULL `const size_t *` specifying minimum required length.
 * @param out_valid Non-NULL output receiving validity flag.
 * @param out_error_msg Optional output receiving error message.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_validator_min_length(
    cfc_form_control_t *ctrl, cfc_signal_payload_u value, void *userdata,
    cfc_bool_e *out_valid, const char **out_error_msg);

/**
 * @brief Built-in maximum string byte-length validator.
 * @param ctrl Non-NULL form control handle (`CFC_SIGNAL_TYPE_STRING`).
 * @param value Candidate string payload.
 * @param userdata Non-NULL `const size_t *` specifying maximum allowed length.
 * @param out_valid Non-NULL output receiving validity flag.
 * @param out_error_msg Optional output receiving error message.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_validator_max_length(
    cfc_form_control_t *ctrl, cfc_signal_payload_u value, void *userdata,
    cfc_bool_e *out_valid, const char **out_error_msg);

/**
 * @brief Built-in inclusive `int32_t` range validator (supports `INT32`,
 * `INT64`, and base-10 `STRING` controls).
 * @param ctrl Non-NULL form control handle.
 * @param value Candidate integer or string payload.
 * @param userdata Non-NULL `const cfc_validator_range_int32_args_t *`.
 * @param out_valid Non-NULL output receiving validity flag.
 * @param out_error_msg Optional output receiving error message.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_validator_range_int32(
    cfc_form_control_t *ctrl, cfc_signal_payload_u value, void *userdata,
    cfc_bool_e *out_valid, const char **out_error_msg);

/**
 * @brief Built-in inclusive `double` range validator (supports `FLOAT64`,
 * `FLOAT32`, `INT32`, `INT64`, and numeric `STRING` controls).
 * @param ctrl Non-NULL form control handle.
 * @param value Candidate numeric or string payload.
 * @param userdata Non-NULL `const cfc_validator_range_float64_args_t *`.
 * @param out_valid Non-NULL output receiving validity flag.
 * @param out_error_msg Optional output receiving error message.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_validator_range_float64(
    cfc_form_control_t *ctrl, cfc_signal_payload_u value, void *userdata,
    cfc_bool_e *out_valid, const char **out_error_msg);

/**
 * @brief Built-in RFC-style email address syntax validator.
 * @param ctrl Non-NULL form control handle (`CFC_SIGNAL_TYPE_STRING`).
 * @param value Candidate string payload (empty/NULL string is treated as
 * invalid; combine or guard as needed).
 * @param userdata Optional custom `const char *` error message override.
 * @param out_valid Non-NULL output receiving validity flag.
 * @param out_error_msg Optional output receiving error message.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_validator_email(
    cfc_form_control_t *ctrl, cfc_signal_payload_u value, void *userdata,
    cfc_bool_e *out_valid, const char **out_error_msg);

/**
 * @brief Portable C89 regex-subset & character-class matcher supporting `^`,
 * `$`, `.`, `[a-z0-9]`, `[^...]`, `\d`, `\w`, `\s`, escaped literals `\x`, and
 * quantifiers `*`, `+`, `?` with zero external regex dependency.
 * @param pattern Non-NULL NUL-terminated pattern string.
 * @param text Non-NULL NUL-terminated candidate text.
 * @param out_matched Non-NULL output receiving `CFC_TRUE` on match.
 * @return `CFC_OK` on valid pattern evaluation, or `CFC_ERR_PARSE` /
 * `CFC_ERR_INVAL` on malformed pattern (e.g. unclosed `[`).
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_pattern_match(
    const char *pattern, const char *text, cfc_bool_e *out_matched);

/**
 * @brief Built-in pattern validator delegating to `cfc_pattern_match`.
 * @param ctrl Non-NULL form control handle (`CFC_SIGNAL_TYPE_STRING`).
 * @param value Candidate string payload.
 * @param userdata Non-NULL `const char *` pattern string.
 * @param out_valid Non-NULL output receiving validity flag.
 * @param out_error_msg Optional output receiving error message.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL` / `CFC_ERR_PARSE`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_validator_pattern(
    cfc_form_control_t *ctrl, cfc_signal_payload_u value, void *userdata,
    cfc_bool_e *out_valid, const char **out_error_msg);

#ifndef CFC_NO_ROOM
/**
 * @brief Built-in `c-orm` column validator enforcing non-nullability, fixed
 * character/precision length limits, scalar type parseability, and
 * `c_orm_validate` constraints against a single column of `meta`.
 * @param ctrl Non-NULL form control handle.
 * @param value Candidate value payload.
 * @param userdata Non-NULL `const cfc_validator_orm_column_args_t *`.
 * @param out_valid Non-NULL output receiving validity flag.
 * @param out_error_msg Optional output receiving error message.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_validator_orm_column(
    cfc_form_control_t *ctrl, cfc_signal_payload_u value, void *userdata,
    cfc_bool_e *out_valid, const char **out_error_msg);
#endif

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_FORM_VALIDATORS_H */
