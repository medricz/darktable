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
#include <unistd.h>
#include <utime.h>

#include "catalog_fixture.h"
#include "common/exif.h"
#include "imageio/imageio_module.h"

static gchar *_read(const char *filename)
{
  gchar *content = NULL;
  assert_true(g_file_get_contents(filename, &content, NULL, NULL));
  return content;
}

static void _check_content(const char *filename, const char *expected)
{
  gchar *content = _read(filename);
  assert_string_equal(content, expected);
  g_free(content);
}

static void _check_time(const char *filename, const time_t expected)
{
  GStatBuf st;
  assert_int_equal(g_stat(filename, &st), 0);
  assert_int_equal(st.st_mtime, expected);
}

// files can't grow beyond size bytes here, like on a full disk
static gboolean _write_with_limit(const dt_imgid_t imgid, const char *filename, const size_t size)
{
  struct rlimit limit;
  getrlimit(RLIMIT_FSIZE, &limit);
  const struct rlimit small = { size, limit.rlim_max };
  void (*previous)(int) = signal(SIGXFSZ, SIG_IGN);
  setrlimit(RLIMIT_FSIZE, &small);
  const gboolean error = dt_exif_xmp_write(imgid, filename, TRUE);
  setrlimit(RLIMIT_FSIZE, &limit);
  signal(SIGXFSZ, previous);
  return error;
}

// a sidecar that can't be written completely leaves the old one as it was
static void test_failed_write_keeps_sidecar(void **state)
{
  const dt_imgid_t imgid = dt_test_catalog_image("mire1.cr2");
  gchar *dir = g_dir_make_tmp("dt-sidecar-XXXXXX", NULL);
  assert_non_null(dir);
  gchar *xmp = g_build_filename(dir, "mire1.cr2.xmp", NULL);

  // a new sidecar. a part of it would be loaded, so it has to be empty
  assert_true(_write_with_limit(imgid, xmp, 100));
  _check_content(xmp, "");
  assert_false(dt_exif_xmp_write(imgid, xmp, TRUE));
  gchar *complete = _read(xmp);
  assert_true(strlen(complete) > 200);

  // without the line break at the end it's still complete
  assert_false(_write_with_limit(imgid, xmp, strlen(complete) - 1));
  gchar *content = _read(xmp);
  assert_int_equal(strlen(content), strlen(complete) - 1);
  assert_memory_equal(content, complete, strlen(content));
  g_free(content);

  // the old one keeps its time too, or the crawler would offer it as newer than the database
  struct utimbuf old = { 1000000000, 1000000000 };
  assert_true(g_file_set_contents(xmp, "the old edit", -1, NULL));
  assert_int_equal(g_utime(xmp, &old), 0);
  assert_true(_write_with_limit(imgid, xmp, 100));
  _check_content(xmp, "the old edit");
  _check_time(xmp, old.modtime);

  // written over a shorter and over a longer one, the result is the same
  assert_false(dt_exif_xmp_write(imgid, xmp, TRUE));
  _check_content(xmp, complete);
  gchar *longer = g_strconcat(complete, complete, NULL);
  assert_true(g_file_set_contents(xmp, longer, -1, NULL));
  assert_false(dt_exif_xmp_write(imgid, xmp, TRUE));
  _check_content(xmp, complete);

  // without room for the old one either it's empty
  assert_int_equal(g_utime(xmp, &old), 0);
  assert_true(_write_with_limit(imgid, xmp, 100));
  _check_content(xmp, "");
  _check_time(xmp, old.modtime);

  // also if only its last character is missing, and that isn't a line break
  assert_true(g_file_set_contents(xmp, complete, strlen(complete) - 1, NULL));
  assert_true(_write_with_limit(imgid, xmp, strlen(complete) - 2));
  _check_content(xmp, "");

  g_unlink(xmp);
  assert_int_equal(g_rmdir(dir), 0);
  g_free(longer);
  g_free(complete);
  g_free(xmp);
  g_free(dir);
}

// an export as "copy" never deletes the image, it can be an older one
static void test_failed_copy_keeps_image(void **state)
{
  const dt_imgid_t imgid = dt_test_catalog_image("mire1.cr2");
  gchar *dir = g_dir_make_tmp("dt-sidecar-XXXXXX", NULL);
  assert_non_null(dir);
  gchar *filename = g_build_filename(dir, "export.", NULL);
  gchar *image = g_strconcat(filename, "cr2", NULL);
  gchar *xmp = g_strconcat(image, ".xmp", NULL);
  // a folder with this name, so that no sidecar can be written
  assert_int_equal(g_mkdir(xmp, 0700), 0);

  dt_imageio_module_format_t *copy = dt_imageio_get_format_by_name("copy");
  assert_non_null(copy);
  assert_int_not_equal(copy->write_image(NULL, filename, NULL, DT_COLORSPACE_NONE, NULL,
                                         NULL, 0, imgid, 1, 1, NULL, FALSE), 0);
  assert_true(g_file_test(image, G_FILE_TEST_EXISTS));

  g_unlink(image);
  g_rmdir(xmp);
  assert_int_equal(g_rmdir(dir), 0);
  g_free(xmp);
  g_free(image);
  g_free(filename);
  g_free(dir);
}

int main(int argc, char *argv[])
{
  const struct CMUnitTest tests[] = {
    cmocka_unit_test(test_failed_write_keeps_sidecar),
    cmocka_unit_test(test_failed_copy_keeps_image),
  };
  return cmocka_run_group_tests(tests, dt_test_catalog_setup, dt_test_catalog_teardown);
}
