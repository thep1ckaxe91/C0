#include "../runtime/c0_runtime.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                            \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "CHECK failed at %s:%d: %s\n", __FILE__, __LINE__,       \
              #cond);                                                          \
      abort();                                                                 \
    }                                                                          \
  } while (0)

#ifndef _WIN32
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static void abort_division(void) { (void)c0_div(INT32_MIN, -1); }
static void abort_remainder(void) { (void)c0_mod(INT32_MIN, -1); }
static void abort_shift(void) { (void)c0_shl(1, 32); }
static void abort_bounds(void) {
  C0Array array = {1, 0, 0};
  c0_check_bounds(&array, 1);
}
static void abort_negative_array(void) {
  (void)c0_alloc_array((int32_t)sizeof(int32_t), -1);
}

static void expect_abort(void (*operation)(void)) {
  pid_t child = fork();
  int status;
  CHECK(child >= 0);
  if (child == 0) {
    (void)freopen("/dev/null", "w", stderr);
    operation();
    _exit(0);
  }
  CHECK(waitpid(child, &status, 0) == child);
  CHECK(WIFEXITED(status));
  CHECK(WEXITSTATUS(status) == 1);
}
#endif

int main(void) {
  C0Array *array = c0_alloc_array((int32_t)sizeof(int32_t), 2);
  int32_t *array_data;
  int32_t *parsed_int;
  c0_bool *parsed_bool;
  rand_t random_a;
  rand_t random_b;
  const char *joined;
  const char *sub;
  const char *single;
  file_t file;
  FILE *output;

  CHECK(array != NULL && array->length == 2);
  array_data = (int32_t *)c0_array_data(array);
  CHECK(array_data[0] == 0 && array_data[1] == 0);
  array_data[1] = 42;
  c0_check_bounds(array, 1);
  CHECK(array_data[1] == 42);
  free(array);

  array = c0_alloc_array((int32_t)sizeof(int32_t), 0);
  CHECK(array != NULL && array->length == 0);
  free(array);

  {
    unsigned char *zeroed = (unsigned char *)c0_alloc(8);
    size_t i;
    for (i = 0; i < 8; ++i) {
      CHECK(zeroed[i] == 0);
    }
    free(zeroed);
  }

  CHECK(c0_div(-21, 4) == -5);
  CHECK(c0_mod(-21, 4) == -1);
  CHECK(c0_shl(3, 2) == 12);
  CHECK(c0_shr(-8, 2) == -2);
  CHECK(c0_lib_string_length(NULL) == 0);
  CHECK(c0_lib_string_equal(NULL, ""));
  CHECK(c0_lib_string_charat("abc", 1) == 'b');

  joined = c0_lib_string_join(NULL, "runtime");
  CHECK(strcmp(joined, "runtime") == 0);
  sub = c0_lib_string_sub("runtime", 1, 4);
  CHECK(strcmp(sub, "unt") == 0);
  single = c0_lib_string_fromchar('x');
  CHECK(strcmp(single, "x") == 0);
  free((void *)joined);
  free((void *)sub);
  free((void *)single);

  parsed_int = c0_lib_parse_int(" -2147483648", 10);
  CHECK(parsed_int != NULL && *parsed_int == INT32_MIN);
  free(parsed_int);
  CHECK(c0_lib_parse_int("12x", 10) == NULL);
  CHECK(c0_lib_parse_int(NULL, 10) == NULL);
  CHECK(c0_lib_parse_int("1", 1) == NULL);
  parsed_bool = c0_lib_parse_bool("true");
  CHECK(parsed_bool != NULL && *parsed_bool == 1);
  free(parsed_bool);
  CHECK(c0_lib_parse_bool("False") == NULL);
  CHECK(c0_lib_parse_bool(NULL) == NULL);

  random_a = c0_lib_init_rand(1234);
  random_b = c0_lib_init_rand(1234);
  CHECK(c0_lib_rand(random_a) == c0_lib_rand(random_b));
  CHECK(c0_lib_rand(random_a) == c0_lib_rand(random_b));
  free(random_a);
  free(random_b);
  CHECK(c0_lib_abs(-5) == 5);
  CHECK(c0_lib_min(2, 3) == 2);
  CHECK(c0_lib_max(2, 3) == 3);

  output = fopen("test_runtime_tmp.txt", "w");
  CHECK(output != NULL);
  CHECK(fputs("first line\nsecond line\n", output) >= 0);
  CHECK(fclose(output) == 0);
  file = c0_lib_file_read("test_runtime_tmp.txt");
  CHECK(file != NULL && c0_lib_file_eof(file) == 0);
  joined = c0_lib_file_readline(file);
  CHECK(strcmp(joined, "first line") == 0);
  free((void *)joined);
  joined = c0_lib_file_readline(file);
  CHECK(strcmp(joined, "second line") == 0);
  free((void *)joined);
  CHECK(c0_lib_file_readline(file) == NULL);
  CHECK(c0_lib_file_eof(file) != 0);
  c0_lib_file_close(file);
  CHECK(remove("test_runtime_tmp.txt") == 0);
  CHECK(c0_lib_file_read(NULL) == NULL);

  CHECK(c0_lib_image_load(NULL) == NULL);
  CHECK(c0_lib_image_width(NULL) == 0);
  CHECK(c0_lib_image_height(NULL) == 0);

#ifndef _WIN32
  expect_abort(abort_division);
  expect_abort(abort_remainder);
  expect_abort(abort_shift);
  expect_abort(abort_bounds);
  expect_abort(abort_negative_array);
#endif

  puts("runtime tests passed");
  return 0;
}
