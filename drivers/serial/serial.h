#ifndef SERIAL_H
#define SERIAL_H
#include <stdint.h>
void serial_init(void);
void serial_putc(char c);
void serial_puts(const char *s);
/* Number of times a log write gave up waiting for the console lock. */
uint32_t serial_lock_timeout_count(void);
int serial_is_initialized(void);
#endif
