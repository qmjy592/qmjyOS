#ifndef QMJY_SCHED_ROUND_ROBIN_H
#define QMJY_SCHED_ROUND_ROBIN_H

#include <stdint.h>

/* Return the next ready slot, or -1 when no slot is ready. */
int qm_sched_round_robin_select_ready(const uint8_t *states,
                                      uint32_t count,
                                      uint32_t after_index,
                                      uint8_t ready_state);

/* A zero quantum is invalid and never expires. */
int qm_sched_round_robin_quantum_expired(uint32_t elapsed_ticks,
                                         uint32_t quantum_ticks);

#endif
