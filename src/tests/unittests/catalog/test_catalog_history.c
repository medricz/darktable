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
#include "common/history.h"
#include "common/iop_order.h"
#include "develop/develop.h"
#include "develop/imageop.h"

static void _load(dt_develop_t *dev, const dt_imgid_t imgid)
{
  dt_dev_init(dev, FALSE);
  dev->iop = dt_iop_load_modules_ext(dev, TRUE);
  dt_dev_read_history_ext(dev, imgid, TRUE);
  dt_dev_pop_history_items_ext(dev, dev->history_end);
}

static float *_exposure(dt_iop_module_t *module)
{
  return module->so->get_p(module->params, "exposure");
}

// one instance of exposure, and if it comes after the input color profile
typedef struct _instance_t
{
  int priority;
  float exposure;
  gboolean after_colorin;
} _instance_t;

// checks the instances of exposure in pipe order
static void _check_instances(const dt_imgid_t imgid,
                             const _instance_t *expected,
                             const int count)
{
  dt_develop_t dev;
  _load(&dev, imgid);
  const dt_iop_module_t *colorin =
    dt_iop_get_module_by_op_priority(dev.iop, "colorin", 0);
  assert_non_null(colorin);

  int found = 0;
  for(const GList *l = dev.iop; l; l = g_list_next(l))
  {
    dt_iop_module_t *module = l->data;
    if(!dt_iop_module_is(module, "exposure")) continue;
    assert_true(found < count);
    assert_true(module->enabled);
    assert_int_not_equal(module->iop_order, INT_MAX);
    assert_int_equal(module->multi_priority, expected[found].priority);
    assert_float_equal(*_exposure(module), expected[found].exposure, 1e-6);
    assert_int_equal(module->iop_order > colorin->iop_order,
                     expected[found].after_colorin);
    found++;
  }
  assert_int_equal(found, count);

  // each instance has one place in the module order
  for(int i = 0; i < count; i++)
  {
    int places = 0;
    for(const GList *l = dev.iop_order_list; l; l = g_list_next(l))
    {
      const dt_iop_order_entry_t *entry = l->data;
      if(!strcmp(entry->operation, "exposure")
         && entry->instance == expected[i].priority)
        places++;
    }
    assert_int_equal(places, 1);
  }
  dt_dev_cleanup(&dev);
}

// moves an instance of exposure after the input color profile
static void _move_after_colorin(const dt_imgid_t imgid, const int priority)
{
  dt_develop_t dev;
  _load(&dev, imgid);
  dt_iop_module_t *module =
    dt_iop_get_module_by_op_priority(dev.iop, "exposure", priority);
  dt_iop_module_t *colorin = dt_iop_get_module_by_op_priority(dev.iop, "colorin", 0);
  assert_non_null(module);
  assert_non_null(colorin);
  assert_true(dt_ioppr_move_iop_after(&dev, module, colorin));
  dt_dev_add_history_item_ext(&dev, module, TRUE, TRUE);
  dt_dev_write_history_ext(&dev, imgid);
  dt_dev_cleanup(&dev);
}

// a history with two instances of exposure, the base one has +0.5 EV and the other
// one, with the given number, has +2 EV
static void _create_source(const dt_imgid_t imgid,
                           const int priority,
                           const gboolean after_colorin)
{
  dt_history_delete_on_image(imgid);

  dt_develop_t dev;
  _load(&dev, imgid);
  dt_iop_module_t *base = dt_iop_get_module_by_op_priority(dev.iop, "exposure", 0);
  dt_iop_module_t *colorin = dt_iop_get_module_by_op_priority(dev.iop, "colorin", 0);
  assert_non_null(base);
  assert_non_null(colorin);
  dt_iop_module_t *second = dt_dev_module_duplicate(&dev, base);
  assert_non_null(second);
  GList *place = dt_ioppr_get_iop_order_link(dev.iop_order_list, "exposure", 1);
  assert_non_null(place);
  ((dt_iop_order_entry_t *)place->data)->instance = priority;
  dt_iop_update_multi_priority(second, priority);
  if(after_colorin)
    assert_true(dt_ioppr_move_iop_after(&dev, second, colorin));
  else
    assert_true(dt_ioppr_move_iop_before(&dev, second, base));

  base->enabled = second->enabled = TRUE;
  *_exposure(base) = 0.5f;
  *_exposure(second) = 2.0f;
  dt_dev_add_history_item_ext(&dev, base, TRUE, TRUE);
  dt_dev_add_history_item_ext(&dev, second, TRUE, TRUE);
  dt_dev_write_history_ext(&dev, imgid);
  dt_dev_cleanup(&dev);
}

// append mode with the module order, as the plain copy and paste does
static void _paste(const dt_imgid_t src, const dt_imgid_t dest)
{
  dt_history_copy_and_paste_on_image(src, dest, TRUE, NULL, TRUE, FALSE, TRUE);
}

// instances 0 and 2, as if 1 had been deleted
static void test_paste_instance_gap(void **state)
{
  const dt_imgid_t src = dt_test_catalog_image("mire1.cr2");
  const dt_imgid_t dest = dt_test_catalog_image("bayer4.crw");
  const _instance_t expected[] = { { 0, 0.5f, FALSE }, { 2, 2.0f, TRUE } };

  _create_source(src, 2, TRUE);
  _check_instances(src, expected, 2);

  dt_history_delete_on_image(dest);
  _paste(src, dest);
  _check_instances(dest, expected, 2);

  // the second time replaces the same instances
  _paste(src, dest);
  _check_instances(dest, expected, 2);
}

// the second instance comes first in the pipe, but doesn't take the base instance
static void test_paste_instance_reordered(void **state)
{
  const dt_imgid_t src = dt_test_catalog_image("mire1.cr2");
  const dt_imgid_t dest = dt_test_catalog_image("bayer4.crw");

  for(int priority = 1; priority <= 2; priority++)
  {
    const _instance_t expected[] = { { priority, 2.0f, FALSE }, { 0, 0.5f, FALSE } };
    const _instance_t moved[] = { { 0, 0.5f, FALSE }, { priority, 2.0f, TRUE } };

    _create_source(src, priority, FALSE);
    _check_instances(src, expected, 2);

    dt_history_delete_on_image(dest);
    for(int i = 0; i < 3; i++)
    {
      _paste(src, dest);
      _check_instances(dest, expected, 2);
    }

    // the pasted instance can still be moved
    _move_after_colorin(dest, priority);
    _check_instances(dest, moved, 2);
  }
}

// the destination has its own instance 1 with a name, so the pasted one gets number 2
static void test_paste_instance_named(void **state)
{
  const dt_imgid_t src = dt_test_catalog_image("mire1.cr2");
  const dt_imgid_t dest = dt_test_catalog_image("bayer4.crw");
  const _instance_t expected[] =
    { { 0, 0.5f, FALSE }, { 2, 2.0f, TRUE }, { 1, 1.0f, TRUE } };

  _create_source(src, 1, TRUE);
  _create_source(dest, 1, TRUE);

  dt_develop_t dev;
  _load(&dev, dest);
  dt_iop_module_t *module = dt_iop_get_module_by_op_priority(dev.iop, "exposure", 1);
  assert_non_null(module);
  g_strlcpy(module->multi_name, "face", sizeof(module->multi_name));
  module->multi_name_hand_edited = TRUE;
  *_exposure(module) = 1.0f;
  dt_dev_add_history_item_ext(&dev, module, TRUE, TRUE);
  dt_dev_write_history_ext(&dev, dest);
  dt_dev_cleanup(&dev);

  _paste(src, dest);
  _check_instances(dest, expected, 3);
}

// without the base instance, the first one in the history takes its place
static void test_paste_instances_without_base(void **state)
{
  const dt_imgid_t src = dt_test_catalog_image("mire1.cr2");
  const dt_imgid_t dest = dt_test_catalog_image("bayer4.crw");
  const _instance_t expected[] = { { 0, 3.0f, FALSE }, { 1, 2.0f, TRUE } };

  // the instances 0 and 2 come before the input color profile, 1 comes after it
  _create_source(src, 1, TRUE);
  dt_develop_t dev;
  _load(&dev, src);
  dt_iop_module_t *base = dt_iop_get_module_by_op_priority(dev.iop, "exposure", 0);
  dt_iop_module_t *second = dt_iop_get_module_by_op_priority(dev.iop, "exposure", 1);
  assert_non_null(base);
  assert_non_null(second);
  dt_iop_module_t *third = dt_dev_module_duplicate(&dev, base);
  assert_non_null(third);
  assert_int_equal(third->multi_priority, 2);
  third->enabled = TRUE;
  *_exposure(third) = 3.0f;
  dt_dev_add_history_item_ext(&dev, third, TRUE, TRUE);

  // then the instance 1 is edited again, so it is the last one in the history
  dt_dev_add_history_item_ext(&dev, base, TRUE, TRUE);
  dt_dev_add_history_item_ext(&dev, second, TRUE, TRUE);
  dt_dev_write_history_ext(&dev, src);

  GList *ops = NULL;
  int num = 0;
  for(const GList *l = dev.history; l; l = g_list_next(l), num++)
  {
    const dt_dev_history_item_t *hist = l->data;
    if(hist->module == second || hist->module == third)
      ops = g_list_prepend(ops, GINT_TO_POINTER(num));
  }
  dt_dev_cleanup(&dev);

  dt_history_delete_on_image(dest);
  dt_history_copy_and_paste_on_image(src, dest, TRUE, ops, TRUE, FALSE, TRUE);
  g_list_free(ops);
  _check_instances(dest, expected, 2);
}

int main(int argc, char *argv[])
{
  const struct CMUnitTest tests[] = {
    cmocka_unit_test(test_paste_instance_gap),
    cmocka_unit_test(test_paste_instance_reordered),
    cmocka_unit_test(test_paste_instance_named),
    cmocka_unit_test(test_paste_instances_without_base),
  };
  return cmocka_run_group_tests(tests, dt_test_catalog_setup, dt_test_catalog_teardown);
}
