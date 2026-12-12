/**
 * @file cfc.h
 * @brief Top-level umbrella public header for c-frontend-core (cfc).
 */

#ifndef CFC_H
#define CFC_H

/* clang-format off */
#include "cfc/export.h"
#include "cfc/types.h"
#include "cfc/error.h"
#include "cfc/memory.h"
#include "cfc/arena.h"
#include "cfc/string_safe.h"
#include "cfc/sync.h"
#ifndef CFC_NO_SIGNALS
#include "cfc/signals.h"
#include "cfc/state_registry.h"
#endif
#ifndef CFC_NO_ROUTER
#include "cfc/router.h"
#include "cfc/predictive_back.h"
#endif
#ifndef CFC_NO_ROOM
#include "cfc/room_db.h"
#include "cfc/room_invalidation.h"
#include "cfc/room_dao.h"
#include "cfc/room_sync.h"
#endif
#ifndef CFC_NO_DATA_SOURCE
#include "cfc/data_source.h"
#ifndef CFC_NO_ROOM
#include "cfc/room_paging.h"
#endif
#endif
#ifndef CFC_NO_FORMS
#include "cfc/cva.h"
#include "cfc/form_validators.h"
#include "cfc/form_control.h"
#include "cfc/form_group.h"
#include "cfc/form_array.h"
#include "cfc/form_wizard.h"
#endif
#ifndef CFC_NO_PREFERENCES
#include "cfc/preferences.h"
#endif
#ifndef CFC_NO_I18N
#include "cfc/i18n.h"
#endif
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/** @brief Major semantic version of c-frontend-core. */
#define CFC_VERSION_MAJOR 0
/** @brief Minor semantic version of c-frontend-core. */
#define CFC_VERSION_MINOR 1
/** @brief Patch semantic version of c-frontend-core. */
#define CFC_VERSION_PATCH 0

/**
 * @brief Retrieves the c-frontend-core semantic version string ("0.1.0").
 * @param out_version Non-NULL pointer receiving a static NUL-terminated string.
 * @return CFC_OK on success, or CFC_ERR_INVAL if out_version is NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_version_string(const char **out_version);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_H */
