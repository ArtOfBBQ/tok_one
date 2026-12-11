#ifndef T1_ASSERT_H
#define T1_ASSERT_H

#include "T1_stdint.h"

// compiled out when inactive: no side effects in conditions
#if T1_ASSERTS_ACTIVE == T1_ACTIVE
void T1_assert_failed(
    const char * file, uint32_t line, const char * condition);
#define T1_assert(condition) \
    ((condition) ? (void)0 : \
        T1_assert_failed(__FILE__, __LINE__, #condition))
#elif T1_ASSERTS_ACTIVE == T1_INACTIVE
#define T1_assert(condition) ((void)0)
#else
#error
#endif

void T1_crash(const char * crash_message);

#endif // T1_ASSERT_H
