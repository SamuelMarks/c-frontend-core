/**
 * @file room_db.h
 * @brief Room-inspired database lifecycle builder, nested savepoint
 * transactions, versioned schema migrations, destructive fallback, and portable
 * file snapshot export/import over c-orm and c-fs.
 */

#ifndef CFC_ROOM_DB_H
#define CFC_ROOM_DB_H

/* clang-format off */
#include <stddef.h>
#include "c_orm_db.h"
#include "c_orm_meta.h"
#include "c_orm_migrations.h"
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
 * @brief Scoped transaction body callback executed by
 * cfc_room_db_run_in_transaction.
 * @param db Active Room database handle inside the transaction scope.
 * @param userdata Opaque caller context pointer.
 * @return CFC_OK to commit the scope, or any non-zero cfc_error_e to trigger an
 * automatic rollback.
 */
typedef CFC_NO_DISCARD_FN_PTR cfc_error_e (*cfc_room_tx_fn)(cfc_room_db_t *db,
                                                            void *userdata);

/**
 * @brief Configuration options for opening or wrapping a Room database.
 */
typedef struct cfc_room_config {
  /** @brief SQLite database file path or ":memory:" (required for open). */
  const char *db_path;
  /** @brief Target application schema version (0 disables version checks). */
  uint32_t schema_version;
  /** @brief Optional in-memory array of c-orm migrations to apply. */
  const c_orm_migration_t *migrations;
  /** @brief Number of entries in migrations[]. */
  size_t migration_count;
  /** @brief Optional directory path loaded via c_orm_migration_load_dir. */
  const char *migrations_dir;
  /** @brief Optional target schema DDL executed on bootstrap or destructive
   * reset. */
  const char *target_schema_ddl;
  /** @brief Optional array of registered entity table metadata pointers. */
  const c_orm_table_meta_t *const *registered_tables;
  /** @brief Number of entries in registered_tables[]. */
  size_t registered_table_count;
  /** @brief Drop user tables and recreate schema on unmigratable version gap.
   */
  cfc_bool_e fallback_to_destructive_migration;
  /** @brief Execute PRAGMA journal_mode = WAL on open when CFC_TRUE. */
  cfc_bool_e enable_wal;
  /** @brief Execute PRAGMA foreign_keys = ON on open when CFC_TRUE. */
  cfc_bool_e enable_foreign_keys;
  /** @brief Mutex synchronization mode for DB & InvalidationTracker. */
  cfc_sync_mode_e sync_mode;
  /** @brief Optional signal graph for table & DAO signals (NULL = default). */
  cfc_signal_graph_t *signal_graph;
  /** @brief Optional custom allocator vtable (NULL = default allocator). */
  const cfc_allocator_t *allocator;
  /** @brief Optional UI thread dispatcher for reactive invalidation marshaling.
   */
  cfc_ui_dispatcher_t ui_dispatcher;
} cfc_room_config_t;

/**
 * @brief Opens and initializes a SQLite-backed Room database from config.
 * @param config Non-NULL database configuration (config->db_path must be
 * non-NULL and non-empty).
 * @param out_db Non-NULL output pointer receiving the opened database handle.
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_NOMEM, CFC_ERR_CONFLICT on
 * unmigratable version mismatch without destructive fallback, or CFC_ERR_DB.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_db_open(const cfc_room_config_t *config, cfc_room_db_t **out_db);

/**
 * @brief Convenience 1-line SQLite opener matching cmn_room_db_create.
 * @param db_path Non-NULL, non-empty SQLite file path or ":memory:".
 * @param out_db Non-NULL output pointer receiving the opened database handle.
 * @return CFC_OK on success, or error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_db_open_sqlite(const char *db_path, cfc_room_db_t **out_db);

/**
 * @brief Wraps an existing c_orm_db_t connection (e.g. PostgreSQL, MySQL, or
 * mock driver vtable) inside a Room database lifecycle handle.
 * @param existing_orm_db Non-NULL connected c_orm_db_t handle with non-NULL
 * vtable.
 * @param config Optional configuration (may be NULL for default zero-config).
 * @param out_db Non-NULL output pointer receiving the wrapped Room handle.
 * @return CFC_OK on success, or error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_db_wrap_orm(c_orm_db_t *existing_orm_db,
                     const cfc_room_config_t *config, cfc_room_db_t **out_db);

/**
 * @brief Closes a Room database, detaching DAOs, destroying table signals and
 * invalidation observers, disconnecting the underlying c_orm_db_t, and setting
 * *db = NULL.
 * @param db Non-NULL address of a Room database pointer (*db may be NULL).
 * @return CFC_OK on success, or percolated teardown error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_db_close(cfc_room_db_t **db);

/**
 * @brief Retrieves the underlying c_orm_db_t handle managed by db.
 * @param db Non-NULL Room database handle.
 * @param out_orm_db Non-NULL output pointer receiving borrowed c_orm_db_t *.
 * @return CFC_OK on success, or CFC_ERR_INVAL if db or out_orm_db is NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_db_get_orm(const cfc_room_db_t *db, c_orm_db_t **out_orm_db);

/**
 * @brief Queries the persisted Room schema version from _cfc_room_master.
 * @param db Non-NULL Room database handle.
 * @param out_version Non-NULL output pointer receiving schema version (0 if
 * unversioned).
 * @return CFC_OK on success, CFC_ERR_INVAL, or CFC_ERR_DB.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_db_get_schema_version(cfc_room_db_t *db, uint32_t *out_version);

/**
 * @brief Queries the current nested transaction depth (0 when outside any tx).
 * @param db Non-NULL Room database handle.
 * @param out_depth Non-NULL output pointer receiving active transaction depth.
 * @return CFC_OK on success, or CFC_ERR_INVAL if db or out_depth is NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_db_get_tx_depth(const cfc_room_db_t *db, size_t *out_depth);

/**
 * @brief Executes a raw non-query SQL statement (DDL/DML) on the database.
 * @param db Non-NULL Room database handle.
 * @param sql Non-NULL NUL-terminated SQL statement string.
 * @return CFC_OK on success, CFC_ERR_INVAL, or mapped c-orm error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_db_execute(cfc_room_db_t *db,
                                                          const char *sql);

/**
 * @brief Begins an outer transaction (depth 0 -> 1) or creates a nested SQL
 * savepoint (depth N -> N + 1), deferring InvalidationTracker notifications.
 * @param db Non-NULL Room database handle.
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_NOMEM, or CFC_ERR_DB.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_db_begin_transaction(cfc_room_db_t *db);

/**
 * @brief Releases an inner savepoint (merging dirty table bits into parent
 * scope) or commits the outermost transaction and flushes InvalidationTracker
 * notifications once.
 * @param db Non-NULL Room database handle.
 * @return CFC_OK on success, CFC_ERR_EMPTY_STACK if no transaction is active,
 * or percolated commit/observer error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_db_commit_transaction(cfc_room_db_t *db);

/**
 * @brief Rolls back the innermost active savepoint or outer transaction and
 * discards all dirty invalidation bits recorded within that rolled-back scope.
 * @param db Non-NULL Room database handle.
 * @return CFC_OK on success, CFC_ERR_EMPTY_STACK if no transaction is active,
 * or mapped c-orm error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_db_rollback_transaction(cfc_room_db_t *db);

/**
 * @brief Executes tx_callback_fn inside a transaction/savepoint scope,
 * committing on CFC_OK and rolling back automatically on any error.
 * @param db Non-NULL Room database handle.
 * @param tx_callback_fn Non-NULL transaction body callback.
 * @param userdata Opaque user pointer forwarded to tx_callback_fn.
 * @return CFC_OK on commit, or percolated error from begin/callback/commit.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_db_run_in_transaction(
    cfc_room_db_t *db, cfc_room_tx_fn tx_callback_fn, void *userdata);

/**
 * @brief Exports a consistent snapshot of db (including ":memory:" databases on
 * WASM/Desktop) to dest_path using c-fs path preparation and SQLite VACUUM
 * INTO.
 * @param db Non-NULL Room database handle (must not have an active
 * transaction).
 * @param dest_path Non-NULL, non-empty destination filesystem path.
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_CONFLICT if a transaction
 * is active, CFC_ERR_IO, or CFC_ERR_DB.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_db_export_file(cfc_room_db_t *db, const char *dest_path);

/**
 * @brief Imports schema and table data from a snapshot file at src_path into db
 * (supporting ":memory:" restoration from WASM IDBFS/OPFS or local disk) and
 * invalidates all tracked tables.
 * @param db Non-NULL Room database handle (must not have an active
 * transaction).
 * @param src_path Non-NULL, non-empty source snapshot file path.
 * @return CFC_OK on success, CFC_ERR_NOT_FOUND if src_path does not exist,
 * CFC_ERR_CONFLICT if a transaction is active, or percolated DB/IO error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_db_import_file(cfc_room_db_t *db, const char *src_path);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_ROOM_DB_H */
