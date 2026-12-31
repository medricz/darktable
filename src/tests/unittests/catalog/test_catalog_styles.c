/*
    This file is part of darktable,
    Copyright (C) 2026 darktable developers.

    darktable is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    darktable is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with darktable.  If not, see <http://www.gnu.org/licenses/>.
*/

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include "catalog_fixture.h"
#include "common/database.h"
#include "common/debug.h"
#include "common/history.h"
#include "common/image.h"
#include "common/styles.h"
#include "imageio/imageio_common.h"
#include "imageio/imageio_module.h"

static int _count_styles(void)
{
  int count = -1;
  sqlite3_stmt *stmt;
  DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db), "SELECT COUNT(*) FROM data.styles", -1, &stmt, NULL);
  if(sqlite3_step(stmt) == SQLITE_ROW) count = sqlite3_column_int(stmt, 0);
  sqlite3_finalize(stmt);
  return count;
}

static void test_count_and_nth(void **state)
{
  const dt_imgid_t cr2 = dt_test_catalog_image("mire1.cr2");
  const uint32_t before = dt_styles_count();
  assert_int_equal(before, _count_styles());

  // created out of order: the n-th style is by name
  assert_true(dt_styles_create_from_image("test style b", "", cr2, NULL, FALSE));
  assert_true(dt_styles_create_from_image("test style a", "", cr2, NULL, FALSE));
  const uint32_t n = dt_styles_count();
  assert_int_equal(n, before + 2);

  gchar *prev = NULL;
  gboolean seen_a = FALSE, seen_b = FALSE;
  for(uint32_t i = 0; i < n; i++)
  {
    gchar *name = dt_styles_get_nth_name(i);
    assert_non_null(name);
    if(prev) assert_true(strcmp(prev, name) <= 0);
    if(!strcmp(name, "test style a")) seen_a = TRUE;
    if(!strcmp(name, "test style b"))
    {
      assert_true(seen_a);
      seen_b = TRUE;
    }
    g_free(prev);
    prev = name;
  }
  g_free(prev);
  assert_true(seen_a && seen_b);
  assert_null(dt_styles_get_nth_name(n));
}

// keeps the exported picture in memory, 8 bit
typedef struct _memory_t
{
  dt_imageio_module_data_t head;
  GBytes *pixels;
} _memory_t;

static int _write_image(dt_imageio_module_data_t *data, const char *filename, const void *in,
                        dt_colorspaces_color_profile_type_t over_type, const char *over_filename,
                        void *exif, int exif_len, dt_imgid_t imgid, int num, int total,
                        dt_dev_pixelpipe_t *pipe, const gboolean export_masks)
{
  ((_memory_t *)data)->pixels = g_bytes_new(in, sizeof(uint32_t) * data->width * data->height);
  return 0;
}

static int _bpp(dt_imageio_module_data_t *data)
{
  return 8;
}

static int _levels(dt_imageio_module_data_t *data)
{
  return IMAGEIO_RGB | IMAGEIO_INT8;
}

static const char *_mime(dt_imageio_module_data_t *data)
{
  return "memory";
}

static GBytes *_render(const dt_imgid_t imgid,
                       const char *style,
                       const dt_imageio_style_mode_t mode)
{
  dt_imageio_module_format_t format = {
    .mime = _mime, .levels = _levels, .bpp = _bpp, .write_image = _write_image
  };
  _memory_t data = { .head = { .max_width = 200, .max_height = 200,
                               .style_append = mode } };
  g_strlcpy(data.head.style, style, sizeof(data.head.style));
  assert_false(dt_imageio_export_with_flags(imgid, "memory", &format, &data.head,
                                            TRUE, TRUE, FALSE, FALSE, FALSE, 1.0, FALSE,
                                            NULL, FALSE, FALSE, DT_COLORSPACE_SRGB, NULL,
                                            DT_INTENT_LAST, NULL, NULL, 1, 1, NULL, -1));
  assert_non_null(data.pixels);
  return data.pixels;
}

// the preview of a style looks like the image after applying it
static void test_preview(void **state)
{
  const dt_imgid_t cr2 = dt_test_catalog_image("mire1.cr2");
  const dt_imgid_t arw = dt_test_catalog_image("hlrecovery.arw");
  GBytes *before = _render(cr2, "", DT_IMAGEIO_STYLE_MERGE);
  g_bytes_unref(_render(arw, "", DT_IMAGEIO_STYLE_MERGE)); // adds the modules that are on by default

  // with an exposure of its own, once with a name
  for(int named = 0; named < 2; named++)
  {
    assert_true(dt_styles_create_from_image("test style preview", "", arw, NULL, FALSE));
    sqlite3_stmt *stmt;
    DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db),
                                "UPDATE data.style_items"
                                " SET op_params = X'00000000000080B90000004000004842000080C00000000000000000',"
                                "     multi_name = 'mine', multi_name_hand_edited = ?1"
                                " WHERE operation = 'exposure'", -1, &stmt, NULL);
    DT_DEBUG_SQLITE3_BIND_INT(stmt, 1, named);
    assert_int_equal(sqlite3_step(stmt), SQLITE_DONE);
    sqlite3_finalize(stmt);

    GBytes *preview = _render(cr2, "test style preview", DT_IMAGEIO_STYLE_MERGE);
    dt_styles_apply_to_image("test style preview", FALSE, FALSE, cr2);
    GBytes *applied = _render(cr2, "", DT_IMAGEIO_STYLE_MERGE);
    assert_false(g_bytes_equal(before, applied));
    assert_true(g_bytes_equal(preview, applied));

    g_bytes_unref(preview);
    g_bytes_unref(applied);
    dt_history_delete_on_image(cr2);
    dt_styles_delete_by_name("test style preview");
  }
  g_bytes_unref(before);
}

// a style with only two exposures, the first one off: the image gets just the
// second one, also when the style is appended
static void test_disabled_instance(void **state)
{
  const dt_imgid_t cr2 = dt_test_catalog_image("mire1.cr2");
  g_bytes_unref(_render(cr2, "", DT_IMAGEIO_STYLE_MERGE)); // adds the modules that are on by default
  assert_true(dt_styles_create_from_image("test style off", "", cr2, NULL, FALSE));
  DT_DEBUG_SQLITE3_EXEC(dt_database_get(darktable.db),
                        "DELETE FROM data.style_items WHERE operation != 'exposure';"
                        "INSERT INTO data.style_items"
                        "  (styleid, num, module, operation, op_params, enabled,"
                        "   blendop_params, blendop_version, multi_priority, multi_name,"
                        "   multi_name_hand_edited)"
                        " SELECT styleid, 100, module, operation, op_params, 1,"
                        "        blendop_params, blendop_version, 1, 'second', 1"
                        " FROM data.style_items WHERE operation = 'exposure';"
                        "UPDATE data.style_items SET enabled = 0, multi_name = ''"
                        " WHERE operation = 'exposure' AND multi_priority = 0",
                        NULL, NULL, NULL);

  GBytes *preview = _render(cr2, "test style off", DT_IMAGEIO_STYLE_MERGE);
  GBytes *appended = _render(cr2, "test style off", DT_IMAGEIO_STYLE_APPEND);
  dt_styles_apply_to_image("test style off", FALSE, FALSE, cr2);
  GBytes *applied = _render(cr2, "", DT_IMAGEIO_STYLE_MERGE);
  assert_true(g_bytes_equal(preview, applied));
  assert_true(g_bytes_equal(appended, applied));

  g_bytes_unref(preview);
  g_bytes_unref(appended);
  g_bytes_unref(applied);
  dt_history_delete_on_image(cr2);
  dt_styles_delete_by_name("test style off");
}

// the image has a second exposure, but the history was set back to the step
// before it
static void test_undone_instance(void **state)
{
  const dt_imgid_t cr2 = dt_test_catalog_image("mire1.cr2");
  g_bytes_unref(_render(cr2, "", DT_IMAGEIO_STYLE_MERGE)); // adds the modules that are on by default
  assert_true(dt_styles_create_from_image("test style undone", "", cr2, NULL, FALSE));
  DT_DEBUG_SQLITE3_EXEC(dt_database_get(darktable.db),
                        "DELETE FROM data.style_items WHERE operation != 'exposure';"
                        "UPDATE data.style_items"
                        " SET op_params = X'00000000000080B90000004000004842000080C00000000000000000'",
                        NULL, NULL, NULL);
  GBytes *replaced = _render(cr2, "test style undone", DT_IMAGEIO_STYLE_REPLACE);

  dt_develop_t dev;
  dt_dev_init(&dev, FALSE);
  dt_dev_load_image(&dev, cr2);
  const int history_end = dev.history_end;
  dt_dev_pop_history_items_ext(&dev, history_end);
  dt_iop_module_t *base = dt_iop_get_module_by_op_priority(dev.iop, "exposure", 0);
  dt_iop_module_t *second = dt_dev_module_duplicate_ext(&dev, base, TRUE);
  second->enabled = TRUE;
  dt_dev_add_history_item_ext(&dev, second, TRUE, TRUE);
  dt_dev_write_history_ext(&dev, cr2);
  dt_dev_cleanup(&dev);
  dt_image_set_history_end(cr2, history_end);

  GBytes *preview = _render(cr2, "test style undone", DT_IMAGEIO_STYLE_MERGE);
  GBytes *replaced_again = _render(cr2, "test style undone", DT_IMAGEIO_STYLE_REPLACE);
  dt_styles_apply_to_image("test style undone", FALSE, FALSE, cr2);
  GBytes *applied = _render(cr2, "", DT_IMAGEIO_STYLE_MERGE);
  assert_true(g_bytes_equal(preview, applied));
  assert_true(g_bytes_equal(replaced, replaced_again));

  g_bytes_unref(preview);
  g_bytes_unref(applied);
  g_bytes_unref(replaced);
  g_bytes_unref(replaced_again);
  dt_history_delete_on_image(cr2);
  dt_styles_delete_by_name("test style undone");
}

int main(int argc, char *argv[])
{
  const struct CMUnitTest tests[] = {
    cmocka_unit_test(test_count_and_nth),
    cmocka_unit_test(test_preview),
    cmocka_unit_test(test_disabled_instance),
    cmocka_unit_test(test_undone_instance),
  };
  return cmocka_run_group_tests(tests, dt_test_catalog_setup, dt_test_catalog_teardown);
}
