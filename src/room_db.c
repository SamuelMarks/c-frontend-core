/**
 * @file room_db.c
 * @brief Room database lifecycle builder, nested savepoint transactions,
 * versioned schema migrations with destructive fallback, and portable file
 * snapshot export/import.
 */

/* clang-format off */
#include <string.h>
#include "c_orm_api.h"
#include "c_orm_sqlite.h"
#include "cfs/cfs.h"
#include "cfc/string_safe.h"
#include "room_internal.h"
/* clang-format on */

/**
 * @brief Captured schema object entry used while dropping/cloning SQLite
 * objects during snapshot import.
 */
typedef struct cfc_room_schema_item {
  /** @brief Object type ("table", "index", "view", "trigger"). */
  char *type;
  /** @brief Object name. */
  char *name;
  /** @brief Optional CREATE DDL statement (NULL when only dropping). */
  char *sql;
} cfc_room_schema_item_t;

CFC_NO_DISCARD cfc_error_e cfc_room_err_acc_destroy(cfc_error_e next_err,
                                                    cfc_error_e prev_err) {
  return (prev_err != CFC_OK) ? prev_err : next_err;
}

CFC_NO_DISCARD cfc_error_e cfc_room_free_acc_destroy(
    const cfc_allocator_t *alloc, void **ptr, cfc_error_e prev_err) {
  void *raw;
  raw = *ptr;
  *ptr = NULL;
  return cfc_room_err_acc_destroy(cfc_alloc_free_ptr(alloc, raw), prev_err);
}

CFC_NO_DISCARD cfc_error_e cfc_room_mutex_unlock_destroy(cfc_mutex_t *mutex,
                                                         cfc_error_e prev_err) {
  return cfc_room_err_acc_destroy(cfc_mutex_unlock(mutex), prev_err);
}

CFC_NO_DISCARD cfc_error_e cfc_room_stmt_fin_acc_destroy(c_orm_db_t *orm_db,
                                                         c_orm_query_t *query,
                                                         cfc_error_e prev_err) {
  if (query == NULL) {
    return prev_err;
  }
  return cfc_room_orm_acc_destroy(orm_db->vtable->finalize(query), prev_err);
}

CFC_NO_DISCARD cfc_error_e cfc_room_orm_err_ex(c_orm_error_t orm_err,
                                               cfc_error_e *scratch) {
  cfc_error_e rc;
  rc = cfc_error_from_orm((int)orm_err, scratch);
  if (rc != CFC_OK) {
    return rc;
  }
  return *scratch;
}

CFC_NO_DISCARD cfc_error_e cfc_room_cfs_err_ex(int cfs_err,
                                               cfc_error_e *scratch) {
  cfc_error_e rc;
  rc = cfc_error_from_cfs(cfs_err, scratch);
  if (rc != CFC_OK) {
    return rc;
  }
  return *scratch;
}

CFC_NO_DISCARD cfc_error_e cfc_room_orm_acc_destroy(c_orm_error_t orm_err,
                                                    cfc_error_e prev_err) {
  cfc_error_e tmp;
  return cfc_room_err_acc_destroy(cfc_room_orm_err_ex(orm_err, &tmp), prev_err);
}

CFC_NO_DISCARD cfc_error_e cfc_room_cfs_acc_destroy(int cfs_err,
                                                    cfc_error_e prev_err) {
  cfc_error_e tmp;
  return cfc_room_err_acc_destroy(cfc_room_cfs_err_ex(cfs_err, &tmp), prev_err);
}

CFC_NO_DISCARD cfc_error_e cfc_room_concat2_destroy(const char *a,
                                                    const char *b, char *dst,
                                                    size_t dst_cap,
                                                    cfc_error_e prev_err) {
  cfc_error_e rc;

  rc = cfc_strcpy_s(dst, dst_cap, a);
  if (rc != CFC_OK) {
    return cfc_room_err_acc_destroy(rc, prev_err);
  }
  rc = cfc_strcat_s(dst, dst_cap, b);
  if (rc != CFC_OK) {
    return cfc_room_err_acc_destroy(rc, prev_err);
  }
  return prev_err;
}

CFC_NO_DISCARD cfc_error_e
cfc_room_fmt_u64_prefix_destroy(const char *prefix, uint64_t val, char *dst,
                                size_t dst_cap, cfc_error_e prev_err) {
  char rev[24];
  char digits[24];
  size_t rlen;
  size_t dpos;

  rlen = 0u;
  do {
    rev[rlen] = (char)('0' + (int)(val % (uint64_t)10u));
    val /= (uint64_t)10u;
    rlen += 1u;
  } while (val > (uint64_t)0u);

  dpos = 0u;
  while (rlen > 0u) {
    rlen -= 1u;
    digits[dpos] = rev[rlen];
    dpos += 1u;
  }
  digits[dpos] = '\0';

  return cfc_room_concat2_destroy(prefix, digits, dst, dst_cap, prev_err);
}

CFC_NO_DISCARD cfc_error_e cfc_room_quote_ident(const char *ident,
                                                char *out_buf, size_t buf_cap) {
  size_t pos;
  size_t i;

  if (buf_cap < 3u) {
    return CFC_ERR_OVERFLOW;
  }
  pos = 0u;
  out_buf[pos++] = '"';
  for (i = 0u; ident[i] != '\0'; ++i) {
    if (ident[i] == '"') {
      if (pos + 3u >= buf_cap) {
        out_buf[0] = '\0';
        return CFC_ERR_OVERFLOW;
      }
      out_buf[pos++] = '"';
      out_buf[pos++] = '"';
    } else {
      if (pos + 2u >= buf_cap) {
        out_buf[0] = '\0';
        return CFC_ERR_OVERFLOW;
      }
      out_buf[pos++] = ident[i];
    }
  }
  out_buf[pos++] = '"';
  out_buf[pos] = '\0';
  return CFC_OK;
}

/**
 * @brief Initializes a c-fs cfs_path from a UTF-8 C string across ANSI and
 * Windows UNICODE builds.
 * @param utf8_path Non-NULL UTF-8 filesystem path.
 * @param out_path Non-NULL uninitialized cfs_path to populate.
 * @return CFC_OK on success, or mapped error code.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_cfs_init_utf8(const char *utf8_path,
                                                         cfs_path *out_path) {
  cfs_errc cfs_rc;
#if defined(CFS_OS_WINDOWS) && defined(CFS_UNICODE)
  cfs_size_t req;
  void *raw_w;
  wchar_t *wbuf;
  cfc_error_e rc;

  cfs_path_init(out_path);
  raw_w = NULL;
  req = 0u;
  cfs_rc = cfs_utf8_to_utf16(utf8_path, NULL, 0u, &req);
  if (cfs_rc != cfs_errc_success) {
    rc = cfc_room_cfs_acc_destroy((int)cfs_rc, CFC_OK);
    goto cleanup;
  }
  rc = cfc_malloc(req * sizeof(wchar_t), &raw_w);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  wbuf = (wchar_t *)raw_w;
  cfs_rc = cfs_utf8_to_utf16(utf8_path, wbuf, req, NULL);
  if (cfs_rc != cfs_errc_success) {
    rc = cfc_room_cfs_acc_destroy((int)cfs_rc, CFC_OK);
    goto cleanup;
  }
  cfs_rc = cfs_path_init_str(out_path, wbuf);
  if (cfs_rc != cfs_errc_success) {
    rc = cfc_room_cfs_acc_destroy((int)cfs_rc, CFC_OK);
    goto cleanup;
  }
  return cfc_room_free_acc_destroy(NULL, &raw_w, CFC_OK);

cleanup:
  cfs_path_destroy(out_path);
  return cfc_room_free_acc_destroy(NULL, &raw_w, rc);
#else
  char *dup_path;
  cfc_error_e rc;
  cfc_error_e tmp;

  cfs_path_init(out_path);
  dup_path = NULL;
  rc = cfc_strdup(NULL, utf8_path, &dup_path);
  if (rc != CFC_OK) {
    return rc;
  }
  out_path->str = dup_path;
  out_path->length = strlen(dup_path);
  out_path->capacity = 0u;
  cfs_rc = cfs_errc_success;
  return cfc_room_cfs_err_ex((int)cfs_rc, &tmp);
#endif
}

/**
 * @brief Releases a cfs_path initialized by cfc_room_cfs_init_utf8.
 * @param out_path Initialized cfs_path.
 * @param prev_err Accumulated error code.
 * @return Earliest error encountered, or CFC_OK.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_cfs_destroy_utf8_destroy(cfs_path *out_path, cfc_error_e prev_err) {
#if defined(CFS_OS_WINDOWS) && defined(CFS_UNICODE)
  cfs_path_destroy(out_path);
  return prev_err;
#else
  void *raw;
  raw = (void *)out_path->str;
  out_path->str = NULL;
  out_path->length = 0u;
  out_path->capacity = 0u;
  return cfc_room_free_acc_destroy(NULL, &raw, prev_err);
#endif
}

/**
 * @brief Extracts a leading or embedded unsigned integer version from a
 * migration version label (e.g. "002", "v2", "2_add_posts" -> 2).
 * @param ver_str NUL-terminated migration version string.
 * @param out_ver Non-NULL output receiving parsed integer version (0 if none).
 * @param prev_err Previously accumulated error.
 * @return `prev_err` unchanged.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_migration_version_num_destroy(
    const char *ver_str, uint32_t *out_ver, cfc_error_e prev_err) {
  uint32_t acc;
  size_t i;
  int found;

  acc = 0u;
  found = 0;
  for (i = 0u; ver_str[i] != '\0'; ++i) {
    if (ver_str[i] >= '0' && ver_str[i] <= '9') {
      acc = (acc * 10u) + (uint32_t)(ver_str[i] - '0');
      found = 1;
    } else if (found != 0) {
      break;
    }
  }
  *out_ver = acc;
  return prev_err;
}

/**
 * @brief Ensures _cfc_room_master exists and reads stored schema_version (0 if
 * empty).
 * @param orm_db Non-NULL c_orm_db_t connection.
 * @param out_ver Non-NULL output pointer receiving stored version.
 * @return CFC_OK on success, or mapped c-orm error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_read_master_version(c_orm_db_t *orm_db, uint32_t *out_ver) {
  c_orm_error_t orm_rc;
  c_orm_query_t *q;
  int has_row;
  int32_t val;
  cfc_error_e tmp;

  *out_ver = 0u;
  orm_rc = c_orm_execute_raw(
      orm_db, "CREATE TABLE IF NOT EXISTS _cfc_room_master ("
              "id INTEGER PRIMARY KEY, schema_version INTEGER NOT NULL)");
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }

  q = NULL;
  orm_rc = orm_db->vtable->prepare(
      orm_db, "SELECT schema_version FROM _cfc_room_master WHERE id = 1", &q);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  has_row = 0;
  orm_rc = orm_db->vtable->step(q, &has_row);
  if (orm_rc != C_ORM_OK) {
    goto cleanup;
  }
  if (has_row != 0) {
    val = 0;
    orm_rc = orm_db->vtable->get_int32(q, 0, &val);
    if (orm_rc != C_ORM_OK) {
      goto cleanup;
    }
    if (val > 0) {
      *out_ver = (uint32_t)val;
    }
  }
  orm_rc = C_ORM_OK;

cleanup:
  return cfc_room_stmt_fin_acc_destroy(
      orm_db, q,
      (orm_rc == C_ORM_OK) ? CFC_OK : cfc_room_orm_acc_destroy(orm_rc, CFC_OK));
}

/**
 * @brief Persists target schema_version into _cfc_room_master.
 * @param orm_db Non-NULL c_orm_db_t connection.
 * @param schema_version Target non-zero schema version.
 * @return CFC_OK on success, or mapped error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_write_master_version(c_orm_db_t *orm_db, uint32_t schema_version) {
  c_orm_error_t orm_rc;
  cfc_error_e rc;
  cfc_error_e tmp;
  char prefix_num[96];
  char sql[128];

  orm_rc =
      c_orm_execute_raw(orm_db, "DELETE FROM _cfc_room_master WHERE id = 1");
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  rc = cfc_room_fmt_u64_prefix_destroy(
      "INSERT INTO _cfc_room_master (id, schema_version) VALUES (1, ",
      (uint64_t)schema_version, prefix_num, sizeof(prefix_num), CFC_OK);
  rc = cfc_room_concat2_destroy(prefix_num, ")", sql, sizeof(sql), rc);
  orm_rc = c_orm_execute_raw(orm_db, sql);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_acc_destroy(orm_rc, rc);
  }
  return rc;
}

/**
 * @brief Drops registered user tables and _c_orm_migrations, then rebuilds
 * target schema via target_schema_ddl or migrations.
 * @param db Non-NULL Room database handle.
 * @param config Non-NULL Room configuration.
 * @param migs Optional migrations array.
 * @param mig_count Number of entries in migs[].
 * @return CFC_OK on success, or percolated error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_destructive_reset(cfc_room_db_t *db, const cfc_room_config_t *config,
                           const c_orm_migration_t *migs, size_t mig_count) {
  cfc_error_e rc;
  size_t i;
  char quoted[256];
  char drop_sql[320];

  if (db->enable_foreign_keys == CFC_TRUE) {
    rc = cfc_room_orm_acc_destroy(
        c_orm_execute_raw(db->orm_db, "PRAGMA foreign_keys = OFF"), CFC_OK);
    if (rc != CFC_OK) {
      return rc;
    }
  }

  for (i = 0u; i < config->registered_table_count; ++i) {
    rc = cfc_room_quote_ident(config->registered_tables[i]->name, quoted,
                              sizeof(quoted));
    if (rc != CFC_OK) {
      goto cleanup;
    }
    rc = cfc_room_concat2_destroy("DROP TABLE IF EXISTS ", quoted, drop_sql,
                                  sizeof(drop_sql), rc);
    rc = cfc_room_orm_acc_destroy(c_orm_execute_raw(db->orm_db, drop_sql), rc);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }

  rc = cfc_room_orm_acc_destroy(
      c_orm_execute_raw(db->orm_db, "DROP TABLE IF EXISTS _c_orm_migrations"),
      CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  if (config->target_schema_ddl != NULL) {
    rc = cfc_room_orm_acc_destroy(
        c_orm_execute_raw(db->orm_db, config->target_schema_ddl), CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  } else if (mig_count > 0u) {
    rc = cfc_room_orm_acc_destroy(c_orm_migration_init_table(db->orm_db),
                                  CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    rc = cfc_room_orm_acc_destroy(
        c_orm_migrate_all(db->orm_db, migs, mig_count, NULL), CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }
  rc = CFC_OK;

cleanup:
  if (db->enable_foreign_keys == CFC_TRUE) {
    return cfc_room_orm_acc_destroy(
        c_orm_execute_raw(db->orm_db, "PRAGMA foreign_keys = ON"), rc);
  }
  return rc;
}

/**
 * @brief Frees a directory-loaded migration array while preserving prev_err.
 * @param migs Migration array allocated by c_orm_migration_load_dir (or NULL).
 * @param count Number of loaded migrations.
 * @param prev_err Previously accumulated error.
 * @return prev_err if non-OK, otherwise mapped free result.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_mig_dir_cleanup_destroy(
    c_orm_migration_t *migs, size_t count, cfc_error_e prev_err) {
  if (migs == NULL) {
    return prev_err;
  }
  return cfc_room_orm_acc_destroy(c_orm_migration_free_array(migs, count),
                                  prev_err);
}

/**
 * @brief Executes `c_orm_migrate_all`, requesting destructive reset when
 * `fallback_to_destructive_migration == CFC_TRUE` and percolating the mapped
 * error otherwise.
 * @param db Non-NULL Room database handle.
 * @param config Non-NULL Room configuration.
 * @param migs Non-NULL migration array.
 * @param mig_count Number of entries in `migs` (`>= 1`).
 * @param out_needs_destructive Non-NULL output set to `CFC_TRUE` if migration
 * failed and destructive fallback is enabled.
 * @return `CFC_OK` on migration success or destructive-fallback handoff, or
 * mapped `c-orm` error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_try_migrate_all(cfc_room_db_t *db, const cfc_room_config_t *config,
                         const c_orm_migration_t *migs, size_t mig_count,
                         cfc_bool_e *out_needs_destructive) {
  c_orm_error_t orm_rc;
  cfc_error_e tmp;

  orm_rc = c_orm_migrate_all(db->orm_db, migs, mig_count, NULL);
  if (orm_rc != C_ORM_OK) {
    if (config->fallback_to_destructive_migration == CFC_TRUE) {
      *out_needs_destructive = CFC_TRUE;
      return CFC_OK;
    }
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  return CFC_OK;
}

/**
 * @brief Runs configured PRAGMAs, registers tables, applies c-orm migrations
 * or destructive fallback, and updates _cfc_room_master.
 * @param db Non-NULL Room database handle.
 * @param config Optional Room configuration (may be NULL).
 * @return CFC_OK on success, or percolated error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_configure_and_migrate(
    cfc_room_db_t *db, const cfc_room_config_t *config) {
  c_orm_error_t orm_rc;
  cfc_error_e rc;
  cfc_error_e tmp;
  size_t i;
  const c_orm_migration_t *migs;
  c_orm_migration_t *dir_migs;
  size_t mig_count;
  uint32_t db_version;
  uint32_t max_mig_ver;
  uint32_t parsed_ver;
  cfc_bool_e needs_destructive;

  if (config == NULL) {
    return CFC_OK;
  }

  if (config->enable_wal == CFC_TRUE) {
    orm_rc = c_orm_execute_raw(db->orm_db, "PRAGMA journal_mode = WAL");
    if (orm_rc != C_ORM_OK) {
      return cfc_room_orm_err_ex(orm_rc, &tmp);
    }
  }
  if (config->enable_foreign_keys == CFC_TRUE) {
    orm_rc = c_orm_execute_raw(db->orm_db, "PRAGMA foreign_keys = ON");
    if (orm_rc != C_ORM_OK) {
      return cfc_room_orm_err_ex(orm_rc, &tmp);
    }
  }

  for (i = 0u; i < config->registered_table_count; ++i) {
    rc = cfc_room_invalidation_register_meta(db, config->registered_tables[i],
                                             NULL);
    if (rc != CFC_OK) {
      return rc;
    }
  }

  if (config->schema_version == 0u && config->migration_count == 0u &&
      config->migrations_dir == NULL && config->target_schema_ddl == NULL) {
    return CFC_OK;
  }

  migs = config->migrations;
  dir_migs = NULL;
  mig_count = config->migration_count;
  if (mig_count == 0u && config->migrations_dir != NULL) {
    orm_rc =
        c_orm_migration_load_dir(config->migrations_dir, &dir_migs, &mig_count);
    if (orm_rc != C_ORM_OK) {
      return cfc_room_orm_err_ex(orm_rc, &tmp);
    }
    migs = dir_migs;
  }

  rc = CFC_OK;
  db_version = 0u;
  if (config->schema_version > 0u) {
    rc = cfc_room_read_master_version(db->orm_db, &db_version);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }

  needs_destructive = CFC_FALSE;
  if (config->schema_version > 0u && db_version > config->schema_version) {
    needs_destructive = CFC_TRUE;
  } else if (config->schema_version > 0u && db_version > 0u &&
             db_version < config->schema_version && mig_count == 0u) {
    needs_destructive = CFC_TRUE;
  } else if (mig_count > 0u) {
    rc = cfc_room_orm_acc_destroy(c_orm_migration_init_table(db->orm_db),
                                  CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    rc = cfc_room_try_migrate_all(db, config, migs, mig_count,
                                  &needs_destructive);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    if (needs_destructive == CFC_FALSE && config->schema_version > 0u &&
        db_version > 0u && db_version < config->schema_version) {
      max_mig_ver = 0u;
      for (i = 0u; i < mig_count; ++i) {
        parsed_ver = 0u;
        rc = cfc_room_migration_version_num_destroy(migs[i].version,
                                                    &parsed_ver, rc);
        if (parsed_ver > max_mig_ver) {
          max_mig_ver = parsed_ver;
        }
      }
      if (max_mig_ver < config->schema_version) {
        needs_destructive = CFC_TRUE;
      }
    }
  } else if (db_version == 0u && config->target_schema_ddl != NULL) {
    rc = cfc_room_orm_acc_destroy(
        c_orm_execute_raw(db->orm_db, config->target_schema_ddl), CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }

  if (needs_destructive == CFC_TRUE) {
    if (config->fallback_to_destructive_migration != CFC_TRUE) {
      rc = CFC_ERR_CONFLICT;
      goto cleanup;
    }
    rc = cfc_room_destructive_reset(db, config, migs, mig_count);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }

  if (config->schema_version > 0u && db_version != config->schema_version) {
    rc = cfc_room_write_master_version(db->orm_db, config->schema_version);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }

cleanup:
  return cfc_room_mig_dir_cleanup_destroy(dir_migs, mig_count, rc);
}

/**
 * @brief Validates optional Room configuration parameters prior to DB creation.
 * @param config Optional Room configuration (may be NULL for wrap_orm).
 * @return CFC_OK if valid, or CFC_ERR_INVAL.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_validate_config(const cfc_room_config_t *config) {
  size_t i;

  if (config == NULL) {
    return CFC_OK;
  }
  if (config->sync_mode != CFC_SYNC_SINGLE_THREADED &&
      config->sync_mode != CFC_SYNC_MULTI_THREADED) {
    return CFC_ERR_INVAL;
  }
  if (config->allocator != NULL) {
    if (config->allocator->malloc_fn == NULL ||
        config->allocator->realloc_fn == NULL ||
        config->allocator->free_fn == NULL) {
      return CFC_ERR_INVAL;
    }
  }
  if (config->migration_count > 0u && config->migrations == NULL) {
    return CFC_ERR_INVAL;
  }
  if (config->migrations_dir != NULL && config->migrations_dir[0] == '\0') {
    return CFC_ERR_INVAL;
  }
  if (config->registered_table_count > 0u) {
    if (config->registered_tables == NULL) {
      return CFC_ERR_INVAL;
    }
    for (i = 0u; i < config->registered_table_count; ++i) {
      if (config->registered_tables[i] == NULL ||
          config->registered_tables[i]->name == NULL ||
          config->registered_tables[i]->name[0] == '\0') {
        return CFC_ERR_INVAL;
      }
    }
  }
  return CFC_OK;
}

/**
 * @brief Disconnects orm_db if vtable->disconnect is non-NULL and preserves
 * prev_err.
 * @param orm_db Non-NULL c_orm_db_t connection.
 * @param prev_err Previously accumulated teardown error.
 * @return prev_err if non-OK, otherwise mapped disconnect result.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_orm_disconnect_destroy(c_orm_db_t *orm_db, cfc_error_e prev_err) {
  if (orm_db->vtable->disconnect == NULL) {
    return prev_err;
  }
  return cfc_room_orm_acc_destroy(orm_db->vtable->disconnect(orm_db), prev_err);
}

/**
 * @brief Allocates and initializes a cfc_room_db_t around an active c_orm_db_t.
 * @param orm_db Non-NULL connected c_orm_db_t handle.
 * @param disconnect_on_fail Disconnect orm_db if initialization fails.
 * @param config Optional validated Room configuration.
 * @param out_db Non-NULL output pointer receiving created Room DB handle.
 * @return CFC_OK on success, or percolated error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_db_build(c_orm_db_t *orm_db, cfc_bool_e disconnect_on_fail,
                  const cfc_room_config_t *config, cfc_room_db_t **out_db) {
  const cfc_allocator_t *alloc;
  cfc_sync_mode_e sync_mode;
  void *raw;
  cfc_room_db_t *db;
  cfc_error_e rc;

  alloc = (config != NULL) ? config->allocator : NULL;
  sync_mode = (config != NULL) ? config->sync_mode : CFC_SYNC_SINGLE_THREADED;
  raw = NULL;
  db = NULL;

  rc = cfc_alloc_calloc(alloc, 1u, sizeof(cfc_room_db_t), &raw);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  db = (cfc_room_db_t *)raw;
  db->orm_db = orm_db;
  db->sync_mode = sync_mode;
  if (alloc != NULL) {
    db->custom_alloc = *alloc;
    db->alloc = &db->custom_alloc;
  }
  if (config != NULL) {
    db->ui_dispatcher = config->ui_dispatcher;
    db->signal_graph = config->signal_graph;
    db->enable_foreign_keys = config->enable_foreign_keys;
  }

  db->invalidation.db = db;
  db->invalidation.next_sub_id = (uint64_t)1u;

  rc = cfc_mutex_create(sync_mode, db->alloc, &db->mutex);
  if (rc != CFC_OK) {
    db = NULL;
    goto cleanup;
  }

  rc = cfc_room_configure_and_migrate(db, config);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  *out_db = db;
  return CFC_OK;

cleanup:
  if (db != NULL) {
    if (disconnect_on_fail == CFC_FALSE) {
      db->orm_db = NULL;
    }
    return cfc_room_err_acc_destroy(cfc_room_db_close(&db), rc);
  }
  if (disconnect_on_fail == CFC_TRUE) {
    rc = cfc_room_orm_disconnect_destroy(orm_db, rc);
  }
  return cfc_room_free_acc_destroy(alloc, &raw, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_room_db_open(const cfc_room_config_t *config,
                                            cfc_room_db_t **out_db) {
  cfc_error_e rc;
  c_orm_error_t orm_rc;
  c_orm_db_t *orm_db;
  cfc_error_e tmp;

  if (out_db == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_db = NULL;
  if (config == NULL || config->db_path == NULL || config->db_path[0] == '\0') {
    return CFC_ERR_INVAL;
  }
  rc = cfc_room_validate_config(config);
  if (rc != CFC_OK) {
    return rc;
  }

  orm_db = NULL;
  orm_rc = c_orm_sqlite_connect(config->db_path, &orm_db);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }

  return cfc_room_db_build(orm_db, CFC_TRUE, config, out_db);
}

CFC_NO_DISCARD cfc_error_e cfc_room_db_open_sqlite(const char *db_path,
                                                   cfc_room_db_t **out_db) {
  cfc_room_config_t cfg;
  memset(&cfg, 0, sizeof(cfg));
  cfg.db_path = db_path;
  return cfc_room_db_open(&cfg, out_db);
}

CFC_NO_DISCARD cfc_error_e cfc_room_db_wrap_orm(c_orm_db_t *existing_orm_db,
                                                const cfc_room_config_t *config,
                                                cfc_room_db_t **out_db) {
  cfc_error_e rc;

  if (out_db == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_db = NULL;
  if (existing_orm_db == NULL || existing_orm_db->vtable == NULL) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_room_validate_config(config);
  if (rc != CFC_OK) {
    return rc;
  }

  return cfc_room_db_build(existing_orm_db, CFC_FALSE, config, out_db);
}

CFC_NO_DISCARD cfc_error_e cfc_room_db_close(cfc_room_db_t **db) {
  cfc_room_db_t *inst;
  cfc_allocator_t alloc_copy;
  const cfc_allocator_t *alloc;
  cfc_room_dao_t *dao;
  cfc_room_dao_t *next_dao;
  cfc_error_e err;
  cfc_error_e rc;
  void *self_raw;

  if (db == NULL) {
    return CFC_ERR_INVAL;
  }
  inst = *db;
  if (inst == NULL) {
    return CFC_OK;
  }

  if (inst->alloc != NULL) {
    alloc_copy = inst->custom_alloc;
    alloc = &alloc_copy;
  } else {
    alloc = NULL;
  }

  err = CFC_OK;
  dao = inst->dao_head;
  inst->dao_head = NULL;
  while (dao != NULL) {
    next_dao = dao->next;
    err = cfc_room_dao_detach_from_db_destroy(dao, err);
    dao = next_dao;
  }

  err = cfc_room_invalidation_cleanup_destroy(inst, err);

  if (inst->orm_db != NULL) {
    err = cfc_room_orm_disconnect_destroy(inst->orm_db, err);
    inst->orm_db = NULL;
  }

  rc = cfc_mutex_destroy(&inst->mutex);
  err = cfc_room_err_acc_destroy(rc, err);
  if (inst->mutex != NULL) {
    return err;
  }

  *db = NULL;
  self_raw = (void *)inst;
  return cfc_room_free_acc_destroy(alloc, &self_raw, err);
}

CFC_NO_DISCARD cfc_error_e cfc_room_db_get_orm(const cfc_room_db_t *db,
                                               c_orm_db_t **out_orm_db) {
  if (db == NULL || out_orm_db == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_orm_db = db->orm_db;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_room_db_get_schema_version(cfc_room_db_t *db, uint32_t *out_version) {
  if (db == NULL || out_version == NULL) {
    return CFC_ERR_INVAL;
  }
  return cfc_room_read_master_version(db->orm_db, out_version);
}

CFC_NO_DISCARD cfc_error_e cfc_room_db_get_tx_depth(const cfc_room_db_t *db,
                                                    size_t *out_depth) {
  if (db == NULL || out_depth == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_depth = db->tx_depth;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_db_execute(cfc_room_db_t *db,
                                               const char *sql) {
  c_orm_error_t orm_rc;
  cfc_error_e tmp;

  if (db == NULL || sql == NULL) {
    return CFC_ERR_INVAL;
  }
  orm_rc = c_orm_execute_raw(db->orm_db, sql);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  return CFC_OK;
}

/**
 * @brief Begins an outer transaction (`tx_depth == 0`) or creates an inner
 * savepoint (`tx_depth >= 1`).
 * @param orm_db Non-NULL c_orm_db_t handle.
 * @param tx_depth Current transaction nesting depth prior to increment.
 * @return CFC_OK on success, or mapped c-orm error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_orm_begin_depth(c_orm_db_t *orm_db,
                                                           size_t tx_depth) {
  cfc_error_e rc;
  cfc_error_e tmp;
  char sp_name[64];

  if (tx_depth == 0u) {
    return cfc_room_orm_err_ex(c_orm_transaction_begin(orm_db), &tmp);
  }
  rc = cfc_room_fmt_u64_prefix_destroy("cfc_sp_", (uint64_t)tx_depth, sp_name,
                                       sizeof(sp_name), CFC_OK);
  return cfc_room_orm_acc_destroy(c_orm_savepoint_create(orm_db, sp_name), rc);
}

/**
 * @brief Commits an outer transaction (`prev_depth == 1`) or releases an inner
 * savepoint (`prev_depth > 1`).
 * @param orm_db Non-NULL c_orm_db_t handle.
 * @param prev_depth Current transaction depth prior to decrement (>= 1).
 * @return CFC_OK on success, or mapped c-orm error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_orm_commit_depth(c_orm_db_t *orm_db,
                                                            size_t prev_depth) {
  cfc_error_e rc;
  cfc_error_e tmp;
  char sp_name[64];

  if (prev_depth == 1u) {
    return cfc_room_orm_err_ex(c_orm_transaction_commit(orm_db), &tmp);
  }
  rc = cfc_room_fmt_u64_prefix_destroy("cfc_sp_", (uint64_t)(prev_depth - 1u),
                                       sp_name, sizeof(sp_name), CFC_OK);
  return cfc_room_orm_acc_destroy(c_orm_savepoint_release(orm_db, sp_name), rc);
}

CFC_NO_DISCARD cfc_error_e cfc_room_db_begin_transaction(cfc_room_db_t *db) {
  cfc_error_e rc;

  if (db == NULL) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_mutex_lock(db->mutex);
  if (rc != CFC_OK) {
    return rc;
  }

  rc = cfc_room_invalidation_tx_push(db, db->tx_depth + 1u);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_room_orm_begin_depth(db->orm_db, db->tx_depth);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  db->tx_depth += 1u;

cleanup:
  return cfc_room_mutex_unlock_destroy(db->mutex, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_room_db_commit_transaction(cfc_room_db_t *db) {
  cfc_error_e rc;
  size_t prev_depth;
  void *dirty_copy;
  size_t dirty_words;

  if (db == NULL) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_mutex_lock(db->mutex);
  if (rc != CFC_OK) {
    return rc;
  }
  dirty_copy = NULL;
  dirty_words = 0u;
  if (db->tx_depth == 0u) {
    rc = CFC_ERR_EMPTY_STACK;
    goto cleanup;
  }

  prev_depth = db->tx_depth;
  rc = cfc_room_orm_commit_depth(db->orm_db, prev_depth);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  db->tx_depth = prev_depth - 1u;
  if (prev_depth > 1u) {
    rc = cfc_room_invalidation_tx_merge_locked_destroy(db, prev_depth);
    goto cleanup;
  }
  rc = cfc_room_invalidation_tx_take_locked_destroy(db, &dirty_copy,
                                                    &dirty_words);

cleanup:
  rc = cfc_room_mutex_unlock_destroy(db->mutex, rc);
  return cfc_room_invalidation_tx_flush_taken_destroy(db, &dirty_copy,
                                                      dirty_words, rc);
}

/**
 * @brief Executes SQLite `ROLLBACK` or `ROLLBACK TO SAVEPOINT` + `RELEASE` for
 * `prev_depth`.
 * @param orm_db Non-NULL `c_orm_db_t` connection.
 * @param prev_depth Current transaction depth (`>= 1`).
 * @return `CFC_OK` on success, or mapped `c-orm` error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_orm_rollback_depth(c_orm_db_t *orm_db, size_t prev_depth) {
  c_orm_error_t orm_rc;
  cfc_error_e rc;
  cfc_error_e tmp;
  char sp_name[64];

  if (prev_depth == 1u) {
    return cfc_room_orm_err_ex(c_orm_transaction_rollback(orm_db), &tmp);
  }
  rc = cfc_room_fmt_u64_prefix_destroy("cfc_sp_", (uint64_t)(prev_depth - 1u),
                                       sp_name, sizeof(sp_name), CFC_OK);
  orm_rc = c_orm_savepoint_rollback(orm_db, sp_name);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_acc_destroy(orm_rc, rc);
  }
  return cfc_room_orm_acc_destroy(c_orm_savepoint_release(orm_db, sp_name), rc);
}

CFC_NO_DISCARD cfc_error_e cfc_room_db_rollback_transaction(cfc_room_db_t *db) {
  cfc_error_e rc;
  size_t prev_depth;

  if (db == NULL) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_mutex_lock(db->mutex);
  if (rc != CFC_OK) {
    return rc;
  }
  if (db->tx_depth == 0u) {
    rc = CFC_ERR_EMPTY_STACK;
    goto cleanup;
  }

  prev_depth = db->tx_depth;
  rc = cfc_room_orm_rollback_depth(db->orm_db, prev_depth);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  db->tx_depth = prev_depth - 1u;
  rc = cfc_room_invalidation_tx_rollback_destroy(db, prev_depth);

cleanup:
  return cfc_room_mutex_unlock_destroy(db->mutex, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_room_tx_rollback_acc_destroy(
    cfc_room_db_t *db, size_t base_depth, cfc_error_e prev_err) {
  if (db->tx_depth > base_depth) {
    return cfc_room_err_acc_destroy(cfc_room_db_rollback_transaction(db),
                                    prev_err);
  }
  return prev_err;
}

CFC_NO_DISCARD cfc_error_e cfc_room_db_run_in_transaction(
    cfc_room_db_t *db, cfc_room_tx_fn tx_callback_fn, void *userdata) {
  size_t base_depth;
  cfc_error_e rc;

  if (db == NULL || tx_callback_fn == NULL) {
    return CFC_ERR_INVAL;
  }
  base_depth = db->tx_depth;
  rc = cfc_room_db_begin_transaction(db);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = tx_callback_fn(db, userdata);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_db_commit_transaction(db);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  return CFC_OK;

cleanup:
  return cfc_room_tx_rollback_acc_destroy(db, base_depth, rc);
}

/**
 * @brief Executes a single parameterized 1-string SQLite statement (`VACUUM
 * INTO ?` or `ATTACH DATABASE ? AS ...`).
 * @param orm_db Non-NULL c_orm_db_t handle.
 * @param sql SQL statement with 1 `?` parameter.
 * @param arg1 Non-NULL string bound to parameter 1.
 * @return CFC_OK on success, or mapped c-orm error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_exec_one_str_param(
    c_orm_db_t *orm_db, const char *sql, const char *arg1) {
  c_orm_query_t *q;
  c_orm_error_t orm_rc;
  int has_row;
  cfc_error_e tmp;

  q = NULL;
  orm_rc = orm_db->vtable->prepare(orm_db, sql, &q);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  orm_rc = orm_db->vtable->bind_string(q, 1, arg1);
  if (orm_rc != C_ORM_OK) {
    goto cleanup;
  }
  has_row = 0;
  orm_rc = orm_db->vtable->step(q, &has_row);
  if (orm_rc != C_ORM_OK) {
    goto cleanup;
  }
  orm_rc = C_ORM_OK;

cleanup:
  return cfc_room_stmt_fin_acc_destroy(
      orm_db, q,
      (orm_rc == C_ORM_OK) ? CFC_OK : cfc_room_orm_acc_destroy(orm_rc, CFC_OK));
}

/**
 * @brief Queries cfs_exists_path and accumulates any error into prev_err.
 * @param cpath Initialized c-fs path.
 * @param out_exists Output boolean flag.
 * @param prev_err Previously accumulated error.
 * @return prev_err if non-OK, otherwise mapped cfs_exists_path result.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_cfs_exists_destroy(
    const cfs_path *cpath, cfs_bool *out_exists, cfc_error_e prev_err) {
  cfs_error_code ec;
  *out_exists = cfs_false;
  memset(&ec, 0, sizeof(ec));
  return cfc_room_cfs_acc_destroy((int)cfs_exists_path(cpath, out_exists, &ec),
                                  prev_err);
}

/**
 * @brief Removes `cpath` via `cfs_remove` and maps any failure into `prev_err`.
 * @param cpath Non-NULL initialized `cfs_path`.
 * @param prev_err Previously accumulated error.
 * @return `prev_err` if non-OK, otherwise mapped `cfs_remove` result.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_cfs_remove_destroy(const cfs_path *cpath, cfc_error_e prev_err) {
  cfs_error_code ec;
  memset(&ec, 0, sizeof(ec));
  return cfc_room_cfs_acc_destroy((int)cfs_remove(cpath, &ec), prev_err);
}

CFC_NO_DISCARD cfc_error_e cfc_room_db_export_file(cfc_room_db_t *db,
                                                   const char *dest_path) {
  cfs_path cpath;
  cfs_bool exists;
  cfc_error_e rc;

  if (db == NULL || dest_path == NULL || dest_path[0] == '\0') {
    return CFC_ERR_INVAL;
  }
  if (db->tx_depth > 0u) {
    return CFC_ERR_CONFLICT;
  }

  rc = cfc_room_cfs_init_utf8(dest_path, &cpath);
  if (rc != CFC_OK) {
    return rc;
  }

  exists = cfs_false;
  rc = cfc_room_cfs_exists_destroy(&cpath, &exists, CFC_OK);
  if (exists != cfs_false) {
    rc = cfc_room_cfs_remove_destroy(&cpath, rc);
  }
  rc = cfc_room_cfs_destroy_utf8_destroy(&cpath, rc);
  if (rc != CFC_OK) {
    return rc;
  }

  return cfc_room_exec_one_str_param(db->orm_db, "VACUUM INTO ?", dest_path);
}

/**
 * @brief Releases an array of cfc_room_schema_item_t records.
 * @param alloc Optional allocator pointer.
 * @param items Pointer to heap array (may be NULL).
 * @param count Number of initialized entries in items[].
 * @param prev_err Accumulated error code.
 * @return Earliest error encountered, or CFC_OK.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_schema_items_cleanup_destroy(
    const cfc_allocator_t *alloc, cfc_room_schema_item_t *items, size_t count,
    cfc_error_e prev_err) {
  size_t i;
  void *raw;
  cfc_error_e err;

  err = prev_err;
  if (items == NULL) {
    return err;
  }
  for (i = 0u; i < count; ++i) {
    err = cfc_room_free_acc_destroy(alloc, (void **)&items[i].type, err);
    err = cfc_room_free_acc_destroy(alloc, (void **)&items[i].name, err);
    err = cfc_room_free_acc_destroy(alloc, (void **)&items[i].sql, err);
  }
  raw = (void *)items;
  return cfc_room_free_acc_destroy(alloc, &raw, err);
}

/**
 * @brief Queries `sqlite_master` schema items (`table` / `view` definitions)
 * into a heap-allocated array.
 * @param db Non-NULL Room database handle.
 * @param query_sql `SELECT` query returning `(type, name[, sql])`.
 * @param has_sql_col `CFC_TRUE` when column 2 (`sql`) is present and copied.
 * @param out_items Non-NULL output receiving allocated schema item array.
 * @param out_count Non-NULL output receiving item count.
 * @return `CFC_OK` on success, or percolated driver/allocation error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_collect_schema_items(
    cfc_room_db_t *db, const char *query_sql, cfc_bool_e has_sql_col,
    cfc_room_schema_item_t **out_items, size_t *out_count) {
  c_orm_query_t *q;
  c_orm_error_t orm_rc;
  cfc_room_schema_item_t *items;
  size_t count;
  size_t cap;
  size_t new_cap;
  void *new_raw;
  int has_row;
  const char *col_type;
  const char *col_name;
  const char *col_sql;
  cfc_error_e rc;
  cfc_error_e tmp;

  *out_items = NULL;
  *out_count = 0u;
  items = NULL;
  count = 0u;
  cap = 0u;

  q = NULL;
  orm_rc = db->orm_db->vtable->prepare(db->orm_db, query_sql, &q);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }

  for (;;) {
    has_row = 0;
    rc =
        cfc_room_orm_acc_destroy(db->orm_db->vtable->step(q, &has_row), CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    if (has_row == 0) {
      break;
    }

    if (count == cap) {
      new_cap = (cap == 0u) ? 8u : (cap * 2u);
      rc = cfc_alloc_realloc(
          db->alloc, items, new_cap * sizeof(cfc_room_schema_item_t), &new_raw);
      if (rc != CFC_OK) {
        goto cleanup;
      }
      items = (cfc_room_schema_item_t *)new_raw;
      cap = new_cap;
    }

    memset(&items[count], 0, sizeof(cfc_room_schema_item_t));
    count += 1u;
    col_type = NULL;
    col_name = NULL;
    rc = cfc_room_orm_acc_destroy(
        db->orm_db->vtable->get_string(q, 0, &col_type), CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    rc = cfc_room_orm_acc_destroy(
        db->orm_db->vtable->get_string(q, 1, &col_name), CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
    }

    rc = cfc_strdup(db->alloc, col_type, &items[count - 1u].type);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    rc = cfc_strdup(db->alloc, col_name, &items[count - 1u].name);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    if (has_sql_col == CFC_TRUE) {
      col_sql = NULL;
      rc = cfc_room_orm_acc_destroy(
          db->orm_db->vtable->get_string(q, 2, &col_sql), CFC_OK);
      if (rc != CFC_OK) {
        goto cleanup;
      }
      rc = cfc_strdup(db->alloc, col_sql, &items[count - 1u].sql);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    }
  }

  rc = cfc_room_stmt_fin_acc_destroy(db->orm_db, q, CFC_OK);
  q = NULL;
  if (rc != CFC_OK) {
    goto cleanup;
  }

  *out_items = items;
  *out_count = count;
  return CFC_OK;

cleanup:
  rc = cfc_room_stmt_fin_acc_destroy(db->orm_db, q, rc);
  return cfc_room_schema_items_cleanup_destroy(db->alloc, items, count, rc);
}

/**
 * @brief Executes raw cleanup SQL and preserves earliest error.
 * @param orm_db Non-NULL c_orm_db_t handle.
 * @param sql Raw cleanup SQL statement.
 * @param prev_err Previously accumulated error.
 * @return prev_err if non-OK, otherwise mapped execution error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_exec_raw_acc_destroy(
    c_orm_db_t *orm_db, const char *sql, cfc_error_e prev_err) {
  return cfc_room_orm_acc_destroy(c_orm_execute_raw(orm_db, sql), prev_err);
}

/**
 * @brief Detaches `_cfc_import_src` and restores `PRAGMA foreign_keys = ON` if
 * disabled, preserving `prev_err`.
 * @param db Non-NULL Room database handle.
 * @param is_attached Whether `_cfc_import_src` is currently attached.
 * @param fk_disabled Whether `PRAGMA foreign_keys = OFF` was applied.
 * @param prev_err Accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_import_epilogue_destroy(cfc_room_db_t *db, cfc_bool_e is_attached,
                                 cfc_bool_e fk_disabled, cfc_error_e prev_err) {
  cfc_error_e err;

  err = prev_err;
  if (is_attached == CFC_TRUE) {
    err = cfc_room_exec_raw_acc_destroy(db->orm_db,
                                        "DETACH DATABASE _cfc_import_src", err);
  }
  if (fk_disabled == CFC_TRUE) {
    err = cfc_room_exec_raw_acc_destroy(db->orm_db, "PRAGMA foreign_keys = ON",
                                        err);
  }
  return err;
}

CFC_NO_DISCARD cfc_error_e cfc_room_db_import_file(cfc_room_db_t *db,
                                                   const char *src_path) {
  cfs_path cpath;
  cfs_bool exists;
  cfc_error_e rc;
  cfc_room_schema_item_t *existing_items;
  size_t existing_count;
  cfc_room_schema_item_t *src_items;
  size_t src_count;
  cfc_bool_e fk_disabled;
  cfc_bool_e is_attached;
  cfc_bool_e in_tx;
  size_t i;
  char quoted[256];
  char stmt_sql[640];

  if (db == NULL || src_path == NULL || src_path[0] == '\0') {
    return CFC_ERR_INVAL;
  }
  if (db->tx_depth > 0u) {
    return CFC_ERR_CONFLICT;
  }

  rc = cfc_room_cfs_init_utf8(src_path, &cpath);
  if (rc != CFC_OK) {
    return rc;
  }
  exists = cfs_false;
  rc = cfc_room_cfs_exists_destroy(&cpath, &exists, rc);
  rc = cfc_room_cfs_destroy_utf8_destroy(&cpath, rc);
  if (exists == cfs_false) {
    return cfc_room_err_acc_destroy(CFC_ERR_NOT_FOUND, rc);
  }

  existing_items = NULL;
  existing_count = 0u;
  src_items = NULL;
  src_count = 0u;
  fk_disabled = CFC_FALSE;
  is_attached = CFC_FALSE;
  in_tx = CFC_FALSE;

  if (db->enable_foreign_keys == CFC_TRUE) {
    rc = cfc_room_exec_raw_acc_destroy(db->orm_db, "PRAGMA foreign_keys = OFF",
                                       CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    fk_disabled = CFC_TRUE;
  }

  rc = cfc_room_collect_schema_items(
      db,
      "SELECT type, name FROM main.sqlite_master "
      "WHERE type IN ('view', 'table') AND name NOT LIKE 'sqlite_%' "
      "ORDER BY CASE type WHEN 'view' THEN 1 ELSE 2 END",
      CFC_FALSE, &existing_items, &existing_count);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_room_exec_one_str_param(
      db->orm_db, "ATTACH DATABASE ? AS _cfc_import_src", src_path);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  is_attached = CFC_TRUE;

  rc = cfc_room_collect_schema_items(
      db,
      "SELECT type, name, sql FROM _cfc_import_src.sqlite_master "
      "WHERE sql IS NOT NULL AND name NOT LIKE 'sqlite_%' "
      "ORDER BY CASE type WHEN 'table' THEN 1 WHEN 'index' THEN 2 ELSE 3 END",
      CFC_TRUE, &src_items, &src_count);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_room_exec_raw_acc_destroy(db->orm_db, "BEGIN TRANSACTION", CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  in_tx = CFC_TRUE;

  for (i = 0u; i < existing_count; ++i) {
    rc = cfc_room_quote_ident(existing_items[i].name, quoted, sizeof(quoted));
    if (rc != CFC_OK) {
      goto cleanup;
    }
    if (strcmp(existing_items[i].type, "view") == 0) {
      rc = cfc_room_concat2_destroy("DROP VIEW IF EXISTS ", quoted, stmt_sql,
                                    sizeof(stmt_sql), rc);
    } else {
      rc = cfc_room_concat2_destroy("DROP TABLE IF EXISTS ", quoted, stmt_sql,
                                    sizeof(stmt_sql), rc);
    }
    rc = cfc_room_exec_raw_acc_destroy(db->orm_db, stmt_sql, rc);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }

  for (i = 0u; i < src_count; ++i) {
    rc = cfc_room_exec_raw_acc_destroy(db->orm_db, src_items[i].sql, CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    if (strcmp(src_items[i].type, "table") == 0) {
      char insert_sql[640];
      rc = cfc_room_quote_ident(src_items[i].name, quoted, sizeof(quoted));
      if (rc != CFC_OK) {
        goto cleanup;
      }
      rc = cfc_room_concat2_destroy("INSERT INTO main.", quoted, insert_sql,
                                    sizeof(insert_sql), rc);
      rc = cfc_room_concat2_destroy(insert_sql,
                                    " SELECT * FROM _cfc_import_src.", stmt_sql,
                                    sizeof(stmt_sql), rc);
      rc = cfc_room_concat2_destroy(stmt_sql, quoted, insert_sql,
                                    sizeof(insert_sql), rc);
      rc = cfc_room_exec_raw_acc_destroy(db->orm_db, insert_sql, rc);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    }
  }

  rc = cfc_room_exec_raw_acc_destroy(db->orm_db, "COMMIT", CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  in_tx = CFC_FALSE;

cleanup:
  rc = cfc_room_schema_items_cleanup_destroy(db->alloc, src_items, src_count,
                                             rc);
  rc = cfc_room_schema_items_cleanup_destroy(db->alloc, existing_items,
                                             existing_count, rc);
  if (in_tx == CFC_TRUE) {
    rc = cfc_room_exec_raw_acc_destroy(db->orm_db, "ROLLBACK", rc);
  }
  rc = cfc_room_import_epilogue_destroy(db, is_attached, fk_disabled, rc);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_room_invalidation_notify_all(db);
}
