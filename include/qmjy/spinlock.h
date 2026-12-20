#ifndef QMJY_SPINLOCK_H
#define QMJY_SPINLOCK_H

#include <stdint.h>

/* x86_64 acquire/release spinlock; initialize statically or with init(). */
typedef struct qm_spinlock {
    volatile uint32_t value;
} qm_spinlock_t;

#define QM_SPINLOCK_INITIALIZER { 0U }

static inline void qm_spinlock_init(qm_spinlock_t *lock)
{
    if (lock != 0)
        __atomic_store_n(&lock->value, 0U, __ATOMIC_RELAXED);
}

static inline int qm_spin_trylock(qm_spinlock_t *lock)
{
    return lock != 0 &&
        __atomic_exchange_n(&lock->value, 1U, __ATOMIC_ACQUIRE) == 0U;
}

static inline void qm_spin_lock(qm_spinlock_t *lock)
{
    if (lock == 0)
        return;
    for (;;) {
        if (__atomic_exchange_n(&lock->value, 1U, __ATOMIC_ACQUIRE) == 0U)
            return;
        while (__atomic_load_n(&lock->value, __ATOMIC_RELAXED) != 0U)
#if defined(__x86_64__)
            __asm__ volatile("pause" ::: "memory");
#elif defined(__aarch64__)
            __asm__ volatile("yield" ::: "memory");
#else
            __atomic_signal_fence(__ATOMIC_SEQ_CST);
#endif
    }
}

static inline void qm_spin_unlock(qm_spinlock_t *lock)
{
    if (lock != 0)
        __atomic_store_n(&lock->value, 0U, __ATOMIC_RELEASE);
}

static inline int qm_spin_is_locked(const qm_spinlock_t *lock)
{
    return lock != 0 &&
        __atomic_load_n(&lock->value, __ATOMIC_RELAXED) != 0U;
}

static inline uintptr_t qm_spin_lock_irqsave(qm_spinlock_t *lock)
{
    uintptr_t flags = 0;
#if !defined(QM_SPINLOCK_HOST_TEST) && defined(__x86_64__)
    __asm__ volatile("pushfq; popq %0; cli" : "=r"(flags) :: "memory");
#endif
    qm_spin_lock(lock);
    return flags;
}

static inline void qm_spin_unlock_irqrestore(qm_spinlock_t *lock,
                                             uintptr_t flags)
{
    qm_spin_unlock(lock);
#if !defined(QM_SPINLOCK_HOST_TEST) && defined(__x86_64__)
    __asm__ volatile("pushq %0; popfq" :: "r"(flags) : "memory", "cc");
#else
    (void)flags;
#endif
}

#endif
