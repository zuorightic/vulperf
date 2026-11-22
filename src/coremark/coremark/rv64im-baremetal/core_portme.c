#include "coremark.h"

#define COREMARK_MMIO_DONE_ADDR  ((ee_ptr_int)0x10000000ULL)
#define COREMARK_MMIO_DONE_MAGIC UINT64_C(0x434f52454d41524b)

volatile ee_s32 seed1_volatile = 0;
volatile ee_s32 seed2_volatile = 0;
volatile ee_s32 seed3_volatile = 0x66;
volatile ee_s32 seed4_volatile = 10;
volatile ee_s32 seed5_volatile = 0;

ee_u32 default_num_contexts = 1;

static CORETIMETYPE synthetic_clock;
static CORETIMETYPE start_time_value;
static CORETIMETYPE stop_time_value;

static CORETIMETYPE
baremetal_clock(void)
{
    CORETIMETYPE value = synthetic_clock;
    synthetic_clock += 10;
    return value;
}

void
start_time(void)
{
    start_time_value = baremetal_clock();
}

void
stop_time(void)
{
    stop_time_value = baremetal_clock();
}

CORE_TICKS
get_time(void)
{
    return stop_time_value - start_time_value;
}

secs_ret
time_in_secs(CORE_TICKS ticks)
{
    return (secs_ret)ticks;
}

void
portable_init(core_portable *p, int *argc, char *argv[])
{
    (void)argc;
    (void)argv;
    synthetic_clock = 0;
    p->portable_id   = 1;
}

void
portable_fini(core_portable *p)
{
    volatile uint64_t *done = (volatile uint64_t *)COREMARK_MMIO_DONE_ADDR;
    p->portable_id           = 0;
    *done                    = COREMARK_MMIO_DONE_MAGIC;
}

void *
portable_malloc(ee_size_t size)
{
    (void)size;
    return NULL;
}

void
portable_free(void *p)
{
    (void)p;
}

