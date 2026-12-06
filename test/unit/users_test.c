/**
 * users_test.c - pruebas de users.c. Dueño: Mats.
 */
#include <check.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "users.h"

static void setup(void){
    users_init();
}

static void teardown(void){
    users_destroy();
}

/** valida con largos explícitos, como llegan de la red */
static bool check(const char *name, const char *pass){
    return users_check(name, strlen(name), pass, strlen(pass));
}

START_TEST(test_add_and_check){
    ck_assert_int_eq(users_count(), 0);
    ck_assert_int_eq(users_add("juan", "clave"), USERS_OK);
    ck_assert_int_eq(users_count(), 1);

    ck_assert(check("juan", "clave"));
    ck_assert(!check("juan", "otra"));
    ck_assert(!check("juan", "clav"));
    ck_assert(!check("juan", "claves"));
    ck_assert(!check("ana", "clave"));
}
END_TEST

START_TEST(test_duplicate){
    ck_assert_int_eq(users_add("juan", "clave"), USERS_OK);
    ck_assert_int_eq(users_add("juan", "otra"), USERS_EXISTS);
    ck_assert(check("juan", "clave"));
    ck_assert_int_eq(users_count(), 1);
}
END_TEST

START_TEST(test_invalid){
    char long_str[USERS_STR_MAX + 2];
    memset(long_str, 'a', sizeof(long_str) - 1);
    long_str[sizeof(long_str) - 1] = '\0';

    ck_assert_int_eq(users_add("", "clave"), USERS_INVALID);
    ck_assert_int_eq(users_add("juan", ""), USERS_INVALID);
    ck_assert_int_eq(users_add("ju an", "clave"), USERS_INVALID);
    ck_assert_int_eq(users_add("juan", "cla:ve"), USERS_INVALID);
    ck_assert_int_eq(users_add("ju\nan", "clave"), USERS_INVALID);
    ck_assert_int_eq(users_add("jüan", "clave"), USERS_INVALID);
    ck_assert_int_eq(users_add(long_str, "clave"), USERS_INVALID);
    ck_assert_int_eq(users_add(NULL, "clave"), USERS_INVALID);

    // El máximo exacto sí se acepta.
    long_str[USERS_STR_MAX] = '\0';
    ck_assert_int_eq(users_add(long_str, "clave"), USERS_OK);
    ck_assert_int_eq(users_count(), 1);
}
END_TEST

START_TEST(test_embedded_zero){
    ck_assert_int_eq(users_add("admin", "clave"), USERS_OK);
    // "admin\0x" comparado como texto pasaría por "admin".
    ck_assert(!users_check("admin\0x", 7, "clave", 5));
    ck_assert(!users_check("admin", 5, "clave\0x", 7));
    ck_assert(users_check("admin", 5, "clave", 5));
}
END_TEST

START_TEST(test_secret_equal){
    ck_assert(users_secret_equal("clave", 5, "clave", 5));
    ck_assert(!users_secret_equal("clave", 5, "clavo", 5));
    // Un prefijo no alcanza, en ninguno de los dos órdenes.
    ck_assert(!users_secret_equal("clave", 5, "clav", 4));
    ck_assert(!users_secret_equal("clav", 4, "clave", 5));
    // Se compara por largo: un cero en el medio cuenta.
    ck_assert(!users_secret_equal("a\0b", 3, "a\0c", 3));
    ck_assert(users_secret_equal("a\0b", 3, "a\0b", 3));
    ck_assert(users_secret_equal("", 0, "", 0));
}
END_TEST

START_TEST(test_remove){
    ck_assert_int_eq(users_add("a", "1"), USERS_OK);
    ck_assert_int_eq(users_add("b", "2"), USERS_OK);
    ck_assert_int_eq(users_add("c", "3"), USERS_OK);

    ck_assert_int_eq(users_remove("b"), USERS_OK);
    ck_assert_int_eq(users_remove("b"), USERS_NOT_FOUND);
    ck_assert_int_eq(users_count(), 2);
    ck_assert(!check("b", "2"));
    ck_assert(check("a", "1"));
    ck_assert(check("c", "3"));

    // Se puede volver a crear.
    ck_assert_int_eq(users_add("b", "4"), USERS_OK);
    ck_assert(check("b", "4"));
}
END_TEST

START_TEST(test_set_password){
    ck_assert_int_eq(users_add("juan", "vieja"), USERS_OK);
    ck_assert_int_eq(users_set_password("juan", "nueva"), USERS_OK);
    ck_assert(check("juan", "nueva"));
    ck_assert(!check("juan", "vieja"));

    ck_assert_int_eq(users_set_password("juan", "con espacio"), USERS_INVALID);
    ck_assert(check("juan", "nueva"));
    ck_assert_int_eq(users_set_password("ana", "x"), USERS_NOT_FOUND);
}
END_TEST

struct visit_ctx {
    char   names[8][8];
    size_t n;
};

static void collect(const char *name, void *ctx){
    struct visit_ctx *v = ctx;
    strcpy(v->names[v->n++], name);
}

START_TEST(test_foreach_keeps_order){
    struct visit_ctx v = { .n = 0 };
    users_add("c", "1");
    users_add("a", "1");
    users_add("b", "1");
    users_remove("a");

    users_foreach(collect, &v);
    ck_assert_int_eq(v.n, 2);
    ck_assert_str_eq(v.names[0], "c");
    ck_assert_str_eq(v.names[1], "b");
}
END_TEST

START_TEST(test_many_users){
    char name[16];
    for(int i = 0; i < 1000; i++){
        snprintf(name, sizeof(name), "u%d", i);
        ck_assert_int_eq(users_add(name, "x"), USERS_OK);
    }
    ck_assert_int_eq(users_count(), 1000);
    ck_assert(check("u999", "x"));
}
END_TEST

START_TEST(test_strerror){
    ck_assert_str_eq(users_strerror(USERS_EXISTS), "el usuario ya existe");
    ck_assert_str_eq(users_strerror((enum users_status)99), "error desconocido");
}
END_TEST

static Suite *suite(void){
    Suite *s  = suite_create("users");
    TCase *tc = tcase_create("users");
    tcase_add_checked_fixture(tc, setup, teardown);

    tcase_add_test(tc, test_add_and_check);
    tcase_add_test(tc, test_duplicate);
    tcase_add_test(tc, test_invalid);
    tcase_add_test(tc, test_embedded_zero);
    tcase_add_test(tc, test_secret_equal);
    tcase_add_test(tc, test_remove);
    tcase_add_test(tc, test_set_password);
    tcase_add_test(tc, test_foreach_keeps_order);
    tcase_add_test(tc, test_many_users);
    tcase_add_test(tc, test_strerror);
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
