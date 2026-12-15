#ifndef IRQ_H
#define IRQ_H

#include <stdint.h>

/* Called by irq_entry.S with the IDT vector and interrupted CS. */
void irq_handler(uint64_t vector, uint64_t interrupted_cs);

#endif
