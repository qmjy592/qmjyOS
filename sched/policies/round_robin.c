#include "round_robin.h"

int qm_sched_round_robin_select_ready(const uint8_t *states,
                                      uint32_t count,
                                      uint32_t after_index,
                                      uint8_t ready_state)
{
    uint32_t offset;

    if (states == 0 || count == 0)
        return -1;

    for (offset = 1; offset <= count; ++offset) {
        uint32_t index = after_index >= count ?
            offset - 1U : (after_index + offset) % count;
        if (states[index] == ready_state)
            return (int)index;
    }
    return -1;
}

int qm_sched_round_robin_quantum_expired(uint32_t elapsed_ticks,
                                         uint32_t quantum_ticks)
{
    return quantum_ticks != 0U && elapsed_ticks >= quantum_ticks;
}
