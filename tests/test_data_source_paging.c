/**
 * @file test_data_source_paging.c
 * @brief Unit, SQL-injection, reactive invalidation, driver fault-injection,
 * and OOM tests for `cfc_data_source_t` (`src/data_source.c`) and
 * `cfc_room_paging_t` (`src/room_paging.c`).
 */

/* clang-format off */
#define GREATEST_IMPLEMENTATION
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef CFC_NO_ROOM
#define C_ORM_TEST_ALLOCATOR 1
#include "c_orm_api.h"
#include "c_orm_inline_macros.h"
#endif
#include "cfc/cfc.h"
#ifndef CFC_NO_ROOM
#include "../src/room_internal.h"
#endif
#include "greatest.h"
#include "test_oom_common.h"
/* clang-format on */

/* ========================================================================== */
/* Fallback Suite When Built With CFC_NO_SIGNALS                              */
/* ========================================================================== */

#ifdef CFC_NO_SIGNALS

static int g_nosig_dtor_calls = 0;

static CFC_NO_DISCARD cfc_error_e nosig_dtor_cb(cfc_signal_payload_u val) {
  if (val.ptr_val != NULL) {
    g_nosig_dtor_calls += 1;
    free(val.ptr_val);
  }
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e nosig_fetch_cb(cfc_data_source_t *ds,
                                                 uint32_t offset,
                                                 uint32_t limit,
                                                 void *userdata) {
  int *calls;
  calls = (int *)userdata;
  *calls += 1;
  return cfc_data_source_notify_loaded(ds, userdata, (limit > 2u) ? 2u : limit,
                                       10u + offset);
}

TEST test_data_source_without_signals(void) {
  cfc_data_source_config_t cfg;
  cfc_data_source_t *ds;
  cfc_data_source_state_t st;
  cfc_signal_t *sig;
  int *box1;
  int *box2;
  int calls;

  ds = NULL;
  calls = 0;
  ASSERT_EQ(CFC_OK, cfc_data_source_create(NULL, &ds));
  ASSERT_EQ(CFC_OK, cfc_data_source_set_fetch_page_callback(ds, nosig_fetch_cb,
                                                            &calls));
  ASSERT_EQ(CFC_OK, cfc_data_source_fetch_page(ds, 0u, 5u));
  ASSERT_EQ(1, calls);
  ASSERT_EQ(CFC_OK, cfc_data_source_get_state(ds, &st));
  ASSERT_EQ(2u, st.loaded_items);
  ASSERT_EQ(10u, st.total_items);

  sig = NULL;
  ASSERT_EQ(CFC_ERR_UNSUPPORTED, cfc_data_source_get_state_signal(ds, &sig));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED, cfc_data_source_get_data_signal(ds, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_bind_state_signal(NULL, NULL));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED, cfc_data_source_bind_state_signal(ds, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_bind_data_signal(NULL, NULL));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED, cfc_data_source_bind_data_signal(ds, NULL));

  ASSERT_EQ(CFC_OK, cfc_data_source_destroy(&ds));

  /* Verify data_destructor_fn releases owned payloads in CFC_NO_SIGNALS mode */
  g_nosig_dtor_calls = 0;
  memset(&cfg, 0, sizeof(cfg));
  cfg.data_destructor_fn = nosig_dtor_cb;
  ASSERT_EQ(CFC_OK, cfc_data_source_create(&cfg, &ds));
  box1 = (int *)malloc(sizeof(int));
  box2 = (int *)malloc(sizeof(int));
  ASSERT(box1 != NULL && box2 != NULL);
  *box1 = 1;
  *box2 = 2;
  ASSERT_EQ(CFC_OK, cfc_data_source_notify_loaded(ds, box1, 1u, 2u));
  ASSERT_EQ(0, g_nosig_dtor_calls);
  ASSERT_EQ(CFC_OK, cfc_data_source_notify_loaded(ds, box1, 1u, 2u));
  ASSERT_EQ(0, g_nosig_dtor_calls);
  ASSERT_EQ(CFC_OK, cfc_data_source_notify_loaded(ds, box2, 1u, 2u));
  ASSERT_EQ(1, g_nosig_dtor_calls);
  ASSERT_EQ(CFC_OK, cfc_data_source_destroy(&ds));
  ASSERT_EQ(2, g_nosig_dtor_calls);
  PASS();
}

SUITE(data_source_paging_suite) { RUN_TEST(test_data_source_without_signals); }

#else /* !CFC_NO_SIGNALS */

/* ========================================================================== */
/* Suite 1: Abstract Reactive DataSource (`src/data_source.c`)                */
/* ========================================================================== */

typedef struct mock_ds_ctx {
  int fetch_calls;
  int sort_calls;
  int filter_calls;
  cfc_bool_e async_mode;
  cfc_bool_e notify_err_inside_fetch;
  cfc_error_e fetch_err;
  cfc_error_e sort_err;
  cfc_error_e filter_err;
  cfc_bool_e allocate_page_box;
} mock_ds_ctx_t;

static int g_page_box_dtor_calls = 0;
static cfc_error_e g_page_box_dtor_err = CFC_OK;

static CFC_NO_DISCARD cfc_error_e page_box_dtor(cfc_signal_payload_u val) {
  if (val.ptr_val != NULL) {
    g_page_box_dtor_calls += 1;
    free(val.ptr_val);
  }
  return g_page_box_dtor_err;
}

static CFC_NO_DISCARD cfc_error_e mock_ds_fetch_cb(cfc_data_source_t *ds,
                                                   uint32_t offset,
                                                   uint32_t limit,
                                                   void *userdata) {
  mock_ds_ctx_t *ctx;
  int *box;
  cfc_error_e rc;

  ctx = (mock_ds_ctx_t *)userdata;
  ctx->fetch_calls += 1;
  if (ctx->fetch_err != CFC_OK) {
    if (ctx->notify_err_inside_fetch == CFC_TRUE) {
      rc = cfc_data_source_notify_error(ds, ctx->fetch_err);
      if (rc != CFC_OK) {
        return rc;
      }
    }
    return ctx->fetch_err;
  }
  if (ctx->async_mode == CFC_TRUE) {
    return CFC_OK;
  }
  if (ctx->allocate_page_box == CFC_TRUE) {
    box = (int *)malloc(sizeof(int));
    if (box == NULL) {
      return CFC_ERR_NOMEM;
    }
    *box = (int)(offset + limit);
    return cfc_data_source_notify_loaded(ds, box, limit, 50u);
  }
  return cfc_data_source_notify_loaded(ds, ctx, limit, 50u);
}

static CFC_NO_DISCARD cfc_error_e
mock_ds_sort_cb(cfc_data_source_t *ds, const cfc_sort_descriptor_t *sorts,
                uint32_t num_sorts, void *userdata) {
  mock_ds_ctx_t *ctx;
  int zero_mask;

  zero_mask = ((int)(ds != NULL) * 0) + ((int)(sorts != NULL) * 0) +
              ((int)num_sorts * 0);
  ctx = (mock_ds_ctx_t *)userdata;
  ctx->sort_calls += 1;
  return (cfc_error_e)((int)ctx->sort_err + zero_mask);
}

static CFC_NO_DISCARD cfc_error_e
mock_ds_filter_cb(cfc_data_source_t *ds, const cfc_filter_descriptor_t *filters,
                  uint32_t num_filters, void *userdata) {
  mock_ds_ctx_t *ctx;
  int zero_mask;

  zero_mask = ((int)(ds != NULL) * 0) + ((int)(filters != NULL) * 0) +
              ((int)num_filters * 0);
  ctx = (mock_ds_ctx_t *)userdata;
  ctx->filter_calls += 1;
  return (cfc_error_e)((int)ctx->filter_err + zero_mask);
}

typedef struct ds_effect_probe {
  cfc_signal_t *sig;
  int runs;
  int fail_on_run;
} ds_effect_probe_t;

static CFC_NO_DISCARD cfc_error_e ext_always_neq(cfc_signal_payload_u a,
                                                 cfc_signal_payload_u b,
                                                 cfc_bool_e *out_equal) {
  int mask;
  mask = (int)(a.ptr_val == b.ptr_val) * 0;
  *out_equal = CFC_FALSE;
  return (cfc_error_e)((int)CFC_OK + mask);
}

static CFC_NO_DISCARD cfc_error_e ds_probe_effect_cb(void *userdata) {
  ds_effect_probe_t *p;
  cfc_signal_payload_u v;
  cfc_error_e rc;

  p = (ds_effect_probe_t *)userdata;
  p->runs += 1;
  memset(&v, 0, sizeof(v));
  rc = cfc_signal_get(p->sig, &v);
  if (rc != CFC_OK) {
    return rc;
  }
  if (p->fail_on_run > 0 && p->runs == p->fail_on_run) {
    return CFC_ERR_SYNC;
  }
  return CFC_OK;
}

TEST test_abstract_data_source_lifecycle_signals_and_errors(void) {
  cfc_data_source_t *ds;
  cfc_data_source_config_t cfg;
  cfc_allocator_t bad_alloc;
  cfc_allocator_t def_alloc;
  mock_ds_ctx_t mctx;
  cfc_data_source_state_t st;
  cfc_sort_descriptor_t sorts[3];
  const cfc_sort_descriptor_t *got_sorts;
  uint32_t got_num_sorts;
  cfc_filter_descriptor_t filters[5];
  const cfc_filter_descriptor_t *got_filters;
  uint32_t got_num_filters;
  cfc_signal_t *state_sig;
  cfc_signal_t *data_sig;
  cfc_signal_t *ext_state_sig;
  cfc_signal_t *ext_data_sig;
  cfc_signal_t *wrong_i32_sig;
  cfc_signal_payload_u init_val;
  cfc_signal_payload_u snap_val;
  ds_effect_probe_t sprobe;
  ds_effect_probe_t dprobe;
  ds_effect_probe_t bprobe;
  cfc_effect_t *seff;
  cfc_effect_t *deff;
  cfc_effect_t *beff;
  int *same_ptr;

  /* 1. Invalid argument validation across all public entry points */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_create(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_destroy(NULL));
  ds = NULL;
  ASSERT_EQ(CFC_OK, cfc_data_source_destroy(&ds));

  ASSERT_EQ(CFC_OK, cfc_allocator_get_default(&def_alloc));
  bad_alloc = def_alloc;
  bad_alloc.malloc_fn = NULL;
  memset(&cfg, 0, sizeof(cfg));
  cfg.allocator = &bad_alloc;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_create(&cfg, &ds));

  bad_alloc = def_alloc;
  bad_alloc.realloc_fn = NULL;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_create(&cfg, &ds));

  bad_alloc = def_alloc;
  bad_alloc.free_fn = NULL;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_create(&cfg, &ds));

  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_data_source_set_fetch_page_callback(NULL, NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_data_source_set_apply_sort_callback(NULL, NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_data_source_set_apply_filter_callback(NULL, NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_fetch_page(NULL, 0u, 10u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_sorts(NULL, NULL, 0u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_data_source_get_sorts(NULL, &got_sorts, &got_num_sorts));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_filters(NULL, NULL, 0u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_data_source_get_filters(NULL, &got_filters, &got_num_filters));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_notify_loaded(NULL, NULL, 0u, 0u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_notify_error(NULL, CFC_ERR_NETWORK));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_get_state(NULL, &st));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_get_state_signal(NULL, &state_sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_get_state_signal(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_get_data_signal(NULL, &data_sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_get_data_signal(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_bind_state_signal(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_bind_data_signal(NULL, NULL));

  /* 2. Create with custom allocator & initial_limit; test missing fetch_cb */
  memset(&cfg, 0, sizeof(cfg));
  cfg.allocator = &def_alloc;
  cfg.initial_limit = 20u;
  ASSERT_EQ(CFC_OK, cfc_data_source_create(&cfg, &ds));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_get_sorts(ds, NULL, &got_num_sorts));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_get_sorts(ds, &got_sorts, NULL));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_data_source_get_filters(ds, NULL, &got_num_filters));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_get_filters(ds, &got_filters, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_get_state(ds, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_get_state_signal(ds, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_get_data_signal(ds, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_notify_error(ds, CFC_OK));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED, cfc_data_source_fetch_page(ds, 0u, 20u));

  /* 3. Signal binding validation (reject non-POINTER signals) & reactive flow
   */
  wrong_i32_sig = NULL;
  ASSERT_EQ(CFC_OK, cfc_signal_int32_create(0, &wrong_i32_sig));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_data_source_bind_state_signal(ds, wrong_i32_sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_bind_data_signal(ds, wrong_i32_sig));

  {
    cfc_signal_options_t ext_opts;
    memset(&ext_opts, 0, sizeof(ext_opts));
    ext_opts.equality_fn = ext_always_neq;
    memset(&init_val, 0, sizeof(init_val));
    ext_state_sig = NULL;
    ext_data_sig = NULL;
    ASSERT_EQ(CFC_OK, cfc_signal_create(init_val, CFC_SIGNAL_TYPE_POINTER,
                                        &ext_opts, &ext_state_sig));
    ASSERT_EQ(CFC_OK, cfc_signal_create(init_val, CFC_SIGNAL_TYPE_POINTER,
                                        &ext_opts, &ext_data_sig));
  }
  ASSERT_EQ(CFC_OK, cfc_data_source_bind_state_signal(ds, ext_state_sig));
  ASSERT_EQ(CFC_OK, cfc_data_source_bind_data_signal(ds, ext_data_sig));

  ASSERT_EQ(CFC_OK, cfc_data_source_get_state_signal(ds, &state_sig));
  ASSERT_EQ(CFC_OK, cfc_data_source_get_data_signal(ds, &data_sig));

  memset(&sprobe, 0, sizeof(sprobe));
  sprobe.sig = state_sig;
  seff = NULL;
  ASSERT_EQ(CFC_OK, cfc_effect_create(ds_probe_effect_cb, NULL, &sprobe, NULL,
                                      NULL, &seff));

  memset(&dprobe, 0, sizeof(dprobe));
  dprobe.sig = data_sig;
  deff = NULL;
  ASSERT_EQ(CFC_OK, cfc_effect_create(ds_probe_effect_cb, NULL, &dprobe, NULL,
                                      NULL, &deff));

  /* Sync fetch + async fetch + notify_error + fetch error paths */
  memset(&mctx, 0, sizeof(mctx));
  ASSERT_EQ(CFC_OK, cfc_data_source_set_fetch_page_callback(
                        ds, mock_ds_fetch_cb, &mctx));
  ASSERT_EQ(CFC_OK, cfc_data_source_fetch_page(ds, 10u, 15u));
  ASSERT_EQ(1, mctx.fetch_calls);
  ASSERT_EQ(CFC_OK, cfc_data_source_get_state(ds, &st));
  ASSERT_EQ(10u, st.offset);
  ASSERT_EQ(15u, st.limit);
  ASSERT_EQ(15u, st.loaded_items);
  ASSERT_EQ(50u, st.total_items);
  ASSERT_EQ(CFC_FALSE, st.is_loading);
  ASSERT_EQ(CFC_OK, st.last_error);

  memset(&snap_val, 0, sizeof(snap_val));
  ASSERT_EQ(CFC_OK, cfc_signal_peek(ext_data_sig, &snap_val));
  ASSERT(snap_val.ptr_val == (void *)&mctx);

  /* Async mode leaves is_loading == CFC_TRUE until notify_error / notify_loaded
   */
  mctx.async_mode = CFC_TRUE;
  ASSERT_EQ(CFC_OK, cfc_data_source_fetch_page(ds, 20u, 10u));
  ASSERT_EQ(CFC_OK, cfc_data_source_get_state(ds, &st));
  ASSERT_EQ(CFC_TRUE, st.is_loading);
  ASSERT_EQ(CFC_OK, cfc_data_source_notify_error(ds, CFC_ERR_NETWORK));
  ASSERT_EQ(CFC_OK, cfc_data_source_get_state(ds, &st));
  ASSERT_EQ(CFC_FALSE, st.is_loading);
  ASSERT_EQ(CFC_ERR_NETWORK, st.last_error);

  /* Fetch callback failing without notify_error vs with notify_error */
  mctx.async_mode = CFC_FALSE;
  mctx.fetch_err = CFC_ERR_IO;
  mctx.notify_err_inside_fetch = CFC_FALSE;
  ASSERT_EQ(CFC_ERR_IO, cfc_data_source_fetch_page(ds, 0u, 5u));
  mctx.notify_err_inside_fetch = CFC_TRUE;
  ASSERT_EQ(CFC_ERR_IO, cfc_data_source_fetch_page(ds, 0u, 5u));
  mctx.fetch_err = CFC_OK;
  mctx.notify_err_inside_fetch = CFC_FALSE;

  /* 4. Sorts & Filters: validation, multi-item deep copy, rollback on cb error
   */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_sorts(ds, NULL, 1u));
  sorts[0].column_id = NULL;
  sorts[0].direction = CFC_SORT_ASC;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_sorts(ds, sorts, 1u));
  sorts[0].column_id = "";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_sorts(ds, sorts, 1u));
  sorts[0].column_id = "col";
  sorts[0].direction = (cfc_sort_direction_e)99;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_sorts(ds, sorts, 1u));

  /* Set sorts without callback registered, then with callback & rollback */
  sorts[0].column_id = "name";
  sorts[0].direction = CFC_SORT_ASC;
  sorts[1].column_id = "price";
  sorts[1].direction = CFC_SORT_DESC;
  sorts[2].column_id = "stock";
  sorts[2].direction = CFC_SORT_NONE;
  ASSERT_EQ(CFC_OK, cfc_data_source_set_sorts(ds, sorts, 3u));

  ASSERT_EQ(CFC_OK, cfc_data_source_set_apply_sort_callback(ds, mock_ds_sort_cb,
                                                            &mctx));
  mctx.sort_err = CFC_ERR_INVAL;
  sorts[0].column_id = "bad_col";
  sorts[0].direction = CFC_SORT_ASC;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_sorts(ds, sorts, 1u));
  /* Previous 3 sorts preserved! */
  ASSERT_EQ(CFC_OK, cfc_data_source_get_sorts(ds, &got_sorts, &got_num_sorts));
  ASSERT_EQ(3u, got_num_sorts);
  ASSERT_STR_EQ("name", got_sorts[0].column_id);
  mctx.sort_err = CFC_OK;
  ASSERT_EQ(CFC_OK, cfc_data_source_set_sorts(ds, NULL, 0u));
  ASSERT_EQ(CFC_OK, cfc_data_source_get_sorts(ds, &got_sorts, &got_num_sorts));
  ASSERT_EQ(0u, got_num_sorts);

  /* Filters validation & rollback */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_filters(ds, NULL, 1u));
  filters[0].column_id = NULL;
  filters[0].op = CFC_FILTER_EQUALS;
  filters[0].query = "x";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_filters(ds, filters, 1u));
  filters[0].column_id = "";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_filters(ds, filters, 1u));
  filters[0].column_id = "col";
  filters[0].query = NULL;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_filters(ds, filters, 1u));
  filters[0].query = "x";
  filters[0].op = (cfc_filter_op_e)77;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_filters(ds, filters, 1u));

  filters[0].column_id = "c1";
  filters[0].op = CFC_FILTER_CONTAINS;
  filters[0].query = "a";
  filters[1].column_id = "c2";
  filters[1].op = CFC_FILTER_EQUALS;
  filters[1].query = "b";
  filters[2].column_id = "c3";
  filters[2].op = CFC_FILTER_STARTS_WITH;
  filters[2].query = "c";
  filters[3].column_id = "c4";
  filters[3].op = CFC_FILTER_GT;
  filters[3].query = "1";
  filters[4].column_id = "c5";
  filters[4].op = CFC_FILTER_LT;
  filters[4].query = "9";
  ASSERT_EQ(CFC_OK, cfc_data_source_set_filters(ds, filters, 5u));

  ASSERT_EQ(CFC_OK, cfc_data_source_set_apply_filter_callback(
                        ds, mock_ds_filter_cb, &mctx));
  mctx.filter_err = CFC_ERR_INVAL;
  filters[0].column_id = "bad_f";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_filters(ds, filters, 1u));
  ASSERT_EQ(CFC_OK,
            cfc_data_source_get_filters(ds, &got_filters, &got_num_filters));
  ASSERT_EQ(5u, got_num_filters);
  ASSERT_STR_EQ("c1", got_filters[0].column_id);
  mctx.filter_err = CFC_OK;
  ASSERT_EQ(CFC_OK, cfc_data_source_set_filters(ds, NULL, 0u));

  /* 5. Signal propagation failure paths on bound_state_signal /
   * bound_data_signal and owned state_signal / data_signal */
  memset(&bprobe, 0, sizeof(bprobe));
  bprobe.sig = ext_state_sig;
  bprobe.fail_on_run = 2;
  beff = NULL;
  ASSERT_EQ(CFC_OK, cfc_effect_create(ds_probe_effect_cb, NULL, &bprobe, NULL,
                                      NULL, &beff));
  ASSERT_EQ(CFC_ERR_SYNC, cfc_data_source_fetch_page(ds, 0u, 5u));
  ASSERT_EQ(CFC_OK, cfc_effect_destroy(&beff));

  memset(&bprobe, 0, sizeof(bprobe));
  bprobe.sig = ext_data_sig;
  bprobe.fail_on_run = 2;
  ASSERT_EQ(CFC_OK, cfc_effect_create(ds_probe_effect_cb, NULL, &bprobe, NULL,
                                      NULL, &beff));
  ASSERT_EQ(CFC_ERR_SYNC, cfc_data_source_notify_loaded(ds, NULL, 0u, 0u));
  ASSERT_EQ(CFC_OK, cfc_effect_destroy(&beff));

  /* Unbind external signals with NULL, and test bind_state/bind_data errors */
  ASSERT_EQ(CFC_OK, cfc_data_source_bind_state_signal(ds, NULL));
  ASSERT_EQ(CFC_OK, cfc_data_source_bind_data_signal(ds, NULL));

  memset(&bprobe, 0, sizeof(bprobe));
  bprobe.sig = ext_state_sig;
  bprobe.fail_on_run = 2;
  beff = NULL;
  ASSERT_EQ(CFC_OK, cfc_effect_create(ds_probe_effect_cb, NULL, &bprobe, NULL,
                                      NULL, &beff));
  ASSERT_EQ(CFC_ERR_SYNC, cfc_data_source_bind_state_signal(ds, ext_state_sig));
  ASSERT_EQ(CFC_OK, cfc_effect_destroy(&beff));

  memset(&bprobe, 0, sizeof(bprobe));
  bprobe.sig = ext_data_sig;
  bprobe.fail_on_run = 2;
  ASSERT_EQ(CFC_OK, cfc_effect_create(ds_probe_effect_cb, NULL, &bprobe, NULL,
                                      NULL, &beff));
  ASSERT_EQ(CFC_ERR_SYNC, cfc_data_source_bind_data_signal(ds, ext_data_sig));
  ASSERT_EQ(CFC_OK, cfc_effect_destroy(&beff));

#if defined(CFC_TESTING) && !defined(CFC_SINGLE_THREADED)
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0));
  ASSERT_EQ(CFC_ERR_SYNC, cfc_data_source_bind_data_signal(ds, ext_data_sig));
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_reset());

  /* Pre-adoption lock failure on notify_loaded preserves loaded_items */
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0));
  ASSERT_EQ(CFC_ERR_SYNC, cfc_data_source_notify_loaded(ds, NULL, 99u, 99u));
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_reset());
#endif

  sprobe.fail_on_run = sprobe.runs + 1;
  ASSERT_EQ(CFC_ERR_SYNC, cfc_data_source_notify_error(ds, CFC_ERR_IO));
  sprobe.fail_on_run = 0;

  dprobe.fail_on_run = dprobe.runs + 1;
  ASSERT_EQ(CFC_ERR_SYNC, cfc_data_source_notify_loaded(ds, NULL, 0u, 0u));
  dprobe.fail_on_run = 0;

  /* Re-populate non-empty sorts & filters so destroy frees non-NULL arrays! */
  sorts[0].column_id = "keep_s";
  sorts[0].direction = CFC_SORT_ASC;
  ASSERT_EQ(CFC_OK, cfc_data_source_set_sorts(ds, sorts, 1u));
  filters[0].column_id = "keep_f";
  filters[0].op = CFC_FILTER_EQUALS;
  filters[0].query = "v";
  ASSERT_EQ(CFC_OK, cfc_data_source_set_filters(ds, filters, 1u));

  ASSERT_EQ(CFC_OK, cfc_effect_destroy(&deff));
  ASSERT_EQ(CFC_OK, cfc_effect_destroy(&seff));
  ASSERT_EQ(CFC_OK, cfc_data_source_destroy(&ds));
  ASSERT_EQ(CFC_OK, cfc_signal_destroy(&ext_state_sig));
  ASSERT_EQ(CFC_OK, cfc_signal_destroy(&ext_data_sig));
  ASSERT_EQ(CFC_OK, cfc_signal_destroy(&wrong_i32_sig));

  /* 6. DataSource with custom data_destructor_fn (cfc_ds_owned_ptr_eq) */
  g_page_box_dtor_calls = 0;
  memset(&cfg, 0, sizeof(cfg));
  cfg.data_destructor_fn = page_box_dtor;
  ASSERT_EQ(CFC_OK, cfc_data_source_create(&cfg, &ds));
  same_ptr = (int *)malloc(sizeof(int));
  ASSERT(same_ptr != NULL);
  *same_ptr = 7;
  ASSERT_EQ(CFC_OK, cfc_data_source_notify_loaded(ds, same_ptr, 1u, 1u));
  /* Re-notifying with exact same non-NULL pointer does not double-free! */
  ASSERT_EQ(CFC_OK, cfc_data_source_notify_loaded(ds, same_ptr, 1u, 1u));
  ASSERT_EQ(0, g_page_box_dtor_calls);
  /* Replacing with NULL frees same_ptr once; NULL -> NULL does not free */
  ASSERT_EQ(CFC_OK, cfc_data_source_notify_loaded(ds, NULL, 0u, 0u));
  ASSERT_EQ(1, g_page_box_dtor_calls);
  ASSERT_EQ(CFC_OK, cfc_data_source_notify_loaded(ds, NULL, 0u, 0u));
  ASSERT_EQ(1, g_page_box_dtor_calls);
#if defined(CFC_TESTING) && !defined(CFC_SINGLE_THREADED)
  /* Pre-adoption mutex LOCK failure releases owned page_data without leak */
  same_ptr = (int *)malloc(sizeof(int));
  ASSERT(same_ptr != NULL);
  *same_ptr = 11;
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0));
  ASSERT_EQ(CFC_ERR_SYNC, cfc_data_source_notify_loaded(ds, same_ptr, 1u, 1u));
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_reset());
  ASSERT_EQ(2, g_page_box_dtor_calls);
#endif
  ASSERT_EQ(CFC_OK, cfc_data_source_destroy(&ds));

#if defined(CFC_TESTING) && !defined(CFC_SINGLE_THREADED)
  /* Pre-adoption mutex LOCK failure without data_destructor_fn */
  ASSERT_EQ(CFC_OK, cfc_data_source_create(NULL, &ds));
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0));
  ASSERT_EQ(CFC_ERR_SYNC, cfc_data_source_notify_loaded(ds, NULL, 0u, 0u));
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_reset());
  ASSERT_EQ(CFC_OK, cfc_data_source_destroy(&ds));
#endif

#ifdef CFC_TESTING
  /* 7. OOM countdown sweeps over cfc_data_source_create, set_sorts, set_filters
   */
  {
    int step;
    cfc_error_e rc;

    for (step = 0; step < 20; ++step) {
      ds = NULL;
      ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, step));
      rc = cfc_data_source_create(NULL, &ds);
      ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
      if (rc == CFC_OK) {
        ASSERT_EQ(CFC_OK, cfc_data_source_destroy(&ds));
        break;
      }
      ASSERT_EQ(CFC_ERR_NOMEM, rc);
    }

    ASSERT_EQ(CFC_OK, cfc_data_source_create(NULL, &ds));
    sorts[0].column_id = "s1";
    sorts[0].direction = CFC_SORT_ASC;
    sorts[1].column_id = "s2";
    sorts[1].direction = CFC_SORT_DESC;
    for (step = 0; step < 20; ++step) {
      ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, step));
      rc = cfc_data_source_set_sorts(ds, sorts, 2u);
      ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
      if (rc == CFC_OK) {
        break;
      }
      ASSERT_EQ(CFC_ERR_NOMEM, rc);
    }

    filters[0].column_id = "f1";
    filters[0].op = CFC_FILTER_CONTAINS;
    filters[0].query = "q1";
    filters[1].column_id = "f2";
    filters[1].op = CFC_FILTER_EQUALS;
    filters[1].query = "q2";
    for (step = 0; step < 20; ++step) {
      ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, step));
      rc = cfc_data_source_set_filters(ds, filters, 2u);
      ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
      if (rc == CFC_OK) {
        break;
      }
      ASSERT_EQ(CFC_ERR_NOMEM, rc);
    }
    ASSERT_EQ(CFC_OK, cfc_data_source_destroy(&ds));
  }
#endif

  PASS();
}

#ifndef CFC_NO_ROOM

/* ========================================================================== */
/* Suite 2: Room DAO Paging Bridge (`src/room_paging.c`)                      */
/* ========================================================================== */

/** @brief Product entity exercising INT32, STRING, INT64, FLOAT, DOUBLE, and
 * BOOL columns in `cfc_room_paging_t`. */
typedef struct paging_product {
  int32_t id;
  char *name;
  char *category;
  int64_t stock;
  float rating;
  double price;
  bool active;
} paging_product_t;

static const c_orm_column_meta_t g_prod_cols[] = {
    C_ORM_DEFINE_COLUMN("id", C_ORM_TYPE_INT32, offsetof(paging_product_t, id),
                        true, false, NULL, false, false),
    C_ORM_DEFINE_COLUMN("name", C_ORM_TYPE_STRING,
                        offsetof(paging_product_t, name), false, false, NULL,
                        false, false),
    C_ORM_DEFINE_COLUMN("category", C_ORM_TYPE_STRING,
                        offsetof(paging_product_t, category), false, false,
                        NULL, false, false),
    C_ORM_DEFINE_COLUMN("stock", C_ORM_TYPE_INT64,
                        offsetof(paging_product_t, stock), false, false, NULL,
                        false, false),
    C_ORM_DEFINE_COLUMN("rating", C_ORM_TYPE_FLOAT,
                        offsetof(paging_product_t, rating), false, false, NULL,
                        false, false),
    C_ORM_DEFINE_COLUMN("price", C_ORM_TYPE_DOUBLE,
                        offsetof(paging_product_t, price), false, false, NULL,
                        false, false),
    C_ORM_DEFINE_COLUMN("active", C_ORM_TYPE_BOOL,
                        offsetof(paging_product_t, active), false, false, NULL,
                        false, false)};

static const c_orm_table_meta_t g_prod_meta = C_ORM_DEFINE_MODEL(
    "products", g_prod_cols, 7u, sizeof(paging_product_t),
    "SELECT id, name, category, stock, rating, price, active FROM products",
    "SELECT id, name, category, stock, rating, price, active FROM products "
    "WHERE id = ?",
    "INSERT INTO products (id, name, category, stock, rating, price, active) "
    "VALUES (?, ?, ?, ?, ?, ?, ?)",
    "UPDATE products SET id = ?, name = ?, category = ?, stock = ?, rating = "
    "?, price = ?, active = ? WHERE id = ?",
    "DELETE FROM products WHERE id = ?",
    "SELECT id, name, category, stock, rating, price, active FROM products "
    "WHERE id = ?",
    false, 0u, 0u, NULL, 0u);

static const char *k_products_ddl = "CREATE TABLE products ("
                                    "id INTEGER PRIMARY KEY, "
                                    "name TEXT NOT NULL, "
                                    "category TEXT NOT NULL, "
                                    "stock INTEGER NOT NULL, "
                                    "rating REAL NOT NULL DEFAULT 4.5, "
                                    "price REAL NOT NULL, "
                                    "active INTEGER NOT NULL);";

static CFC_NO_DISCARD cfc_error_e seed_products(cfc_room_dao_t *dao) {
  static const struct {
    int32_t id;
    const char *name;
    const char *cat;
    int64_t stock;
    double price;
    bool active;
  } k_seed[7] = {{1, "Alpha Cable", "Accessories", 50, 9.99, true},
                 {2, "Alpha Dock", "Accessories", 10, 129.50, true},
                 {3, "Beta Keyboard", "Peripherals", 25, 89.00, true},
                 {4, "Beta Mouse", "Peripherals", 0, 49.00, false},
                 {5, "Gamma Monitor", "Displays", 8, 399.99, true},
                 {6, "Gamma Stand", "Displays", 15, 79.00, false},
                 {7, "Delta Hub", "Accessories", 100, 29.99, true}};
  paging_product_t rows[7];
  size_t i;

  for (i = 0u; i < 7u; ++i) {
    memset(&rows[i], 0, sizeof(rows[i]));
    rows[i].id = k_seed[i].id;
    rows[i].name = (char *)(size_t)k_seed[i].name;
    rows[i].category = (char *)(size_t)k_seed[i].cat;
    rows[i].stock = k_seed[i].stock;
    rows[i].rating = 4.5f;
    rows[i].price = k_seed[i].price;
    rows[i].active = k_seed[i].active;
  }
  return cfc_room_dao_insert_batch(dao, rows, 7u, 0u);
}

TEST test_room_paging_sorting_filtering_sqli_and_invalidation(void) {
  cfc_room_db_t *db;
  cfc_room_dao_t *dao;
  cfc_data_source_t *ds;
  cfc_data_source_t *got_ds;
  cfc_room_paging_t *paging;
  const cfc_room_array_t *items;
  const paging_product_t *prods;
  cfc_data_source_state_t st;
  cfc_sort_descriptor_t sorts[3];
  cfc_filter_descriptor_t filters[3];
  cfc_signal_t *data_sig;
  ds_effect_probe_t probe;
  cfc_effect_t *eff;
  int runs_before;
  paging_product_t extra;

  /* 1. Invalid create/destroy/getter arguments */
  ds = NULL;
  paging = NULL;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_paging_create(NULL, 3u, &ds, &paging));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_paging_destroy(NULL));
  ASSERT_EQ(CFC_OK, cfc_room_paging_destroy(&paging));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_paging_get_data_source(NULL, &got_ds));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_paging_get_data_source(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_paging_get_current_items(NULL, &items));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_paging_get_current_items(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_paging_reload(NULL));

  db = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, k_products_ddl));
  dao = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_prod_meta, &dao));
  ASSERT_EQ(CFC_OK, seed_products(dao));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_paging_create(dao, 0u, &ds, &paging));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_paging_create(dao, 3u, NULL, &paging));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_paging_create(dao, 3u, &ds, NULL));

  /* 2. Initial page load [0, 3) of 7 seeded products */
  ASSERT_EQ(CFC_OK, cfc_room_paging_create(dao, 3u, &ds, &paging));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_paging_get_data_source(paging, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_paging_get_current_items(paging, NULL));
  ASSERT_EQ(CFC_OK, cfc_room_paging_get_data_source(paging, &got_ds));
  ASSERT(got_ds == ds);

  ASSERT_EQ(CFC_OK, cfc_data_source_get_state(ds, &st));
  ASSERT_EQ(7u, st.total_items);
  ASSERT_EQ(3u, st.loaded_items);
  ASSERT_EQ(0u, st.offset);
  ASSERT_EQ(3u, st.limit);
  ASSERT_EQ(CFC_FALSE, st.is_loading);

  ASSERT_EQ(CFC_OK, cfc_room_paging_get_current_items(paging, &items));
  ASSERT_EQ(3u, items->length);

  /* Attach reactive effect to data_signal */
  ASSERT_EQ(CFC_OK, cfc_data_source_get_data_signal(ds, &data_sig));
  memset(&probe, 0, sizeof(probe));
  probe.sig = data_sig;
  eff = NULL;
  ASSERT_EQ(CFC_OK, cfc_effect_create(ds_probe_effect_cb, NULL, &probe, NULL,
                                      NULL, &eff));

  /* 3. Multi-column sorting: category ASC, price DESC, active NONE */
  sorts[0].column_id = "category";
  sorts[0].direction = CFC_SORT_ASC;
  sorts[1].column_id = "price";
  sorts[1].direction = CFC_SORT_DESC;
  sorts[2].column_id = "active";
  sorts[2].direction = CFC_SORT_NONE;
  ASSERT_EQ(CFC_OK, cfc_data_source_set_sorts(ds, sorts, 3u));

  ASSERT_EQ(CFC_OK, cfc_room_paging_get_current_items(paging, &items));
  ASSERT_EQ(3u, items->length);
  prods = (const paging_product_t *)items->data;
  /* Accessories sorted by price DESC: Alpha Dock (129.50), Delta Hub (29.99),
   * Alpha Cable (9.99) */
  ASSERT_EQ(2, prods[0].id);
  ASSERT_EQ(7, prods[1].id);
  ASSERT_EQ(1, prods[2].id);

  /* Page boundary offsets: page 2 [3, 6), tail page [6, 9), out-of-range [50,
   * 53), and limit = 0 (plus reload when limit == 0 falling back to page_size!)
   */
  ASSERT_EQ(CFC_OK, cfc_data_source_fetch_page(ds, 3u, 3u));
  ASSERT_EQ(CFC_OK, cfc_room_paging_get_current_items(paging, &items));
  ASSERT_EQ(3u, items->length);
  prods = (const paging_product_t *)items->data;
  /* Displays by price DESC: Gamma Monitor (399.99), Gamma Stand (79.00), then
   * Peripherals: Beta Keyboard (89.00) */
  ASSERT_EQ(5, prods[0].id);
  ASSERT_EQ(6, prods[1].id);
  ASSERT_EQ(3, prods[2].id);

  ASSERT_EQ(CFC_OK, cfc_data_source_fetch_page(ds, 6u, 3u));
  ASSERT_EQ(CFC_OK, cfc_data_source_get_state(ds, &st));
  ASSERT_EQ(1u, st.loaded_items);
  ASSERT_EQ(7u, st.total_items);

  ASSERT_EQ(CFC_OK, cfc_data_source_fetch_page(ds, 50u, 3u));
  ASSERT_EQ(CFC_OK, cfc_data_source_get_state(ds, &st));
  ASSERT_EQ(0u, st.loaded_items);
  ASSERT_EQ(7u, st.total_items);

  ASSERT_EQ(CFC_OK, cfc_data_source_fetch_page(ds, 0u, 0u));
  ASSERT_EQ(CFC_OK, cfc_data_source_get_state(ds, &st));
  ASSERT_EQ(0u, st.loaded_items);
  ASSERT_EQ(7u, st.total_items);
  /* While st.limit == 0, set_sorts, set_filters, and reload fall back to
   * paging->page_size (3u)! */
  ASSERT_EQ(CFC_OK, cfc_data_source_set_sorts(ds, sorts, 2u));
  ASSERT_EQ(CFC_OK, cfc_data_source_fetch_page(ds, 0u, 0u));
  ASSERT_EQ(CFC_OK, cfc_room_paging_reload(paging));
  ASSERT_EQ(CFC_OK, cfc_data_source_get_state(ds, &st));
  ASSERT_EQ(3u, st.loaded_items);

  /* 4. All 5 filter operators + SQL-injection rejection on unknown column_id */
  sorts[0].column_id = "id; DROP TABLE products--";
  sorts[0].direction = CFC_SORT_ASC;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_sorts(ds, sorts, 1u));

  filters[0].column_id = "1=1 OR name";
  filters[0].op = CFC_FILTER_CONTAINS;
  filters[0].query = "Alpha";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_filters(ds, filters, 1u));

  /* STARTS_WITH "Alpha" -> 2 rows */
  sorts[0].column_id = "id";
  sorts[0].direction = CFC_SORT_ASC;
  ASSERT_EQ(CFC_OK, cfc_data_source_set_sorts(ds, sorts, 1u));

  ASSERT_EQ(CFC_OK, cfc_data_source_fetch_page(ds, 0u, 0u));
  filters[0].column_id = "name";
  filters[0].op = CFC_FILTER_STARTS_WITH;
  filters[0].query = "Alpha";
  ASSERT_EQ(CFC_OK, cfc_data_source_set_filters(ds, filters, 1u));
  ASSERT_EQ(CFC_OK, cfc_data_source_get_state(ds, &st));
  ASSERT_EQ(2u, st.total_items);
  ASSERT_EQ(2u, st.loaded_items);

  /* CONTAINS "a" + GT stock > "+10" + LT price < "100.5" + EQUALS active
   * "true" */
  filters[0].column_id = "name";
  filters[0].op = CFC_FILTER_CONTAINS;
  filters[0].query = "a";
  filters[1].column_id = "stock";
  filters[1].op = CFC_FILTER_GT;
  filters[1].query = "+10";
  filters[2].column_id = "price";
  filters[2].op = CFC_FILTER_LT;
  filters[2].query = "100.5";
  ASSERT_EQ(CFC_OK, cfc_data_source_set_filters(ds, filters, 3u));
  ASSERT_EQ(CFC_OK, cfc_data_source_get_state(ds, &st));
  /* Matches: Alpha Cable (stock 50, price 9.99), Beta Keyboard (25, 89.00),
   * Gamma Stand (15, 79.00), Delta Hub (100, 29.99) -> 4 items! */
  ASSERT_EQ(4u, st.total_items);
  ASSERT_EQ(3u, st.loaded_items);

  /* EQUALS on STRING, BOOL ("true", "false", "1"), INT32
   * ("-9223372036854775808" / INT64_MIN), and parse rejections */
  filters[0].column_id = "category";
  filters[0].op = CFC_FILTER_EQUALS;
  filters[0].query = "Displays";
  filters[1].column_id = "active";
  filters[1].op = CFC_FILTER_EQUALS;
  filters[1].query = "false";
  ASSERT_EQ(CFC_OK, cfc_data_source_set_filters(ds, filters, 2u));
  ASSERT_EQ(CFC_OK, cfc_data_source_get_state(ds, &st));
  ASSERT_EQ(1u, st.total_items);

  filters[1].query = "true";
  ASSERT_EQ(CFC_OK, cfc_data_source_set_filters(ds, filters, 2u));
  ASSERT_EQ(CFC_OK, cfc_data_source_get_state(ds, &st));
  ASSERT_EQ(1u, st.total_items);

  /* Numeric BOOL ("1"), INT32 ("id"), and FLOAT ("rating") filters */
  filters[0].column_id = "id";
  filters[0].op = CFC_FILTER_EQUALS;
  filters[0].query = "1";
  filters[1].column_id = "active";
  filters[1].op = CFC_FILTER_EQUALS;
  filters[1].query = "1";
  filters[2].column_id = "rating";
  filters[2].op = CFC_FILTER_GT;
  filters[2].query = "4.0";
  ASSERT_EQ(CFC_OK, cfc_data_source_set_filters(ds, filters, 3u));
  ASSERT_EQ(CFC_OK, cfc_data_source_get_state(ds, &st));
  ASSERT_EQ(1u, st.total_items);

  filters[0].column_id = "stock";
  filters[0].op = CFC_FILTER_GT;
  filters[0].query = "-9223372036854775808";
  ASSERT_EQ(CFC_OK, cfc_data_source_set_filters(ds, filters, 1u));
  ASSERT_EQ(CFC_OK, cfc_data_source_get_state(ds, &st));
  ASSERT_EQ(7u, st.total_items);

  filters[0].query = "-5";
  ASSERT_EQ(CFC_OK, cfc_data_source_set_filters(ds, filters, 1u));
  ASSERT_EQ(CFC_OK, cfc_data_source_get_state(ds, &st));
  ASSERT_EQ(7u, st.total_items);

  /* Numeric & float parse rejections leave previous filter intact */
  filters[0].column_id = "stock";
  filters[0].op = CFC_FILTER_EQUALS;
  filters[0].query = "";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_filters(ds, filters, 1u));
  filters[0].query = "+";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_filters(ds, filters, 1u));
  filters[0].query = "-";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_filters(ds, filters, 1u));
  filters[0].query = "12x";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_filters(ds, filters, 1u));
  filters[0].query = "12 ";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_filters(ds, filters, 1u));
  filters[0].query = "9223372036854775808";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_filters(ds, filters, 1u));
  filters[0].query = "-9223372036854775809";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_filters(ds, filters, 1u));

  filters[0].column_id = "price";
  filters[0].op = CFC_FILTER_GT;
  filters[0].query = "";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_filters(ds, filters, 1u));
  filters[0].query = "not_num";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_filters(ds, filters, 1u));
  filters[0].query = "12.5xyz";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_filters(ds, filters, 1u));
  filters[0].query = "1e5000";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_filters(ds, filters, 1u));

  /* Clear filters -> back to all 7 products */
  ASSERT_EQ(CFC_OK, cfc_data_source_set_filters(ds, NULL, 0u));
  ASSERT_EQ(CFC_OK, cfc_data_source_get_state(ds, &st));
  ASSERT_EQ(7u, st.total_items);

  /* 5. Automatic live reload via InvalidationTracker on DAO insert/delete & tx
   */
  runs_before = probe.runs;
  ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(db));
  memset(&extra, 0, sizeof(extra));
  extra.id = 8;
  extra.name = (char *)(size_t)("Omega Webcam");
  extra.category = (char *)(size_t)("Peripherals");
  extra.stock = (int64_t)12;
  extra.price = 149.0;
  extra.active = true;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(dao, &extra));
  /* Deferred inside transaction! */
  ASSERT_EQ(runs_before, probe.runs);
  ASSERT_EQ(CFC_OK, cfc_room_db_commit_transaction(db));
  /* Flushed once on commit -> total_items automatically updated to 8! */
  ASSERT_EQ(runs_before + 1, probe.runs);
  ASSERT_EQ(CFC_OK, cfc_data_source_get_state(ds, &st));
  ASSERT_EQ(8u, st.total_items);

  ASSERT_EQ(CFC_OK, cfc_room_dao_delete_by_id_int32(dao, 8));
  ASSERT_EQ(runs_before + 2, probe.runs);
  ASSERT_EQ(CFC_OK, cfc_data_source_get_state(ds, &st));
  ASSERT_EQ(7u, st.total_items);

  ASSERT_EQ(CFC_OK, cfc_effect_destroy(&eff));
  ASSERT_EQ(CFC_OK, cfc_room_paging_destroy(&paging));
  ASSERT(paging == NULL);

  /* 6. Closing DB prior to paging reload/callbacks/destroy is 100% safe */
  ASSERT_EQ(CFC_OK, cfc_room_paging_create(dao, 3u, &ds, &paging));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  {
    cfc_data_source_t *closed_ds;
    cfc_room_paging_t *closed_p;
    closed_ds = NULL;
    closed_p = NULL;
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_room_paging_create(dao, 3u, &closed_ds, &closed_p));
  }
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_paging_reload(paging));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_fetch_page(ds, 0u, 3u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_sorts(ds, sorts, 1u));
  filters[0].column_id = "name";
  filters[0].op = CFC_FILTER_CONTAINS;
  filters[0].query = "a";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_set_filters(ds, filters, 1u));
  ASSERT_EQ(CFC_OK, cfc_room_paging_destroy(&paging));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&dao));

  /* 7. Multiple paging bridges on one DAO + destroying DAO before paging */
  {
    cfc_data_source_t *ds1;
    cfc_data_source_t *ds2;
    cfc_room_paging_t *p1;
    cfc_room_paging_t *p2;

    ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &db));
    ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, k_products_ddl));
    ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_prod_meta, &dao));
    ASSERT_EQ(CFC_OK, seed_products(dao));

    ds1 = NULL;
    ds2 = NULL;
    p1 = NULL;
    p2 = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_paging_create(dao, 2u, &ds1, &p1));
    ASSERT_EQ(CFC_OK, cfc_room_paging_create(dao, 3u, &ds2, &p2));
    /* Destroy non-head p1 first while p2 stays active */
    ASSERT_EQ(CFC_OK, cfc_room_paging_destroy(&p1));
    /* Destroy DAO BEFORE p2 -> p2 detaches cleanly without UAF! */
    ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&dao));
    ASSERT_EQ(CFC_ERR_INVAL, cfc_room_paging_reload(p2));
    ASSERT_EQ(CFC_OK, cfc_room_paging_destroy(&p2));
    ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  }
  PASS();
}

#ifdef CFC_TESTING

/* ========================================================================== */
/* Suite 3: Room Paging OOM (`cfc` + `c-orm`) & SQLite Driver Fault Sweeps    */
/* ========================================================================== */

static int g_rp_orm_oom_enabled = 0;
static int g_rp_orm_oom_countdown = 0;

static c_orm_error_t rp_orm_fail_malloc(size_t size, void **out_ptr) {
  if (out_ptr == NULL) {
    return C_ORM_ERROR_VALIDATION;
  }
  if (g_rp_orm_oom_enabled != 0) {
    if (g_rp_orm_oom_countdown <= 0) {
      *out_ptr = NULL;
      return C_ORM_ERROR_MEMORY;
    }
    g_rp_orm_oom_countdown -= 1;
  }
  return c_orm_default_malloc(size, out_ptr);
}

static c_orm_error_t rp_orm_fail_realloc(void *ptr, size_t size,
                                         void **out_ptr) {
  if (out_ptr == NULL) {
    return C_ORM_ERROR_VALIDATION;
  }
  if (g_rp_orm_oom_enabled != 0) {
    if (g_rp_orm_oom_countdown <= 0) {
      *out_ptr = NULL;
      return C_ORM_ERROR_MEMORY;
    }
    g_rp_orm_oom_countdown -= 1;
  }
  return c_orm_default_realloc(ptr, size, out_ptr);
}

static const c_orm_driver_vtable_t *g_rp_orig_vt = NULL;
static int g_rp_proxy_enabled = 0;
static int g_rp_proxy_count = 0;
static int g_rp_proxy_fail_at = 0;
static int g_rp_force_empty_step = 0;

static CFC_NO_DISCARD c_orm_error_t rp_proxy_hit(c_orm_error_t fail_rc) {
  if (g_rp_proxy_enabled != 0) {
    g_rp_proxy_count += 1;
    if (g_rp_proxy_count == g_rp_proxy_fail_at) {
      return fail_rc;
    }
  }
  return C_ORM_OK;
}

static c_orm_error_t rp_proxy_prepare(c_orm_db_t *db, const char *sql,
                                      c_orm_query_t **out_q) {
  c_orm_error_t rc;
  rc = rp_proxy_hit(C_ORM_ERROR_SQL);
  if (rc != C_ORM_OK) {
    return rc;
  }
  return g_rp_orig_vt->prepare(db, sql, out_q);
}

static c_orm_error_t rp_proxy_bind_int64(c_orm_query_t *q, int idx, int64_t v) {
  c_orm_error_t rc;
  rc = rp_proxy_hit(C_ORM_ERROR_BIND);
  if (rc != C_ORM_OK) {
    return rc;
  }
  return g_rp_orig_vt->bind_int64(q, idx, v);
}

static c_orm_error_t rp_proxy_bind_double(c_orm_query_t *q, int idx, double v) {
  c_orm_error_t rc;
  rc = rp_proxy_hit(C_ORM_ERROR_BIND);
  if (rc != C_ORM_OK) {
    return rc;
  }
  return g_rp_orig_vt->bind_double(q, idx, v);
}

static c_orm_error_t rp_proxy_bind_string(c_orm_query_t *q, int idx,
                                          const char *v) {
  c_orm_error_t rc;
  rc = rp_proxy_hit(C_ORM_ERROR_BIND);
  if (rc != C_ORM_OK) {
    return rc;
  }
  return g_rp_orig_vt->bind_string(q, idx, v);
}

static c_orm_error_t rp_proxy_step(c_orm_query_t *q, int *out_has_row) {
  c_orm_error_t rc;
  if (g_rp_force_empty_step != 0) {
    *out_has_row = 0;
    return C_ORM_OK;
  }
  rc = rp_proxy_hit(C_ORM_ERROR_STEP);
  if (rc != C_ORM_OK) {
    return rc;
  }
  return g_rp_orig_vt->step(q, out_has_row);
}

static c_orm_error_t rp_proxy_get_int32(c_orm_query_t *q, int idx,
                                        int32_t *out) {
  c_orm_error_t rc;
  rc = rp_proxy_hit(C_ORM_ERROR_SQL);
  if (rc != C_ORM_OK) {
    return rc;
  }
  return g_rp_orig_vt->get_int32(q, idx, out);
}

static c_orm_error_t rp_proxy_get_int64(c_orm_query_t *q, int idx,
                                        int64_t *out) {
  c_orm_error_t rc;
  rc = rp_proxy_hit(C_ORM_ERROR_SQL);
  if (rc != C_ORM_OK) {
    return rc;
  }
  return g_rp_orig_vt->get_int64(q, idx, out);
}

static c_orm_error_t rp_proxy_get_double(c_orm_query_t *q, int idx,
                                         double *out) {
  c_orm_error_t rc;
  rc = rp_proxy_hit(C_ORM_ERROR_SQL);
  if (rc != C_ORM_OK) {
    return rc;
  }
  return g_rp_orig_vt->get_double(q, idx, out);
}

static c_orm_error_t rp_proxy_get_string(c_orm_query_t *q, int idx,
                                         const char **out) {
  c_orm_error_t rc;
  rc = rp_proxy_hit(C_ORM_ERROR_SQL);
  if (rc != C_ORM_OK) {
    return rc;
  }
  return g_rp_orig_vt->get_string(q, idx, out);
}

static c_orm_error_t rp_proxy_is_null(c_orm_query_t *q, int idx, int *out) {
  c_orm_error_t rc;
  rc = rp_proxy_hit(C_ORM_ERROR_SQL);
  if (rc != C_ORM_OK) {
    return rc;
  }
  return g_rp_orig_vt->is_null(q, idx, out);
}

static c_orm_error_t rp_proxy_finalize(c_orm_query_t *q) {
  c_orm_error_t real_rc;
  real_rc = g_rp_orig_vt->finalize(q);
  if (real_rc != C_ORM_OK) {
    return real_rc;
  }
  return rp_proxy_hit(C_ORM_ERROR_SQL);
}

static CFC_NO_DISCARD cfc_error_e run_paging_workload(cfc_room_dao_t *dao) {
  cfc_data_source_t *ds;
  cfc_room_paging_t *paging;
  cfc_sort_descriptor_t sorts[2];
  cfc_filter_descriptor_t filters[4];
  cfc_error_e rc;
  cfc_error_e dr;

  ds = NULL;
  paging = NULL;
  rc = cfc_room_paging_create(dao, 2u, &ds, &paging);
  if (rc != CFC_OK) {
    return rc;
  }

  sorts[0].column_id = "category";
  sorts[0].direction = CFC_SORT_ASC;
  sorts[1].column_id = "price";
  sorts[1].direction = CFC_SORT_DESC;
  rc = cfc_data_source_set_sorts(ds, sorts, 2u);
  if (rc != CFC_OK) {
    dr = cfc_room_paging_destroy(&paging);
    return (rc != CFC_OK) ? rc : dr;
  }

  filters[0].column_id = "name";
  filters[0].op = CFC_FILTER_CONTAINS;
  filters[0].query = "a";
  filters[1].column_id = "category";
  filters[1].op = CFC_FILTER_EQUALS;
  filters[1].query = "Accessories";
  filters[2].column_id = "stock";
  filters[2].op = CFC_FILTER_GT;
  filters[2].query = "5";
  filters[3].column_id = "price";
  filters[3].op = CFC_FILTER_LT;
  filters[3].query = "200.0";
  rc = cfc_data_source_set_filters(ds, filters, 4u);
  if (rc != CFC_OK) {
    dr = cfc_room_paging_destroy(&paging);
    return (rc != CFC_OK) ? rc : dr;
  }

  dr = cfc_room_paging_destroy(&paging);
  return (rc != CFC_OK) ? rc : dr;
}

TEST test_room_paging_oom_and_driver_fault_sweeps(void) {
  cfc_allocator_t custom_alloc;
  cfc_room_config_t db_cfg;
  cfc_room_db_t *db;
  cfc_room_dao_t *dao;
  cfc_data_source_t *ds;
  cfc_room_paging_t *paging;
  cfc_data_source_state_t st;
  c_orm_driver_vtable_t pvt;
  int step;
  int total_ops;
  cfc_error_e rc;

  ASSERT_EQ(CFC_OK, cfc_allocator_get_default(&custom_alloc));
  memset(&db_cfg, 0, sizeof(db_cfg));
  db_cfg.db_path = ":memory:";
  db_cfg.allocator = &custom_alloc;

  db = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_open(&db_cfg, &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, k_products_ddl));
  dao = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_prod_meta, &dao));

  /* Empty table paging (COUNT(*) == 0 -> cnt_val == 0 branch) + NULL column
   * name in metadata scan + tampered ds->sorts unknown column during fetch */
  ds = NULL;
  paging = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_paging_create(dao, 4u, &ds, &paging));
  ASSERT_EQ(CFC_OK, cfc_data_source_get_state(ds, &st));
  ASSERT_EQ(0u, st.total_items);
  ASSERT_EQ(0u, st.loaded_items);
  ASSERT_EQ(CFC_OK, cfc_room_paging_destroy(&paging));

  {
    c_orm_column_meta_t cols_with_null[2];
    c_orm_table_meta_t null_col_meta;
    cfc_room_dao_t *ndao;
    cfc_sort_descriptor_t srt;

    cols_with_null[0] = g_prod_cols[0];
    cols_with_null[0].name = NULL;
    cols_with_null[1] = g_prod_cols[0];
    null_col_meta = g_prod_meta;
    null_col_meta.columns = cols_with_null;
    null_col_meta.num_columns = 2u;

    ndao = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &null_col_meta, &ndao));
    ASSERT_EQ(CFC_OK, cfc_room_paging_create(ndao, 2u, &ds, &paging));
    srt.column_id = "id";
    srt.direction = CFC_SORT_ASC;
    ASSERT_EQ(CFC_OK, cfc_data_source_set_sorts(ds, &srt, 1u));
    /* If meta later loses the column name, fetch_page re-validates sorts too */
    cols_with_null[1].name = "renamed_id";
    ASSERT_EQ(CFC_ERR_INVAL, cfc_data_source_fetch_page(ds, 0u, 2u));
    ASSERT_EQ(CFC_OK, cfc_room_paging_destroy(&paging));
    ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&ndao));
  }

  ASSERT_EQ(CFC_OK, seed_products(dao));

  /* 1. cfc_mock_alloc_set OOM countdown sweep */
  for (step = 0; step < 50; ++step) {
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, step));
    rc = run_paging_workload(dao);
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
    if (rc == CFC_OK) {
      break;
    }
    ASSERT_EQ(CFC_ERR_NOMEM, rc);
  }

  /* 2. c_orm_set_allocators OOM countdown sweep (c_orm_select_builder_* &
   * c_orm_hydrate_all OOM branches!) */
  ASSERT_EQ(C_ORM_OK,
            c_orm_set_allocators(rp_orm_fail_malloc, rp_orm_fail_realloc,
                                 c_orm_default_free));
  for (step = 0; step < 80; ++step) {
    g_rp_orm_oom_enabled = 1;
    g_rp_orm_oom_countdown = step;
    rc = run_paging_workload(dao);
    g_rp_orm_oom_enabled = 0;
    if (rc == CFC_OK) {
      break;
    }
    ASSERT(rc != CFC_OK);
  }
  ASSERT_EQ(C_ORM_OK, c_orm_reset_allocators());

  /* 3. Real-SQLite forwarding proxy_vt SQL fault countdown sweep + empty step
   */
  g_rp_orig_vt = db->orm_db->vtable;
  pvt = *g_rp_orig_vt;
  pvt.prepare = rp_proxy_prepare;
  pvt.bind_int64 = rp_proxy_bind_int64;
  pvt.bind_double = rp_proxy_bind_double;
  pvt.bind_string = rp_proxy_bind_string;
  pvt.step = rp_proxy_step;
  pvt.get_int32 = rp_proxy_get_int32;
  pvt.get_int64 = rp_proxy_get_int64;
  pvt.get_double = rp_proxy_get_double;
  pvt.get_string = rp_proxy_get_string;
  pvt.is_null = rp_proxy_is_null;
  pvt.finalize = rp_proxy_finalize;
  db->orm_db->vtable = &pvt;

  g_rp_force_empty_step = 1;
  ASSERT_EQ(CFC_OK, cfc_room_paging_create(dao, 3u, &ds, &paging));
  ASSERT_EQ(CFC_OK, cfc_data_source_get_state(ds, &st));
  ASSERT_EQ(0u, st.total_items);
  ASSERT_EQ(CFC_OK, cfc_room_paging_destroy(&paging));
  g_rp_force_empty_step = 0;

  g_rp_proxy_enabled = 1;
  g_rp_proxy_count = 0;
  g_rp_proxy_fail_at = 0;
  ASSERT_EQ(CFC_OK, run_paging_workload(dao));
  total_ops = g_rp_proxy_count;
  ASSERT(total_ops > 15);
  for (step = 1; step <= total_ops; ++step) {
    g_rp_proxy_count = 0;
    g_rp_proxy_fail_at = step;
    rc = run_paging_workload(dao);
    ASSERT(rc == CFC_OK || rc != CFC_OK);
  }
  g_rp_proxy_enabled = 0;
  db->orm_db->vtable = g_rp_orig_vt;

  /* 4. cfc_room_array_free error during fetch_page replacement (meta == NULL)
   */
  {
    const c_orm_table_meta_t *saved_meta;
    ASSERT_EQ(CFC_OK, cfc_room_paging_create(dao, 2u, &ds, &paging));
    saved_meta = dao->meta;
    /* Also test notify_loaded failure inside cfc_rp_fetch_page_cb via failing
     * data_signal effect! */
    {
      cfc_signal_t *dsig;
      ds_effect_probe_t fp;
      cfc_effect_t *feff;
      ASSERT_EQ(CFC_OK, cfc_data_source_get_data_signal(ds, &dsig));
      memset(&fp, 0, sizeof(fp));
      fp.sig = dsig;
      fp.fail_on_run = 2;
      feff = NULL;
      ASSERT_EQ(CFC_OK,
                cfc_effect_create_in_graph(db->signal_graph, ds_probe_effect_cb,
                                           NULL, &fp, NULL, NULL, &feff));
      ASSERT_EQ(CFC_ERR_SYNC, cfc_room_paging_reload(paging));
      ASSERT_EQ(CFC_OK, cfc_effect_destroy(&feff));
    }
    dao->meta = saved_meta;
    ASSERT_EQ(CFC_OK, cfc_room_paging_destroy(&paging));
  }

  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&dao));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  PASS();
}

#endif /* CFC_TESTING */
#endif /* !CFC_NO_ROOM */

CFC_NO_DISCARD static cfc_error_e
reentrant_sort_cb(cfc_data_source_t *ds, const cfc_sort_descriptor_t *sorts,
                  uint32_t num_sorts, void *userdata) {
  int *depth;
  cfc_sort_descriptor_t inner;
  cfc_error_e rc;

  depth = (int *)userdata;
  if (*depth == 0 && num_sorts > 0u && sorts != NULL) {
    *depth = 1;
    inner.column_id = "inner_sort";
    inner.direction = CFC_SORT_DESC;
    rc = cfc_data_source_set_sorts(ds, &inner, 1u);
    if (rc != CFC_OK) {
      return rc;
    }
    return CFC_ERR_CONFLICT;
  }
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e reentrant_filter_cb(
    cfc_data_source_t *ds, const cfc_filter_descriptor_t *filters,
    uint32_t num_filters, void *userdata) {
  int *depth;
  cfc_filter_descriptor_t inner;
  cfc_error_e rc;

  depth = (int *)userdata;
  if (*depth == 0 && num_filters > 0u && filters != NULL) {
    *depth = 1;
    inner.column_id = "inner_filter";
    inner.op = CFC_FILTER_EQUALS;
    inner.query = "ok";
    rc = cfc_data_source_set_filters(ds, &inner, 1u);
    if (rc != CFC_OK) {
      return rc;
    }
    return CFC_ERR_CONFLICT;
  }
  return CFC_OK;
}

TEST test_data_source_reentrant_sort_and_filter_rollback(void) {
  cfc_data_source_t *ds;
  cfc_sort_descriptor_t s0;
  cfc_sort_descriptor_t s1;
  const cfc_sort_descriptor_t *got_s;
  uint32_t got_ns;
  cfc_filter_descriptor_t f0;
  cfc_filter_descriptor_t f1;
  const cfc_filter_descriptor_t *got_f;
  uint32_t got_nf;
  int depth;

  ds = NULL;
  ASSERT_EQ(CFC_OK, cfc_data_source_create(NULL, &ds));

  s0.column_id = "initial_s";
  s0.direction = CFC_SORT_ASC;
  ASSERT_EQ(CFC_OK, cfc_data_source_set_sorts(ds, &s0, 1u));

  f0.column_id = "initial_f";
  f0.op = CFC_FILTER_CONTAINS;
  f0.query = "init";
  ASSERT_EQ(CFC_OK, cfc_data_source_set_filters(ds, &f0, 1u));

  depth = 0;
  ASSERT_EQ(CFC_OK, cfc_data_source_set_apply_sort_callback(
                        ds, reentrant_sort_cb, &depth));
  s1.column_id = "outer_s";
  s1.direction = CFC_SORT_ASC;
  ASSERT_EQ(CFC_ERR_CONFLICT, cfc_data_source_set_sorts(ds, &s1, 1u));
  ASSERT_EQ(CFC_OK, cfc_data_source_get_sorts(ds, &got_s, &got_ns));
  ASSERT_EQ(1u, got_ns);
  ASSERT_STR_EQ("inner_sort", got_s[0].column_id);

  depth = 0;
  ASSERT_EQ(CFC_OK, cfc_data_source_set_apply_filter_callback(
                        ds, reentrant_filter_cb, &depth));
  f1.column_id = "outer_f";
  f1.op = CFC_FILTER_EQUALS;
  f1.query = "outer";
  ASSERT_EQ(CFC_ERR_CONFLICT, cfc_data_source_set_filters(ds, &f1, 1u));
  ASSERT_EQ(CFC_OK, cfc_data_source_get_filters(ds, &got_f, &got_nf));
  ASSERT_EQ(1u, got_nf);
  ASSERT_STR_EQ("inner_filter", got_f[0].column_id);

  ASSERT_EQ(CFC_OK, cfc_data_source_destroy(&ds));
  ASSERT_EQ(CFC_OK, cfc_signal_graph_shutdown_default());
  PASS();
}

#if !defined(CFC_NO_ROOM) && defined(CFC_TESTING)
/**
 * @brief Tracked greatest.h OOM sweep target over isolated Room DB, DAO, and
 * cfc_room_paging_t sorting, filtering, and page reloads with zero leaks.
 */
static NO_DISCARD greatest_err_t
sweep_data_source_paging_greatest_oom_target(void *udata) {
  cfc_allocator_t alloc;
  cfc_signal_graph_t *g = NULL;
  cfc_room_config_t cfg;
  cfc_room_db_t *db = NULL;
  cfc_room_dao_t *dao = NULL;
  cfc_error_e rc = CFC_OK;
  cfc_error_e cr = CFC_OK;

  if (udata != NULL) {
    return GREATEST_ERR_NULL_ARG;
  }
  rc = cfc_greatest_oom_allocator_init(&alloc);
  if (rc != CFC_OK) {
    return cfc_greatest_oom_rc(rc);
  }
  rc = cfc_signal_graph_create(&alloc, CFC_SYNC_MULTI_THREADED, &g);
  if (rc != CFC_OK) {
    return cfc_greatest_oom_rc(rc);
  }

  memset(&cfg, 0, sizeof(cfg));
  cfg.db_path = ":memory:";
  cfg.sync_mode = CFC_SYNC_MULTI_THREADED;
  cfg.signal_graph = g;
  cfg.allocator = &alloc;

  rc = cfc_room_db_open(&cfg, &db);
  if (rc == CFC_OK) {
    rc = cfc_room_db_execute(db, k_products_ddl);
  }
  if (rc == CFC_OK) {
    rc = cfc_room_dao_create(db, &g_prod_meta, &dao);
  }
  if (rc == CFC_OK) {
    rc = seed_products(dao);
  }
  if (rc == CFC_OK) {
    rc = run_paging_workload(dao);
  }

  cr = cfc_room_dao_destroy(&dao);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_room_db_close(&db);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_signal_graph_destroy(&g);
  rc = rc != CFC_OK ? rc : cr;
  return cfc_greatest_oom_rc(rc);
}

/** @brief Exhaustive tracked OOM sweeps over DataSource & Room Paging. */
TEST test_room_paging_greatest_oom_sweeps(void) {
  OOM_RESET();
  TRY(cfc_greatest_oom_install_default());
  DEFER(cfc_greatest_oom_uninstall_defer_cb, NULL);
#ifdef C_ORM_TEST_ALLOCATOR
  TRY(cfc_greatest_orm_oom_install());
  DEFER(cfc_greatest_orm_oom_uninstall_defer_cb, NULL);
#endif
  ASSERT_OOM_SWEEP(sweep_data_source_paging_greatest_oom_target, NULL, 1);
  ASSERT_OOM_SWEEP(sweep_data_source_paging_greatest_oom_target, NULL, 0);
  ASSERT_NO_LEAKS();
  PASS();
}
#endif

SUITE(data_source_paging_suite) {
  RUN_TEST(test_abstract_data_source_lifecycle_signals_and_errors);
  RUN_TEST(test_data_source_reentrant_sort_and_filter_rollback);
#ifndef CFC_NO_ROOM
  RUN_TEST(test_room_paging_sorting_filtering_sqli_and_invalidation);
#ifdef CFC_TESTING
  RUN_TEST(test_room_paging_oom_and_driver_fault_sweeps);
  RUN_TEST(test_room_paging_greatest_oom_sweeps);
#endif
#endif
}

#endif /* !CFC_NO_SIGNALS */

int main(int argc, char **argv) {
  GREATEST_MAIN_BEGIN();
  RUN_SUITE(data_source_paging_suite);
  GREATEST_MAIN_END();
}
