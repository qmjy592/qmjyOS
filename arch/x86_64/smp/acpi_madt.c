#include "acpi_madt.h"
#include "qmjy/smp.h"

#include <stddef.h>

#define ACPI_RSDP_SIGNATURE "RSD PTR "
#define ACPI_RSDP_V1_SIZE 20U
#define ACPI_RSDP_V2_MIN_SIZE 36U
#define ACPI_SDT_HEADER_SIZE 36U
#define ACPI_MAX_RSDP_SIZE 4096U
#define ACPI_SIG_RSDT 0x54445352U /* RSDT */
#define ACPI_SIG_XSDT 0x54445358U /* XSDT */
#define ACPI_SIG_MADT 0x43495041U /* APIC */
#define MADT_TYPE_LOCAL_APIC 0U
#define MADT_TYPE_IO_APIC 1U
#define MADT_TYPE_INTERRUPT_OVERRIDE 2U
#define MADT_TYPE_LOCAL_APIC_OVERRIDE 5U
#define MADT_TYPE_LOCAL_X2APIC 9U

struct acpi_sdt_header {
    uint8_t signature[4];
    uint32_t length;
    uint8_t revision;
    uint8_t checksum;
    uint8_t oem_id[6];
    uint8_t oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
} __attribute__((packed));

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t read_le64(const uint8_t *p)
{
    return (uint64_t)read_le32(p) | ((uint64_t)read_le32(p + 4U) << 32);
}

static int checksum_valid(const uint8_t *bytes, size_t length)
{
    uint8_t sum = 0U;
    size_t i;
    if (bytes == NULL || length == 0U)
        return 0;
    for (i = 0; i < length; ++i)
        sum = (uint8_t)(sum + bytes[i]);
    return sum == 0U;
}

static qm_status_t map_checked(qm_acpi_map_fn mapper,
                               void *context,
                               uint64_t address,
                               size_t minimum_size,
                               const uint8_t **out_bytes)
{
    const void *mapped;
    if (mapper == NULL || out_bytes == NULL || address == 0U ||
        minimum_size == 0U)
        return QM_ERR_INVALID;
    mapped = mapper(context, address, minimum_size);
    if (mapped == NULL)
        return QM_ERR_NOT_FOUND;
    *out_bytes = (const uint8_t *)mapped;
    return QM_OK;
}

static qm_status_t find_madt(const uint8_t *rsdt,
                             uint32_t root_length,
                             uint32_t entry_size,
                             qm_acpi_map_fn mapper,
                             void *map_context,
                             const uint8_t **out_madt,
                             uint32_t *out_madt_length)
{
    uint32_t offset;
    if (root_length < ACPI_SDT_HEADER_SIZE || entry_size == 0U ||
        ((root_length - ACPI_SDT_HEADER_SIZE) % entry_size) != 0U)
        return QM_ERR_CORRUPT;

    for (offset = ACPI_SDT_HEADER_SIZE; offset < root_length;
         offset += entry_size) {
        uint64_t address = entry_size == 8U ?
            read_le64(rsdt + offset) : read_le32(rsdt + offset);
        const uint8_t *header;
        const uint8_t *table;
        uint32_t length;
        qm_status_t status;

        if (address == 0U)
            continue;
        status = map_checked(mapper, map_context, address,
                             ACPI_SDT_HEADER_SIZE, &header);
        if (status != QM_OK)
            return status;
        length = read_le32(header + 4U);
        if (length < ACPI_SDT_HEADER_SIZE ||
            length > QM_ACPI_MADT_MAX_TABLE_SIZE)
            return QM_ERR_CORRUPT;
        status = map_checked(mapper, map_context, address, length, &table);
        if (status != QM_OK)
            return status;
        if (!checksum_valid(table, length))
            return QM_ERR_CORRUPT;
        if (read_le32(table) == ACPI_SIG_MADT) {
            *out_madt = table;
            *out_madt_length = length;
            return QM_OK;
        }
    }
    return QM_ERR_NOT_FOUND;
}

static qm_status_t parse_madt(const uint8_t *madt,
                              uint32_t length,
                              qm_acpi_cpu_visit_fn visit_cpu,
                              void *visit_context,
                              qm_acpi_madt_info_t *info)
{
    uint32_t offset;
    uint32_t apic_ids[QM_SMP_MAX_CPUS];
    uint32_t apic_count = 0U;
    if (length < 44U)
        return QM_ERR_CORRUPT;

    info->local_apic_physical = read_le32(madt + 36U);
    info->flags = read_le32(madt + 40U);
    info->processor_count = 0U;
    info->io_apic_count = 0U;
    info->interrupt_override_count = 0U;

    for (offset = 44U; offset < length;) {
        uint8_t type;
        uint8_t sub_length;
        const uint8_t *entry;
        qm_acpi_cpu_info_t cpu;
        int is_cpu = 0;
        uint32_t i;

        if (length - offset < 2U)
            return QM_ERR_CORRUPT;
        entry = madt + offset;
        type = entry[0];
        sub_length = entry[1];
        if (sub_length < 2U || (uint32_t)sub_length > length - offset)
            return QM_ERR_CORRUPT;

        if (type == MADT_TYPE_LOCAL_APIC) {
            if (sub_length < 8U)
                return QM_ERR_CORRUPT;
            cpu.processor_uid = entry[2];
            cpu.apic_id = entry[3];
            cpu.flags = read_le32(entry + 4U);
            cpu.is_x2apic = 0U;
            is_cpu = 1;
        } else if (type == MADT_TYPE_LOCAL_X2APIC) {
            if (sub_length < 16U)
                return QM_ERR_CORRUPT;
            cpu.apic_id = read_le32(entry + 4U);
            cpu.flags = read_le32(entry + 8U);
            cpu.processor_uid = read_le32(entry + 12U);
            cpu.is_x2apic = 1U;
            is_cpu = 1;
        } else if (type == MADT_TYPE_IO_APIC) {
            qm_acpi_io_apic_info_t *io_apic;
            if (sub_length < 12U)
                return QM_ERR_CORRUPT;
            if (info->io_apic_count >= QM_ACPI_MADT_MAX_IO_APICS)
                return QM_ERR_NO_SPACE;
            io_apic = &info->io_apics[info->io_apic_count];
            io_apic->id = entry[2];
            io_apic->reserved[0] = 0U;
            io_apic->reserved[1] = 0U;
            io_apic->reserved[2] = 0U;
            io_apic->physical_address = read_le32(entry + 4U);
            io_apic->gsi_base = read_le32(entry + 8U);
            if (io_apic->physical_address == 0U)
                return QM_ERR_CORRUPT;
            ++info->io_apic_count;
        } else if (type == MADT_TYPE_INTERRUPT_OVERRIDE) {
            qm_acpi_interrupt_override_t *override;
            uint16_t flags;
            uint16_t polarity;
            uint16_t trigger;
            if (sub_length < 10U)
                return QM_ERR_CORRUPT;
            if (info->interrupt_override_count >= QM_ACPI_MADT_MAX_ISO)
                return QM_ERR_NO_SPACE;
            flags = (uint16_t)entry[8] | ((uint16_t)entry[9] << 8);
            polarity = flags & 3U;
            trigger = (flags >> 2) & 3U;
            if ((flags & 0xFFF0U) != 0U || polarity == 2U || trigger == 2U)
                return QM_ERR_CORRUPT;
            override =
                &info->interrupt_overrides[info->interrupt_override_count];
            override->bus = entry[2];
            override->source_irq = entry[3];
            override->gsi = read_le32(entry + 4U);
            override->flags = flags;
            ++info->interrupt_override_count;
        } else if (type == MADT_TYPE_LOCAL_APIC_OVERRIDE) {
            if (sub_length < 12U)
                return QM_ERR_CORRUPT;
            info->local_apic_physical = read_le64(entry + 4U);
        }

        if (is_cpu) {
            cpu.enabled = (cpu.flags & 1U) != 0U ? 1U : 0U;
            cpu.online_capable = (cpu.flags & 2U) != 0U ? 1U : 0U;
            cpu.reserved = 0U;
            if (cpu.enabled || cpu.online_capable) {
                for (i = 0U; i < apic_count; ++i) {
                    if (apic_ids[i] == cpu.apic_id)
                        return QM_ERR_CORRUPT;
                }
                if (apic_count >= QM_SMP_MAX_CPUS)
                    return QM_ERR_NO_SPACE;
                apic_ids[apic_count++] = cpu.apic_id;
                if (info->processor_count == UINT32_MAX)
                    return QM_ERR_OVERFLOW;
                info->cpus[info->processor_count] = cpu;
                ++info->processor_count;
                if (visit_cpu != NULL) {
                    qm_status_t status = visit_cpu(visit_context, &cpu);
                    if (status != QM_OK)
                        return status;
                }
            }
        }
        offset += sub_length;
    }

    if (info->local_apic_physical == 0U || info->processor_count == 0U)
        return QM_ERR_CORRUPT;
    return QM_OK;
}

qm_status_t qm_acpi_madt_parse(const void *rsdp_pointer,
                               qm_acpi_map_fn map_physical,
                               void *map_context,
                               qm_acpi_cpu_visit_fn visit_cpu,
                               void *visit_context,
                               qm_acpi_madt_info_t *out_info)
{
    const uint8_t *rsdp = (const uint8_t *)rsdp_pointer;
    const uint8_t *root_header;
    const uint8_t *root;
    const uint8_t *madt;
    uint64_t root_address;
    uint32_t root_length;
    uint32_t madt_length;
    uint32_t entry_size;
    uint32_t rsdp_length;
    uint8_t revision;
    uint32_t i;
    qm_status_t status;

    if (out_info != NULL) {
        out_info->local_apic_physical = 0U;
        out_info->flags = 0U;
        out_info->processor_count = 0U;
        out_info->io_apic_count = 0U;
        out_info->interrupt_override_count = 0U;
        for (i = 0U; i < QM_SMP_MAX_CPUS; ++i) {
            out_info->cpus[i].processor_uid = 0U;
            out_info->cpus[i].apic_id = 0U;
            out_info->cpus[i].flags = 0U;
            out_info->cpus[i].is_x2apic = 0U;
            out_info->cpus[i].enabled = 0U;
            out_info->cpus[i].online_capable = 0U;
            out_info->cpus[i].reserved = 0U;
        }
    }
    if (rsdp == NULL || map_physical == NULL || out_info == NULL)
        return QM_ERR_INVALID;
    if (rsdp[0] != ACPI_RSDP_SIGNATURE[0] ||
        rsdp[1] != ACPI_RSDP_SIGNATURE[1] ||
        rsdp[2] != ACPI_RSDP_SIGNATURE[2] ||
        rsdp[3] != ACPI_RSDP_SIGNATURE[3] ||
        rsdp[4] != ACPI_RSDP_SIGNATURE[4] ||
        rsdp[5] != ACPI_RSDP_SIGNATURE[5] ||
        rsdp[6] != ACPI_RSDP_SIGNATURE[6] ||
        rsdp[7] != ACPI_RSDP_SIGNATURE[7])
        return QM_ERR_CORRUPT;
    if (!checksum_valid(rsdp, ACPI_RSDP_V1_SIZE))
        return QM_ERR_CORRUPT;

    revision = rsdp[15];
    root_address = read_le32(rsdp + 16U);
    entry_size = 4U;
    if (revision >= 2U) {
        rsdp_length = read_le32(rsdp + 20U);
        if (rsdp_length < ACPI_RSDP_V2_MIN_SIZE ||
            rsdp_length > ACPI_MAX_RSDP_SIZE ||
            !checksum_valid(rsdp, rsdp_length))
            return QM_ERR_CORRUPT;
        if (read_le64(rsdp + 24U) != 0U) {
            root_address = read_le64(rsdp + 24U);
            entry_size = 8U;
        }
    }
    if (root_address == 0U)
        return QM_ERR_NOT_FOUND;

    status = map_checked(map_physical, map_context, root_address,
                         ACPI_SDT_HEADER_SIZE, &root_header);
    if (status != QM_OK)
        return status;
    root_length = read_le32(root_header + 4U);
    if (root_length < ACPI_SDT_HEADER_SIZE ||
        root_length > QM_ACPI_MADT_MAX_TABLE_SIZE)
        return QM_ERR_CORRUPT;
    status = map_checked(map_physical, map_context, root_address,
                         root_length, &root);
    if (status != QM_OK)
        return status;
    if (!checksum_valid(root, root_length))
        return QM_ERR_CORRUPT;
    if ((entry_size == 8U && read_le32(root) != ACPI_SIG_XSDT) ||
        (entry_size == 4U && read_le32(root) != ACPI_SIG_RSDT))
        return QM_ERR_CORRUPT;

    status = find_madt(root, root_length, entry_size, map_physical,
                       map_context, &madt, &madt_length);
    if (status != QM_OK)
        return status;
    return parse_madt(madt, madt_length, visit_cpu, visit_context, out_info);
}
