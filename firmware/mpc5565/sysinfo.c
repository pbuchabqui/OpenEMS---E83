/* Identificacao do chip e causa do ultimo reset (GM ACDelco E83). Ver sysinfo.h. NAO executado em chip. */
#include "sysinfo.h"
#include "watchdog.h"

#define BIT32(n) (1u << (31 - (n)))
_Static_assert(E83_RSR_PORS == BIT32(0) && E83_RSR_ERS == BIT32(1) && E83_RSR_LLRS == BIT32(2), "SIU_RSR 0-2");
_Static_assert(E83_RSR_LCRS == BIT32(3) && E83_RSR_WDRS == BIT32(4) && E83_RSR_CRS == BIT32(5), "SIU_RSR 3-5");
_Static_assert(E83_RSR_SSRS == BIT32(14) && E83_RSR_SERF == BIT32(15), "SIU_RSR 14-15");

volatile struct e83_reset_cause e83_last_reset;

uint32_t chip_idcode(void)
{
    return *(volatile const uint32_t *)E83_SIU_MIDR_ADDR;
}

void e83_reset_cause_capture(void)
{
    uint32_t tsr;
    __asm__ volatile("mfspr %0, 336" : "=r"(tsr));
    e83_last_reset.rsr = *(volatile const uint32_t *)E83_SIU_RSR_ADDR;
    e83_last_reset.wrs = (uint8_t)((tsr >> E83_TSR_WRS_SHIFT) & 0x3u);
}
