#include "qmjy/pci.h"

#include <assert.h>
#include <stdio.h>

int main(void)
{
    qm_pci_resource_allocator_t allocator;
    uint64_t base = 0U;

    qm_pci_resource_allocator_init(&allocator);
    assert(qm_pci_resource_reserve(&allocator,
                                   QM_PCI_RESOURCE_MEM32,
                                   0xFC000000ULL, 0x00001000ULL) == QM_OK);
    assert(qm_pci_resource_reserve(&allocator,
                                   QM_PCI_RESOURCE_MEM32,
                                   0xFC200000ULL, 0x1000ULL) == QM_OK);
    assert(qm_pci_resource_allocate(&allocator,
                                   QM_PCI_RESOURCE_MEM32,
                                   0xF0000000ULL, 0xFFFFFFFFULL,
                                   0x1000ULL, 0x10000ULL, &base) == QM_OK);
    assert(base == 0xF0000000ULL);
    assert(qm_pci_resource_reserve(&allocator,
                                   QM_PCI_RESOURCE_MEM32,
                                   base, 0x10000ULL) == QM_ERR_EXISTS);
    assert(qm_pci_resource_release(&allocator,
                                   QM_PCI_RESOURCE_MEM32,
                                   base, 0x10000ULL) == QM_OK);
    assert(qm_pci_resource_release(&allocator,
                                   QM_PCI_RESOURCE_MEM32,
                                   base, 0x10000ULL) == QM_ERR_NOT_FOUND);

    assert(qm_pci_resource_allocate(&allocator,
                                   QM_PCI_RESOURCE_MEM32,
                                   0xFC001000ULL, 0xFCFFFFFFULL,
                                   0x1000ULL, 0x1000ULL, &base) == QM_OK);
    assert(base == 0xFC001000ULL);

    assert(qm_pci_resource_reserve(&allocator,
                                   QM_PCI_RESOURCE_IO,
                                   0x1000ULL, 0x100ULL) == QM_OK);
    assert(qm_pci_resource_allocate(&allocator,
                                   QM_PCI_RESOURCE_IO,
                                   0x1000ULL, 0xFFFFULL,
                                   0x100ULL, 0x100ULL, &base) == QM_OK);
    assert(base == 0x1100ULL);
    assert(qm_pci_resource_release(&allocator,
                                   QM_PCI_RESOURCE_IO,
                                   0x1100ULL, 0x100ULL) == QM_OK);
    assert(qm_pci_resource_reserve(&allocator,
                                   QM_PCI_RESOURCE_IO,
                                   0x1100ULL, 0x100ULL) == QM_OK);
    assert(qm_pci_resource_allocate(&allocator,
                                   QM_PCI_RESOURCE_IO,
                                   0x1000ULL, 0xFFFFULL,
                                   0x100ULL, 0x100ULL, &base) == QM_OK);
    assert(base == 0x1200ULL);

    assert(qm_pci_resource_allocate(&allocator,
                                   QM_PCI_RESOURCE_MEM64,
                                   0ULL, 0xFFFFULL,
                                   0x1000ULL, 0x1000ULL, &base) == QM_OK);
    assert(base == 0ULL);

    puts("PCI BAR resource reserve, align, conflict and release tests: PASS");
    return 0;
}
