#ifndef C0_RUNTIME_H
#define C0_RUNTIME_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Core C0 Value & Aggregate ABI
 * ============================================================================
 * - int    : int32_t               (LLVM: i32)
 * - bool   : c0_bool (uint8_t 0/1) (LLVM: i8)
 * - char   : char                  (LLVM: i8)
 * - string : const char*           (LLVM: ptr; NULL is treated as "")
 * - T*     : void* / T*            (LLVM: ptr)
 * - T[]    : C0Array*              (LLVM: ptr; 16-byte header + elements;
 *                                   NULL represents the default zero-length array)
 * ============================================================================ */

typedef uint8_t c0_bool;

/* 16-byte header guarantees payload alignment for structs/pointers on 64-bit. */
typedef struct C0Array {
  int32_t length;
  uint32_t reserved;
  uint64_t align_pad;
} C0Array;

static inline void *c0_array_data(C0Array *arr) {
  return (void *)(arr + 1);
}

/* Entry point emitted by the LLVM backend for C0 `int main()`.
 * The runtime's C main() calls c0_main(), prints the returned integer to
 * stdout (c0-ref.pdf Section 16), and returns OS exit code 0. */
extern int32_t c0_main(void);

/* ============================================================================
 * Memory Allocation, Safety Checks & Runtime Exceptions
 * ============================================================================ */

void *c0_alloc(int32_t size);
C0Array *c0_alloc_array(int32_t elem_size, int32_t count);

void c0_abort(const char *msg);
void c0_assert_fail(const char *file, int32_t line);
void c0_error(const char *msg);

void c0_check_null(const void *ptr);
void c0_check_bounds(const C0Array *arr, int32_t index);

int32_t c0_div(int32_t a, int32_t b);
int32_t c0_mod(int32_t a, int32_t b);
int32_t c0_shl(int32_t a, int32_t k);
int32_t c0_shr(int32_t a, int32_t k);

/* ============================================================================
 * Opaque Standard Library Handles
 * ============================================================================ */

struct file;
typedef struct file *file_t;

struct args;
typedef struct args *args_t;

struct rand;
typedef struct rand *rand_t;

struct image;
typedef struct image *image_t;

/* ============================================================================
 * C0 Standard Libraries (prefixed c0_lib_ to avoid libc symbol collisions
 * such as rand(void), abs(int), printf, etc.)
 * ============================================================================ */

/* <conio> */
void c0_lib_print(const char *s);
void c0_lib_printint(int32_t x);
void c0_lib_printchar(char c);
void c0_lib_printbool(c0_bool b);
void c0_lib_println(const char *s);
void c0_lib_flush(void);
c0_bool c0_lib_eof(void);
const char *c0_lib_readline(void);

/* <string> */
int32_t c0_lib_string_length(const char *s);
char c0_lib_string_charat(const char *s, int32_t idx);
const char *c0_lib_string_join(const char *a, const char *b);
const char *c0_lib_string_sub(const char *s, int32_t start, int32_t end);
c0_bool c0_lib_string_equal(const char *a, const char *b);
const char *c0_lib_string_fromchar(char c);

/* <parse> */
int32_t *c0_lib_parse_int(const char *s, int32_t base);
c0_bool *c0_lib_parse_bool(const char *s);

/* <file> */
file_t c0_lib_file_read(const char *path);
void c0_lib_file_close(file_t f);
const char *c0_lib_file_readline(file_t f);
c0_bool c0_lib_file_eof(file_t f);

/* <args> */
args_t c0_lib_args_parse(int32_t argc, C0Array *argv);
const char *c0_lib_args_get(args_t a, int32_t idx);
int32_t c0_lib_args_count(args_t a);

/* <rand> */
rand_t c0_lib_init_rand(int32_t seed);
int32_t c0_lib_rand(rand_t r);

/* <util> */
int32_t c0_lib_abs(int32_t x);
int32_t c0_lib_min(int32_t a, int32_t b);
int32_t c0_lib_max(int32_t a, int32_t b);

/* <img> */
image_t c0_lib_image_load(const char *path);
int32_t c0_lib_image_width(image_t im);
int32_t c0_lib_image_height(image_t im);

#ifdef __cplusplus
}
#endif

#endif /* C0_RUNTIME_H */
