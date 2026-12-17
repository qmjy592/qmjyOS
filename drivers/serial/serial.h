#ifndef SERIAL_H
#define SERIAL_H
#include <stdint.h>
void serial_init(void);
void serial_putc(char c);
void serial_puts(const char *s);
/*
 * Scope one logical line.  A line is assembled from several serial_puts() calls
 * (message, hex value, newline); without this, a context switch on the same CPU
 * lets the next task append into the half-written buffer and the two lines come
 * out welded together.  Between begin and end interrupts stay off and the
 * buffer is flushed only by serial_line_end().
 */
#if defined(VM_HOST_TEST)
/* Host test binaries link the scheduler without a console driver. */
static inline void serial_line_begin(void) {}
static inline void serial_line_end(void) {}
#else
void serial_line_begin(void);
void serial_line_end(void);
#endif
/* Number of times a log write gave up waiting for the console lock. */
uint32_t serial_lock_timeout_count(void);
int serial_is_initialized(void);
#endif
