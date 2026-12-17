#include "serial.h"
#include <stdint.h>

#define COM1 0x3F8
#define QM_SERIAL_SLOTS 16U
#define QM_SERIAL_LINE_MAX 160U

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

/*
 * Serial output is shared by every CPU, and a single log line is assembled from
 * several serial_puts() calls (message, hex value, newline).  Writing each call
 * straight to COM1 lets concurrent CPUs interleave characters inside a line,
 * which mangled the per-AP scheduler evidence under -smp 4.  Buffer a line per
 * CPU and flush it as one unit under a cross-CPU lock, so every line reaches the
 * console intact and in one piece.
 */
static volatile int serial_lock;
static char serial_line[QM_SERIAL_SLOTS][QM_SERIAL_LINE_MAX];
static uint32_t serial_line_len[QM_SERIAL_SLOTS];

static uint32_t serial_cpu_slot(void)
{
#if defined(__x86_64__) && !__STDC_HOSTED__
    uint32_t ebx = 0U;

    __asm__ volatile("cpuid" : "=b"(ebx) : "a"(1U) : "ecx", "edx", "memory");
    return (ebx >> 24) & (QM_SERIAL_SLOTS - 1U);
#else
    return 0U;
#endif
}

/* Take the console for one line; interrupts stay off so a nested print cannot
   deadlock against the CPU that already owns the port. */
static uint64_t serial_console_acquire(void)
{
    uint64_t flags = serial_irq_save();

    while (__atomic_exchange_n(&serial_lock, 1, __ATOMIC_ACQUIRE) != 0) {
        while (__atomic_load_n(&serial_lock, __ATOMIC_RELAXED) != 0)
            __asm__ volatile("pause" ::: "memory");
    }
    return flags;
}

static void serial_console_release(uint64_t flags)
{
    __atomic_store_n(&serial_lock, 0, __ATOMIC_RELEASE);
    serial_irq_restore(flags);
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

static void serial_line_flush(uint32_t slot)
{
    uint32_t i;
    uint32_t len;
    uint64_t flags;

    if (serial_line_len[slot] == 0U)
        return;
    flags = serial_console_acquire();
    len = serial_line_len[slot];
    for (i = 0U; i < len; ++i)
        serial_putc_unlocked(serial_line[slot][i]);
    serial_line_len[slot] = 0U;
    serial_console_release(flags);
}

static void serial_line_push(uint32_t slot, char c)
{
    if (serial_line_len[slot] >= QM_SERIAL_LINE_MAX)
        serial_line_flush(slot); /* pathological run-on line: emit what we have */
    serial_line[slot][serial_line_len[slot]++] = c;
}

void serial_putc(char c)
{
    uint32_t slot = serial_cpu_slot();
    uint64_t flags;

    /* Keep bytes that are already buffered ahead of this one. */
    serial_line_flush(slot);
    flags = serial_console_acquire();
    serial_putc_unlocked(c);
    serial_console_release(flags);
}

void serial_puts(const char *text)
{
    uint32_t slot;

    if (text == 0)
        return;
    slot = serial_cpu_slot();
    while (*text) {
        char c = *text++;

        if (c == '\n') {
            serial_line_push(slot, '\r');
            serial_line_push(slot, '\n');
            serial_line_flush(slot);
        } else {
            serial_line_push(slot, c);
        }
    }
}
