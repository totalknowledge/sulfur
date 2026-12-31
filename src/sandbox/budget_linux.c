#define _GNU_SOURCE

#include "budget.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

#endif
#define SECOND UINT64_C(1000000000)
#ifndef _WIN32
#define ACTIVE_SAMPLE_NS UINT64_C(2000000)
#define IDLE_SAMPLE_NS UINT64_C(20000000)
#endif

enum {MAX_PERSISTENT_WORKERS = 64};

#ifdef _WIN32
static SRWLOCK application_mutex = SRWLOCK_INIT;
#else
static pthread_mutex_t application_mutex = PTHREAD_MUTEX_INITIALIZER;
#endif
static unsigned application_workers;
static sandbox_bucket application_broker = {.rate = {16384, 8192}, .available = 16384};
static sandbox_bucket application_output = {.rate = {64U << 20, 16U << 20}, .available = 64U << 20};
static sandbox_bucket application_cpu = {.rate = {2 * SECOND, SECOND}, .available = 2 * SECOND};

static void lock_application(void)
{
#ifdef _WIN32
    AcquireSRWLockExclusive(&application_mutex);
#else
    pthread_mutex_lock(&application_mutex);
#endif
}

static void unlock_application(void)
{
#ifdef _WIN32
    ReleaseSRWLockExclusive(&application_mutex);
#else
    pthread_mutex_unlock(&application_mutex);
#endif
}

#ifdef _WIN32
uint64_t sandbox_monotonic_ns(void)
{
    return GetTickCount64() * 1000000;
}
#else
static uint64_t ns(struct timespec time)
{
    return (uint64_t)time.tv_sec * SECOND + (uint64_t)time.tv_nsec;
}

uint64_t sandbox_monotonic_ns(void)
{
    struct timespec time;
    return clock_gettime(CLOCK_MONOTONIC, &time) == 0 ? ns(time) : 0;
}

#endif
uint64_t sandbox_saturating_add(uint64_t left, uint64_t right)
{
    return right > UINT64_MAX - left ? UINT64_MAX : left + right;
}

uint64_t sandbox_bucket_charge(sandbox_bucket *bucket, uint64_t now, uint64_t amount)
{
    if (now > bucket->updated) {
        const uint64_t elapsed = now - bucket->updated;
        const uint64_t missing = bucket->rate.burst - bucket->available;
        const uint64_t whole = elapsed / SECOND;
        const uint64_t scaled = (elapsed % SECOND) * bucket->rate.per_second + bucket->fraction;
        const uint64_t restored = whole > missing / bucket->rate.per_second ? missing :
            sandbox_saturating_add(whole * bucket->rate.per_second, scaled / SECOND);
        bucket->updated = now;
        if (restored >= missing) {
            bucket->available = bucket->rate.burst;
            bucket->fraction = 0;
        } else {
            bucket->available += restored;
            bucket->fraction = scaled % SECOND;
        }
    }
    if (amount > bucket->available) {
        const uint64_t consumed = sandbox_saturating_add(bucket->rate.burst - bucket->available, amount);
        bucket->available = 0;
        bucket->fraction = 0;
        return consumed;
    }
    bucket->available -= amount;
    return 0;
}

static void fail(sandbox_budget *budget, sulfur_sandbox_failure failure, sulfur_sandbox_limit_scope scope,
    uint64_t allowance, uint64_t consumption, int error)
{
    budget->failure = (sulfur_sandbox_diagnostic){.failure = failure, .scope = scope, .allowance = allowance,
        .consumption = consumption, .request_sequence = budget->sequence, .state = budget->state,
        .profile = budget->policy->profile, .system_error = error};
    budget->finished = true;
#ifndef _WIN32
    (void)syscall(SYS_pidfd_send_signal, budget->pidfd, SIGKILL, NULL, 0);
    pthread_cond_signal(&budget->changed);
#endif
}

static bool charge(sandbox_budget *budget, sulfur_sandbox_failure failure, sandbox_bucket *local,
    sandbox_bucket *application, uint64_t now, uint64_t amount)
{
    if (amount == 0) {
        return true;
    }
    const uint64_t used = sandbox_bucket_charge(local, now, amount);
    lock_application();
    const uint64_t total = sandbox_bucket_charge(application, now, amount);
    unlock_application();
    if (used != 0) {
        fail(budget, failure, SULFUR_SANDBOX_SCOPE_SUSTAINED, local->rate.burst, used, 0);
    } else if (total != 0) {
        fail(budget, failure, SULFUR_SANDBOX_SCOPE_APPLICATION, application->rate.burst, total, 0);
    }
    return !budget->finished;
}

#ifdef _WIN32
bool sandbox_budget_charge(sandbox_budget *budget, sulfur_sandbox_failure failure, uint64_t amount)
{
    if (!budget->reserved) return true;
    sandbox_bucket *local = failure == SULFUR_SANDBOX_CPU_TIMEOUT ? &budget->cpu :
        failure == SULFUR_SANDBOX_OUTPUT_LIMIT ? &budget->output : &budget->broker;
    sandbox_bucket *global = failure == SULFUR_SANDBOX_CPU_TIMEOUT ? &application_cpu :
        failure == SULFUR_SANDBOX_OUTPUT_LIMIT ? &application_output : &application_broker;
    return charge(budget, failure, local, global, sandbox_monotonic_ns(), amount);
}
#else
static uint64_t deadline(const sandbox_budget *budget)
{
    uint64_t next = UINT64_MAX;
    if (budget->wall_limit != 0) {
        next = sandbox_saturating_add(budget->phase_started, budget->wall_limit);
    }
    if (budget->policy->limits.wall_time_ns != 0) {
        const uint64_t lifetime = sandbox_saturating_add(budget->launched, budget->policy->limits.wall_time_ns);
        if (lifetime < next) {
            next = lifetime;
        }
    }
    return next;
}

static void set_phase(sandbox_budget *budget, sulfur_sandbox_state state, uint32_t sequence, uint64_t now,
    uint64_t wall_limit)
{
    budget->state = state;
    budget->sequence = sequence;
    budget->phase_started = now;
    budget->phase_cpu = budget->process_cpu;
    budget->wall_limit = wall_limit;
    pthread_cond_signal(&budget->changed);
}

static void observe_completion(sandbox_budget *budget, const sandbox_packet *packet, uint64_t now)
{
    if (sandbox_packet_ends_phase(packet, budget->state, budget->sequence)) {
        const sulfur_sandbox_state completed = budget->state == SULFUR_SANDBOX_STARTING ?
            SULFUR_SANDBOX_IDLE : SULFUR_SANDBOX_REPLY;
        set_phase(budget, completed, budget->sequence, now, budget->policy->session.idle_wall_ns);
    }
}

static void sample(sandbox_budget *budget, uint64_t now)
{
    if (budget->finished) {
        return;
    }
    struct pollfd pid = {.fd = budget->pidfd, .events = POLLIN};
    if (poll(&pid, 1, 0) > 0) {
        return;
    }
    struct timespec cpu;
    if (now < budget->phase_started || clock_gettime(budget->process_clock, &cpu) != 0) {
        const int error = errno;
        if (now < budget->phase_started || error != ESRCH) {
            fail(budget, SULFUR_SANDBOX_LIMITS, SULFUR_SANDBOX_SCOPE_NONE, 0, 0,
                now < budget->phase_started ? EIO : error);
        }
        return;
    }
    const uint64_t used = ns(cpu);
    if (used < budget->process_cpu) {
        fail(budget, SULFUR_SANDBOX_LIMITS, SULFUR_SANDBOX_SCOPE_NONE, 0, 0, EIO);
        return;
    }
    const uint64_t delta = used - budget->process_cpu;
    budget->process_cpu = used;
    const sulfur_execution_session_limits *session = &budget->policy->session;
    const sulfur_execution_limits *lifetime = &budget->policy->limits;
    const bool starting = budget->state == SULFUR_SANDBOX_STARTING;
    const bool pending = budget->state == SULFUR_SANDBOX_PENDING;
    const sulfur_sandbox_limit_scope scope = starting ? SULFUR_SANDBOX_SCOPE_STARTUP :
        pending ? SULFUR_SANDBOX_SCOPE_REQUEST : budget->state == SULFUR_SANDBOX_CLOSING ?
        SULFUR_SANDBOX_SCOPE_SHUTDOWN : SULFUR_SANDBOX_SCOPE_IDLE;
    const uint64_t phase_cpu = used - budget->phase_cpu;
    const uint64_t cpu_limit = starting ? session->startup_cpu_ns : pending ? session->request_cpu_ns : 0;
    const uint64_t phase_wall = now - budget->phase_started;
    const uint64_t total_wall = now - budget->launched;
    if (!charge(budget, SULFUR_SANDBOX_CPU_TIMEOUT, &budget->cpu, &application_cpu, now, delta)) {
        return;
    }
    if (lifetime->cpu_time_ns != 0 && used >= lifetime->cpu_time_ns) {
        fail(budget, SULFUR_SANDBOX_CPU_TIMEOUT, SULFUR_SANDBOX_SCOPE_LIFETIME, lifetime->cpu_time_ns, used, 0);
    } else if (cpu_limit != 0 && phase_cpu >= cpu_limit) {
        fail(budget, SULFUR_SANDBOX_CPU_TIMEOUT, scope, cpu_limit, phase_cpu, 0);
    } else if (lifetime->wall_time_ns != 0 && total_wall >= lifetime->wall_time_ns) {
        fail(budget, SULFUR_SANDBOX_WALL_TIMEOUT, SULFUR_SANDBOX_SCOPE_LIFETIME,
            lifetime->wall_time_ns, total_wall, 0);
    } else if (budget->wall_limit != 0 && phase_wall >= budget->wall_limit) {
        fail(budget, SULFUR_SANDBOX_WALL_TIMEOUT, scope, budget->wall_limit, phase_wall, 0);
    }
}

static void *watchdog(void *user)
{
    sandbox_budget *budget = user;
    sandbox_packet packet;
    pthread_mutex_lock(&budget->mutex);
    while (!budget->finished) {
        const uint64_t now = sandbox_monotonic_ns();
        sample(budget, now);
        if (budget->finished) {
            break;
        }
        if ((budget->state == SULFUR_SANDBOX_STARTING || budget->state == SULFUR_SANDBOX_PENDING) &&
            sandbox_packet_receive(budget->socket, &packet, MSG_DONTWAIT | MSG_PEEK) == 0) {
            observe_completion(budget, &packet, now);
        }
        const bool idle = budget->state == SULFUR_SANDBOX_IDLE || budget->state == SULFUR_SANDBOX_REPLY;
        const uint64_t next = sandbox_saturating_add(now, idle ? IDLE_SAMPLE_NS : ACTIVE_SAMPLE_NS);
        const uint64_t until = deadline(budget);
        const uint64_t wake = until < next && until > now ? until : next;
        const struct timespec time = {.tv_sec = (time_t)(wake / SECOND), .tv_nsec = (long)(wake % SECOND)};
        const int error = pthread_cond_timedwait(&budget->changed, &budget->mutex, &time);
        if (error != 0 && error != ETIMEDOUT) {
            fail(budget, SULFUR_SANDBOX_LIMITS, SULFUR_SANDBOX_SCOPE_NONE, 0, 0, error);
        }
    }
    pthread_mutex_unlock(&budget->mutex);
    return NULL;
}

#endif

int sandbox_budget_reserve(sandbox_budget *budget, const sulfur_execution_policy *policy, uint64_t launched)
{
    lock_application();
    if (application_workers >= MAX_PERSISTENT_WORKERS) {
        budget->failure = (sulfur_sandbox_diagnostic){.failure = SULFUR_SANDBOX_WORKER_LIMIT,
            .scope = SULFUR_SANDBOX_SCOPE_APPLICATION, .allowance = MAX_PERSISTENT_WORKERS,
            .consumption = application_workers + 1, .profile = policy->profile, .system_error = EBUSY};
        unlock_application();
        return EBUSY;
    }
    ++application_workers;
    unlock_application();

#ifndef _WIN32
    int error = pthread_mutex_init(&budget->mutex, NULL);
    if (error == 0) {
        pthread_condattr_t attributes;
        error = pthread_condattr_init(&attributes);
        if (error == 0) {
            error = pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC);
            if (error == 0) {
                error = pthread_cond_init(&budget->changed, &attributes);
            }
            pthread_condattr_destroy(&attributes);
        }
        if (error != 0) {
            pthread_mutex_destroy(&budget->mutex);
        }
    }
    if (error != 0) {
        lock_application();
        --application_workers;
        unlock_application();
        return error;
    }
#endif
    budget->reserved = true;
    budget->policy = policy;
    budget->launched = launched;
    budget->phase_started = launched;
    budget->wall_limit = policy->session.startup_wall_ns;
    budget->broker = (sandbox_bucket){policy->session.broker_calls, policy->session.broker_calls.burst, launched, 0};
    budget->output = (sandbox_bucket){policy->session.output_bytes, policy->session.output_bytes.burst, launched, 0};
    budget->cpu = (sandbox_bucket){policy->session.cpu_ns, policy->session.cpu_ns.burst, launched, 0};
    return 0;
}

#ifndef _WIN32
int sandbox_budget_watch(sandbox_budget *budget, int pid, int pidfd, int socket)
{
    budget->pidfd = pidfd;
    budget->socket = socket;
    int error = clock_getcpuclockid(pid, &budget->process_clock);
    if (error == 0) {
        error = pthread_create(&budget->watchdog, NULL, watchdog, budget);
    }
    budget->watching = error == 0;
    return error;
}

bool sandbox_budget_phase(sandbox_budget *budget, sulfur_sandbox_state state, uint32_t sequence, uint64_t wall_limit)
{
    if (!budget->reserved) {
        return true;
    }
    pthread_mutex_lock(&budget->mutex);
    const uint64_t now = sandbox_monotonic_ns();
    sample(budget, now);
    if (!budget->finished) {
        if (budget->state == SULFUR_SANDBOX_REPLY && state == SULFUR_SANDBOX_IDLE) {
            budget->state = state;
        } else {
            set_phase(budget, state, sequence, now, wall_limit);
        }
    }
    const bool active = !budget->finished;
    pthread_mutex_unlock(&budget->mutex);
    return active;
}

int sandbox_budget_submit(sandbox_budget *budget, int socket, const sandbox_packet *packet)
{
    if (!budget->reserved) {
        return sandbox_packet_send(socket, packet, MSG_DONTWAIT);
    }
    pthread_mutex_lock(&budget->mutex);
    const uint64_t now = sandbox_monotonic_ns();
    sample(budget, now);
    const int error = budget->finished ? ECANCELED : sandbox_packet_send(socket, packet, MSG_DONTWAIT);
    if (error == 0) {
        set_phase(budget, SULFUR_SANDBOX_PENDING, packet->sequence, now, budget->policy->session.request_wall_ns);
    }
    pthread_mutex_unlock(&budget->mutex);
    return error;
}

int sandbox_budget_receive(sandbox_budget *budget, int socket, sandbox_packet *packet)
{
    if (!budget->reserved) {
        return sandbox_packet_receive(socket, packet, MSG_DONTWAIT);
    }
    pthread_mutex_lock(&budget->mutex);
    const uint64_t now = sandbox_monotonic_ns();
    sample(budget, now);
    const int error = budget->finished ? ECANCELED : sandbox_packet_receive(socket, packet, MSG_DONTWAIT);
    if (error == 0) {
        observe_completion(budget, packet, now);
    }
    pthread_mutex_unlock(&budget->mutex);
    return error;
}

bool sandbox_budget_charge(sandbox_budget *budget, sulfur_sandbox_failure failure, uint64_t amount)
{
    if (!budget->reserved) {
        return true;
    }
    pthread_mutex_lock(&budget->mutex);
    const bool broker = failure == SULFUR_SANDBOX_BROKER_LIMIT;
    const uint64_t now = sandbox_monotonic_ns();
    sample(budget, now);
    const bool accepted = !budget->finished && charge(budget, failure, broker ? &budget->broker : &budget->output,
        broker ? &application_broker : &application_output, now, amount);
    pthread_mutex_unlock(&budget->mutex);
    return accepted;
}

static bool leaves_half(sandbox_bucket *bucket, uint64_t now, uint64_t amount)
{
    (void)sandbox_bucket_charge(bucket, now, 0);
    return amount <= bucket->available && bucket->available - amount >= bucket->rate.burst / 2;
}

bool sandbox_budget_charge_optional(sandbox_budget *budget, uint64_t amount)
{
    if (!budget->reserved) {
        return true;
    }
    pthread_mutex_lock(&budget->mutex);
    const uint64_t now = sandbox_monotonic_ns();
    sample(budget, now);
    lock_application();
    const bool accepted = !budget->finished && leaves_half(&budget->output, now, amount) &&
        leaves_half(&application_output, now, amount);
    if (accepted) {
        budget->output.available -= amount;
        application_output.available -= amount;
    }
    unlock_application();
    pthread_mutex_unlock(&budget->mutex);
    return accepted;
}

sulfur_sandbox_diagnostic sandbox_budget_status(sandbox_budget *budget, uint64_t *cpu)
{
    if (!budget->reserved) {
        return (sulfur_sandbox_diagnostic){0};
    }
    pthread_mutex_lock(&budget->mutex);
    if (cpu != NULL) {
        *cpu = budget->process_cpu;
    }
    const sulfur_sandbox_diagnostic result = budget->failure;
    pthread_mutex_unlock(&budget->mutex);
    return result;
}

sulfur_sandbox_diagnostic sandbox_budget_stop(sandbox_budget *budget)
{
    if (!budget->reserved) {
        return (sulfur_sandbox_diagnostic){0};
    }
    pthread_mutex_lock(&budget->mutex);
    budget->finished = true;
    pthread_cond_signal(&budget->changed);
    const sulfur_sandbox_diagnostic result = budget->failure;
    pthread_mutex_unlock(&budget->mutex);
    return result;
}

#endif

void sandbox_budget_destroy(sandbox_budget *budget)
{
    if (!budget->reserved) {
        return;
    }
#ifndef _WIN32
    sandbox_budget_stop(budget);
    if (budget->watching) {
        pthread_join(budget->watchdog, NULL);
    }
    pthread_cond_destroy(&budget->changed);
    pthread_mutex_destroy(&budget->mutex);
#endif
    lock_application();
    --application_workers;
    unlock_application();
}

size_t sulfur_sandbox_format_diagnostic(const sulfur_sandbox_diagnostic *diagnostic, char *text, size_t capacity)
{
    static const char *const failures[] = {"ok", "execution policy", "worker launch", "worker descriptors",
        "worker privileges", "resource limits", "Landlock", "seccomp", "worker protocol", "output bytes",
        "broker calls", "cancelled", "wall time", "process CPU time", "worker exit", "live workers"};
    static const char *const scopes[] = {"", "packet", "request", "sustained", "lifetime", "startup", "idle",
        "shutdown", "application"};
    static const char *const states[] = {"starting", "idle", "pending", "reply", "stopped", "closing"};
    static const char *const profiles[] = {"X3D", "game mod", "engine", "scientific"};
    if (diagnostic == NULL || (text == NULL && capacity != 0)) {
        return 0;
    }
    const unsigned failure = diagnostic->failure, scope = diagnostic->scope, state = diagnostic->state;
    const unsigned profile = diagnostic->profile;
    const char *resource = failure < sizeof(failures) / sizeof(*failures) ? failures[failure] : "unknown failure";
    const char *range = scope < sizeof(scopes) / sizeof(*scopes) ? scopes[scope] : "unknown scope";
    const int length = snprintf(text, capacity, "%s%s%s%s (%" PRIu64 "/%" PRIu64
        ", req %" PRIu32 ", %s, %s, errno %d, exit %d, signal %d)", range, *range ? " " : "", resource,
        scope != SULFUR_SANDBOX_SCOPE_NONE ? " limit" : "", diagnostic->consumption, diagnostic->allowance,
        diagnostic->request_sequence, state < sizeof(states) / sizeof(*states) ? states[state] : "unknown state",
        profile < sizeof(profiles) / sizeof(*profiles) ? profiles[profile] : "unknown profile",
        diagnostic->system_error, diagnostic->exit_code, diagnostic->signal);
    return length > 0 ? (size_t)length : 0;
}
