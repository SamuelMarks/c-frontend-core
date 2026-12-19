/**
 * @file test_forms_faults.c
 * @brief Deterministic OOM sweeps, fault-callback branches, and cleanup /
 * rollback regression tests for Phase 8 Headless Reactive Forms.
 */

/* clang-format off */
#include "test_forms_common.h"
/* clang-format on */

#ifdef CFC_NO_SIGNALS
/** @brief Empty fault suite when built with `CFC_ENABLE_SIGNALS=OFF`. */
SUITE(forms_faults_suite) {}
#else

#ifdef CFC_TESTING

/* ========================================================================== */
/* Suite 5: OOM & Exhaustive Edge-Case Branch Sweeps                          */
/* ========================================================================== */

static CFC_NO_DISCARD cfc_error_e run_forms_oom_workload(void) {
  cfc_form_container_config_t ccfg;
  cfc_wizard_config_t wcfg;
  cfc_form_control_config_t fcfg;
  mock_ui_queue_t uiq;
  async_val_ctx_t actx;
  cfc_wizard_t *wiz;
  cfc_form_group_t *g[5];
  cfc_form_array_t *arr;
  cfc_form_control_t *c;
  cfc_form_node_t node;
  cfc_signal_payload_u v;
  char pid[16];
  int i;
  cfc_error_e rc;
  cfc_error_e dr;

  memset(&uiq, 0, sizeof(uiq));
  memset(&actx, 0, sizeof(actx));
  memset(&fcfg, 0, sizeof(fcfg));
  fcfg.ui_dispatcher.ui_ctx = &uiq;
  fcfg.ui_dispatcher.dispatch_fn = mock_post_to_ui;

  memset(&ccfg, 0, sizeof(ccfg));
  ccfg.owns_children = CFC_TRUE;
  memset(&wcfg, 0, sizeof(wcfg));
  wcfg.owns_groups = CFC_TRUE;

  wiz = NULL;
  rc = cfc_wizard_create(&wcfg, &wiz);
  if (rc != CFC_OK) {
    return rc;
  }

  for (i = 0; i < 5; ++i) {
    g[i] = NULL;
    rc = cfc_form_group_create(&ccfg, &g[i]);
    if (rc != CFC_OK) {
      dr = cfc_wizard_destroy(&wiz);
      return (rc != CFC_OK) ? rc : dr;
    }
    memset(&v, 0, sizeof(v));
    v.str_val = (char *)(size_t)("init");
    c = NULL;
    rc = cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, &fcfg, &c);
    if (rc != CFC_OK) {
      dr = cfc_form_group_destroy(&g[i]);
      dr = cfc_wizard_destroy(&wiz);
      return (rc != CFC_OK) ? rc : dr;
    }
    rc = cfc_form_control_add_validator(c, cfc_validator_required, NULL);
    if (rc != CFC_OK) {
      dr = cfc_form_control_destroy(&c);
      dr = cfc_form_group_destroy(&g[i]);
      dr = cfc_wizard_destroy(&wiz);
      return (rc != CFC_OK) ? rc : dr;
    }
    rc = cfc_form_group_add_control(g[i], "f", c);
    if (rc != CFC_OK) {
      dr = cfc_form_control_destroy(&c);
      dr = cfc_form_group_destroy(&g[i]);
      dr = cfc_wizard_destroy(&wiz);
      return (rc != CFC_OK) ? rc : dr;
    }
    if (i == 0) {
      int k;
      for (k = 0; k < 5; ++k) {
        cfc_form_control_t *extra_c;
        char fnm[16];
        rc = cfc_sprintf_s(fnm, sizeof(fnm), "ef%d", k);
        if (rc != CFC_OK) {
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        extra_c = NULL;
        rc = cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &extra_c);
        if (rc != CFC_OK) {
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        rc = cfc_form_group_add_control(g[i], fnm, extra_c);
        if (rc != CFC_OK) {
          dr = cfc_form_control_destroy(&extra_c);
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
      }
      arr = NULL;
      rc = cfc_form_array_create(&ccfg, &arr);
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      for (k = 0; k < 5; ++k) {
        cfc_form_control_t *ac;
        ac = NULL;
        rc = cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &ac);
        if (rc != CFC_OK) {
          dr = cfc_form_array_destroy(&arr);
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        rc = cfc_form_node_from_control(ac, &node);
        if (rc != CFC_OK) {
          dr = cfc_form_control_destroy(&ac);
          dr = cfc_form_array_destroy(&arr);
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        rc = cfc_form_array_push(arr, node);
        if (rc != CFC_OK) {
          dr = cfc_form_control_destroy(&ac);
          dr = cfc_form_array_destroy(&arr);
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
      }
      rc = cfc_form_node_from_array(arr, &node);
      if (rc != CFC_OK) {
        dr = cfc_form_array_destroy(&arr);
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      rc = cfc_form_group_add_node(g[i], "arr", node);
      if (rc != CFC_OK) {
        dr = cfc_form_array_destroy(&arr);
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }

      /* Exercise set_value, set_error, touched+reset, async completion under
       * OOM */
      v.str_val = (char *)(size_t)("");
      rc = cfc_form_control_set_value(c, v);
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      rc = cfc_form_control_mark_as_touched(c);
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      rc = cfc_form_control_set_error(c, "temp_err");
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      rc = cfc_form_control_reset(c);
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      {
        /* Also exercise add_node / array_push rollback when child is INVALID */
        cfc_form_control_t *inv_c;
        cfc_form_control_t *inv_ac;
        v.str_val = (char *)(size_t)("");
        inv_c = NULL;
        rc = cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &inv_c);
        if (rc != CFC_OK) {
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        rc =
            cfc_form_control_add_validator(inv_c, cfc_validator_required, NULL);
        if (rc != CFC_OK) {
          dr = cfc_form_control_destroy(&inv_c);
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        rc = cfc_form_group_add_control(g[i], "inv_f", inv_c);
        if (rc != CFC_OK) {
          dr = cfc_form_control_destroy(&inv_c);
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        v.str_val = (char *)(size_t)("ok");
        rc = cfc_form_control_set_value(inv_c, v);
        if (rc != CFC_OK) {
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }

        v.str_val = (char *)(size_t)("");
        inv_ac = NULL;
        rc = cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &inv_ac);
        if (rc != CFC_OK) {
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        rc = cfc_form_control_add_validator(inv_ac, cfc_validator_required,
                                            NULL);
        if (rc != CFC_OK) {
          dr = cfc_form_control_destroy(&inv_ac);
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        rc = cfc_form_node_from_control(inv_ac, &node);
        if (rc != CFC_OK) {
          dr = cfc_form_control_destroy(&inv_ac);
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        rc = cfc_form_array_insert_at(arr, 0u, node);
        if (rc != CFC_OK) {
          dr = cfc_form_control_destroy(&inv_ac);
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
        v.str_val = (char *)(size_t)("ok");
        rc = cfc_form_control_set_value(inv_ac, v);
        if (rc != CFC_OK) {
          dr = cfc_form_group_destroy(&g[i]);
          dr = cfc_wizard_destroy(&wiz);
          return rc;
        }
      }
      rc = cfc_form_control_set_async_validator(c, mock_async_validator, &actx);
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      rc = cfc_form_control_validate(c, NULL);
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      rc = cfc_form_control_complete_async_validation(c, actx.last_ticket,
                                                      CFC_FALSE, "async_err");
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      rc = uiq.fn(uiq.arg);
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      rc = cfc_form_control_set_async_validator(c, NULL, NULL);
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
      rc = cfc_form_control_validate(c, NULL);
      if (rc != CFC_OK) {
        dr = cfc_form_group_destroy(&g[i]);
        dr = cfc_wizard_destroy(&wiz);
        return rc;
      }
    }

    rc = cfc_sprintf_s(pid, sizeof(pid), "p%d", i);
    if (rc != CFC_OK) {
      dr = cfc_form_group_destroy(&g[i]);
      dr = cfc_wizard_destroy(&wiz);
      return rc;
    }
    rc = cfc_wizard_add_page(wiz, pid, g[i]);
    if (rc != CFC_OK) {
      dr = cfc_form_group_destroy(&g[i]);
      dr = cfc_wizard_destroy(&wiz);
      return rc;
    }
  }

  /* Exercise wizard navigation & reset under OOM */
  rc = cfc_wizard_next(wiz);
  if (rc != CFC_OK) {
    dr = cfc_wizard_destroy(&wiz);
    return rc;
  }
  rc = cfc_wizard_prev(wiz);
  if (rc != CFC_OK) {
    dr = cfc_wizard_destroy(&wiz);
    return rc;
  }
  rc = cfc_wizard_go_to_index(wiz, 2u);
  if (rc != CFC_OK) {
    dr = cfc_wizard_destroy(&wiz);
    return rc;
  }
  rc = cfc_wizard_reset(wiz);
  if (rc != CFC_OK) {
    dr = cfc_wizard_destroy(&wiz);
    return rc;
  }

  dr = cfc_wizard_destroy(&wiz);
  return dr;
}

/** @brief Tracked greatest.h OOM sweep target over run_forms_oom_workload. */
static NO_DISCARD greatest_err_t sweep_forms_greatest_oom_target(void *udata) {
  cfc_error_e rc = CFC_OK;
  cfc_error_e sr = CFC_OK;

  if (udata != NULL) {
    return GREATEST_ERR_NULL_ARG;
  }
  rc = run_forms_oom_workload();
  sr = cfc_signal_graph_shutdown_default();
  if (rc == CFC_OK && sr != CFC_OK) {
    rc = sr;
  }
  return cfc_greatest_oom_rc(rc);
}

TEST test_forms_oom_sweeps(void) {
  int step;
  cfc_error_e rc;

  for (step = 0; step < 650; ++step) {
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, step));
    rc = run_forms_oom_workload();
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
    if (rc == CFC_OK) {
      break;
    }
    ASSERT_EQ(CFC_ERR_NOMEM, rc);
  }
  ASSERT(step > 20 && step < 650);

  /* Leak-verified greatest.h tracked OOM sweep across FormControl/Group/Wizard
   */
  ASSERT_ENUM_EQ(CFC_OK, cfc_signal_graph_shutdown_default(),
                 cfc_greatest_error_str);
  OOM_RESET();
  TRY(cfc_greatest_oom_install_default());
  DEFER(cfc_greatest_oom_uninstall_defer_cb, NULL);
  ASSERT_OOM_SWEEP(sweep_forms_greatest_oom_target, NULL, 1);
  ASSERT_NO_LEAKS();
  TRY(cfc_greatest_oom_uninstall_default());

#ifndef CFC_NO_ROOM
  /* OOM on cfc_validator_orm_column & cfc_form_group_validate_orm_meta */
  {
    cfc_form_group_t *grp;
    cfc_form_control_t *ctrl;
    cfc_signal_payload_u v;
    cfc_validator_orm_column_args_t args;
    cfc_bool_e ok;

    ASSERT_EQ(CFC_OK, init_emp_orm_meta());
    memset(&v, 0, sizeof(v));
    v.str_val = (char *)(size_t)("Jane");
    ctrl = NULL;
    ASSERT_EQ(CFC_OK,
              cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &ctrl));
    args.meta = &g_emp_meta;
    args.column_name = "name";
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 0));
    ASSERT_EQ(CFC_ERR_NOMEM,
              cfc_validator_orm_column(ctrl, v, &args, &ok, NULL));
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());

    grp = NULL;
    ASSERT_EQ(CFC_OK, cfc_form_group_create(NULL, &grp));
    ASSERT_EQ(CFC_OK, cfc_form_group_add_control(grp, "name", ctrl));
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 0));
    ASSERT_EQ(CFC_ERR_NOMEM,
              cfc_form_group_validate_orm_meta(grp, &g_emp_meta, &ok));
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());

    ASSERT_EQ(CFC_OK, cfc_form_group_destroy(&grp));
    ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&ctrl));
  }
#endif

  PASS();
}

#endif /* CFC_TESTING */

/* ========================================================================== */
/* Suite 6: Exhaustive Edge-Case & Fault-Callback Branch Verification         */
/* ========================================================================== */

typedef struct fault_ctrl_ctx {
  cfc_error_e free_err;
  cfc_error_e eq_err;
  cfc_error_e dtor_err;
  cfc_error_e val_err;
  cfc_bool_e val_empty_msg;
  cfc_bool_e val_null_msg;
  int dtor_count;
} fault_ctrl_ctx_t;

static CFC_NO_DISCARD cfc_error_e fault_malloc_cb(void *ctx, size_t size,
                                                  void **out_ptr) {
  return cfc_malloc(size + ((size_t)(ctx == (void *)out_ptr) * 0u), out_ptr);
}

static CFC_NO_DISCARD cfc_error_e fault_realloc_cb(void *ctx, void *ptr,
                                                   size_t new_size,
                                                   void **out_ptr) {
  return cfc_realloc(ptr, new_size + ((size_t)(ctx == ptr) * 0u), out_ptr);
}

static CFC_NO_DISCARD cfc_error_e fault_free_cb(void *ctx, void *ptr) {
  fault_ctrl_ctx_t *fc;
  cfc_error_e rc;
  fc = (fault_ctrl_ctx_t *)ctx;
  rc = cfc_free(&ptr);
  if (fc != NULL && fc->free_err != CFC_OK) {
    return fc->free_err;
  }
  return rc;
}

static CFC_NO_DISCARD cfc_error_e fault_eq_cb(cfc_signal_payload_u a,
                                              cfc_signal_payload_u b,
                                              cfc_bool_e *out_eq) {
  if (a.i32_val == -999 || b.i32_val == -999) {
    return CFC_ERR_IO;
  }
  *out_eq = (a.i32_val == b.i32_val) ? CFC_TRUE : CFC_FALSE;
  return CFC_OK;
}

static fault_ctrl_ctx_t *g_active_fault_ctx = NULL;

static CFC_NO_DISCARD cfc_error_e fault_ptr_dtor_cb(cfc_signal_payload_u val) {
  if (val.ptr_val != NULL && g_active_fault_ctx != NULL) {
    g_active_fault_ctx->dtor_count += 1;
    if (g_active_fault_ctx->dtor_err != CFC_OK) {
      return g_active_fault_ctx->dtor_err;
    }
  }
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e fault_sync_validator_cb(
    cfc_form_control_t *ctrl, cfc_signal_payload_u value, void *userdata,
    cfc_bool_e *out_valid, const char **out_error_msg) {
  fault_ctrl_ctx_t *fc;
  fc = (fault_ctrl_ctx_t *)userdata;
  if (fc->val_err != CFC_OK) {
    return (cfc_error_e)((int)fc->val_err +
                         (((ctrl == NULL) + (value.i32_val == 0)) * 0));
  }
  if (fc->val_null_msg == CFC_TRUE) {
    *out_valid = CFC_FALSE;
    if (out_error_msg != NULL) {
      *out_error_msg = NULL;
    }
    return CFC_OK;
  }
  if (fc->val_empty_msg == CFC_TRUE) {
    *out_valid = CFC_FALSE;
    if (out_error_msg != NULL) {
      *out_error_msg = "";
    }
    return CFC_OK;
  }
  *out_valid = CFC_TRUE;
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e unreg_fail_reg_change_cb(void *widget,
                                                           cfc_cva_change_cb cb,
                                                           void *userdata) {
  if (cb == NULL) {
    return CFC_ERR_IO;
  }
  return mock_cva_reg_change(widget, cb, userdata);
}

static CFC_NO_DISCARD cfc_error_e min_cva_write_cb(void *widget,
                                                   cfc_signal_payload_u val) {
  int *cnt;
  cnt = (int *)widget;
  *cnt += 1 + ((val.i32_val == 0) * 0);
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e
reentrant_cva_write_cb(void *widget, cfc_signal_payload_u val) {
  cfc_form_control_t *c;
  c = (cfc_form_control_t *)widget;
  val.i32_val += 1;
  return cfc_form_control_set_value(c, val);
}

static CFC_NO_DISCARD cfc_error_e int_cva_write_cb(void *widget,
                                                   cfc_signal_payload_u val) {
  mock_cva_widget_t *w;
  w = (mock_cva_widget_t *)widget;
  w->write_count += 1 + ((val.i32_val == 0) * 0);
  if (w->write_err != CFC_OK) {
    return w->write_err;
  }
  return CFC_OK;
}

TEST test_forms_exhaustive_branches(void) {
  cfc_bool_e ok;
  cfc_signal_payload_u v;
  cfc_form_control_t *ctrl;
  cfc_form_control_t *f32c;
  cfc_form_control_t *f64c;
  cfc_form_control_t *ptrc;
  cfc_form_control_config_t fcfg;
  cfc_form_container_config_t ccfg;
  cfc_wizard_config_t wcfg;
  cfc_allocator_t bad_alloc;
  fault_ctrl_ctx_t fctx;
  cfc_form_status_e st;
  const char *msg;
  cfc_cva_t min_cva;
  mock_cva_widget_t w;
  cfc_cva_t full_cva;
  mock_ui_queue_t uiq;
  async_val_ctx_t actx;
  int min_writes;
  int dummy_a;
  int dummy_b;
  int dummy_c;
  cfc_form_group_t *grp;
  cfc_form_group_t *subg;
  cfc_form_array_t *arr;
  cfc_wizard_t *wiz;
  cfc_form_node_t node;
  cfc_signal_t *sig;
  size_t cnt;

  /* 1. Remaining email & pattern matcher branches */
  memset(&v, 0, sizeof(v));
  ctrl = NULL;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &ctrl));
  v.str_val = (char *)(size_t)("a+b_0@Ex1.Co");
  ASSERT_EQ(CFC_OK, cfc_validator_email(ctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);
  v.str_val = (char *)(size_t)("Alice@Ex1.Co");
  ASSERT_EQ(CFC_OK, cfc_validator_email(ctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_TRUE, ok);
  v.str_val = (char *)(size_t)("a\x7f@Ex1.Co");
  ASSERT_EQ(CFC_OK, cfc_validator_email(ctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("a@b.c-");
  ASSERT_EQ(CFC_OK, cfc_validator_email(ctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("a@b/c.com");
  ASSERT_EQ(CFC_OK, cfc_validator_email(ctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("a@b:c.com");
  ASSERT_EQ(CFC_OK, cfc_validator_email(ctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("a@b_c.com");
  ASSERT_EQ(CFC_OK, cfc_validator_email(ctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("a@b~c.com");
  ASSERT_EQ(CFC_OK, cfc_validator_email(ctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);
  v.str_val = (char *)(size_t)("a@b."
                               "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
                               "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
  ASSERT_EQ(CFC_OK, cfc_validator_email(ctrl, v, NULL, &ok, &msg));
  ASSERT_EQ(CFC_FALSE, ok);

  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[\\d\\s-]+$", "1 \t\r\n-", &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[\\d\\s-]+$", "x", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[\\w]+$", "Az09_", &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[\\w]+$", "/", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[\\w]+$", ":", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[\\w]+$", "[", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[\\w]+$", "~", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[0-9]$", "/", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[0-9]$", ":", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("[\\d-", "1", &ok));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("[a-", "a", &ok));
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[a-]$", "-", &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("^[\\d-z]$", "1", &ok));
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^[\\d-]$", "-", &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("^[a-\\d]$", "a", &ok));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("^[a-\\w]$", "a", &ok));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_pattern_match("^[a-\\s]$", "a", &ok));
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^\\w+$", "Az_9", &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^\\d+$", "a", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^\\w+$", "/", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^\\w+$", ":", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^\\w+$", "[", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^\\w+$", "~", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^\\s+$", " \t\r\n", &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^\\s+$", "x", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("a$b", "a$b", &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("a$", "abc", &ok));
  ASSERT_EQ(CFC_FALSE, ok);
  ASSERT_EQ(CFC_OK, cfc_pattern_match("^a?b$", "b", &ok));
  ASSERT_EQ(CFC_TRUE, ok);

  /* STRING NULL vs NULL, NULL vs non-NULL, non-NULL vs NULL equality */
  v.str_val = NULL;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ctrl, v));
  v.str_val = (char *)(size_t)("hi");
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ctrl, v));
  v.str_val = NULL;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ctrl, v));
  ASSERT_EQ(CFC_OK, cfc_form_control_set_error(ctrl, ""));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&ctrl));

  /* 2. FLOAT32, FLOAT64, POINTER equality/release & invalid create args */
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_form_control_create(v, (cfc_signal_type_e)-1, NULL, &ctrl));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_form_control_create(v, (cfc_signal_type_e)99, NULL, &ctrl));
  memset(&bad_alloc, 0, sizeof(bad_alloc));
  memset(&fcfg, 0, sizeof(fcfg));
  fcfg.allocator = &bad_alloc;
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_INT32, &fcfg, &ctrl));
  bad_alloc.malloc_fn = fault_malloc_cb;
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_INT32, &fcfg, &ctrl));
  bad_alloc.realloc_fn = fault_realloc_cb;
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_INT32, &fcfg, &ctrl));

  memset(&v, 0, sizeof(v));
  v.f32_val = 2.0f;
  f32c = NULL;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_FLOAT32, NULL, &f32c));
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(f32c, v));
  v.f32_val = 1.0f;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(f32c, v));
  v.f32_val = 3.0f;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(f32c, v));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&f32c));

  memset(&v, 0, sizeof(v));
  v.f64_val = 2.0;
  f64c = NULL;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_FLOAT64, NULL, &f64c));
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(f64c, v));
  v.f64_val = 1.0;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(f64c, v));
  v.f64_val = 3.0;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(f64c, v));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&f64c));

  /* POINTER with NULL and non-NULL initial + dtor + dtor error */
  memset(&fctx, 0, sizeof(fctx));
  g_active_fault_ctx = &fctx;
  memset(&fcfg, 0, sizeof(fcfg));
  fcfg.destructor_fn = fault_ptr_dtor_cb;
  memset(&v, 0, sizeof(v));
  v.ptr_val = NULL;
  ptrc = NULL;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_POINTER, &fcfg, &ptrc));
  ASSERT_EQ(CFC_OK, cfc_form_control_reset(ptrc));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&ptrc));

  v.ptr_val = &dummy_a;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_POINTER, &fcfg, &ptrc));
  /* Reset while current == initial -> does NOT invoke dtor on initial */
  ASSERT_EQ(CFC_OK, cfc_form_control_reset(ptrc));
  ASSERT_EQ(0, fctx.dtor_count);
  v.ptr_val = &dummy_b;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ptrc, v));
  ASSERT_EQ(0, fctx.dtor_count);
  /* Second set_value frees dummy_b via dtor; test dtor error then success */
  fctx.dtor_err = CFC_ERR_IO;
  v.ptr_val = &dummy_c;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_set_value(ptrc, v));
  fctx.dtor_err = CFC_OK;
  /* Reset when current != initial invokes dtor; test dtor error on reset */
  v.ptr_val = &dummy_b;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ptrc, v));
  fctx.dtor_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_reset(ptrc));
  fctx.dtor_err = CFC_OK;
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&ptrc));
  /* POINTER without dtor */
  v.ptr_val = &dummy_a;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_POINTER, NULL, &ptrc));
  v.ptr_val = &dummy_b;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ptrc, v));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&ptrc));
  g_active_fault_ctx = NULL;

  /* 3. Fault allocator free_fn, equality_fn, validator_fn, CVA & async edges */
  memset(&fctx, 0, sizeof(fctx));
  memset(&uiq, 0, sizeof(uiq));
  memset(&actx, 0, sizeof(actx));
  bad_alloc.ctx = &fctx;
  bad_alloc.malloc_fn = fault_malloc_cb;
  bad_alloc.realloc_fn = fault_realloc_cb;
  bad_alloc.free_fn = fault_free_cb;
  memset(&fcfg, 0, sizeof(fcfg));
  fcfg.allocator = &bad_alloc;
  fcfg.equality_fn = fault_eq_cb;
  fcfg.ui_dispatcher.ui_ctx = &uiq;
  fcfg.ui_dispatcher.dispatch_fn = mock_post_to_ui;
  memset(&v, 0, sizeof(v));
  v.i32_val = 10;
  ctrl = NULL;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_INT32, &fcfg, &ctrl));

  /* equality_fn returning error */
  v.i32_val = -999;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_set_value(ctrl, v));

  /* free_fn returning error when freeing old_err */
  ASSERT_EQ(CFC_OK, cfc_form_control_set_error(ctrl, "first_err"));
  fctx.free_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_set_error(ctrl, "second_err"));
  fctx.free_err = CFC_OK;

  /* Validator error, empty validator error msg, validate with non-NULL &st */
  ASSERT_EQ(CFC_OK, cfc_form_control_add_validator(
                        ctrl, fault_sync_validator_cb, &fctx));
  ASSERT_EQ(CFC_OK, cfc_form_control_validate(ctrl, &st));
  ASSERT_EQ(CFC_FORM_VALID, st);
  fctx.val_empty_msg = CFC_TRUE;
  ASSERT_EQ(CFC_OK, cfc_form_control_validate(ctrl, &st));
  ASSERT_EQ(CFC_FORM_INVALID, st);
  ASSERT_EQ(CFC_OK, cfc_form_control_get_error(ctrl, &msg));
  ASSERT_STR_EQ("Validation failed", msg);
  fctx.val_empty_msg = CFC_FALSE;
  fctx.val_null_msg = CFC_TRUE;
  ASSERT_EQ(CFC_OK, cfc_form_control_validate(ctrl, &st));
  ASSERT_EQ(CFC_FORM_INVALID, st);
  fctx.val_null_msg = CFC_FALSE;
  fctx.val_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_validate(ctrl, &st));
  fctx.val_err = CFC_OK;

  /* Async completion: NULL & empty error_msg on failure, NULL error_msg on
   * success via UI queue, and while control is DISABLED */
  ASSERT_EQ(CFC_OK, cfc_form_control_set_async_validator(
                        ctrl, mock_async_validator, &actx));
  ASSERT_EQ(CFC_OK, cfc_form_control_validate(ctrl, &st));
  ASSERT_EQ(CFC_FORM_PENDING, st);
  ASSERT_EQ(CFC_OK, cfc_form_control_complete_async_validation(
                        ctrl, actx.last_ticket, CFC_FALSE, ""));
  ASSERT_EQ(CFC_OK, uiq.fn(uiq.arg));
  ASSERT_EQ(CFC_OK, cfc_form_control_get_error(ctrl, &msg));
  ASSERT_STR_EQ("Async validation failed", msg);

  ASSERT_EQ(CFC_OK, cfc_form_control_validate(ctrl, NULL));
  ASSERT_EQ(CFC_OK, cfc_form_control_complete_async_validation(
                        ctrl, actx.last_ticket, CFC_FALSE, NULL));
  ASSERT_EQ(CFC_OK, uiq.fn(uiq.arg));
  {
    /* Direct async completion without ui_dispatcher with empty error_msg "" */
    cfc_form_control_t *direct_c;
    direct_c = NULL;
    ASSERT_EQ(CFC_OK, cfc_form_control_create(v, CFC_SIGNAL_TYPE_INT32, NULL,
                                              &direct_c));
    ASSERT_EQ(CFC_OK, cfc_form_control_set_async_validator(
                          direct_c, mock_async_validator, &actx));
    ASSERT_EQ(CFC_OK, cfc_form_control_validate(direct_c, NULL));
    ASSERT_EQ(CFC_OK, cfc_form_control_complete_async_validation(
                          direct_c, actx.last_ticket, CFC_FALSE, ""));
    ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&direct_c));
  }

  ASSERT_EQ(CFC_OK, cfc_form_control_validate(ctrl, NULL));
  ASSERT_EQ(CFC_OK, cfc_form_control_disable(ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_control_complete_async_validation(
                        ctrl, actx.last_ticket, CFC_TRUE, NULL));
  ASSERT_EQ(CFC_OK, uiq.fn(uiq.arg));
  ASSERT_EQ(CFC_OK, cfc_form_control_enable(ctrl));
  /* enable when already enabled */
  ASSERT_EQ(CFC_OK, cfc_form_control_enable(ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_control_set_async_validator(ctrl, NULL, NULL));

  /* Minimal CVA (no disabled/change/touch callbacks) + bind while disabled +
   * full CVA error paths on set_value / on_change / unbind */
  min_writes = 0;
  memset(&min_cva, 0, sizeof(min_cva));
  min_cva.widget = &min_writes;
  min_cva.write_value_fn = min_cva_write_cb;
  ASSERT_EQ(CFC_OK, cfc_form_control_disable(ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_control_bind_cva(ctrl, &min_cva));
  ASSERT_EQ(CFC_OK, cfc_form_control_disable(ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_control_enable(ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_control_bind_cva(ctrl, NULL));

  /* Re-entrant write_value_fn calling set_value while in_cva_update == TRUE */
  memset(&min_cva, 0, sizeof(min_cva));
  min_cva.widget = ctrl;
  min_cva.write_value_fn = reentrant_cva_write_cb;
  ASSERT_EQ(CFC_OK, cfc_form_control_bind_cva(ctrl, &min_cva));
  ASSERT_EQ(CFC_OK, cfc_form_control_bind_cva(ctrl, NULL));

  memset(&w, 0, sizeof(w));
  memset(&full_cva, 0, sizeof(full_cva));
  full_cva.widget = &w;
  full_cva.write_value_fn = int_cva_write_cb;
  full_cva.register_on_change_fn = unreg_fail_reg_change_cb;
  full_cva.register_on_touched_fn = mock_cva_reg_touch;
  full_cva.set_disabled_state_fn = mock_cva_set_disabled;
  ASSERT_EQ(CFC_OK, cfc_form_control_disable(ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_control_bind_cva(ctrl, &full_cva));
  ASSERT_EQ(CFC_TRUE, w.is_disabled);
  ASSERT_EQ(CFC_OK, cfc_form_control_enable(ctrl));
  w.write_err = CFC_ERR_IO;
  v.i32_val = 77;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_set_value(ctrl, v));
  w.write_err = CFC_OK;
  fctx.val_err = CFC_ERR_IO;
  v.i32_val = 88;
  ASSERT_EQ(CFC_ERR_IO, w.on_change(v, w.change_ud));
  fctx.val_err = CFC_OK;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_bind_cva(ctrl, NULL));

  /* set_debounce_ms edge cases */
  ASSERT_EQ(CFC_OK, cfc_form_control_set_debounce_ms(ctrl, 0u));
  ASSERT_EQ(CFC_OK, cfc_form_control_set_debounce_ms(ctrl, 100u));
  v.i32_val = 99;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ctrl, v));
  ASSERT_EQ(CFC_OK, cfc_form_control_set_debounce_ms(ctrl, 50u));
  ASSERT_EQ(CFC_OK, cfc_form_control_set_debounce_ms(ctrl, 0u));

  /* 4. FormGroup, FormArray & Wizard NULL guards, array cycle, disabled wizard
   * page, non-owning wizard, and error percolation through validate_all */
  memset(&ccfg, 0, sizeof(ccfg));
  ccfg.allocator = &bad_alloc;
  bad_alloc.free_fn = NULL;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_create(&ccfg, &grp));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_create(&ccfg, &arr));
  memset(&wcfg, 0, sizeof(wcfg));
  wcfg.allocator = &bad_alloc;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_create(&wcfg, &wiz));
  bad_alloc.free_fn = fault_free_cb;

  grp = NULL;
  subg = NULL;
  arr = NULL;
  ASSERT_EQ(CFC_OK, cfc_form_group_create(NULL, &grp));
  ASSERT_EQ(CFC_OK, cfc_form_group_create(NULL, &subg));
  ASSERT_EQ(CFC_OK, cfc_form_array_create(NULL, &arr));

  /* Cycle through FormArray: grp -> arr -> subg, then trying subg -> grp! */
  ASSERT_EQ(CFC_OK, cfc_form_node_from_group(subg, &node));
  ASSERT_EQ(CFC_OK, cfc_form_array_push(arr, node));
  ASSERT_EQ(CFC_OK, cfc_form_node_from_array(arr, &node));
  ASSERT_EQ(CFC_OK, cfc_form_group_add_node(grp, "arr", node));
  ASSERT_EQ(CFC_OK, cfc_form_node_from_group(grp, &node));
  ASSERT_EQ(CFC_ERR_CYCLE, cfc_form_group_add_node(subg, "cycle", node));

  /* NULL / invalid parameter guards across FormGroup, FormArray, Wizard */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_create(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_destroy(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_add_node(NULL, "a", node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_add_node(grp, NULL, node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_add_node(grp, "", node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_add_control(grp, "x", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_remove(NULL, "a"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_remove(grp, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_remove(grp, ""));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_node(NULL, "a", &node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_node(grp, NULL, &node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_node(grp, "a", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_control(NULL, "a", &ptrc));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_control(grp, NULL, &ptrc));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_control(grp, "a", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_status(NULL, &st));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_status(grp, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_is_valid(NULL, &ok));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_is_valid(grp, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_validate_all(NULL, &st));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_mark_all_as_touched(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_reset(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_status_signal(NULL, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_status_signal(grp, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_is_valid_signal(NULL, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_group_get_is_valid_signal(grp, NULL));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_create(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_destroy(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_insert_at(NULL, 0u, node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_insert_at(arr, 99u, node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_push(NULL, node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_remove_at(NULL, 0u));
  ASSERT_EQ(CFC_ERR_NOT_FOUND, cfc_form_array_remove_at(arr, 99u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_clear(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_get_node(NULL, 0u, &node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_get_node(arr, 0u, NULL));
  ASSERT_EQ(CFC_ERR_NOT_FOUND, cfc_form_array_get_node(arr, 99u, &node));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_count(NULL, &cnt));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_count(arr, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_get_status(NULL, &st));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_get_status(arr, NULL));
  ASSERT_EQ(CFC_OK, cfc_form_array_get_status(arr, &st));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_validate_all(NULL, &st));
  ASSERT_EQ(CFC_OK, cfc_form_array_validate_all(arr, &st));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_mark_all_as_touched(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_reset(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_get_status_signal(NULL, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_form_array_get_status_signal(arr, NULL));

  /* Attach ctrl into subg (inside arr inside grp) and test validator error
   * percolation through array_validate_all / group_validate_all / wizard_next!
   */
  ASSERT_EQ(CFC_OK, cfc_form_group_add_control(subg, "c", ctrl));
  wiz = NULL;
  /* Non-owning wizard (`config == NULL` -> `owns_groups == CFC_FALSE`) */
  ASSERT_EQ(CFC_OK, cfc_wizard_create(NULL, &wiz));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_create(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_destroy(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_add_page(NULL, "p", grp));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_add_page(wiz, NULL, grp));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_add_page(wiz, "", grp));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_add_page(wiz, "p", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_page_count(NULL, &cnt));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_page_count(wiz, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_current_page(NULL, NULL, NULL, NULL));
  ASSERT_EQ(CFC_ERR_NOT_FOUND,
            cfc_wizard_get_current_page(wiz, NULL, NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_is_complete(NULL, &ok));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_is_complete(wiz, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_next(NULL));
  ASSERT_EQ(CFC_ERR_EMPTY_STACK, cfc_wizard_next(wiz));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_prev(NULL));
  ASSERT_EQ(CFC_ERR_EMPTY_STACK, cfc_wizard_prev(wiz));
  ASSERT_EQ(CFC_OK, cfc_wizard_reset(wiz));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_go_to_index(NULL, 0u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_reset(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_current_index_signal(NULL, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_current_index_signal(wiz, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_can_next_signal(NULL, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_can_next_signal(wiz, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_can_prev_signal(NULL, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_can_prev_signal(wiz, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_is_complete_signal(NULL, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_wizard_get_is_complete_signal(wiz, NULL));

  ASSERT_EQ(CFC_OK, cfc_wizard_add_page(wiz, "p0", grp));
  ASSERT_EQ(CFC_OK, cfc_wizard_get_current_page(wiz, NULL, NULL, NULL));

  /* Validator error percolating out of array, group, and wizard_next */
  fctx.val_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_array_validate_all(arr, &st));
  ASSERT_EQ(CFC_ERR_IO, cfc_form_group_validate_all(grp, &st));
  ASSERT_EQ(CFC_ERR_IO, cfc_wizard_next(wiz));
  fctx.val_err = CFC_OK;

#ifdef CFC_TESTING
  /* OOM inside mark_all_as_touched on array, group, and wizard_next */
  fctx.val_null_msg = CFC_TRUE;
  ASSERT_EQ(CFC_OK, cfc_form_control_validate(ctrl, NULL));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 0));
  ASSERT_EQ(CFC_ERR_NOMEM, cfc_form_array_mark_all_as_touched(arr));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
  ASSERT_EQ(CFC_OK, cfc_form_control_reset(ctrl));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 0));
  ASSERT_EQ(CFC_ERR_NOMEM, cfc_form_group_mark_all_as_touched(subg));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
  ASSERT_EQ(CFC_OK, cfc_form_control_reset(ctrl));
  fctx.val_null_msg = CFC_TRUE;
  ASSERT_EQ(CFC_OK, cfc_form_control_validate(ctrl, NULL));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 1));
  ASSERT_EQ(CFC_ERR_NOMEM, cfc_wizard_next(wiz));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
  fctx.val_null_msg = CFC_FALSE;
  ASSERT_EQ(CFC_OK, cfc_form_control_validate(ctrl, NULL));
#endif

  /* Disabled page group advances cleanly in wizard! */
  ASSERT_EQ(CFC_OK, cfc_form_control_disable(ctrl));
  ASSERT_EQ(CFC_OK, cfc_wizard_next(wiz));
  ASSERT_EQ(CFC_OK, cfc_wizard_is_complete(wiz, &ok));
  ASSERT_EQ(CFC_TRUE, ok);
  ASSERT_EQ(CFC_OK, cfc_form_control_enable(ctrl));

  /* Destroy non-owning wizard & containers cleanly */
  ASSERT_EQ(CFC_OK, cfc_wizard_destroy(&wiz));
  ASSERT_EQ(CFC_OK, cfc_form_group_destroy(&grp));
  ASSERT_EQ(CFC_OK, cfc_form_array_destroy(&arr));
  ASSERT_EQ(CFC_OK, cfc_form_group_destroy(&subg));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&ctrl));

#ifndef CFC_NO_ROOM
  /* 5. Exhaustive c_orm column/group nullable, relation & non-control edges */
  {
    c_orm_table_meta_t custom_meta;
    c_orm_column_meta_t cols[6];
    c_orm_relation_meta_t rels[3];
    cfc_validator_orm_column_args_t cargs;
    cfc_form_control_t *cs;
    cfc_form_control_t *cb;
    cfc_form_group_t *og;
    cfc_form_group_t *child_g;

    ASSERT_EQ(CFC_OK, init_emp_orm_meta());
    memset(cols, 0, sizeof(cols));
    cols[0] = g_emp_cols[1]; /* non-nullable INT32 "company_id" */
    cols[1] = g_emp_cols[3]; /* nullable CHAR_FIXED "code" */
    cols[2] = g_emp_cols[5]; /* INT64 "salary", make nullable */
    cols[2].is_nullable = true;
    cols[3] = g_emp_cols[7]; /* DOUBLE "bonus", make nullable */
    cols[3].is_nullable = true;
    cols[4] = g_emp_cols[8]; /* BOOL "active", make nullable */
    cols[4].is_nullable = true;
    cols[5].name = "blob_col";
    cols[5].type = C_ORM_TYPE_BLOB;
    cols[5].is_nullable = true;

    memset(rels, 0, sizeof(rels));
    rels[0].type = C_ORM_RELATION_ONE_TO_MANY;
    rels[0].foreign_key = "company_id";
    rels[1] = g_emp_rels[0]; /* BELONGS_TO "company_id" */

    memset(&custom_meta, 0, sizeof(custom_meta));
    custom_meta.name = "emp_custom";
    custom_meta.columns = cols;
    custom_meta.num_columns = 6u;
    custom_meta.relations = rels;
    custom_meta.num_relations = 2u;
    custom_meta.struct_size = 0u;

    memset(&v, 0, sizeof(v));
    cs = NULL;
    cb = NULL;
    ASSERT_EQ(CFC_OK,
              cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &cs));
    ASSERT_EQ(CFC_OK,
              cfc_form_control_create(v, CFC_SIGNAL_TYPE_BOOL, NULL, &cb));

    cargs.meta = &custom_meta;
    cargs.column_name = NULL;
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_validator_orm_column(cs, v, &cargs, &ok, &msg));
    cargs.column_name = "code";
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_validator_orm_column(cs, v, &cargs, &ok, &msg));
    og = NULL;
    ASSERT_EQ(CFC_OK, cfc_form_group_create(NULL, &og));
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_form_group_validate_orm_meta(og, &custom_meta, &ok));

    custom_meta.struct_size = sizeof(orm_employee_form_t);
    /* NULL & empty string on nullable text column, plus FK column itself */
    v.str_val = NULL;
    ASSERT_EQ(CFC_OK, cfc_validator_orm_column(cs, v, &cargs, &ok, &msg));
    ASSERT_EQ(CFC_TRUE, ok);
    v.str_val = (char *)(size_t)("");
    ASSERT_EQ(CFC_OK, cfc_validator_orm_column(cs, v, &cargs, &ok, &msg));
    ASSERT_EQ(CFC_TRUE, ok);
    cargs.column_name = "company_id";
    v.str_val = (char *)(size_t)("5");
    ASSERT_EQ(CFC_OK, cfc_validator_orm_column(cs, v, &cargs, &ok, &msg));
    ASSERT_EQ(CFC_TRUE, ok);
    cargs.column_name = "code";
    /* NULL string & valid string on nullable INT64 column */
    cargs.column_name = "salary";
    v.str_val = NULL;
    ASSERT_EQ(CFC_OK, cfc_validator_orm_column(cs, v, &cargs, &ok, &msg));
    ASSERT_EQ(CFC_FALSE, ok);
    v.str_val = (char *)(size_t)("42");
    ASSERT_EQ(CFC_OK, cfc_validator_orm_column(cs, v, &cargs, &ok, &msg));
    ASSERT_EQ(CFC_TRUE, ok);
    /* NULL string & valid string on nullable DOUBLE column */
    cargs.column_name = "bonus";
    v.str_val = NULL;
    ASSERT_EQ(CFC_OK, cfc_validator_orm_column(cs, v, &cargs, &ok, &msg));
    ASSERT_EQ(CFC_FALSE, ok);
    v.str_val = (char *)(size_t)("42.5");
    ASSERT_EQ(CFC_OK, cfc_validator_orm_column(cs, v, &cargs, &ok, &msg));
    ASSERT_EQ(CFC_TRUE, ok);
    /* Nullable BOOL column & BLOB column */
    cargs.column_name = "active";
    v.bool_val = CFC_FALSE;
    ASSERT_EQ(CFC_OK, cfc_validator_orm_column(cb, v, &cargs, &ok, &msg));
    ASSERT_EQ(CFC_TRUE, ok);
    cargs.column_name = "blob_col";
    ASSERT_EQ(CFC_OK, cfc_validator_orm_column(cs, v, &cargs, &ok, &msg));
    ASSERT_EQ(CFC_TRUE, ok);

    /* validate_orm_meta with missing FK control (company_id absent from group,
     * c_orm_validate fails BELONGS_TO), validator error, OOM on set_error,
     * valid schema with extra invalid control, & non-control entry */
    v.str_val = (char *)(size_t)("123456"); /* exceeds code fixed_length 5 */
    ASSERT_EQ(CFC_OK, cfc_form_control_set_value(cs, v));
    ASSERT_EQ(CFC_OK, cfc_form_group_add_control(og, "code", cs));
#ifdef CFC_TESTING
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 1));
    ASSERT_EQ(CFC_ERR_NOMEM,
              cfc_form_group_validate_orm_meta(og, &custom_meta, &ok));
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
#endif
    ASSERT_EQ(CFC_OK, cfc_form_group_validate_orm_meta(og, &custom_meta, &ok));
    ASSERT_EQ(CFC_FALSE, ok);

    {
      cfc_form_control_t *cfk;
      cfc_form_control_t *cextra;
      memset(&v, 0, sizeof(v));
      v.i32_val = 0;
      cfk = NULL;
      ASSERT_EQ(CFC_OK,
                cfc_form_control_create(v, CFC_SIGNAL_TYPE_INT32, NULL, &cfk));
      ASSERT_EQ(CFC_OK, cfc_form_group_add_control(og, "company_id", cfk));
      v.str_val = (char *)(size_t)("123");
      ASSERT_EQ(CFC_OK, cfc_form_control_set_value(cs, v));
#ifdef CFC_TESTING
      /* OOM when setting BELONGS_TO FK error on company_id */
      ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 1));
      ASSERT_EQ(CFC_ERR_NOMEM,
                cfc_form_group_validate_orm_meta(og, &custom_meta, &ok));
      ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
#endif
      v.i32_val = 3;
      ASSERT_EQ(CFC_OK, cfc_form_control_set_value(cfk, v));

      /* Extra non-schema control that fails validator OR is disabled */
      memset(&fctx, 0, sizeof(fctx));
      cextra = NULL;
      ASSERT_EQ(CFC_OK, cfc_form_control_create(v, CFC_SIGNAL_TYPE_INT32, NULL,
                                                &cextra));
      ASSERT_EQ(CFC_OK, cfc_form_control_add_validator(
                            cextra, fault_sync_validator_cb, &fctx));
      ASSERT_EQ(CFC_OK, cfc_form_group_add_control(og, "extra_ui", cextra));
      fctx.val_err = CFC_ERR_IO;
      ASSERT_EQ(CFC_ERR_IO,
                cfc_form_group_validate_orm_meta(og, &custom_meta, &ok));
      fctx.val_err = CFC_OK;
      fctx.val_null_msg = CFC_TRUE;
      ASSERT_EQ(CFC_OK,
                cfc_form_group_validate_orm_meta(og, &custom_meta, &ok));
      ASSERT_EQ(CFC_FALSE, ok);
      fctx.val_null_msg = CFC_FALSE;

      ASSERT_EQ(CFC_OK, cfc_form_group_remove(og, "extra_ui"));
      ASSERT_EQ(CFC_OK, cfc_form_group_remove(og, "company_id"));
      ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&cextra));
      ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&cfk));
    }

    child_g = NULL;
    ASSERT_EQ(CFC_OK, cfc_form_group_create(NULL, &child_g));
    ASSERT_EQ(CFC_OK, cfc_form_node_from_group(child_g, &node));
    ASSERT_EQ(CFC_OK, cfc_form_group_add_node(og, "salary", node));
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_form_group_validate_orm_meta(og, &custom_meta, &ok));

    ASSERT_EQ(CFC_OK, cfc_form_group_destroy(&og));
    ASSERT_EQ(CFC_OK, cfc_form_group_destroy(&child_g));
    ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&cb));
    ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&cs));
  }
#endif

  PASS();
}

/**
 * @brief Custom pointer equality comparator always reporting unequal so
 * in-place pointer mutations re-emit through `set_value`.
 */
static CFC_NO_DISCARD cfc_error_e always_unequal_ptr_eq(cfc_signal_payload_u a,
                                                        cfc_signal_payload_u b,
                                                        cfc_bool_e *out_equal) {
  *out_equal = (cfc_bool_e)((int)CFC_FALSE + (((a.ptr_val == b.ptr_val)) * 0));
  return CFC_OK;
}

/**
 * @brief CVA `register_on_change_fn` tracking unregistrations (`cb == NULL`).
 */
static CFC_NO_DISCARD cfc_error_e track_unreg_change_cb(void *widget,
                                                        cfc_cva_change_cb cb,
                                                        void *userdata) {
  int *unreg_cnt;
  unreg_cnt = (int *)widget;
  if (cb == NULL && userdata == NULL) {
    *unreg_cnt += 1;
  }
  return CFC_OK;
}

/**
 * @brief CVA `register_on_touched_fn` failing on registration (`cb != NULL`)
 * and incrementing counter if unregistration (`cb == NULL`) is ever called.
 */
static CFC_NO_DISCARD cfc_error_e fail_reg_touch_cb(void *widget,
                                                    cfc_cva_touch_cb cb,
                                                    void *userdata) {
  int *unreg_cnt;
  unreg_cnt = (int *)widget;
  if (cb == NULL && userdata == NULL) {
    *unreg_cnt += 100;
    return CFC_OK;
  }
  return CFC_ERR_IO;
}

/**
 * @brief CVA `write_value_fn` configured to fail when `*unreg_cnt < 0`.
 */
static CFC_NO_DISCARD cfc_error_e
cond_fail_cva_write_cb(void *widget, cfc_signal_payload_u val) {
  int *unreg_cnt;
  unreg_cnt = (int *)widget;
  if (*unreg_cnt < 0) {
    return (cfc_error_e)((int)CFC_ERR_IO + ((val.i32_val == 0) * 0));
  }
  return CFC_OK;
}

TEST test_forms_cleanup_and_rollback_regressions(void) {
  cfc_form_control_t *ctrl;
  cfc_form_group_t *grp;
  cfc_wizard_t *wiz;
  cfc_signal_payload_u v;
  cfc_form_status_e st;
  cfc_form_control_config_t cfg;
  fault_ctrl_ctx_t fctx;
  async_val_ctx_t actx;
  cfc_cva_t cva;
  int unreg_cnt;
  int *p1;
  int *p2;

  /* 1. enable() propagates DISABLED -> VALID to parent FormGroup & Wizard */
  memset(&v, 0, sizeof(v));
  v.str_val = (char *)(size_t)("ok");
  ctrl = NULL;
  grp = NULL;
  wiz = NULL;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_group_create(NULL, &grp));
  ASSERT_EQ(CFC_OK, cfc_form_group_add_control(grp, "f", ctrl));
  ASSERT_EQ(CFC_OK, cfc_wizard_create(NULL, &wiz));
  ASSERT_EQ(CFC_OK, cfc_wizard_add_page(wiz, "step1", grp));

  ASSERT_EQ(CFC_OK, cfc_form_control_disable(ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_group_get_status(grp, &st));
  ASSERT_EQ(CFC_FORM_DISABLED, st);

  ASSERT_EQ(CFC_OK, cfc_form_control_enable(ctrl));
  ASSERT_EQ(CFC_OK, cfc_form_group_get_status(grp, &st));
  ASSERT_EQ(CFC_FORM_VALID, st);

  /* 2. Failed async_validator_fn rolls back PENDING on ctrl & parent group */
  memset(&actx, 0, sizeof(actx));
  actx.start_err = CFC_ERR_NETWORK;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_async_validator(
                        ctrl, mock_async_validator, &actx));
  ASSERT_EQ(CFC_ERR_NETWORK, cfc_form_control_validate(ctrl, &st));
  ASSERT_EQ(CFC_OK, cfc_form_control_get_status(ctrl, &st));
  ASSERT_EQ(CFC_FORM_VALID, st);
  ASSERT_EQ(CFC_OK, cfc_form_group_get_status(grp, &st));
  ASSERT_EQ(CFC_FORM_VALID, st);
  ASSERT_EQ(CFC_OK, cfc_form_control_set_async_validator(ctrl, NULL, NULL));

  /* 3. Failed add_validator rolls back validator_count */
  memset(&fctx, 0, sizeof(fctx));
  fctx.val_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_add_validator(
                            ctrl, fault_sync_validator_cb, &fctx));
  ASSERT_EQ(0u, ctrl->validator_count);

  /* 4. bind_cva partial registration rollback only unregisters registered cb */
  unreg_cnt = -1;
  memset(&cva, 0, sizeof(cva));
  cva.widget = &unreg_cnt;
  cva.write_value_fn = cond_fail_cva_write_cb;
  cva.register_on_change_fn = track_unreg_change_cb;
  cva.register_on_touched_fn = fail_reg_touch_cb;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_bind_cva(ctrl, &cva));
  ASSERT_EQ(-1, unreg_cnt);

  unreg_cnt = 0;
  ASSERT_EQ(CFC_ERR_IO, cfc_form_control_bind_cva(ctrl, &cva));
  ASSERT_EQ(1, unreg_cnt);

  ASSERT_EQ(CFC_OK, cfc_wizard_destroy(&wiz));
  ASSERT_EQ(CFC_OK, cfc_form_group_destroy(&grp));
  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&ctrl));

  /* 5. Self-pointer set_value with custom equality_fn & create rollback dtor */
  g_ptr_dtor_count = 0;
  p1 = (int *)malloc(sizeof(int));
  p2 = (int *)malloc(sizeof(int));
  ASSERT(p1 != NULL && p2 != NULL);
  *p1 = 10;
  *p2 = 20;

  memset(&cfg, 0, sizeof(cfg));
  cfg.destructor_fn = test_ptr_dtor;
  cfg.equality_fn = always_unequal_ptr_eq;

#ifdef CFC_TESTING
  /* Constructor signal OOM must NOT destroy caller's p1! */
  memset(&v, 0, sizeof(v));
  v.ptr_val = p1;
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(2, 1));
  ASSERT_EQ(CFC_ERR_NOMEM,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_POINTER, &cfg, &ctrl));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
  ASSERT_EQ(0, g_ptr_dtor_count);
#endif

  memset(&v, 0, sizeof(v));
  v.ptr_val = p1;
  ASSERT_EQ(CFC_OK,
            cfc_form_control_create(v, CFC_SIGNAL_TYPE_POINTER, &cfg, &ctrl));
  v.ptr_val = p2;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ctrl, v));
  ASSERT_EQ(0, g_ptr_dtor_count);
  /* Re-setting p2 onto current_value == p2 (!= initial p1) must NOT free p2! */
  *p2 = 21;
  ASSERT_EQ(CFC_OK, cfc_form_control_set_value(ctrl, v));
  ASSERT_EQ(0, g_ptr_dtor_count);

  ASSERT_EQ(CFC_OK, cfc_form_control_destroy(&ctrl));
  ASSERT_EQ(2, g_ptr_dtor_count);

  /* Mid-loop child reset failure in array, group, and wizard refreshes status
   * & rewinds wizard signals via cleanup: */
  {
    cfc_form_control_t *rc0;
    cfc_form_control_t *rc1;
    cfc_form_array_t *rarr;
    cfc_form_group_t *rp0;
    cfc_form_group_t *rp1;
    cfc_wizard_t *rwiz;
    cfc_form_container_config_t ccfg;
    cfc_wizard_config_t wcfg;
    cfc_cva_t fail_cva;
    mock_cva_widget_t fail_w;
    cfc_form_status_e rst;
    cfc_form_node_t ntmp;
    size_t ridx;

    memset(&v, 0, sizeof(v));
    v.str_val = (char *)(size_t)("init_ok");
    ASSERT_EQ(CFC_OK,
              cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &rc0));
    ASSERT_EQ(CFC_OK, cfc_form_control_add_validator(
                          rc0, cfc_validator_required, NULL));
    ASSERT_EQ(CFC_OK,
              cfc_form_control_create(v, CFC_SIGNAL_TYPE_STRING, NULL, &rc1));

    memset(&fail_w, 0, sizeof(fail_w));
    memset(&fail_cva, 0, sizeof(fail_cva));
    fail_cva.widget = &fail_w;
    fail_cva.write_value_fn = mock_cva_write;
    ASSERT_EQ(CFC_OK, cfc_form_control_bind_cva(rc1, &fail_cva));

    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.owns_children = CFC_TRUE;
    ASSERT_EQ(CFC_OK, cfc_form_array_create(&ccfg, &rarr));
    ASSERT_EQ(CFC_OK, cfc_form_node_from_control(rc0, &ntmp));
    ASSERT_EQ(CFC_OK, cfc_form_array_push(rarr, ntmp));
    ASSERT_EQ(CFC_OK, cfc_form_node_from_control(rc1, &ntmp));
    ASSERT_EQ(CFC_OK, cfc_form_array_push(rarr, ntmp));

    ASSERT_EQ(CFC_OK, cfc_form_group_create(&ccfg, &rp0));
    ASSERT_EQ(CFC_OK, cfc_form_node_from_array(rarr, &ntmp));
    ASSERT_EQ(CFC_OK, cfc_form_group_add_node(rp0, "items", ntmp));
    ASSERT_EQ(CFC_OK, cfc_form_group_create(&ccfg, &rp1));

    memset(&wcfg, 0, sizeof(wcfg));
    wcfg.owns_groups = CFC_TRUE;
    ASSERT_EQ(CFC_OK, cfc_wizard_create(&wcfg, &rwiz));
    ASSERT_EQ(CFC_OK, cfc_wizard_add_page(rwiz, "p0", rp0));
    ASSERT_EQ(CFC_OK, cfc_wizard_add_page(rwiz, "p1", rp1));
    ASSERT_EQ(CFC_OK, cfc_wizard_next(rwiz));
    ridx = 0u;
    ASSERT_EQ(CFC_OK, cfc_wizard_get_current_page(rwiz, &ridx, NULL, NULL));
    ASSERT_EQ(1u, ridx);

    /* Make rc0 INVALID ("") before reset so rc0 resetting to "init_ok" flips
     * status back to VALID even when rc1 fails with CFC_ERR_IO! */
    v.str_val = (char *)(size_t)("");
    ASSERT_EQ(CFC_OK, cfc_form_control_set_value(rc0, v));
    ASSERT_EQ(CFC_OK, cfc_form_group_get_status(rp0, &rst));
    ASSERT_EQ(CFC_FORM_INVALID, rst);

    fail_w.write_err = CFC_ERR_IO;
    ASSERT_EQ(CFC_ERR_IO, cfc_wizard_reset(rwiz));
    ASSERT_EQ(CFC_OK, cfc_wizard_get_current_page(rwiz, &ridx, NULL, NULL));
    ASSERT_EQ(0u, ridx);
    ASSERT_EQ(CFC_OK, cfc_form_array_get_status(rarr, &rst));
    ASSERT_EQ(CFC_FORM_VALID, rst);
    ASSERT_EQ(CFC_OK, cfc_form_group_get_status(rp0, &rst));
    ASSERT_EQ(CFC_FORM_VALID, rst);

    /* Also hit group_reset directly with a second failing control entry */
    fail_w.write_err = CFC_OK;
    ASSERT_EQ(CFC_OK, cfc_wizard_destroy(&rwiz));
  }

  PASS();
}

/** @brief Phase 8 forms OOM and fault-injection suite. */
SUITE(forms_faults_suite) {
#ifdef CFC_TESTING
  RUN_TEST(test_forms_oom_sweeps);
#endif
  RUN_TEST(test_forms_exhaustive_branches);
  RUN_TEST(test_forms_cleanup_and_rollback_regressions);
}

#endif /* !CFC_NO_SIGNALS */
