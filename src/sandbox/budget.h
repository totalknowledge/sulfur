#ifndef SULFUR_SANDBOX_BUDGET_H
#define SULFUR_SANDBOX_BUDGET_H

#include <sulfur/sandbox.h>

#ifndef _WIN32
#include <pthread.h>
#endif
#include <time.h>

#include "transport.h"

typedef struct sandbox_bucket {
    sulfur_execution_rate rate;
    uint64_t available, updated, fraction;
} sandbox_bucket;

typedef struct sandbox_budget {
    const sulfur_execution_policy *policy;
#ifndef _WIN32
    pthread_mutex_t mutex;
    pthread_cond_t changed;
    pthread_t watchdog;
    clockid_t process_clock;
    int pidfd, socket;
#endif
    uint64_t launched, phase_started, process_cpu, phase_cpu, wall_limit;
    uint32_t sequence;
    sulfur_sandbox_state state;
    sulfur_sandbox_diagnostic failure;
    sandbox_bucket broker, output, cpu;
    bool reserved, watching, finished;
} sandbox_budget;

uint64_t sandbox_monotonic_ns(void);
uint64_t sandbox_saturating_add(uint64_t left, uint64_t right);
uint64_t sandbox_bucket_charge(sandbox_bucket *bucket, uint64_t now, uint64_t amount);
int sandbox_budget_reserve(sandbox_budget *budget, const sulfur_execution_policy *policy, uint64_t launched);
void sandbox_budget_destroy(sandbox_budget *budget);
bool sandbox_budget_charge(sandbox_budget *budget, sulfur_sandbox_failure failure, uint64_t amount);
#ifndef _WIN32
int sandbox_budget_watch(sandbox_budget *budget, int pid, int pidfd, int socket);
bool sandbox_budget_phase(sandbox_budget *budget, sulfur_sandbox_state state, uint32_t sequence, uint64_t wall_limit);
int sandbox_budget_submit(sandbox_budget *budget, int socket, const sandbox_packet *packet);
int sandbox_budget_receive(sandbox_budget *budget, int socket, sandbox_packet *packet);
/* Charges output that can be left out only if half of each bucket's burst remains, and charges nothing otherwise. */
bool sandbox_budget_charge_optional(sandbox_budget *budget, uint64_t amount);
sulfur_sandbox_diagnostic sandbox_budget_status(sandbox_budget *budget, uint64_t *cpu);
sulfur_sandbox_diagnostic sandbox_budget_stop(sandbox_budget *budget);

#endif
#endif
