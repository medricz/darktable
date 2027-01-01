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

#include "catalog_fixture.h"
#include "common/exif.h"
#include "imageio/imageio_module.h"

static gchar *_read(const char *filename)
{
  gchar *content = NULL;
  assert_true(g_file_get_contents(filename, &content, NULL, NULL));
  return content;
}

// files can't grow beyond 100 bytes here, like on a full disk
static gboolean _write_on_full_disk(const dt_imgid_t imgid, const char *filename)
{
  struct rlimit limit;
  getrlimit(RLIMIT_FSIZE, &limit);
  const struct rlimit small = { 100, limit.rlim_max };
  signal(SIGXFSZ, SIG_IGN);
  setrlimit(RLIMIT_FSIZE, &small);
  const gboolean error = dt_exif_xmp_write(imgid, filename, TRUE);
  setrlimit(RLIMIT_FSIZE, &limit);
  return error;
}

// a sidecar that can't be written completely leaves the old one alone
static void test_failed_write_keeps_sidecar(void **state)
{
  const dt_imgid_t imgid = dt_test_catalog_image("mire1.cr2");
  gchar *dir = g_dir_make_tmp("dt-sidecar-XXXXXX", NULL);
  assert_non_null(dir);
  gchar *xmp = g_build_filename(dir, "mire1.cr2.xmp", NULL);
  gchar *new_xmp = g_build_filename(dir, "new.xmp", NULL);
  // with .tmp this name would be too long
  gchar *stem = g_strnfill(247, 'a');
  gchar *long_xmp = g_strdup_printf("%s/%s.cr2.xmp", dir, stem);
  g_free(stem);

  assert_false(dt_exif_xmp_write(imgid, xmp, TRUE));
  gchar *complete = _read(xmp);
  assert_true(strlen(complete) > 200);
  assert_false(dt_exif_xmp_write(imgid, long_xmp, TRUE));

  assert_true(g_file_set_contents(xmp, "the old edit", -1, NULL));
  assert_true(_write_on_full_disk(imgid, xmp));
  gchar *content = _read(xmp);
  assert_string_equal(content, "the old edit");
  g_free(content);
  assert_true(_write_on_full_disk(imgid, long_xmp));
  content = _read(long_xmp);
  assert_string_equal(content, complete);
  g_free(content);
  // the error of a new sidecar is reported too
  assert_true(_write_on_full_disk(imgid, new_xmp));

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
  g_unlink(new_xmp);
  g_unlink(long_xmp);
  // no temporary file is left
  assert_int_equal(g_rmdir(dir), 0);
  g_free(longer);
  g_free(complete);
  g_free(long_xmp);
  g_free(new_xmp);
  g_free(xmp);
  g_free(dir);
}

// links stay links, and other files stay as they are
static void test_links_and_other_files(void **state)
{
  const dt_imgid_t imgid = dt_test_catalog_image("mire1.cr2");
  gchar *dir = g_dir_make_tmp("dt-sidecar-XXXXXX", NULL);
  assert_non_null(dir);
  gchar *other_dir = g_build_filename(dir, "other", NULL);
  gchar *target = g_build_filename(other_dir, "target.xmp", NULL);
  gchar *symbolic = g_build_filename(dir, "mire1.cr2.xmp", NULL);
  gchar *hard = g_build_filename(dir, "hard.xmp", NULL);
  gchar *second = g_build_filename(dir, "second.xmp", NULL);
  gchar *other = g_build_filename(dir, "mire1.cr2.xmp.tmp", NULL);
  assert_true(g_file_set_contents(other, "another file", -1, NULL));
  assert_int_equal(symlink(target, symbolic), 0);

  // the folder of the target is missing, like a disk that isn't connected
  assert_true(dt_exif_xmp_write(imgid, symbolic, TRUE));
  assert_true(g_file_test(symbolic, G_FILE_TEST_IS_SYMLINK));

  // with the folder, the file behind the link is replaced
  assert_int_equal(g_mkdir(other_dir, 0700), 0);
  assert_true(g_file_set_contents(target, "the old edit", -1, NULL));
  assert_true(_write_on_full_disk(imgid, symbolic));
  gchar *content = _read(target);
  assert_string_equal(content, "the old edit");
  g_free(content);
  assert_false(dt_exif_xmp_write(imgid, symbolic, TRUE));
  assert_true(g_file_test(symbolic, G_FILE_TEST_IS_SYMLINK));
  gchar *complete = _read(target);
  assert_true(strlen(complete) > 200);

  // a file with two names is written in place. without enough room
  // there's an error and it's empty, a part of it would be loaded
  assert_true(g_file_set_contents(hard, "the old edit", -1, NULL));
  assert_int_equal(link(hard, second), 0);
  assert_true(_write_on_full_disk(imgid, hard));
  content = _read(second);
  assert_string_equal(content, "");
  g_free(content);
  assert_false(dt_exif_xmp_write(imgid, hard, TRUE));
  content = _read(second);
  assert_string_equal(content, complete);
  g_free(content);

  content = _read(other);
  assert_string_equal(content, "another file");
  g_free(content);

  g_unlink(target);
  // no temporary file is left
  assert_int_equal(g_rmdir(other_dir), 0);
  g_unlink(symbolic);
  g_unlink(hard);
  g_unlink(second);
  g_unlink(other);
  assert_int_equal(g_rmdir(dir), 0);
  g_free(complete);
  g_free(other);
  g_free(second);
  g_free(hard);
  g_free(symbolic);
  g_free(target);
  g_free(other_dir);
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
    cmocka_unit_test(test_links_and_other_files),
    cmocka_unit_test(test_failed_copy_keeps_image),
  };
  return cmocka_run_group_tests(tests, dt_test_catalog_setup, dt_test_catalog_teardown);
}
