#include "ap_startup.h"
#include "../apic/lapic.h"

qm_status_t qm_ap_startup_one(const qm_ap_startup_ops_t *ops,
                              void *context,
                              uint8_t apic_id,
                              uint8_t startup_vector,
                              uint32_t poll_limit)
{
    uint32_t poll;
    qm_status_t status;

    if (ops == NULL || ops->send_ipi == NULL || ops->is_online == NULL ||
        startup_vector == 0U)
        return QM_ERR_INVALID;
    if (poll_limit == 0U)
        return QM_ERR_RANGE;

    status = ops->send_ipi(context, apic_id, 0U,
                           QM_LAPIC_IPI_INIT);
    if (status != QM_OK)
        return status;
    if (ops->delay != NULL)
        ops->delay(context);

    status = ops->send_ipi(context, apic_id, startup_vector,
                           QM_LAPIC_IPI_STARTUP);
    if (status != QM_OK)
        return status;
    for (poll = 0U; poll < poll_limit; ++poll) {
        if (ops->is_online(context, apic_id))
            return QM_OK;
        if (ops->delay != NULL)
            ops->delay(context);
    }

    status = ops->send_ipi(context, apic_id, startup_vector,
                           QM_LAPIC_IPI_STARTUP);
    if (status != QM_OK)
        return status;
    for (poll = 0U; poll < poll_limit; ++poll) {
        if (ops->is_online(context, apic_id))
            return QM_OK;
        if (ops->delay != NULL)
            ops->delay(context);
    }
    return QM_ERR_TIMEOUT;
}
