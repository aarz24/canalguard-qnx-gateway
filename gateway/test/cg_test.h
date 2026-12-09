/* Minimal test helpers, so the same tests build on the host and on QNX. */
#ifndef CG_TEST_H
#define CG_TEST_H

#include <stdio.h>

extern int cg_test_checks;
extern int cg_test_failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        cg_test_checks++;                                                    \
        if (!(cond)) {                                                       \
            cg_test_failures++;                                              \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
        }                                                                    \
    } while (0)

#define CHECK_EQ(a, b)                                                       \
    do {                                                                     \
        unsigned long long cg_a_ = (unsigned long long)(a);                  \
        unsigned long long cg_b_ = (unsigned long long)(b);                  \
        cg_test_checks++;                                                    \
        if (cg_a_ != cg_b_) {                                                \
            cg_test_failures++;                                              \
            fprintf(stderr, "FAIL %s:%d: %s == %s (got %llu, want %llu)\n",  \
                    __FILE__, __LINE__, #a, #b, cg_a_, cg_b_);               \
        }                                                                    \
    } while (0)

#define RUN(test)                                                            \
    do {                                                                     \
        int cg_before_ = cg_test_failures;                                   \
        test();                                                              \
        printf("%-48s %s\n", #test,                                          \
               cg_test_failures == cg_before_ ? "ok" : "FAILED");            \
    } while (0)

#endif /* CG_TEST_H */
