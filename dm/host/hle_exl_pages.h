// The code pages a mod's plugins change when they start, made at build time (hle_exl_pages.c; docs/reference/rewriter.md, "Code plugins on iOS")
#ifndef DM_EXL_PAGES_H
#define DM_EXL_PAGES_H
#include "dm.h"

#define EXL_PAGE 0x4000ull
#define EXL_MAX_MODULES 32

int exl_capturing(void);
int exl_signed(void);

int exl_set_open(const char *dir, char *why, size_t why_len);
int exl_set_plugins(const char **names, int room);
int exl_set_place(const char *const *names, int n, char *why, size_t why_len);

uint8_t *exl_capture_reserve(size_t len);
uint8_t *exl_span(size_t *len);
uint8_t *exl_span_slot(const module_t *m, size_t *len);

void exl_start_begin(void);
int exl_page_write(const module_t *m, uint64_t off, uint32_t word);
void exl_page_touch(const module_t *m, uint64_t off);
void exl_page_refused(const module_t *m, uint64_t off);
void exl_code_read(void *dst, uint64_t src, uint64_t size);
int exl_start_end(char *why, size_t why_len);
void exl_capture_write(int (*is_plugin)(const module_t *));
#endif
