#include "serial.h"
#include <stdint.h>

#define COM1 0x3F8
#define QM_SERIAL_SLOTS 16U
#define QM_SERIAL_LINE_MAX 256U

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
/* 0 = free slot, otherwise APIC id + 1 of the CPU that owns it. */
static int32_t serial_slot_owner[QM_SERIAL_SLOTS];

static uint32_t serial_cpu_id(void)
{
#if defined(__x86_64__) && !__STDC_HOSTED__
    uint32_t ebx = 0U;

    __asm__ volatile("cpuid" : "=b"(ebx) : "a"(1U) : "ecx", "edx", "memory");
    return (ebx >> 24) & 0xFFU;
#else
    return 0U;
#endif
}

/*
 * Bind each CPU to its own line buffer by claiming a slot for its full APIC id.
 * Deriving the slot by masking the id would let two CPUs with ids that differ by
 * a multiple of the slot count share a buffer and shred each other's lines.
 */
static uint32_t serial_cpu_slot(void)
{
    uint32_t id = serial_cpu_id() + 1U;
    uint32_t free_slot = QM_SERIAL_SLOTS;
    uint32_t i;

    for (i = 0U; i < QM_SERIAL_SLOTS; ++i) {
        int32_t owner = __atomic_load_n(&serial_slot_owner[i], __ATOMIC_ACQUIRE);
        if (owner == (int32_t)id)
            return i;
        if (owner == 0 && free_slot == QM_SERIAL_SLOTS)
            free_slot = i;
    }
    if (free_slot != QM_SERIAL_SLOTS) {
        int32_t expected = 0;

        if (__atomic_compare_exchange_n(&serial_slot_owner[free_slot], &expected,
                                        (int32_t)id, 0, __ATOMIC_ACQ_REL,
                                        __ATOMIC_ACQUIRE))
            return free_slot;
        /* Lost the claim race; this call uses slot 0, the next one retries. */
    }
    return 0U;
}

/* Take the console for one line; interrupts stay off so a nested print cannot
   deadlock against the CPU that already owns the port.

   The spin is bounded: a CPU that dies while holding the console (fault, NMI
   storm, halted AP) must not turn every other CPU's log write into a permanent
   hang, because that would also swallow the panic text explaining the fault.
   If the limit is hit the caller writes anyway, unsynchronised, and one
   diagnostic line records the degraded console. */
#define QM_SERIAL_LOCK_SPIN_LIMIT 4000000U
static uint32_t serial_lock_skips;

static uint64_t serial_console_acquire(int *acquired)
{
    uint64_t flags = serial_irq_save();
    uint32_t spins = 0U;

    *acquired = 0;
    while (__atomic_exchange_n(&serial_lock, 1, __ATOMIC_ACQUIRE) != 0) {
        while (__atomic_load_n(&serial_lock, __ATOMIC_RELAXED) != 0) {
            __asm__ volatile("pause" ::: "memory");
            if (++spins >= QM_SERIAL_LOCK_SPIN_LIMIT) {
                (void)__atomic_add_fetch(&serial_lock_skips, 1U,
                                         __ATOMIC_RELAXED);
                return flags; /* give up; caller writes without the lock */
            }
        }
    }
    *acquired = 1;
    return flags;
}

static void serial_console_release(uint64_t flags, int acquired)
{
    if (acquired)
        __atomic_store_n(&serial_lock, 0, __ATOMIC_RELEASE);
    serial_irq_restore(flags);
}

uint32_t serial_lock_timeout_count(void)
{
    return __atomic_load_n(&serial_lock_skips, __ATOMIC_ACQUIRE);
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
    int acquired;

    if (serial_line_len[slot] == 0U)
        return;
    flags = serial_console_acquire(&acquired);
    len = serial_line_len[slot];
    for (i = 0U; i < len; ++i)
        serial_putc_unlocked(serial_line[slot][i]);
    serial_line_len[slot] = 0U;
    serial_console_release(flags, acquired);
}

static void serial_line_push(uint32_t slot, char c)
{
    if (serial_line_len[slot] >= QM_SERIAL_LINE_MAX)
        serial_line_flush(slot); /* pathological run-on line: emit what we have */
    serial_line[slot][serial_line_len[slot]++] = c;
}

/*
 * Logical-line scope.  The per-CPU buffer is shared by every task running on
 * that CPU, so a line built from multiple serial_puts() calls was still being
 * shredded: task A pushed "...seq=", the timer preempted it, task B pushed and
 * flushed its own line, and the console showed "seq=[SMP-STRESS] hb ...".
 * Keeping interrupts off across the whole line stops the switch, and the flush
 * stays inside serial_line_end() so nothing half-written reaches COM1.
 */
static uint64_t serial_line_flags[QM_SERIAL_SLOTS];
static uint32_t serial_line_depth[QM_SERIAL_SLOTS];

void serial_line_begin(void)
{
    uint32_t slot = serial_cpu_slot();

    if (serial_line_depth[slot] == 0U)
        serial_line_flags[slot] = serial_irq_save();
    if (serial_line_depth[slot] != 0xFFFFFFFFU)
        serial_line_depth[slot]++;
}

void serial_line_end(void)
{
    uint32_t slot = serial_cpu_slot();

    if (serial_line_depth[slot] == 0U)
        return;
    serial_line_depth[slot]--;
    if (serial_line_depth[slot] == 0U) {
        serial_line_flush(slot);
        serial_irq_restore(serial_line_flags[slot]);
    }
}

void serial_putc(char c)
{
    uint32_t slot = serial_cpu_slot();
    uint64_t flags;
    int acquired;

    /* Keep bytes that are already buffered ahead of this one. */
    serial_line_flush(slot);
    flags = serial_console_acquire(&acquired);
    serial_putc_unlocked(c);
    serial_console_release(flags, acquired);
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
            /* Inside a line scope the flush belongs to serial_line_end(). */
            if (serial_line_depth[slot] == 0U)
                serial_line_flush(slot);
        } else {
            serial_line_push(slot, c);
        }
    }
}
