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

#include <signal.h>
#include <sys/resource.h>

#include "catalog_fixture.h"
#include "common/exif.h"

static gchar *_read(const char *filename)
{
  gchar *content = NULL;
  assert_true(g_file_get_contents(filename, &content, NULL, NULL));
  return content;
}

// a sidecar that can't be written completely leaves the old one alone
static void test_failed_write_keeps_sidecar(void **state)
{
  const dt_imgid_t imgid = dt_test_catalog_image("mire1.cr2");
  gchar *dir = g_dir_make_tmp("dt-sidecar-XXXXXX", NULL);
  assert_non_null(dir);
  gchar *xmp = g_build_filename(dir, "mire1.cr2.xmp", NULL);
  gchar *new_xmp = g_build_filename(dir, "new.xmp", NULL);

  assert_false(dt_exif_xmp_write(imgid, xmp, TRUE));
  gchar *complete = _read(xmp);
  assert_true(strlen(complete) > 200);

  // files can't grow beyond 100 bytes, like on a full disk
  assert_true(g_file_set_contents(xmp, "the old edit", -1, NULL));
  struct rlimit limit;
  getrlimit(RLIMIT_FSIZE, &limit);
  const struct rlimit small = { 100, limit.rlim_max };
  signal(SIGXFSZ, SIG_IGN);
  setrlimit(RLIMIT_FSIZE, &small);
  const gboolean error = dt_exif_xmp_write(imgid, xmp, TRUE);
  const gboolean new_error = dt_exif_xmp_write(imgid, new_xmp, TRUE);
  setrlimit(RLIMIT_FSIZE, &limit);
  assert_true(error);
  gchar *content = _read(xmp);
  assert_string_equal(content, "the old edit");
  g_free(content);
  // no incomplete new sidecar is left
  assert_true(new_error);
  assert_false(g_file_test(new_xmp, G_FILE_TEST_EXISTS));

  // written over a shorter and over a longer one, the result is the same
  assert_false(dt_exif_xmp_write(imgid, xmp, TRUE));
  content = _read(xmp);
  assert_string_equal(content, complete);
  g_free(content);
  gchar *longer = g_strconcat(complete, complete, NULL);
  assert_true(g_file_set_contents(xmp, longer, -1, NULL));
  assert_false(dt_exif_xmp_write(imgid, xmp, TRUE));
  content = _read(xmp);
  assert_string_equal(content, complete);
  g_free(content);

  g_unlink(xmp);
  g_rmdir(dir);
  g_free(longer);
  g_free(complete);
  g_free(new_xmp);
  g_free(xmp);
  g_free(dir);
}

int main(int argc, char *argv[])
{
  const struct CMUnitTest tests[] = {
    cmocka_unit_test(test_failed_write_keeps_sidecar),
  };
  return cmocka_run_group_tests(tests, dt_test_catalog_setup, dt_test_catalog_teardown);
}
