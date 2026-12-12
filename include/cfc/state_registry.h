/**
 * @file state_registry.h
 * @brief Keyed application state registry for reactive signal lookup, sharing,
 * and mutation.
 */

#ifndef CFC_STATE_REGISTRY_H
#define CFC_STATE_REGISTRY_H

/* clang-format off */
#include <stddef.h>
#include "cfc/error.h"
#include "cfc/export.h"
#include "cfc/memory.h"
#include "cfc/signals.h"
#include "cfc/sync.h"
#include "cfc/types.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Creates a keyed application state registry instance.
 * @param alloc Optional custom allocator (NULL uses default allocator).
 * @param sync_mode Single-threaded or multi-threaded locking mode.
 * @param out_reg Non-NULL output pointer receiving the created registry handle.
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_NOMEM, or CFC_ERR_SYNC.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_state_registry_create(
    const cfc_allocator_t *alloc, cfc_sync_mode_e sync_mode,
    cfc_state_registry_t **out_reg);

/**
 * @brief Destroys an application state registry and sets *reg = NULL.
 * Note: Registered signals remain owned by their creator and are not destroyed.
 * @param reg Non-NULL address of registry handle pointer (*reg may be NULL).
 * @return CFC_OK on success, CFC_ERR_INVAL, or CFC_ERR_SYNC.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_state_registry_destroy(cfc_state_registry_t **reg);

/**
 * @brief Registers a non-NULL signal under a unique non-empty string key.
 * @param reg Non-NULL registry handle.
 * @param key Non-NULL, non-empty NUL-terminated string identifier.
 * @param sig Non-NULL signal handle to bind to key.
 * @return CFC_OK on success, CFC_ERR_INVAL on invalid args, CFC_ERR_CONFLICT if
 * key is already registered, CFC_ERR_NOMEM on OOM, or CFC_ERR_SYNC.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_state_registry_register_signal(
    cfc_state_registry_t *reg, const char *key, cfc_signal_t *sig);

/**
 * @brief Unregisters a previously registered signal key from the registry.
 * @param reg Non-NULL registry handle.
 * @param key Non-NULL, non-empty NUL-terminated key to remove.
 * @return CFC_OK on success, CFC_ERR_INVAL on NULL/empty args,
 * CFC_ERR_NOT_FOUND if key is absent, or CFC_ERR_SYNC.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_state_registry_unregister_signal(
    cfc_state_registry_t *reg, const char *key);

/**
 * @brief Looks up a registered signal handle by its string key.
 * @param reg Non-NULL registry handle.
 * @param key Non-NULL, non-empty NUL-terminated key to query.
 * @param out_sig Non-NULL output pointer receiving the registered signal.
 * @return CFC_OK on success, CFC_ERR_INVAL on invalid args,
 * CFC_ERR_NOT_FOUND if key is absent, or CFC_ERR_SYNC.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_state_registry_get_signal(
    const cfc_state_registry_t *reg, const char *key, cfc_signal_t **out_sig);

/**
 * @brief Reads the current value of a registered signal (tracking
 * dependencies).
 * @param reg Non-NULL registry handle.
 * @param key Non-NULL, non-empty NUL-terminated key to query.
 * @param out_val Non-NULL output pointer receiving the signal's payload.
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_NOT_FOUND, or signal error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_state_registry_get_value(const cfc_state_registry_t *reg, const char *key,
                             cfc_signal_payload_u *out_val);

/**
 * @brief Updates the value of a registered signal by key, propagating updates.
 * @param reg Non-NULL registry handle.
 * @param key Non-NULL, non-empty NUL-terminated key to mutate.
 * @param val New payload value to assign to the registered signal.
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_NOT_FOUND, or signal error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_state_registry_set_value(
    cfc_state_registry_t *reg, const char *key, cfc_signal_payload_u val);

/**
 * @brief Retrieves (lazily initializing if needed) the global singleton state
 * registry.
 * @param out_reg Non-NULL output pointer receiving the global registry handle.
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_NOMEM, or CFC_ERR_SYNC.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_state_registry_get_global(cfc_state_registry_t **out_reg);

/**
 * @brief Shuts down and destroys the global singleton state registry.
 * @return CFC_OK on success, or percolated destroy error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_state_registry_shutdown_global(void);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_STATE_REGISTRY_H */
