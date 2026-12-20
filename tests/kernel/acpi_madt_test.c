#include "arch/x86_64/smp/acpi_madt.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define TEST_RSDP_PHYS 0x0800ULL
#define TEST_XSDT_PHYS 0x1000ULL
#define TEST_MADT_PHYS 0x2000ULL
#define TEST_XSDT_SIZE 44U
#define TEST_MADT_SIZE 110U

struct fake_tables {
    uint8_t rsdp[36];
    uint8_t xsdt[TEST_XSDT_SIZE];
    uint8_t madt[TEST_MADT_SIZE];
};

struct visit_state {
    qm_acpi_cpu_info_t cpus[4];
    uint32_t count;
    qm_status_t stop_status;
};

static void write_le32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static void write_le64(uint8_t *p, uint64_t value)
{
    write_le32(p, (uint32_t)value);
    write_le32(p + 4U, (uint32_t)(value >> 32));
}

static void set_checksum(uint8_t *bytes, size_t length, size_t checksum_offset)
{
    uint8_t sum = 0U;
    size_t i;
    bytes[checksum_offset] = 0U;
    for (i = 0; i < length; ++i)
        sum = (uint8_t)(sum + bytes[i]);
    bytes[checksum_offset] = (uint8_t)(0U - sum);
}

static const void *fake_map(void *context, uint64_t physical, size_t size)
{
    struct fake_tables *tables = (struct fake_tables *)context;
    if (physical == TEST_XSDT_PHYS && size <= sizeof(tables->xsdt))
        return tables->xsdt;
    if (physical == TEST_MADT_PHYS && size <= sizeof(tables->madt))
        return tables->madt;
    return NULL;
}

static qm_status_t visit_cpu(void *context, const qm_acpi_cpu_info_t *cpu)
{
    struct visit_state *state = (struct visit_state *)context;
    assert(state != NULL && cpu != NULL);
    assert(state->count < 4U);
    state->cpus[state->count++] = *cpu;
    return state->stop_status;
}

static void build_tables(struct fake_tables *tables)
{
    uint8_t *entry;
    memset(tables, 0, sizeof(*tables));

    memcpy(tables->rsdp, "RSD PTR ", 8U);
    tables->rsdp[15] = 2U;
    write_le32(tables->rsdp + 16U, 0U);
    write_le32(tables->rsdp + 20U, sizeof(tables->rsdp));
    write_le64(tables->rsdp + 24U, TEST_XSDT_PHYS);
    set_checksum(tables->rsdp, 20U, 8U);
    set_checksum(tables->rsdp, sizeof(tables->rsdp), 32U);

    memcpy(tables->xsdt, "XSDT", 4U);
    write_le32(tables->xsdt + 4U, sizeof(tables->xsdt));
    tables->xsdt[8] = 1U;
    write_le64(tables->xsdt + 36U, TEST_MADT_PHYS);
    set_checksum(tables->xsdt, sizeof(tables->xsdt), 9U);

    memcpy(tables->madt, "APIC", 4U);
    write_le32(tables->madt + 4U, sizeof(tables->madt));
    tables->madt[8] = 5U;
    write_le32(tables->madt + 36U, 0xFEE00000U);
    write_le32(tables->madt + 40U, 1U);

    /* Processor Local APIC: enabled BSP. */
    entry = tables->madt + 44U;
    entry[0] = 0U; entry[1] = 8U; entry[2] = 0U; entry[3] = 0x10U;
    write_le32(entry + 4U, 1U);

    /* Disabled local APIC entry is valid but is not sent to the visitor. */
    entry += 8U;
    entry[0] = 0U; entry[1] = 8U; entry[2] = 1U; entry[3] = 0x11U;
    write_le32(entry + 4U, 0U);

    /* x2APIC processor entry. */
    entry += 8U;
    entry[0] = 9U; entry[1] = 16U;
    write_le32(entry + 4U, 0x1234U);
    write_le32(entry + 8U, 1U);
    write_le32(entry + 12U, 2U);

    /* I/O APIC entry. */
    entry += 16U;
    entry[0] = 1U; entry[1] = 12U; entry[2] = 2U;
    write_le32(entry + 4U, 0xFEC00000U);
    write_le32(entry + 8U, 0U);

    /* 64-bit Local APIC address override. */
    entry += 12U;
    entry[0] = 5U; entry[1] = 12U;
    write_le64(entry + 4U, 0xFEE01000ULL);

    /* ISA source override: IRQ 9 -> GSI 20, active-low and level-triggered. */
    entry += 12U;
    entry[0] = 2U; entry[1] = 10U; entry[2] = 0U; entry[3] = 9U;
    write_le32(entry + 4U, 20U);
    entry[8] = 0x0FU; entry[9] = 0U;
    set_checksum(tables->madt, sizeof(tables->madt), 9U);
}

int main(void)
{
    struct fake_tables tables;
    struct visit_state visit = {{{0}}, 0U, QM_OK};
    qm_acpi_madt_info_t info;

    build_tables(&tables);
    assert(qm_acpi_madt_parse(tables.rsdp, fake_map, &tables,
                              visit_cpu, &visit, &info) == QM_OK);
    assert(visit.count == 2U);
    assert(visit.cpus[0].processor_uid == 0U);
    assert(visit.cpus[0].apic_id == 0x10U);
    assert(visit.cpus[0].enabled == 1U);
    assert(visit.cpus[1].is_x2apic == 1U);
    assert(visit.cpus[1].apic_id == 0x1234U);
    assert(info.local_apic_physical == 0xFEE01000ULL);
    assert(info.processor_count == 2U);
    assert(info.io_apic_count == 1U);
    assert(info.io_apics[0].id == 2U);
    assert(info.io_apics[0].physical_address == 0xFEC00000U);
    assert(info.io_apics[0].gsi_base == 0U);
    assert(info.interrupt_override_count == 1U);
    assert(info.interrupt_overrides[0].bus == 0U);
    assert(info.interrupt_overrides[0].source_irq == 9U);
    assert(info.interrupt_overrides[0].gsi == 20U);
    assert(info.interrupt_overrides[0].flags == 0x0FU);
    assert(info.cpus[0].apic_id == 0x10U);
    assert(info.cpus[0].enabled == 1U);
    assert(info.cpus[1].apic_id == 0x1234U);
    assert(info.cpus[1].enabled == 1U);

    visit.count = 0U;
    visit.stop_status = QM_ERR_INTERRUPTED;
    assert(qm_acpi_madt_parse(tables.rsdp, fake_map, &tables,
                              visit_cpu, &visit, &info) ==
           QM_ERR_INTERRUPTED);
    assert(visit.count == 1U);

    visit.count = 0U;
    visit.stop_status = QM_OK;
    tables.madt[45] = 0U;
    set_checksum(tables.madt, sizeof(tables.madt), 9U);
    assert(qm_acpi_madt_parse(tables.rsdp, fake_map, &tables,
                              visit_cpu, &visit, &info) == QM_ERR_CORRUPT);

    build_tables(&tables);
    tables.rsdp[8] ^= 1U;
    assert(qm_acpi_madt_parse(tables.rsdp, fake_map, &tables,
                              visit_cpu, &visit, &info) == QM_ERR_CORRUPT);

    build_tables(&tables);
    tables.madt[108] = 2U;
    set_checksum(tables.madt, sizeof(tables.madt), 9U);
    assert(qm_acpi_madt_parse(tables.rsdp, fake_map, &tables,
                              visit_cpu, &visit, &info) == QM_ERR_CORRUPT);

    build_tables(&tables);
    assert(qm_acpi_madt_parse(NULL, fake_map, &tables,
                              visit_cpu, &visit, &info) == QM_ERR_INVALID);

    puts("ACPI RSDP/XSDT/MADT checksum, xAPIC/x2APIC discovery and bounds tests: PASS");
    return 0;
}
