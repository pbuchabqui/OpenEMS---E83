/* Falso do firmware/mpc5565/intc.h para o teste de host da cola (sem assembly PowerPC). */
#ifndef E83_INTC_H
#define E83_INTC_H
#include <stdint.h>
typedef void (*e83_isr_t)(void);
#define E83_INTC_OK 0
int32_t e83_intc_install(uint32_t vector, e83_isr_t isr, uint32_t priority);
static inline uint32_t e83_irq_save(void) { return 0u; }
static inline void e83_irq_restore(uint32_t msr) { (void)msr; }
#endif
