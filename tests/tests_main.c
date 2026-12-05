/* tests_main.c - test driver */
#include "../src/keyloft.h"
#include "tests.h"

int kl_pass = 0, kl_fail = 0;

int main(void) {
    if (kl_net_init() != KL_OK) {
        fprintf(stderr, "network init failed\n");
        return 1;
    }

    printf("[resp] basic ...\n");        test_resp_parse_basic();
    printf("[resp] inline ... \n");      test_resp_parse_inline();
    printf("[resp] fragmented ...\n");   test_resp_parse_fragmented();
    printf("[resp] errors ...\n");       test_resp_parse_errors();
    printf("[db] set/get/del ...\n");    test_db_set_get_del();
    printf("[db] ttl lazy ...\n");       test_db_ttl_lazy();
    printf("[db] active expire ...\n");  test_db_active_expire();
    printf("[db] lru eviction ...\n");   test_db_lru_eviction();
    printf("[aof] roundtrip ...\n");     test_aof_roundtrip();
    printf("[net] integration ...\n");   test_integration_socket();

    printf("\n%d passed, %d failed\n", kl_pass, kl_fail);
    return kl_fail ? 1 : 0;
}
