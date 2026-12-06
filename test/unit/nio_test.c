/**
 * nio_test.c - pruebas de nio.c. Dueño: Santi.
 */
#include <check.h>
#include <errno.h>
#include <stdlib.h>

#include "nio.h"

START_TEST(test_would_block){
    // Ninguno de los tres es un error (contratos.md §5).
    errno = EAGAIN;
    ck_assert(nio_would_block());
    errno = EWOULDBLOCK;
    ck_assert(nio_would_block());
    errno = EINTR;
    ck_assert(nio_would_block());
}
END_TEST

START_TEST(test_real_errors){
    errno = ECONNRESET;
    ck_assert(!nio_would_block());
    errno = EPIPE;
    ck_assert(!nio_would_block());
    errno = 0;
    ck_assert(!nio_would_block());
}
END_TEST

static Suite *suite(void){
    Suite *s  = suite_create("nio");
    TCase *tc = tcase_create("nio");

    tcase_add_test(tc, test_would_block);
    tcase_add_test(tc, test_real_errors);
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
