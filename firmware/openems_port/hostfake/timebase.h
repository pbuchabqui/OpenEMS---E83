/* Falso do firmware/mpc5565/timebase.h para o teste de host da cola: o TB vem do teste. */
#ifndef E83_TIMEBASE_H
#define E83_TIMEBASE_H
#include <stdint.h>
uint64_t e83_tb_read(void);
#endif
