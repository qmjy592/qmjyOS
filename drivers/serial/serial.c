#include "serial.h"
#include <stdint.h>

#define COM1 0x3F8

static int serial_initialized;

#if defined(__x86_64__) && !__STDC_HOSTED__
static uint64_t serial_irq_save(void)
{
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0; cli" : "=r"(flags) :: "memory");
    return flags;
}

static void serial_irq_restore(uint64_t flags)
{
    if (flags & (1ULL << 9))
        __asm__ volatile("sti" ::: "memory");
}
#else
static uint64_t serial_irq_save(void) { return 0; }
static void serial_irq_restore(uint64_t flags) { (void)flags; }
#endif

static inline void outb(unsigned short port, unsigned char val)
{
    __asm__ volatile("outb %0, %1" :: "a"(val), "Nd"(port));
}

static inline unsigned char inb(unsigned short port)
{
    unsigned char result;
    __asm__ volatile("inb %1, %0" : "=a"(result) : "Nd"(port));
    return result;
}

void serial_init(void)
{
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x80);
    outb(COM1 + 0, 0x03);
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);
    outb(COM1 + 2, 0xC7);
    outb(COM1 + 4, 0x0B);
    serial_initialized = 1;
}

int serial_is_initialized(void)
{
    return serial_initialized;
}

static int tx_empty(void)
{
    return inb(COM1 + 5) & 0x20;
}

static void serial_putc_unlocked(char c)
{
    while (!tx_empty())
        ;
    outb(COM1, (unsigned char)c);
}

void serial_putc(char c)
{
    uint64_t flags = serial_irq_save();
    serial_putc_unlocked(c);
    serial_irq_restore(flags);
}

void serial_puts(const char *text)
{
    uint64_t flags = serial_irq_save();

    while (*text) {
        if (*text == '\n')
            serial_putc_unlocked('\r');
        serial_putc_unlocked(*text++);
    }

    serial_irq_restore(flags);
}
