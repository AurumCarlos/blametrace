/* minitest.h - tiny unit-test harness (no external dependency). */
#ifndef MINITEST_H
#define MINITEST_H

#include <stdio.h>
#include <string.h>

extern int mt_checks;
extern int mt_failures;

#define CHECK(cond)                                                                 \
    do {                                                                            \
        mt_checks++;                                                                \
        if (!(cond)) {                                                              \
            mt_failures++;                                                          \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                           \
    } while (0)

#define CHECK_STREQ(got, want)                                                      \
    do {                                                                            \
        const char *mt_g = (got), *mt_w = (want);                                   \
        mt_checks++;                                                                \
        if (!mt_g || !mt_w || strcmp(mt_g, mt_w) != 0) {                            \
            mt_failures++;                                                          \
            fprintf(stderr, "%s:%d: expected \"%s\", got \"%s\"\n", __FILE__,       \
                    __LINE__, mt_w ? mt_w : "(null)", mt_g ? mt_g : "(null)");      \
        }                                                                           \
    } while (0)

#define CHECK_INTEQ(got, want)                                                      \
    do {                                                                            \
        long long mt_g = (long long)(got), mt_w = (long long)(want);                \
        mt_checks++;                                                                \
        if (mt_g != mt_w) {                                                         \
            mt_failures++;                                                          \
            fprintf(stderr, "%s:%d: expected %lld, got %lld\n", __FILE__, __LINE__, \
                    mt_w, mt_g);                                                    \
        }                                                                           \
    } while (0)

/* Suites, one per test file. */
void suite_decode(void);
void suite_symbolize(void);
void suite_blame(void);
void suite_json(void);
void suite_normalize(void);
void suite_seccomp(void);
void suite_trace(void);
void suite_gui_core(void);

#endif
