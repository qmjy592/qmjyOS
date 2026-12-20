#include "qmjy/pci.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

struct fake_pci {
    uint32_t words[256 / 4U];
};

static qm_status_t fake_read(void *context, qm_pci_address_t address,
                             uint16_t offset, uint32_t *value)
{
    struct fake_pci *pci = (struct fake_pci *)context;
    (void)address;
    if (pci == NULL || value == NULL || (offset & 3U) != 0U ||
        offset >= QM_PCI_CONFIG_SPACE_SIZE)
        return QM_ERR_INVALID;
    *value = pci->words[offset / 4U];
    return QM_OK;
}

static qm_status_t fake_write(void *context, qm_pci_address_t address,
                              uint16_t offset, uint32_t value)
{
    struct fake_pci *pci = (struct fake_pci *)context;
    (void)address;
    if (pci == NULL || (offset & 3U) != 0U ||
        offset >= QM_PCI_CONFIG_SPACE_SIZE)
        return QM_ERR_INVALID;
    pci->words[offset / 4U] = value;
    return QM_OK;
}

int main(void)
{
    struct fake_pci pci;
    const qm_pci_config_ops_t ops = { fake_read, fake_write };
    qm_pci_device_t device;
    qm_pci_msi_t msi;
    qm_pci_msix_t msix;
    uint16_t offset;

    memset(&pci, 0, sizeof(pci));
    memset(&device, 0, sizeof(device));
    device.address.bus = 0U;
    device.address.device = 3U;
    device.address.function = 0U;

    pci.words[0x04U / 4U] = QM_PCI_STATUS_CAPABILITIES;
    pci.words[0x34U / 4U] = 0x50U;
    pci.words[0x50U / 4U] = 0x00810005U;
    pci.words[0x58U / 4U] = 0U;
    pci.words[0x5CU / 4U] = 0U;

    assert(qm_pci_find_capability(&ops, &pci, &device,
                                  QM_PCI_CAPABILITY_MSI, &offset) == QM_OK);
    assert(offset == 0x50U);
    assert(qm_pci_msi_configure(&ops, &pci, &device, 7U, 0x45U,
                                &msi) == QM_OK);
    assert(msi.enabled != 0U);
    assert(msi.is_64_bit != 0U);
    assert(msi.address_low == (0xFEE00000U | (7U << 12)));
    assert(msi.address_high == 0U);
    assert(msi.data == 0x0045U);
    assert((pci.words[0x50U / 4U] >> 16) & 0x0001U);

    pci.words[0x50U / 4U] = 0x00030011U;
    pci.words[0x54U / 4U] = 0x10021002U;
    pci.words[0x58U / 4U] = 0x20032003U;
    assert(qm_pci_find_capability(&ops, &pci, &device,
                                  QM_PCI_CAPABILITY_MSIX, &offset) == QM_OK);
    assert(offset == 0x50U);
    assert(qm_pci_msix_configure(&ops, &pci, &device, 1U, &msix) == QM_OK);
    assert(msix.enabled != 0U);
    assert(msix.table_size == 4U);
    assert(msix.table_bar == 2U);
    assert(msix.table_offset == 0x10021000U);
    assert(msix.pending_bar == 3U);
    assert(msix.pending_offset == 0x20032000U);
    assert(pci.words[0x50U / 4U] == 0x80030011U);
    assert((pci.words[0x04U / 4U] & 0x0400U) == 0U);
    assert(qm_pci_msix_configure(&ops, &pci, &device, 0U, &msix) == QM_OK);
    assert(msix.enabled == 0U);
    assert(pci.words[0x50U / 4U] == 0x00030011U);

    puts("PCI MSI/MSI-X capability discovery and programming tests: PASS");
    return 0;
}
