#ifndef T1_OBJC_H
#define T1_OBJC_H

#include "T1_stdint.h"

void T1_objc_init(
    void * (* malloc_perma)(size_t),
    char ** const fatal_error);

// on x86-64, methods returning structs too big for registers need objc_msgSend_stret
typedef void (* T1ObjcRawFn)(void);
T1ObjcRawFn T1_objc_unsafe_get_raw_msg_send(void);

b8 T1_objc_open_framework(
    const char * framework_name);

#ifdef NDEBUG
#define T1_objc_autorelease_pool_push(x) T1_objc_autorelease_pool_push_internal()
void * T1_objc_autorelease_pool_push_internal(void);
#else
#define T1_objc_autorelease_pool_push(x) T1_objc_autorelease_pool_push_internal_with_func(__func__)
void * T1_objc_autorelease_pool_push_internal_with_func(
    const char * func);
#endif

#ifdef NDEBUG
#define T1_objc_autorelease_pool_pop(pool) T1_objc_autorelease_pool_pop_internal(pool)
void T1_objc_autorelease_pool_pop_internal(void * pool);
#else
#define T1_objc_autorelease_pool_pop(pool) T1_objc_autorelease_pool_pop_internal_with_func(pool, __func__)
void T1_objc_autorelease_pool_pop_internal_with_func(
    void * pool,
    const char * func);
#endif

void * T1_objc_get_func(
    const char * func_name);

void * T1_objc_get_class(
    const char * class_name);

void * T1_objc_inherit_from_class(
    const char * base_class_name,
    const char * new_class_name);

// type encodings: the return type, then self (@) and _cmd (:) before the arguments
void T1_objc_add_method(
    void * to_class,
    const char * method_name,
    void * func_ptr,
    const char * types_magicstr);

void T1_objc_commit_child_class(void * class_ptr);

void * T1_objc_reg_sel(
    const char * selector_name);

uintptr_t T1_objc_msg(
    void * recip,
    void * selector);

uintptr_t T1_objc_msg_1arg(
    void * recip,
    void * selector,
    uintptr_t arg1);

uintptr_t T1_objc_msg_2arg(
    void * recip,
    void * selector,
    uintptr_t arg1,
    uintptr_t arg2);

uintptr_t T1_objc_msg_3arg(
    void * recip,
    void * selector,
    uintptr_t arg1,
    uintptr_t arg2,
    uintptr_t arg3);

uintptr_t T1_objc_msg_4arg(
    void * recip,
    void * selector,
    uintptr_t arg1,
    uintptr_t arg2,
    uintptr_t arg3,
    uintptr_t arg4);

uintptr_t T1_objc_msg_1f64(
    void * recip,
    void * selector,
    f64 arg1);

f64 T1_objc_msg_get_f64(
    void * recip,
    void * selector);

void * T1_objc_nsstring_construct(
    const char * from);

char * T1_objc_nsstring_to_cstring(
    void * nsstring);

#endif // T1_OBJC_H
