/* tests.h - test suite declarations */
#ifndef KL_TESTS_H
#define KL_TESTS_H

#include <stdio.h>

extern int kl_pass, kl_fail;

#define KL_CHECK(cond) do { \
    if (cond) { kl_pass++; } \
    else { kl_fail++; \
        printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

#define KL_CHECK_STR(got, want) do { \
    if (strcmp(got, want) == 0) kl_pass++; \
    else { kl_fail++; \
        printf("  FAIL %s:%d  got=[%s] want=[%s]\n", __FILE__, __LINE__, got, want); } \
} while (0)

void test_resp_parse_basic(void);
void test_resp_parse_inline(void);
void test_resp_parse_fragmented(void);
void test_resp_parse_errors(void);
void test_db_set_get_del(void);
void test_db_ttl_lazy(void);
void test_db_active_expire(void);
void test_db_lru_eviction(void);
void test_aof_roundtrip(void);
void test_integration_socket(void);

#endif
