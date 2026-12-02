#include "c0_runtime.h"

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct file {
  FILE *stream;
};

struct args {
  int32_t count;
  const char **values;
};

struct rand {
  uint32_t state;
};

struct image {
  int32_t width;
  int32_t height;
};

static const char *normalize_string(const char *s) {
  return s != NULL ? s : "";
}

static int32_t int32_from_bits(uint32_t bits) {
  int32_t value;
  memcpy(&value, &bits, sizeof(value));
  return value;
}

static char *read_line(FILE *stream) {
  size_t length = 0;
  size_t capacity = 128;
  char *line = (char *)malloc(capacity);
  int ch;

  if (line == NULL) {
    c0_abort("out of memory");
  }

  while ((ch = fgetc(stream)) != EOF && ch != '\n') {
    if (length + 1 >= capacity) {
      size_t new_capacity = capacity * 2;
      char *new_line;
      if (new_capacity < capacity) {
        free(line);
        c0_abort("line is too long");
      }
      new_line = (char *)realloc(line, new_capacity);
      if (new_line == NULL) {
        free(line);
        c0_abort("out of memory");
      }
      line = new_line;
      capacity = new_capacity;
    }
    line[length++] = (char)ch;
  }

  if (ch == EOF && ferror(stream)) {
    free(line);
    c0_abort("input error");
  }
  if (ch == EOF && length == 0) {
    free(line);
    return NULL;
  }

  if (length > 0 && line[length - 1] == '\r') {
    --length;
  }
  line[length] = '\0';
  return line;
}

void *c0_alloc(int32_t size) {
  void *memory = calloc(1, size > 0 ? (size_t)size : 1);
  if (memory == NULL) {
    c0_abort("out of memory");
  }
  return memory;
}

C0Array *c0_alloc_array(int32_t elem_size, int32_t count) {
  size_t payload_size;
  C0Array *array;

  if (count < 0 || elem_size < 0) {
    c0_abort("invalid array size");
  }
  if (elem_size > 0 &&
      (size_t)count > (SIZE_MAX - sizeof(C0Array)) / (size_t)elem_size) {
    c0_abort("array size overflow");
  }

  payload_size = (size_t)elem_size * (size_t)count;
  array = (C0Array *)calloc(1, sizeof(C0Array) + payload_size);
  if (array == NULL) {
    c0_abort("out of memory");
  }
  array->length = count;
  return array;
}

void c0_abort(const char *msg) {
  fprintf(stderr, "C0 runtime abort: %s\n", normalize_string(msg));
  exit(1);
}

void c0_assert_fail(const char *file, int32_t line) {
  fprintf(stderr, "C0 assertion failed at %s:%d\n", normalize_string(file),
          line);
  exit(1);
}

void c0_error(const char *msg) {
  fprintf(stderr, "C0 error: %s\n", normalize_string(msg));
  exit(1);
}

void c0_check_null(const void *ptr) {
  if (ptr == NULL) {
    c0_abort("null pointer");
  }
}

void c0_check_bounds(const C0Array *arr, int32_t index) {
  if (arr == NULL || index < 0 || index >= arr->length) {
    c0_abort("array index out of bounds");
  }
}

int32_t c0_div(int32_t a, int32_t b) {
  if (b == 0 || (a == INT32_MIN && b == -1)) {
    c0_abort("invalid integer division");
  }
  return a / b;
}

int32_t c0_mod(int32_t a, int32_t b) {
  if (b == 0 || (a == INT32_MIN && b == -1)) {
    c0_abort("invalid integer remainder");
  }
  return a % b;
}

int32_t c0_shl(int32_t a, int32_t k) {
  if (k < 0 || k >= 32) {
    c0_abort("invalid shift amount");
  }
  return int32_from_bits((uint32_t)a << (uint32_t)k);
}

int32_t c0_shr(int32_t a, int32_t k) {
  uint32_t shifted;
  if (k < 0 || k >= 32) {
    c0_abort("invalid shift amount");
  }
  if (a < 0) {
    shifted = (uint32_t)~((~(uint32_t)a) >> (uint32_t)k);
  } else {
    shifted = (uint32_t)a >> (uint32_t)k;
  }
  return int32_from_bits(shifted);
}

void c0_lib_print(const char *s) {
  fputs(normalize_string(s), stdout);
}

void c0_lib_printint(int32_t x) {
  printf("%" PRId32, x);
}

void c0_lib_printchar(char c) {
  putchar((unsigned char)c);
}

void c0_lib_printbool(c0_bool b) {
  fputs(b ? "true" : "false", stdout);
}

void c0_lib_println(const char *s) {
  c0_lib_print(s);
  putchar('\n');
}

void c0_lib_flush(void) {
  if (fflush(stdout) == EOF) {
    c0_abort("output error");
  }
}

c0_bool c0_lib_eof(void) {
  return feof(stdin) ? 1 : 0;
}

const char *c0_lib_readline(void) {
  return read_line(stdin);
}

int32_t c0_lib_string_length(const char *s) {
  size_t length = strlen(normalize_string(s));
  if (length > INT32_MAX) {
    c0_abort("string is too long");
  }
  return (int32_t)length;
}

char c0_lib_string_charat(const char *s, int32_t idx) {
  s = normalize_string(s);
  if (idx < 0 || (size_t)idx >= strlen(s)) {
    c0_abort("string index out of bounds");
  }
  return s[idx];
}

const char *c0_lib_string_join(const char *a, const char *b) {
  size_t a_length;
  size_t b_length;
  char *result;

  a = normalize_string(a);
  b = normalize_string(b);
  a_length = strlen(a);
  b_length = strlen(b);
  if (b_length > SIZE_MAX - a_length - 1) {
    c0_abort("string is too long");
  }
  result = (char *)malloc(a_length + b_length + 1);
  if (result == NULL) {
    c0_abort("out of memory");
  }
  memcpy(result, a, a_length);
  memcpy(result + a_length, b, b_length + 1);
  return result;
}

const char *c0_lib_string_sub(const char *s, int32_t start, int32_t end) {
  size_t length;
  size_t sub_length;
  char *result;

  s = normalize_string(s);
  length = strlen(s);
  if (start < 0 || end < start || (size_t)end > length) {
    c0_abort("invalid string slice");
  }
  sub_length = (size_t)(end - start);
  result = (char *)malloc(sub_length + 1);
  if (result == NULL) {
    c0_abort("out of memory");
  }
  memcpy(result, s + start, sub_length);
  result[sub_length] = '\0';
  return result;
}

c0_bool c0_lib_string_equal(const char *a, const char *b) {
  return strcmp(normalize_string(a), normalize_string(b)) == 0 ? 1 : 0;
}

const char *c0_lib_string_fromchar(char c) {
  char *result = (char *)malloc(2);
  if (result == NULL) {
    c0_abort("out of memory");
  }
  result[0] = c;
  result[1] = '\0';
  return result;
}

int32_t *c0_lib_parse_int(const char *s, int32_t base) {
  char *end;
  long value;
  int32_t *result;

  s = normalize_string(s);
  if (base < 2 || base > 36 || *s == '\0') {
    return NULL;
  }
  errno = 0;
  value = strtol(s, &end, base);
  if (errno == ERANGE || end == s || *end != '\0' || value < INT32_MIN ||
      value > INT32_MAX) {
    return NULL;
  }
  result = (int32_t *)malloc(sizeof(*result));
  if (result == NULL) {
    c0_abort("out of memory");
  }
  *result = (int32_t)value;
  return result;
}

c0_bool *c0_lib_parse_bool(const char *s) {
  c0_bool *result;
  s = normalize_string(s);
  if (strcmp(s, "true") != 0 && strcmp(s, "false") != 0) {
    return NULL;
  }
  result = (c0_bool *)malloc(sizeof(*result));
  if (result == NULL) {
    c0_abort("out of memory");
  }
  *result = strcmp(s, "true") == 0 ? 1 : 0;
  return result;
}

file_t c0_lib_file_read(const char *path) {
  struct file *file;
  FILE *stream = fopen(normalize_string(path), "r");
  if (stream == NULL) {
    return NULL;
  }
  file = (struct file *)malloc(sizeof(*file));
  if (file == NULL) {
    fclose(stream);
    c0_abort("out of memory");
  }
  file->stream = stream;
  return file;
}

void c0_lib_file_close(file_t f) {
  c0_check_null(f);
  if (fclose(f->stream) == EOF) {
    free(f);
    c0_abort("file close failed");
  }
  free(f);
}

const char *c0_lib_file_readline(file_t f) {
  c0_check_null(f);
  return read_line(f->stream);
}

c0_bool c0_lib_file_eof(file_t f) {
  c0_check_null(f);
  return feof(f->stream) ? 1 : 0;
}

args_t c0_lib_args_parse(int32_t argc, C0Array *argv) {
  struct args *args;
  if (argc < 0 || (argv != NULL && argc > argv->length) ||
      (argv == NULL && argc > 0)) {
    c0_abort("invalid argument array");
  }
  if ((size_t)argc > SIZE_MAX / sizeof(char *)) {
    c0_abort("argument array size overflow");
  }
  args = (struct args *)malloc(sizeof(*args));
  if (args == NULL) {
    c0_abort("out of memory");
  }
  args->count = argc;
  args->values =
      argc == 0 ? NULL : (const char **)malloc((size_t)argc * sizeof(char *));
  if (argc > 0 && args->values == NULL) {
    free(args);
    c0_abort("out of memory");
  }
  if (argc > 0) {
    memcpy(args->values, c0_array_data(argv), (size_t)argc * sizeof(char *));
  }
  return args;
}

const char *c0_lib_args_get(args_t a, int32_t idx) {
  c0_check_null(a);
  if (idx < 0 || idx >= a->count) {
    c0_abort("argument index out of bounds");
  }
  return normalize_string(a->values[idx]);
}

int32_t c0_lib_args_count(args_t a) {
  c0_check_null(a);
  return a->count;
}

rand_t c0_lib_init_rand(int32_t seed) {
  struct rand *random = (struct rand *)malloc(sizeof(*random));
  if (random == NULL) {
    c0_abort("out of memory");
  }
  random->state = (uint32_t)seed;
  return random;
}

int32_t c0_lib_rand(rand_t r) {
  c0_check_null(r);
  r->state = r->state * UINT32_C(1103515245) + UINT32_C(12345);
  return (int32_t)(r->state & UINT32_C(0x7fffffff));
}

int32_t c0_lib_abs(int32_t x) {
  if (x == INT32_MIN) {
    c0_abort("integer absolute value overflow");
  }
  return x < 0 ? -x : x;
}

int32_t c0_lib_min(int32_t a, int32_t b) {
  return a < b ? a : b;
}

int32_t c0_lib_max(int32_t a, int32_t b) {
  return a > b ? a : b;
}

image_t c0_lib_image_load(const char *path) {
  (void)normalize_string(path);
  return NULL;
}

int32_t c0_lib_image_width(image_t im) {
  (void)im;
  return 0;
}

int32_t c0_lib_image_height(image_t im) {
  (void)im;
  return 0;
}

#ifndef C0_RUNTIME_NO_MAIN
int main(int argc, char **argv) {
  int32_t res;
  (void)argc;
  (void)argv;
  res = c0_main();
  printf("%" PRId32 "\n", res);
  fflush(stdout);
  return 0;
}
#endif
