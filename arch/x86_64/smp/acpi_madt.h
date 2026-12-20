#ifndef QMJY_ARCH_X86_64_ACPI_MADT_H
#define QMJY_ARCH_X86_64_ACPI_MADT_H

#include <stddef.h>
#include <stdint.h>
#include "qmjy/error.h"
#include "qmjy/smp.h"

#define QM_ACPI_MADT_MAX_TABLE_SIZE (1024U * 1024U)
#define QM_ACPI_MADT_MAX_IO_APICS 8U
#define QM_ACPI_MADT_MAX_ISO 16U

typedef struct qm_acpi_cpu_info {
    uint32_t processor_uid;
    uint32_t apic_id;
    uint32_t flags;
    uint8_t is_x2apic;
    uint8_t enabled;
    uint8_t online_capable;
    uint8_t reserved;
} qm_acpi_cpu_info_t;

typedef struct qm_acpi_io_apic_info {
    uint8_t id;
    uint8_t reserved[3];
    uint32_t gsi_base;
    uint64_t physical_address;
} qm_acpi_io_apic_info_t;

typedef struct qm_acpi_interrupt_override {
    uint8_t bus;
    uint8_t source_irq;
    uint16_t flags;
    uint32_t gsi;
} qm_acpi_interrupt_override_t;

typedef struct qm_acpi_madt_info {
    uint64_t local_apic_physical;
    uint32_t flags;
    uint32_t processor_count;
    uint32_t io_apic_count;
    uint32_t interrupt_override_count;
    qm_acpi_io_apic_info_t io_apics[QM_ACPI_MADT_MAX_IO_APICS];
    qm_acpi_interrupt_override_t
        interrupt_overrides[QM_ACPI_MADT_MAX_ISO];
    qm_acpi_cpu_info_t cpus[QM_SMP_MAX_CPUS];
} qm_acpi_madt_info_t;

typedef const void *(*qm_acpi_map_fn)(void *context,
                                      uint64_t physical_address,
                                      size_t minimum_size);
typedef qm_status_t (*qm_acpi_cpu_visit_fn)(void *context,
                                            const qm_acpi_cpu_info_t *cpu);

/*
 * Parse an already mapped RSDP and its MADT. All referenced physical tables
 * are obtained through map_physical; no firmware pointer is dereferenced
 * implicitly. Checksums, table sizes and subtable lengths are validated.
 */
qm_status_t qm_acpi_madt_parse(const void *rsdp,
                               qm_acpi_map_fn map_physical,
                               void *map_context,
                               qm_acpi_cpu_visit_fn visit_cpu,
                               void *visit_context,
                               qm_acpi_madt_info_t *out_info);

#endif
