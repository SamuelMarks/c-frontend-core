/**
 * @file error.c
 * @brief Implementation of unified error formatting and upstream error
 * translators (c-orm, c-abstract-http, c-fs).
 */

/* clang-format off */
#include "cfc/cfc.h"
#include "cfc/error.h"
#include "c_abstract_http/http_types.h"
#include "cfs/cfs.h"
#ifdef CFC_HAS_ORM
#include "c_orm_meta.h"
#endif
/* clang-format on */

#ifndef CFC_HAS_ORM
/** @brief Fallback c-orm OK code when built without CFC_ENABLE_ROOM. */
#define C_ORM_OK 0
/** @brief Fallback c-orm OOM code when built without CFC_ENABLE_ROOM. */
#define C_ORM_ERROR_MEMORY 1
/** @brief Fallback c-orm bind error code when built without CFC_ENABLE_ROOM. */
#define C_ORM_ERROR_BIND 4
/** @brief Fallback c-orm type mismatch code when built without Room. */
#define C_ORM_ERROR_TYPE_MISMATCH 6
/** @brief Fallback c-orm not-found code when built without CFC_ENABLE_ROOM. */
#define C_ORM_ERROR_NOT_FOUND 7
/** @brief Fallback c-orm not-implemented code when built without Room. */
#define C_ORM_ERROR_NOT_IMPLEMENTED 8
/** @brief Fallback c-orm expired code when built without CFC_ENABLE_ROOM. */
#define C_ORM_ERROR_EXPIRED 10
/** @brief Fallback c-orm validation code when built without CFC_ENABLE_ROOM. */
#define C_ORM_ERROR_VALIDATION 11
/** @brief Fallback c-orm recursion code when built without CFC_ENABLE_ROOM. */
#define C_ORM_ERROR_RECURSION 12
/** @brief Fallback c-orm read-only code when built without CFC_ENABLE_ROOM. */
#define C_ORM_ERROR_READ_ONLY 13
/** @brief Fallback c-orm null-pointer code when built without Room. */
#define C_ORM_ERROR_NULL_POINTER 14
/** @brief Fallback c-orm I/O code when built without CFC_ENABLE_ROOM. */
#define C_ORM_ERROR_IO 15
/** @brief Fallback c-orm parse code when built without CFC_ENABLE_ROOM. */
#define C_ORM_ERROR_PARSE 16
/** @brief Fallback c-orm overflow code when built without CFC_ENABLE_ROOM. */
#define C_ORM_ERROR_OVERFLOW 17
/** @brief Fallback c-orm cycle code when built without CFC_ENABLE_ROOM. */
#define C_ORM_ERROR_CYCLE 18
/** @brief Fallback c-orm busy code when built without CFC_ENABLE_ROOM. */
#define C_ORM_ERROR_BUSY 19
/** @brief Fallback c-orm crypto code when built without CFC_ENABLE_ROOM. */
#define C_ORM_ERROR_CRYPTO 20
/** @brief Fallback c-orm constraint code when built without CFC_ENABLE_ROOM. */
#define C_ORM_ERROR_CONSTRAINT 21
/** @brief Fallback c-orm deadlock code when built without CFC_ENABLE_ROOM. */
#define C_ORM_ERROR_DEADLOCK 25
/** @brief Fallback c-orm truncation code when built without CFC_ENABLE_ROOM. */
#define C_ORM_ERROR_TRUNCATION 26
/** @brief Fallback c-orm decimal syntax code when built without Room. */
#define C_ORM_ERROR_DECIMAL_SYNTAX 27
/** @brief Fallback c-orm decimal overflow code when built without Room. */
#define C_ORM_ERROR_DECIMAL_OVERFLOW 28
/** @brief Fallback c-orm decimal inexact code when built without Room. */
#define C_ORM_ERROR_DECIMAL_INEXACT 29
/** @brief Fallback c-orm codepage code when built without CFC_ENABLE_ROOM. */
#define C_ORM_ERROR_CODEPAGE 30
/** @brief Fallback c-orm copybook syntax code when built without Room. */
#define C_ORM_ERROR_COPYBOOK_SYNTAX 31
#endif

CFC_NO_DISCARD cfc_error_e cfc_version_string(const char **out_version) {
  if (out_version == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_version = "0.1.0";
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_error_string(cfc_error_e err,
                                            const char **out_str) {
  if (out_str == NULL) {
    return CFC_ERR_INVAL;
  }
  switch (err) {
  case CFC_OK:
    *out_str = "Success";
    break;
  case CFC_ERR_NOMEM:
    *out_str = "Out of memory";
    break;
  case CFC_ERR_INVAL:
    *out_str = "Invalid argument";
    break;
  case CFC_ERR_NOT_FOUND:
    *out_str = "Not found";
    break;
  case CFC_ERR_IO:
    *out_str = "Input/output error";
    break;
  case CFC_ERR_DB:
    *out_str = "Database error";
    break;
  case CFC_ERR_NETWORK:
    *out_str = "Network transport error";
    break;
  case CFC_ERR_HTTP_STATUS:
    *out_str = "Unexpected HTTP status code";
    break;
  case CFC_ERR_AUTH:
    *out_str = "Authentication or authorization failed";
    break;
  case CFC_ERR_CONFLICT:
    *out_str = "Concurrency or synchronization conflict";
    break;
  case CFC_ERR_VALIDATION:
    *out_str = "Validation constraint failed";
    break;
  case CFC_ERR_PARSE:
    *out_str = "Parse or syntax error";
    break;
  case CFC_ERR_OVERFLOW:
    *out_str = "Buffer or arithmetic overflow";
    break;
  case CFC_ERR_EMPTY_STACK:
    *out_str = "Stack is empty";
    break;
  case CFC_ERR_CYCLE:
    *out_str = "Cyclic dependency detected";
    break;
  case CFC_ERR_GUARD_BLOCKED:
    *out_str = "Navigation blocked by route guard";
    break;
  case CFC_ERR_REDIRECT_LOOP:
    *out_str = "Redirect loop exceeded maximum hops";
    break;
  case CFC_ERR_CANCELLED:
    *out_str = "Operation cancelled";
    break;
  case CFC_ERR_SYNC:
    *out_str = "Synchronization or dispatch error";
    break;
  case CFC_ERR_CRYPTO:
    *out_str = "Cryptographic operation failed";
    break;
  case CFC_ERR_UNSUPPORTED:
    *out_str = "Operation not supported";
    break;
  default:
    *out_str = "Unknown error";
    break;
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_error_from_orm(int orm_err,
                                              cfc_error_e *out_err) {
  if (out_err == NULL) {
    return CFC_ERR_INVAL;
  }
  switch (orm_err) {
  case C_ORM_OK:
    *out_err = CFC_OK;
    break;
  case C_ORM_ERROR_MEMORY:
    *out_err = CFC_ERR_NOMEM;
    break;
  case C_ORM_ERROR_NULL_POINTER:
  case C_ORM_ERROR_BIND:
  case C_ORM_ERROR_TYPE_MISMATCH:
    *out_err = CFC_ERR_INVAL;
    break;
  case C_ORM_ERROR_NOT_FOUND:
    *out_err = CFC_ERR_NOT_FOUND;
    break;
  case C_ORM_ERROR_IO:
    *out_err = CFC_ERR_IO;
    break;
  case C_ORM_ERROR_VALIDATION:
  case C_ORM_ERROR_CONSTRAINT:
    *out_err = CFC_ERR_VALIDATION;
    break;
  case C_ORM_ERROR_PARSE:
  case C_ORM_ERROR_DECIMAL_SYNTAX:
  case C_ORM_ERROR_COPYBOOK_SYNTAX:
  case C_ORM_ERROR_CODEPAGE:
    *out_err = CFC_ERR_PARSE;
    break;
  case C_ORM_ERROR_OVERFLOW:
  case C_ORM_ERROR_TRUNCATION:
  case C_ORM_ERROR_DECIMAL_OVERFLOW:
  case C_ORM_ERROR_DECIMAL_INEXACT:
    *out_err = CFC_ERR_OVERFLOW;
    break;
  case C_ORM_ERROR_CYCLE:
  case C_ORM_ERROR_RECURSION:
    *out_err = CFC_ERR_CYCLE;
    break;
  case C_ORM_ERROR_CRYPTO:
    *out_err = CFC_ERR_CRYPTO;
    break;
  case C_ORM_ERROR_NOT_IMPLEMENTED:
    *out_err = CFC_ERR_UNSUPPORTED;
    break;
  case C_ORM_ERROR_EXPIRED:
  case C_ORM_ERROR_READ_ONLY:
  case C_ORM_ERROR_BUSY:
  case C_ORM_ERROR_DEADLOCK:
    *out_err = CFC_ERR_CONFLICT;
    break;
  default:
    *out_err = CFC_ERR_DB;
    break;
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_error_from_http(int http_err, int status_code,
                                               cfc_error_e *out_err) {
  if (out_err == NULL) {
    return CFC_ERR_INVAL;
  }
  if (http_err != C_ABSTRACT_HTTP_SUCCESS) {
    switch (http_err) {
    case C_ABSTRACT_HTTP_ERR_INVAL:
      *out_err = CFC_ERR_INVAL;
      break;
    case C_ABSTRACT_HTTP_ERR_NOMEM:
    case C_ABSTRACT_HTTP_ERR_SSE_OOM:
      *out_err = CFC_ERR_NOMEM;
      break;
    case C_ABSTRACT_HTTP_ERR_NOTSUP:
      *out_err = CFC_ERR_UNSUPPORTED;
      break;
    case C_ABSTRACT_HTTP_ERR_CANCELED:
      *out_err = CFC_ERR_CANCELLED;
      break;
    case C_ABSTRACT_HTTP_ERR_LOOP:
      *out_err = CFC_ERR_REDIRECT_LOOP;
      break;
    case C_ABSTRACT_HTTP_ERR_SSE_PARSE:
    case C_ABSTRACT_HTTP_ERR_WS_FRAMING:
      *out_err = CFC_ERR_PARSE;
      break;
    case C_ABSTRACT_HTTP_ERR_MSGSIZE:
      *out_err = CFC_ERR_OVERFLOW;
      break;
    case C_ABSTRACT_HTTP_ERR_ACCES:
      *out_err = CFC_ERR_AUTH;
      break;
    case C_ABSTRACT_HTTP_ERR_EXIST:
      *out_err = CFC_ERR_CONFLICT;
      break;
    default:
      *out_err = CFC_ERR_NETWORK;
      break;
    }
    return CFC_OK;
  }

  if (status_code == 0 || (status_code >= 200 && status_code < 400)) {
    *out_err = CFC_OK;
  } else if (status_code == 401 || status_code == 403) {
    *out_err = CFC_ERR_AUTH;
  } else if (status_code == 404) {
    *out_err = CFC_ERR_NOT_FOUND;
  } else if (status_code == 409 || status_code == 412) {
    *out_err = CFC_ERR_CONFLICT;
  } else if (status_code == 422) {
    *out_err = CFC_ERR_VALIDATION;
  } else {
    *out_err = CFC_ERR_HTTP_STATUS;
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_error_from_cfs(int cfs_err,
                                              cfc_error_e *out_err) {
  if (out_err == NULL) {
    return CFC_ERR_INVAL;
  }
  switch (cfs_err) {
  case cfs_errc_success:
    *out_err = CFC_OK;
    break;
  case cfs_errc_not_enough_memory:
  case cfs_errc_no_buffer_space:
    *out_err = CFC_ERR_NOMEM;
    break;
  case cfs_errc_invalid_argument:
  case cfs_errc_bad_address:
  case cfs_errc_argument_out_of_domain:
    *out_err = CFC_ERR_INVAL;
    break;
  case cfs_errc_no_such_file_or_directory:
  case cfs_errc_no_such_device:
  case cfs_errc_no_such_device_or_address:
    *out_err = CFC_ERR_NOT_FOUND;
    break;
  case cfs_errc_permission_denied:
  case cfs_errc_operation_not_permitted:
    *out_err = CFC_ERR_AUTH;
    break;
  case cfs_errc_file_exists:
  case cfs_errc_device_or_resource_busy:
  case cfs_errc_text_file_busy:
  case cfs_errc_directory_not_empty:
    *out_err = CFC_ERR_CONFLICT;
    break;
  case cfs_errc_file_too_large:
  case cfs_errc_filename_too_long:
  case cfs_errc_result_out_of_range:
  case cfs_errc_value_too_large:
  case cfs_errc_argument_list_too_long:
    *out_err = CFC_ERR_OVERFLOW;
    break;
  case cfs_errc_operation_canceled:
    *out_err = CFC_ERR_CANCELLED;
    break;
  case cfs_errc_function_not_supported:
  case cfs_errc_not_supported:
  case cfs_errc_operation_not_supported:
    *out_err = CFC_ERR_UNSUPPORTED;
    break;
  default:
    *out_err = CFC_ERR_IO;
    break;
  }
  return CFC_OK;
}
