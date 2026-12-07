/**
 * addr_test.c - pruebas de addr.c. Dueño: Santi.
 */
#include <arpa/inet.h>
#include <check.h>
#include <stdlib.h>
#include <string.h>

#include "addr.h"

/** sockaddr a partir de una IP literal, IPv4 o IPv6 */
static struct sockaddr_storage ip(const char *text){
    struct sockaddr_storage ss;
    memset(&ss, 0, sizeof(ss));
    struct sockaddr_in *in = (struct sockaddr_in *)&ss;
    struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&ss;
    if(inet_pton(AF_INET, text, &in->sin_addr) == 1){
        in->sin_family = AF_INET;
    }else{
        ck_assert_int_eq(inet_pton(AF_INET6, text, &in6->sin6_addr), 1);
        in6->sin6_family = AF_INET6;
    }
    return ss;
}

/** R-11: lo que main.c rechaza como dirección de la administración */
START_TEST(test_unspecified){
    const char *yes[] = { "0.0.0.0", "::", "::ffff:0.0.0.0" };
    for(size_t i = 0; i < sizeof(yes) / sizeof(yes[0]); i++){
        struct sockaddr_storage ss = ip(yes[i]);
        ck_assert_msg(addr_is_unspecified((struct sockaddr *)&ss), "%s", yes[i]);
    }
}
END_TEST

START_TEST(test_not_unspecified){
    const char *no[] = { "127.0.0.1", "::1", "::ffff:127.0.0.1", "192.168.1.50", "0.0.0.1" };
    for(size_t i = 0; i < sizeof(no) / sizeof(no[0]); i++){
        struct sockaddr_storage ss = ip(no[i]);
        ck_assert_msg(!addr_is_unspecified((struct sockaddr *)&ss), "%s", no[i]);
    }
    ck_assert(!addr_is_unspecified(NULL));
    struct sockaddr_storage other = { .ss_family = AF_UNIX };
    ck_assert(!addr_is_unspecified((struct sockaddr *)&other));
}
END_TEST

static Suite *suite(void){
    Suite *s  = suite_create("addr");
    TCase *tc = tcase_create("addr");

    tcase_add_test(tc, test_unspecified);
    tcase_add_test(tc, test_not_unspecified);
    suite_add_tcase(s, tc);
    return s;
}

int main(void){
    SRunner *sr = srunner_create(suite());
    // CK_ENV: como CK_NORMAL, salvo que CK_VERBOSITY indique otra cosa.
    srunner_run_all(sr, CK_ENV);
    const int failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
