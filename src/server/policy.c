#include "policy.h"

/* STUB(Tony): permite todo. */

void
policy_set_management(const struct sockaddr *addr) {
    (void)addr;
}

bool
policy_allows(const struct sockaddr *dst) {
    (void)dst;
    return true;
}
