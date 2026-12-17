#include "qmjy/pci_mmio.h"
#include "drivers/pci/pci_intx.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------------ fake MMIO */

#define FAKE_VIRTUAL_OFFSET 0x100000000ULL

struct fake_mmio {
    uint64_t last_physical;
    uint64_t last_size;
    uint32_t last_flags;
    uint32_t map_calls;
    uint32_t unmap_calls;
    int fail;
};

static qm_status_t fake_map(void *opaque, uint64_t physical, size_t size,
                            uint32_t flags, volatile void **mapping)
{
    struct fake_mmio *hw = opaque;

    if (mapping == NULL)
        return QM_ERR_INVALID;
    if ((physical & (QM_PCI_MMIO_PAGE_SIZE - 1ULL)) != 0ULL)
        return QM_ERR_ALIGNMENT;
    if (size == 0U || (size & (QM_PCI_MMIO_PAGE_SIZE - 1U)) != 0U)
        return QM_ERR_ALIGNMENT;
    hw->map_calls++;
    hw->last_physical = physical;
    hw->last_size = size;
    hw->last_flags = flags;
    if (hw->fail)
        return QM_ERR_NO_MEMORY;
    *mapping = (volatile void *)(uintptr_t)(physical + FAKE_VIRTUAL_OFFSET);
    return QM_OK;
}

static void fake_unmap(void *opaque, volatile void *mapping, size_t size)
{
    struct fake_mmio *hw = opaque;
    (void)mapping;
    (void)size;
    hw->unmap_calls++;
}

/* ----------------------------------------------------------- fake IOAPIC */

struct fake_ioapic {
    uint32_t regs[256];
    uint32_t writes;
};

static qm_status_t fake_ioapic_read(void *opaque, uint8_t reg, uint32_t *value)
{
    struct fake_ioapic *hw = opaque;
    *value = hw->regs[reg];
    return QM_OK;
}

static qm_status_t fake_ioapic_write(void *opaque, uint8_t reg, uint32_t value)
{
    struct fake_ioapic *hw = opaque;
    hw->regs[reg] = value;
    hw->writes++;
    return QM_OK;
}

/* ---------------------------------------------------------- fake PCI cfg */

struct fake_config {
    uint32_t interrupt_register;
    int fail;
};

static qm_status_t fake_config_read32(void *opaque, qm_pci_address_t address,
                                      uint16_t offset, uint32_t *value)
{
    struct fake_config *cfg = opaque;
    (void)address;
    if (cfg->fail)
        return QM_ERR_IO;
    *value = offset == 0x3CU ? cfg->interrupt_register : 0U;
    return QM_OK;
}

static qm_status_t fake_config_write32(void *opaque, qm_pci_address_t address,
                                       uint16_t offset, uint32_t value)
{
    (void)opaque;
    (void)address;
    (void)offset;
    (void)value;
    return QM_ERR_NOT_SUPPORTED;
}

static qm_pci_device_t make_device(uint8_t bus, uint8_t device,
                                   uint8_t function)
{
    qm_pci_device_t dev;
    memset(&dev, 0, sizeof(dev));
    dev.address.bus = bus;
    dev.address.device = device;
    dev.address.function = function;
    dev.header_type = 0x00U;
    return dev;
}

static qm_pci_bar_t make_bar(uint8_t index, uint64_t base, uint64_t size)
{
    qm_pci_bar_t bar;
    memset(&bar, 0, sizeof(bar));
    bar.index = index;
    bar.base = base;
    bar.size = size;
    return bar;
}

static void test_mmio_validation(void)
{
    struct fake_mmio hw;
    qm_pci_mmio_t mmio;
    const qm_pci_mmio_ops_t ops = { fake_map, fake_unmap };
    qm_pci_device_t device = make_device(0U, 2U, 0U);
    qm_pci_bar_t bar = make_bar(0U, 0xFEBC0000ULL, 0x100U);
    void *mapping = NULL;

    memset(&hw, 0, sizeof(hw));
    assert(qm_pci_mmio_init(&mmio, &ops, &hw) == QM_OK);
    assert(qm_pci_mmio_init(NULL, &ops, &hw) == QM_ERR_INVALID);
    assert(qm_pci_mmio_active_count(&mmio) == 0U);

    bar.is_io = 1U;
    assert(qm_pci_mmio_map_bar(&mmio, &device, &bar, 0U, &mapping) ==
           QM_ERR_NOT_SUPPORTED);
    bar.is_io = 0U;

    bar.base = 0U;
    assert(qm_pci_mmio_map_bar(&mmio, &device, &bar, 0U, &mapping) ==
           QM_ERR_STATE);
    bar.base = 0xFEBC0000ULL;

    bar.size = 0U;
    assert(qm_pci_mmio_map_bar(&mmio, &device, &bar, 0U, &mapping) ==
           QM_ERR_RANGE);
    bar.size = 0x100U;

    assert(qm_pci_mmio_map_bar(&mmio, &device, &bar, 0x40U, &mapping) ==
           QM_ERR_INVALID);
    assert(hw.map_calls == 0U);
}

static void test_mmio_map_and_release(void)
{
    struct fake_mmio hw;
    qm_pci_mmio_t mmio;
    const qm_pci_mmio_ops_t ops = { fake_map, fake_unmap };
    qm_pci_device_t device = make_device(0U, 3U, 0U);
    qm_pci_bar_t bar = make_bar(0U, 0xFEBC0F00ULL, 0x200U);
    void *first = NULL;
    void *second = NULL;

    memset(&hw, 0, sizeof(hw));
    assert(qm_pci_mmio_init(&mmio, &ops, &hw) == QM_OK);

    assert(qm_pci_mmio_map_bar(&mmio, &device, &bar,
                               QM_PCI_MMIO_CACHE_UNCACHED, &first) == QM_OK);
    assert(first != NULL);
    /* Base is page aligned down; the size covers the 0xF00 prefix plus the
     * BAR itself, so a BAR straddling a page boundary maps two pages. */
    assert(hw.last_physical == 0xFEBC0000ULL);
    assert(hw.last_size == 0x2000U);
    assert(hw.last_flags == QM_PCI_MMIO_CACHE_UNCACHED);
    assert(qm_pci_mmio_active_count(&mmio) == 1U);

    /* A second map of the same BAR is a reference, not a new mapping. */
    assert(qm_pci_mmio_map_bar(&mmio, &device, &bar, 0U, &second) == QM_OK);
    assert(second == first);
    assert(hw.map_calls == 1U);
    assert(qm_pci_mmio_active_count(&mmio) == 1U);

    assert(qm_pci_mmio_unmap_bar(&mmio, &device, &bar) == QM_OK);
    assert(hw.unmap_calls == 0U);
    assert(qm_pci_mmio_active_count(&mmio) == 1U);

    assert(qm_pci_mmio_unmap_bar(&mmio, &device, &bar) == QM_OK);
    assert(hw.unmap_calls == 1U);
    assert(qm_pci_mmio_active_count(&mmio) == 0U);
    assert(qm_pci_mmio_unmap_bar(&mmio, &device, &bar) == QM_ERR_NOT_FOUND);

    /* A failed mapping leaves no state behind and never unmaps. */
    hw.fail = 1;
    assert(qm_pci_mmio_map_bar(&mmio, &device, &bar, 0U, &first) ==
           QM_ERR_NO_MEMORY);
    assert(qm_pci_mmio_active_count(&mmio) == 0U);
    assert(hw.unmap_calls == 1U);
    hw.fail = 0;

    /* Different functions of the same device are distinct mappings. */
    {
        qm_pci_device_t other = make_device(0U, 3U, 1U);
        assert(qm_pci_mmio_map_bar(&mmio, &other, &bar, 0U, &first) == QM_OK);
        assert(qm_pci_mmio_active_count(&mmio) == 1U);
        assert(qm_pci_mmio_unmap_bar(&mmio, &other, &bar) == QM_OK);
        assert(qm_pci_mmio_active_count(&mmio) == 0U);
    }
}

static void test_mmio_exhaustion(void)
{
    struct fake_mmio hw;
    qm_pci_mmio_t mmio;
    const qm_pci_mmio_ops_t ops = { fake_map, fake_unmap };
    uint32_t i;

    memset(&hw, 0, sizeof(hw));
    assert(qm_pci_mmio_init(&mmio, &ops, &hw) == QM_OK);
    for (i = 0U; i < QM_PCI_MMIO_MAX_MAPPINGS; ++i) {
        qm_pci_device_t device = make_device(0U, (uint8_t)(i + 1U), 0U);
        qm_pci_bar_t bar = make_bar(0U, 0xF0000000ULL + i * 0x1000ULL, 0x100U);
        void *mapping = NULL;
        assert(qm_pci_mmio_map_bar(&mmio, &device, &bar, 0U, &mapping) ==
               QM_OK);
    }
    {
        qm_pci_device_t device = make_device(0U, 31U, 0U);
        qm_pci_bar_t bar = make_bar(1U, 0xFA000000ULL, 0x100U);
        void *mapping = NULL;
        assert(qm_pci_mmio_map_bar(&mmio, &device, &bar, 0U, &mapping) ==
               QM_ERR_NO_SPACE);
    }
    assert(qm_pci_mmio_active_count(&mmio) == QM_PCI_MMIO_MAX_MAPPINGS);
}

static void test_intx_swizzle(void)
{
    assert(qm_pci_intx_swizzle(0U, 1U) == 1U);
    assert(qm_pci_intx_swizzle(1U, 1U) == 2U);
    assert(qm_pci_intx_swizzle(2U, 1U) == 3U);
    assert(qm_pci_intx_swizzle(3U, 1U) == 4U);
    assert(qm_pci_intx_swizzle(4U, 1U) == 1U);
    assert(qm_pci_intx_swizzle(3U, 4U) == 3U);
    assert(qm_pci_intx_swizzle(0U, 0U) == 0U);
    assert(qm_pci_intx_swizzle(0U, 5U) == 0U);
}

static void test_intx_route(void)
{
    struct fake_ioapic hw;
    struct fake_config cfg;
    qm_ioapic_t ioapic;
    const qm_ioapic_ops_t ioapic_ops = { fake_ioapic_read, fake_ioapic_write };
    const qm_pci_config_ops_t config_ops = { fake_config_read32,
                                             fake_config_write32 };
    qm_pci_device_t device = make_device(0U, 2U, 0U);
    uint32_t gsi = 0U;
    uint32_t low_reg;

    memset(&hw, 0, sizeof(hw));
    hw.regs[QM_IOAPIC_REG_VERSION] = 0x00170011U; /* 24 redirection entries */
    assert(qm_ioapic_init(&ioapic, &ioapic_ops, &hw, 16U) == QM_OK);

    /* Pin 2 (bits 8..15 of offset 0x3C), device 2 -> swizzled pin 4. */
    cfg.interrupt_register = 0x00000200U | 0x0000000BU;
    cfg.fail = 0;
    assert(qm_pci_intx_route(&config_ops, &cfg, &device, &ioapic,
                             16U, 0x2AU, 1U,
                             QM_IOAPIC_ROUTE_LEVEL, &gsi) == QM_OK);
    assert(gsi == 19U); /* 16 + (4 - 1) */
    low_reg = QM_IOAPIC_REG_REDIR_BASE + (gsi - 16U) * 2U;
    assert(hw.regs[low_reg] == (0x2AU | QM_IOAPIC_REDIR_LEVEL));
    assert(hw.regs[low_reg + 1U] == (1U << 24));

    /* Pin 0 means the device has no INTx. */
    cfg.interrupt_register = 0x00000000U;
    assert(qm_pci_intx_route(&config_ops, &cfg, &device, &ioapic,
                             16U, 0x2AU, 1U, 0U, &gsi) ==
           QM_ERR_NOT_SUPPORTED);

    /* A config-space read failure must not program the IOAPIC. */
    cfg.fail = 1;
    cfg.interrupt_register = 0x00000100U;
    assert(qm_pci_intx_route(&config_ops, &cfg, &device, &ioapic,
                             16U, 0x2AU, 1U, 0U, &gsi) == QM_ERR_IO);

    /* GSI outside the IOAPIC window is rejected by the routing layer. */
    cfg.fail = 0;
    cfg.interrupt_register = 0x00000400U; /* pin 4 */
    assert(qm_pci_intx_route(&config_ops, &cfg, &device, &ioapic,
                             100U, 0x2AU, 1U, 0U, &gsi) == QM_ERR_RANGE);
}

int main(void)
{
    test_mmio_validation();
    test_mmio_map_and_release();
    test_mmio_exhaustion();
    test_intx_swizzle();
    test_intx_route();
    puts("PCI MMIO mapping, release tracking and INTx routing: PASS");
    return 0;
}
