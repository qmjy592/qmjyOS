#include "sched_stress.h"

#if defined(QM_SMP_STRESS)

#include "task.h"
#include "sched_cpu.h"
#include "serial.h"
#include "qmjy/spinlock.h"
#include "qmjy/smp.h"
#include <stdint.h>

#define STRESS_WORKERS 4U
#define STRESS_CONTEND_BURST 32U
#define STRESS_REPORT_TICKS 200U
#define STRESS_PRINT_TICKS 100U

static qm_spinlock_t g_contend_lock;
static volatile uint64_t g_shared_counter;

static uint32_t g_worker_ids[STRESS_WORKERS];
static uint64_t g_worker_iters[STRESS_WORKERS];
static uint32_t g_worker_count;
static uint32_t g_target_cpus = 1U;

static volatile uint64_t g_cpu_hb[QM_SCHED_MAX_CPUS];
static volatile uint64_t g_cpu_hb_seq[QM_SCHED_MAX_CPUS];

static volatile uint64_t g_ipi_sent;
static volatile uint64_t g_ipi_failed;
static volatile uint64_t g_migrate_ok;
static volatile uint64_t g_migrate_failed;
static volatile uint64_t g_block_calls;
static volatile uint64_t g_wake_calls;
static volatile uint64_t g_bad_dequeue;
static volatile uint64_t g_dup_enqueue;
static volatile uint64_t g_stale_home;
static volatile uint64_t g_wake_requeue_failed;
static volatile uint64_t g_stall_events;
static volatile uint64_t g_reports;
static volatile int g_stress_active;

static void stress_putc(char c)
{
    char buffer[2];
    buffer[0] = c;
    buffer[1] = '\0';
    serial_puts(buffer);
}

static void stress_put_dec(uint64_t value)
{
    char buffer[21];
    uint32_t i = sizeof(buffer) - 1U;

    buffer[i] = '\0';
    if (value == 0U) {
        stress_putc('0');
        return;
    }
    while (value != 0U && i > 0U) {
        buffer[--i] = (char)('0' + (char)(value % 10U));
        value /= 10U;
    }
    serial_puts(&buffer[i]);
}

static void stress_put_hex32(uint32_t value)
{
    static const char digits[] = "0123456789ABCDEF";
    char buffer[11];
    uint32_t i;

    buffer[0] = '0';
    buffer[1] = 'x';
    for (i = 0U; i < 8U; ++i)
        buffer[2U + i] = digits[(value >> (28U - 4U * i)) & 0xFU];
    buffer[10] = '\0';
    serial_puts(buffer);
}

/*
 * Invariant counters.  They are defined here (not in task.c) so the scheduler
 * keeps zero cost in builds without SMP stress: task.c only calls these when
 * they resolve, and they only resolve in a SMP_STRESS=1 kernel.
 */
void qm_smp_stress_note_bad_dequeue(void)
{
    __atomic_add_fetch(&g_bad_dequeue, 1U, __ATOMIC_RELAXED);
}

void qm_smp_stress_note_dup_enqueue(void)
{
    __atomic_add_fetch(&g_dup_enqueue, 1U, __ATOMIC_RELAXED);
}

void qm_smp_stress_note_stale_home(void)
{
    __atomic_add_fetch(&g_stale_home, 1U, __ATOMIC_RELAXED);
}

void qm_smp_stress_note_wake_requeue_failed(void)
{
    __atomic_add_fetch(&g_wake_requeue_failed, 1U, __ATOMIC_RELAXED);
}

static void stress_heartbeat(uint32_t worker)
{
    uint32_t cpu = qm_sched_cpu_logical_id();
    uint64_t seq;

    if (cpu >= QM_SCHED_MAX_CPUS)
        return;
    seq = __atomic_add_fetch(&g_cpu_hb_seq[cpu], 1U, __ATOMIC_RELAXED) + 1U;
    serial_line_begin();
    serial_puts("[SMP-STRESS] hb cpu=");
    stress_put_hex32(cpu);
    serial_puts(" seq=");
    stress_put_dec(seq);
    serial_puts(" task=");
    stress_put_dec(worker);
    serial_puts("\n");
    serial_line_end();
}

static void stress_worker(void *argument)
{
    uint32_t worker = (uint32_t)(uintptr_t)argument;
    uint64_t last_print_tick = 0U;

    for (;;) {
        uint32_t i;
        uint32_t cpu;
        uint64_t iterations;
        uint64_t now;

        for (i = 0U; i < STRESS_CONTEND_BURST; ++i) {
            uintptr_t flags = qm_spin_lock_irqsave(&g_contend_lock);
            g_shared_counter = g_shared_counter + 1U;
            qm_spin_unlock_irqrestore(&g_contend_lock, flags);
        }
        iterations = __atomic_add_fetch(&g_worker_iters[worker], 1U,
                                        __ATOMIC_RELAXED);
        cpu = qm_sched_cpu_logical_id();
        if (cpu < QM_SCHED_MAX_CPUS)
            __atomic_add_fetch(&g_cpu_hb[cpu], 1U, __ATOMIC_RELAXED);

        now = task_scheduler_ticks();
        if (now - last_print_tick >= STRESS_PRINT_TICKS) {
            last_print_tick = now;
            stress_heartbeat(worker);
        }
        if ((iterations & 0x1FU) == 0U)
            task_yield();
        if ((iterations & 0x3FU) == 0U) {
            __atomic_add_fetch(&g_block_calls, 1U, __ATOMIC_RELAXED);
            (void)task_sleep_current(1U);
        }
        if ((iterations & 0x7FU) == 0U && g_worker_count > 1U) {
            uint32_t other = (worker + 1U) % g_worker_count;
            if (task_wake_task(g_worker_ids[other]) == 0)
                __atomic_add_fetch(&g_wake_calls, 1U, __ATOMIC_RELAXED);
        }
    }
}

static void stress_ipi_storm(void *argument)
{
    (void)argument;
    for (;;) {
        uint32_t cpu;

        for (cpu = 1U; cpu < g_target_cpus; ++cpu) {
            if (!qm_sched_cpu_is_started(cpu))
                continue;
            if (task_resched_cpu(cpu) == 0)
                __atomic_add_fetch(&g_ipi_sent, 1U, __ATOMIC_RELAXED);
            else
                __atomic_add_fetch(&g_ipi_failed, 1U, __ATOMIC_RELAXED);
        }
        task_yield();
    }
}

static void stress_migrator(void *argument)
{
    uint32_t cursor = 0U;

    (void)argument;
    for (;;) {
        uint32_t worker;

        if (g_target_cpus > 1U) {
            for (worker = 0U; worker < g_worker_count; ++worker) {
                uint32_t target = (cursor + worker) % g_target_cpus;
                if (task_migrate(g_worker_ids[worker], target) == 0)
                    __atomic_add_fetch(&g_migrate_ok, 1U, __ATOMIC_RELAXED);
                else
                    __atomic_add_fetch(&g_migrate_failed, 1U,
                                       __ATOMIC_RELAXED);
            }
            ++cursor;
        }
        (void)task_sleep_current(2U);
    }
}

static void stress_report(uint32_t stalled_mask)
{
    uint64_t ticks = task_scheduler_ticks();

    serial_line_begin();
    serial_puts("[SMP-STRESS] report n=");
    stress_put_dec(g_reports + 1U);
    serial_puts(" ticks=");
    stress_put_dec(ticks);
    serial_puts(" ipi=");
    stress_put_dec(g_ipi_sent);
    serial_puts("/");
    stress_put_dec(g_ipi_failed);
    serial_puts(" mig=");
    stress_put_dec(g_migrate_ok);
    serial_puts("/");
    stress_put_dec(g_migrate_failed);
    serial_puts(" block=");
    stress_put_dec(g_block_calls);
    serial_puts(" wake=");
    stress_put_dec(g_wake_calls);
    serial_puts(" bad=");
    stress_put_dec(g_bad_dequeue);
    serial_puts(" dup=");
    stress_put_dec(g_dup_enqueue);
    serial_puts(" stale=");
    stress_put_dec(g_stale_home);
    serial_puts(" wakeq=");
    stress_put_dec(g_wake_requeue_failed);
    serial_puts(" stall=");
    stress_put_dec(g_stall_events);
    serial_puts(" ser=");
    stress_put_dec(serial_lock_timeout_count());
    serial_puts(" mask=");
    stress_put_hex32(stalled_mask);
    serial_puts("\n");
    serial_line_end();
}

static void stress_reporter(void *argument)
{
    uint64_t previous[QM_SCHED_MAX_CPUS];
    uint32_t cpu;

    (void)argument;
    for (cpu = 0U; cpu < QM_SCHED_MAX_CPUS; ++cpu)
        previous[cpu] = 0U;

    for (;;) {
        qm_sched_cpu_t *record;
        uint32_t stalled_mask = 0U;

        (void)task_sleep_current(STRESS_REPORT_TICKS);
        for (cpu = 0U; cpu < g_target_cpus; ++cpu) {
            uint64_t local_ticks = 0U;
            uint64_t switches = 0U;
            uint64_t heartbeats;
            uint64_t progress;

            /*
             * A CPU counts as alive while it still makes progress on any of the
             * three independent clocks: its own LAPIC timer interrupts, its
             * scheduler switches and the heartbeats its tasks print here.  The
             * BSP schedules from the PIT and an AP can sit idle between tasks,
             * so no single clock is a fair signal on its own.
             */
            (void)qm_smp_cpu_local_get_ticks(cpu, &local_ticks);
            record = qm_sched_cpu(cpu);
            if (record != 0)
                switches = record->switch_count;
            heartbeats = __atomic_load_n(&g_cpu_hb[cpu], __ATOMIC_RELAXED);
            progress = local_ticks + switches + heartbeats;
            if (progress == previous[cpu])
                stalled_mask |= (1U << cpu);
            previous[cpu] = progress;
            serial_line_begin();
            serial_puts("[SMP-STRESS] cpu=");
            stress_put_hex32(cpu);
            serial_puts(" hb=");
            stress_put_dec(heartbeats);
            serial_puts(" lt=");
            stress_put_dec(local_ticks);
            serial_puts(" sw=");
            stress_put_dec(switches);
            serial_puts("\n");
            serial_line_end();
        }
        if (stalled_mask != 0U)
            __atomic_add_fetch(&g_stall_events, 1U, __ATOMIC_RELAXED);
        stress_report(stalled_mask);
        __atomic_add_fetch(&g_reports, 1U, __ATOMIC_RELEASE);
    }
}

int task_smp_stress_start(void)
{
    uint32_t cpu;
    uint32_t online = 0U;
    uint32_t created = 0U;

    if (!task_smp_scheduler_enabled() || !task_scheduler_is_started())
        return -1;
    qm_spinlock_init(&g_contend_lock);
    for (cpu = 0U; cpu < QM_SCHED_MAX_CPUS; ++cpu) {
        if (qm_sched_cpu_is_online(cpu)) {
            ++online;
            g_target_cpus = cpu + 1U;
        }
    }
    if (online < 2U || g_target_cpus < 2U) {
        serial_line_begin();
        serial_puts("[SMP-STRESS] skipped: only ");
        stress_put_dec(online);
        serial_puts(" CPU(s) visible to the scheduler.\n");
        serial_line_end();
        return -1;
    }

    for (cpu = 0U; cpu < STRESS_WORKERS; ++cpu) {
        /* Spread the workers over every CPU including the BSP, so each CPU
           prints its own heartbeat lines and no CPU is idle evidence. */
        uint32_t target = cpu % g_target_cpus;
        uint32_t task_id = TASK_INVALID_ID;
        uint64_t handle = 0x5354524553530000ULL | (uint64_t)(cpu + 1U);

        if (task_create_kernel_thread(stress_worker, (void *)(uintptr_t)cpu,
                                      0U, 0x5354524553ULL, handle,
                                      &task_id) != 0)
            break;
        if (task_migrate(task_id, target) != 0)
            break;
        g_worker_ids[cpu] = task_id;
        ++created;
    }
    g_worker_count = created;
    if (created == 0U) {
        serial_puts("[SMP-STRESS] WARNING: no stress worker could be queued.\n");
        return -1;
    }

    {
        uint32_t task_id = TASK_INVALID_ID;

        if (task_create_kernel_thread(stress_ipi_storm, 0, 0U, 0x5354524553ULL,
                                      0x5354524553495049ULL,
                                      &task_id) != 0) {
            serial_puts("[SMP-STRESS] WARNING: IPI storm task not created.\n");
            return -1;
        }
    }
    {
        uint32_t task_id = TASK_INVALID_ID;

        if (task_create_kernel_thread(stress_migrator, 0, 0U, 0x5354524553ULL,
                                      0x53545245534D4947ULL,
                                      &task_id) != 0) {
            serial_puts("[SMP-STRESS] WARNING: migrator task not created.\n");
            return -1;
        }
    }
    {
        uint32_t task_id = TASK_INVALID_ID;

        if (task_create_kernel_thread(stress_reporter, 0, 0U, 0x5354524553ULL,
                                      0x5354524553524550ULL,
                                      &task_id) != 0) {
            serial_puts("[SMP-STRESS] WARNING: reporter task not created.\n");
            return -1;
        }
    }

    __atomic_store_n(&g_stress_active, 1, __ATOMIC_RELEASE);
    serial_line_begin();
    serial_puts("[SMP-STRESS] start workers=");
    stress_put_dec(g_worker_count);
    serial_puts(" cpus=");
    stress_put_dec(g_target_cpus);
    serial_puts(" burst=");
    stress_put_dec(STRESS_CONTEND_BURST);
    serial_puts(" report_ticks=");
    stress_put_dec(STRESS_REPORT_TICKS);
    serial_puts("\n");
    serial_line_end();
    return 0;
}

#else

/* Keep the translation unit non-empty for builds without SMP_STRESS=1. */
typedef int qm_sched_stress_unused_t;

#endif /* QM_SMP_STRESS */
