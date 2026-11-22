/* RV64IM freestanding CoreMark port for architecture simulation. */
#ifndef CORE_PORTME_H
#define CORE_PORTME_H

#include <stddef.h>
#include <stdint.h>

#define HAS_FLOAT       0
#define HAS_TIME_H      0
#define USE_CLOCK       0
#define HAS_STDIO       0
#define HAS_PRINTF      0
#define SEED_METHOD     SEED_VOLATILE
#define MEM_METHOD      MEM_STATIC
#define MULTITHREAD     1
#define USE_PTHREAD     0
#define USE_FORK        0
#define USE_SOCKET      0
#define MAIN_HAS_NOARGC 1
#define MAIN_HAS_NORETURN 0

#define COMPILER_VERSION "riscv64-unknown-elf-gcc"
#define COMPILER_FLAGS   "-O2 -march=rv64im -mabi=lp64 freestanding"
#define MEM_LOCATION     "static data memory"

typedef int16_t   ee_s16;
typedef uint16_t  ee_u16;
typedef int32_t   ee_s32;
typedef uint32_t  ee_u32;
typedef uint8_t   ee_u8;
typedef double    ee_f32;
typedef uintptr_t ee_ptr_int;
typedef size_t    ee_size_t;

#ifndef NULL
#define NULL ((void *)0)
#endif

#define align_mem(x) ((void *)(4U + (((ee_ptr_int)(x)-1U) & ~(ee_ptr_int)3U)))

typedef uint64_t CORETIMETYPE;
typedef uint64_t CORE_TICKS;

typedef struct CORE_PORTABLE_S
{
    ee_u8 portable_id;
} core_portable;

extern ee_u32 default_num_contexts;

void portable_init(core_portable *p, int *argc, char *argv[]);
void portable_fini(core_portable *p);

/* Compile every official diagnostic/report call to a side-effect-free value. */
#define ee_printf(...) ((void)0)

#if !defined(PROFILE_RUN) && !defined(PERFORMANCE_RUN) && !defined(VALIDATION_RUN)
#define PERFORMANCE_RUN 1
#endif

#endif /* CORE_PORTME_H */
