#include "../../sched/policies/round_robin.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

int main(void)
{
    const uint8_t states[] = {1U, 2U, 1U, 2U, 0U};

    assert(qm_sched_round_robin_select_ready(states, 5U, 0U, 1U) == 2);
    assert(qm_sched_round_robin_select_ready(states, 5U, 2U, 1U) == 0);
    assert(qm_sched_round_robin_select_ready(states, 5U, 4U, 1U) == 0);
    assert(qm_sched_round_robin_select_ready(states, 5U, 0U, 3U) == -1);
    assert(qm_sched_round_robin_select_ready(NULL, 5U, 0U, 1U) == -1);
    assert(qm_sched_round_robin_select_ready(states, 0U, 0U, 1U) == -1);

    assert(!qm_sched_round_robin_quantum_expired(0U, 5U));
    assert(!qm_sched_round_robin_quantum_expired(4U, 5U));
    assert(qm_sched_round_robin_quantum_expired(5U, 5U));
    assert(qm_sched_round_robin_quantum_expired(6U, 5U));
    assert(!qm_sched_round_robin_quantum_expired(100U, 0U));

    puts("Round-robin scheduler policy tests: PASS");
    return 0;
}
