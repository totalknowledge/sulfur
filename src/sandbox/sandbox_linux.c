#ifndef _WIN32
#define _GNU_SOURCE
#endif

#include "transport.h"
#include "budget.h"

static sulfur_status validate_policy(const sulfur_execution_policy *policy, sulfur_sandbox_diagnostic *diagnostic)
{
    const sulfur_status status = sulfur_execution_policy_validate(policy);
    if (status != SULFUR_STATUS_SUCCESS) {
        diagnostic->failure = SULFUR_SANDBOX_POLICY;
        return status;
    }
    if (policy->mode != SULFUR_EXECUTION_SANDBOXED || policy->limits.memory_bytes == 0 ||
        (policy->lifetime == SULFUR_EXECUTION_FINITE && (policy->limits.cpu_time_ns == 0 ||
         policy->limits.wall_time_ns == 0 || policy->limits.output_bytes == 0))) {
        diagnostic->failure = SULFUR_SANDBOX_POLICY;
        return SULFUR_STATUS_UNSUPPORTED;
    }
    for (size_t i = 0; i < policy->grant_count; ++i) {
        const sulfur_execution_access access = policy->grants[i].access;
        if (access <= SULFUR_EXECUTION_THREAD && access != SULFUR_EXECUTION_MODULE) {
            diagnostic->failure = SULFUR_SANDBOX_POLICY;
            return SULFUR_STATUS_UNSUPPORTED;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <userenv.h>
#include <shlobj.h>
#include <bcrypt.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct windows_message {
    uint32_t type, sequence;
    sulfur_status status;
    size_t size;
    unsigned char data[];
} windows_message;

typedef struct windows_channel {
    HANDLE mapping, request, response;
    windows_message *message;
    size_t capacity;
} windows_channel;

struct sulfur_sandbox_worker {
    windows_channel channel;
    sulfur_execution_limits limits;
    uint32_t sequence;
};

struct sulfur_sandbox {
    windows_channel channel;
    HANDLE job, process;
    wchar_t profile[64];
    PTP_TIMER watchdog;
    SRWLOCK lock;
    uint64_t deadline, cpu_limit, sampled;
    sulfur_sandbox_failure exhausted;
    sandbox_budget budget;
    sulfur_event_timer timer;
    sulfur_sandbox_ready_function ready;
    void *ready_user;
    sulfur_execution_policy *policy;
    sulfur_sandbox_state state;
    sulfur_sandbox_diagnostic diagnostic;
    sulfur_sandbox_usage usage;
    sulfur_sandbox_handler_function broker;
    void *broker_user;
    void *broker_reply;
    void *reply_data;
    size_t reply_size;
    sulfur_status reply_status;
    void *request_state;
    void (*release_request_state)(void *);
    sulfur_event_loop *loop;
    uint32_t sequence;
    uint64_t request_broker_calls, started, phase, phase_cpu, output, phase_output;
};

static void windows_release(windows_channel *channel)
{
    if (channel->message) UnmapViewOfFile(channel->message);
    if (channel->mapping) CloseHandle(channel->mapping);
    if (channel->request) CloseHandle(channel->request);
    if (channel->response) CloseHandle(channel->response);
}

static void windows_stop(sulfur_sandbox *sandbox, sulfur_sandbox_failure failure)
{
    sandbox->diagnostic = (sulfur_sandbox_diagnostic){.failure = failure, .state = sandbox->state,
        .request_sequence = sandbox->sequence, .profile = sandbox->policy->profile};
    sandbox->state = SULFUR_SANDBOX_STOPPED;
    if (sandbox->watchdog) {
        SetThreadpoolTimer(sandbox->watchdog, NULL, 0, 0);
        WaitForThreadpoolTimerCallbacks(sandbox->watchdog, TRUE);
    }
    if (sandbox->process) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info;
        if (QueryInformationJobObject(sandbox->job, JobObjectExtendedLimitInformation, &info, sizeof(info), NULL))
            sandbox->usage.peak_memory_bytes = info.PeakProcessMemoryUsed;
        if (WaitForSingleObject(sandbox->process, 0) == WAIT_TIMEOUT) TerminateProcess(sandbox->process, 1);
        sandbox->usage.reaped = WaitForSingleObject(sandbox->process, 5000) == WAIT_OBJECT_0;
        DWORD code;
        if (GetExitCodeProcess(sandbox->process, &code)) sandbox->diagnostic.exit_code = (int)code;
    }
}

static bool windows_launch(sulfur_sandbox *sandbox, const char *path, const char *directory)
{
    windows_channel *channel = &sandbox->channel;
    sulfur_execution_limits limits = sandbox->policy->limits;
    sulfur_execution_policy_value_limits(sandbox->policy, &limits.values);
    channel->capacity = min(limits.values.max_encoded_bytes, limits.memory_bytes / 2);
    if (channel->capacity < sizeof(limits) || channel->capacity > MAXDWORD - sizeof(windows_message)) return false;
    SECURITY_ATTRIBUTES inherit = {sizeof(inherit), NULL, TRUE};
    channel->mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, &inherit, PAGE_READWRITE, 0,
        (DWORD)(sizeof(windows_message) + channel->capacity), NULL);
    channel->request = CreateEventW(&inherit, FALSE, FALSE, NULL);
    channel->response = CreateEventW(&inherit, FALSE, FALSE, NULL);
    sandbox->job = CreateJobObjectW(NULL, NULL);
    if (!channel->mapping || !channel->request || !channel->response || !sandbox->job) return false;
    channel->message = MapViewOfFile(channel->mapping, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    if (!channel->message) return false;
    memcpy(channel->message->data, &limits, sizeof(limits));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION job = {0};
    job.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
        JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    job.BasicLimitInformation.ActiveProcessLimit = 1;
    job.ProcessMemoryLimit = limits.memory_bytes;
    if (!SetInformationJobObject(sandbox->job, JobObjectExtendedLimitInformation, &job, sizeof(job))) return false;

    wchar_t executable[32768], cwd[32768], command[256], name[64];
    uint64_t nonce;
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, executable, 32768) ||
        (directory && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, directory, -1, cwd, 32768)) ||
        BCryptGenRandom(NULL, (PUCHAR)&nonce, sizeof(nonce), BCRYPT_USE_SYSTEM_PREFERRED_RNG)) return false;
    HANDLE image = CreateFileW(executable, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (image == INVALID_HANDLE_VALUE) return false;
    DWORD length = GetFinalPathNameByHandleW(image, executable, 32768, FILE_NAME_NORMALIZED);
    CloseHandle(image);
    if (!length || length >= 32768) return false;
    const wchar_t *resolved = length > 6 && executable[5] == L':' ? executable + 4 : executable;
    swprintf(name, 64, L"Sulfur.Worker.%016llx", (unsigned long long)nonce);
    swprintf(command, 256, L"worker %p %p %p %zu", channel->mapping, channel->request,
        channel->response, channel->capacity);
    SECURITY_CAPABILITIES security = {0};
    HRESULT created = CreateAppContainerProfile(name, name, name, NULL, 0, &security.AppContainerSid);
    if (FAILED(created)) {
        SetLastError(HRESULT_CODE(created));
        return false;
    }
    wcscpy_s(sandbox->profile, 64, name);
    STARTUPINFOEXW startup = {0};
    startup.StartupInfo.cb = sizeof(startup);
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(NULL, 3, 0, &bytes);
    startup.lpAttributeList = malloc(bytes);
    HANDLE handles[] = {channel->mapping, channel->request, channel->response};
    PROCESS_INFORMATION process = {0};
    wchar_t environment[32768] = L"LOCALAPPDATA=";
    DWORD local = SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, SHGFP_TYPE_CURRENT,
        environment + 13)) ? (DWORD)wcslen(environment + 13) : 0;
    wchar_t *system = environment + 14 + local;
    wcscpy_s(system, 12, L"SystemRoot=");
    UINT root = GetWindowsDirectoryW(system + 11, 16000);
    if (!local || local >= 16000 || !root || root >= 16000) {
        free(startup.lpAttributeList);
        FreeSid(security.AppContainerSid);
        return false;
    }
    bool success = false;
    if (startup.lpAttributeList && InitializeProcThreadAttributeList(startup.lpAttributeList, 3, 0, &bytes)) {
        success = UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES,
                &security, sizeof(security), NULL, NULL) &&
            UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                handles, sizeof(handles), NULL, NULL) &&
            UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
                &sandbox->job, sizeof(HANDLE), NULL, NULL) &&
            CreateProcessW(resolved, command, NULL, NULL, TRUE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT |
                EXTENDED_STARTUPINFO_PRESENT, environment, directory ? cwd : NULL, &startup.StartupInfo, &process);
        DWORD error = GetLastError();
        DeleteProcThreadAttributeList(startup.lpAttributeList);
        SetLastError(error);
    }
    DWORD error = GetLastError();
    free(startup.lpAttributeList);
    FreeSid(security.AppContainerSid);
    if (!success) {
        SetLastError(error);
        return false;
    }
    CloseHandle(process.hThread);
    sandbox->process = process.hProcess;
    for (size_t i = 0; i < 3; ++i) SetHandleInformation(handles[i], HANDLE_FLAG_INHERIT, 0);
    return true;
}

static void CALLBACK windows_watch(PTP_CALLBACK_INSTANCE instance, void *user, PTP_TIMER timer)
{
    (void)instance;
    (void)timer;
    sulfur_sandbox *sandbox = user;
    AcquireSRWLockExclusive(&sandbox->lock);
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION usage;
    uint64_t now = GetTickCount64() * 1000000;
    if (sandbox->exhausted) {
        ReleaseSRWLockExclusive(&sandbox->lock);
        return;
    }
    if (!QueryInformationJobObject(sandbox->job, JobObjectBasicAccountingInformation, &usage, sizeof(usage), NULL)) {
        sandbox->exhausted = SULFUR_SANDBOX_LIMITS;
    } else {
        uint64_t cpu = (usage.TotalUserTime.QuadPart + usage.TotalKernelTime.QuadPart) * 100;
        if (now >= sandbox->deadline) sandbox->exhausted = SULFUR_SANDBOX_WALL_TIMEOUT;
        else if (cpu >= sandbox->cpu_limit || !sandbox_budget_charge(&sandbox->budget,
            SULFUR_SANDBOX_CPU_TIMEOUT, cpu - sandbox->sampled)) {
            sandbox->exhausted = SULFUR_SANDBOX_CPU_TIMEOUT;
        }
        sandbox->sampled = cpu;
    }
    if (sandbox->exhausted) TerminateProcess(sandbox->process, 1);
    ReleaseSRWLockExclusive(&sandbox->lock);
}

static void windows_phase(sulfur_sandbox *sandbox, uint64_t wall, uint64_t cpu)
{
    const sulfur_execution_limits *limits = &sandbox->policy->limits;
    AcquireSRWLockExclusive(&sandbox->lock);
    sandbox->deadline = wall ? sandbox_saturating_add(sandbox->phase * 1000000, wall) : UINT64_MAX;
    sandbox->cpu_limit = cpu ? sandbox_saturating_add(sandbox->phase_cpu, cpu) : UINT64_MAX;
    if (limits->wall_time_ns) {
        uint64_t end = sandbox_saturating_add(sandbox->started * 1000000, limits->wall_time_ns);
        sandbox->deadline = min(end, sandbox->deadline);
    }
    if (limits->cpu_time_ns) sandbox->cpu_limit = min(limits->cpu_time_ns, sandbox->cpu_limit);
    ReleaseSRWLockExclusive(&sandbox->lock);
}

static bool windows_budget(sulfur_sandbox *sandbox)
{
    windows_watch(NULL, sandbox, NULL);
    AcquireSRWLockShared(&sandbox->lock);
    sulfur_sandbox_failure failure = sandbox->exhausted;
    ReleaseSRWLockShared(&sandbox->lock);
    if (failure) {
        windows_stop(sandbox, failure);
        if (sandbox->budget.failure.failure) {
            sandbox->diagnostic.scope = sandbox->budget.failure.scope;
            sandbox->diagnostic.allowance = sandbox->budget.failure.allowance;
            sandbox->diagnostic.consumption = sandbox->budget.failure.consumption;
        }
        return false;
    }
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION usage;
    if (!QueryInformationJobObject(sandbox->job, JobObjectBasicAccountingInformation, &usage, sizeof(usage), NULL)) {
        windows_stop(sandbox, SULFUR_SANDBOX_LIMITS);
        return false;
    }
    sandbox->usage.user_time_ns = usage.TotalUserTime.QuadPart * 100;
    sandbox->usage.system_time_ns = usage.TotalKernelTime.QuadPart * 100;
    uint64_t cpu = sandbox->usage.user_time_ns + sandbox->usage.system_time_ns;
    sandbox->usage.process_cpu_ns = cpu;
    return sandbox->state != SULFUR_SANDBOX_STOPPED;
}

void sandbox_value_limits(const sulfur_sandbox *sandbox, sulfur_embed_value_limits *limits)
{
    sulfur_execution_policy_value_limits(sandbox->policy, limits);
}

size_t sandbox_resource_limit(const sulfur_sandbox *sandbox)
{
    return sandbox->policy->limits.resources;
}

void *sandbox_request_state(const sulfur_sandbox *sandbox)
{
    return sandbox->request_state;
}

void sandbox_set_request_state(sulfur_sandbox *sandbox, void *state, void (*release)(void *))
{
    sandbox->request_state = state;
    sandbox->release_request_state = release;
}

bool sulfur_sandbox_allows(const sulfur_sandbox *sandbox, sulfur_execution_access access,
    const char *name, uint64_t identity)
{
    return sandbox != NULL && sulfur_execution_policy_allows(sandbox->policy, access, name, identity);
}

sulfur_sandbox_capabilities sulfur_sandbox_discover(void)
{
    return (sulfur_sandbox_capabilities){0};
}

sulfur_status sulfur_sandbox_create_with_runtime(const char *worker_path, const char *library_directory,
    const sulfur_execution_policy *policy, sulfur_sandbox **out, sulfur_sandbox_diagnostic *diagnostic)
{
    sulfur_sandbox_diagnostic local = {0};
    if (diagnostic == NULL) {
        diagnostic = &local;
    }
    *diagnostic = (sulfur_sandbox_diagnostic){0};
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (worker_path == NULL || worker_path[0] == '\0' || policy == NULL) {
        diagnostic->failure = SULFUR_SANDBOX_POLICY;
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_status validated = validate_policy(policy, diagnostic);
    if (validated != SULFUR_STATUS_SUCCESS) return validated;
    diagnostic->profile = policy->profile;
    sulfur_sandbox *sandbox = calloc(1, sizeof(*sandbox));
    if (sandbox == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = sulfur_execution_policy_copy(policy, &sandbox->policy);
    sandbox->started = sandbox->phase = GetTickCount64();
    if (status == SULFUR_STATUS_SUCCESS && policy->lifetime == SULFUR_EXECUTION_PERSISTENT &&
        sandbox_budget_reserve(&sandbox->budget, sandbox->policy, sandbox_monotonic_ns())) {
        *diagnostic = sandbox->budget.failure;
        sulfur_sandbox_destroy(sandbox);
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (status != SULFUR_STATUS_SUCCESS || !windows_launch(sandbox, worker_path, library_directory)) {
        diagnostic->failure = SULFUR_SANDBOX_LAUNCH;
        diagnostic->system_error = (int)GetLastError();
        sulfur_sandbox_destroy(sandbox);
        return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_INITIALIZATION_FAILED : status;
    }
    const sulfur_execution_session_limits finite = {0};
    const sulfur_execution_session_limits *session = policy->lifetime == SULFUR_EXECUTION_PERSISTENT ?
        &policy->session : &finite;
    sandbox->policy->session = *session;
    sandbox->state = SULFUR_SANDBOX_STARTING;
    windows_phase(sandbox, session->startup_wall_ns, session->startup_cpu_ns);
    sandbox->watchdog = CreateThreadpoolTimer(windows_watch, sandbox, NULL);
    if (!sandbox->watchdog) {
        diagnostic->failure = SULFUR_SANDBOX_LIMITS;
        sulfur_sandbox_destroy(sandbox);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    FILETIME due = {0};
    SetThreadpoolTimer(sandbox->watchdog, &due, 5, 0);
    *out = sandbox;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sandbox_create(const char *worker_path, const sulfur_execution_policy *policy,
    sulfur_sandbox **out, sulfur_sandbox_diagnostic *diagnostic)
{
    return sulfur_sandbox_create_with_runtime(worker_path, NULL, policy, out, diagnostic);
}

int sulfur_sandbox_fd(const sulfur_sandbox *sandbox)
{
    (void)sandbox;
    return -1;
}

static bool windows_charge(sulfur_sandbox *sandbox, sulfur_sandbox_failure failure, size_t amount)
{
    AcquireSRWLockExclusive(&sandbox->lock);
    if (!sandbox->exhausted && !sandbox_budget_charge(&sandbox->budget, failure, amount))
        sandbox->exhausted = failure;
    bool success = !sandbox->exhausted;
    ReleaseSRWLockExclusive(&sandbox->lock);
    return success || windows_budget(sandbox);
}

static bool windows_output(sulfur_sandbox *sandbox, size_t size)
{
    const sulfur_execution_policy *policy = sandbox->policy;
    const size_t limit = policy->session.output_bytes_per_request;
    if (limit && size > limit - sandbox->phase_output) {
        windows_stop(sandbox, SULFUR_SANDBOX_OUTPUT_LIMIT);
        sandbox->diagnostic.scope = SULFUR_SANDBOX_SCOPE_REQUEST;
        sandbox->diagnostic.allowance = limit;
        sandbox->diagnostic.consumption = sandbox_saturating_add(sandbox->phase_output, size);
    } else if (policy->limits.output_bytes && size > policy->limits.output_bytes - sandbox->output) {
        windows_stop(sandbox, SULFUR_SANDBOX_OUTPUT_LIMIT);
        sandbox->diagnostic.scope = SULFUR_SANDBOX_SCOPE_LIFETIME;
        sandbox->diagnostic.allowance = policy->limits.output_bytes;
        sandbox->diagnostic.consumption = sandbox_saturating_add(sandbox->output, size);
    } else if (windows_charge(sandbox, SULFUR_SANDBOX_OUTPUT_LIMIT, size)) {
        sandbox->output = sandbox_saturating_add(sandbox->output, size);
        sandbox->phase_output = sandbox_saturating_add(sandbox->phase_output, size);
        return true;
    }
    return false;
}

sulfur_sandbox_state sulfur_sandbox_poll(sulfur_sandbox *sandbox)
{
    if (!sandbox || sandbox->state == SULFUR_SANDBOX_STOPPED) return SULFUR_SANDBOX_STOPPED;
    windows_channel *channel = &sandbox->channel;
    HANDLE handles[] = {sandbox->process, channel->response};
    unsigned remaining = 32;
next_packet:
    DWORD event = WaitForMultipleObjects(2, handles, FALSE, remaining == 32 ? 0 : 1);
    if (!windows_budget(sandbox) || event == WAIT_TIMEOUT) return sandbox->state;
    if (event != WAIT_OBJECT_0 + 1) {
        windows_stop(sandbox, SULFUR_SANDBOX_WORKER_EXIT);
        return sandbox->state;
    }
    windows_message packet;
    memcpy(&packet, channel->message, sizeof(packet));
    if (sandbox->state == SULFUR_SANDBOX_STARTING && packet.type == SANDBOX_PACKET_READY &&
        packet.sequence == 0 && !packet.size && packet.status == SULFUR_STATUS_SUCCESS) {
        sandbox->state = SULFUR_SANDBOX_IDLE;
        sandbox->phase = GetTickCount64();
        windows_phase(sandbox, sandbox->policy->session.idle_wall_ns, 0);
        return sandbox->state;
    }
    if (sandbox->state != SULFUR_SANDBOX_PENDING || packet.sequence != sandbox->sequence ||
        (unsigned)packet.status > SULFUR_STATUS_COMPUTE_FAILED || packet.size > channel->capacity ||
        (packet.type != SANDBOX_PACKET_REPLY && packet.type != SANDBOX_PACKET_CALL)) {
        windows_stop(sandbox, SULFUR_SANDBOX_PROTOCOL);
        return sandbox->state;
    }
    const sulfur_execution_policy *policy = sandbox->policy;
    if (!windows_output(sandbox, packet.size)) return sandbox->state;
    void *data = malloc(packet.size + 1);
    if (!data) {
        windows_stop(sandbox, SULFUR_SANDBOX_LIMITS);
        return sandbox->state;
    }
    memcpy(data, channel->message->data, packet.size);
    if (packet.type == SANDBOX_PACKET_REPLY) {
        free(sandbox->reply_data);
        sandbox->reply_data = data;
        sandbox->reply_size = packet.size;
        sandbox->reply_status = packet.status;
        sandbox->usage.reply_bytes += packet.size;
        sandbox->state = SULFUR_SANDBOX_REPLY;
        sandbox->phase = GetTickCount64();
        windows_phase(sandbox, sandbox->policy->session.idle_wall_ns, 0);
    } else {
        ++sandbox->usage.broker_calls;
        ++sandbox->request_broker_calls;
        if (!windows_charge(sandbox, SULFUR_SANDBOX_BROKER_LIMIT, 1)) {
            free(data);
            return sandbox->state;
        }
        if ((policy->limits.events && sandbox->usage.broker_calls > policy->limits.events) ||
            (policy->session.broker_calls_per_request &&
                sandbox->request_broker_calls > policy->session.broker_calls_per_request)) {
            free(data);
            windows_stop(sandbox, SULFUR_SANDBOX_BROKER_LIMIT);
            bool lifetime = policy->limits.events && sandbox->usage.broker_calls > policy->limits.events;
            sandbox->diagnostic.scope = lifetime ? SULFUR_SANDBOX_SCOPE_LIFETIME : SULFUR_SANDBOX_SCOPE_REQUEST;
            sandbox->diagnostic.allowance = lifetime ? policy->limits.events : policy->session.broker_calls_per_request;
            sandbox->diagnostic.consumption = lifetime ? sandbox->usage.broker_calls : sandbox->request_broker_calls;
            return sandbox->state;
        }
        size_t size = 0;
        if (!sandbox->broker_reply) sandbox->broker_reply = calloc(1, channel->capacity);
        void *reply = sandbox->broker_reply;
        sulfur_status status = !reply ? SULFUR_STATUS_ALLOCATION_FAILED : !sandbox->broker ?
            SULFUR_STATUS_UNSUPPORTED : sandbox->broker(data, packet.size, reply, channel->capacity,
                &size, sandbox->broker_user);
        free(data);
        if (size > channel->capacity || !reply) {
            windows_stop(sandbox, SULFUR_SANDBOX_PROTOCOL);
        } else if (sandbox->state == SULFUR_SANDBOX_PENDING && windows_budget(sandbox) &&
            (policy->lifetime != SULFUR_EXECUTION_PERSISTENT || windows_output(sandbox, size))) {
            memcpy(channel->message->data, reply, size);
            sandbox->usage.broker_response_bytes += size;
            *channel->message = (windows_message){SANDBOX_PACKET_RETURN, sandbox->sequence, status, size};
            if (!SetEvent(channel->request)) windows_stop(sandbox, SULFUR_SANDBOX_PROTOCOL);
        }
        if (sandbox->state == SULFUR_SANDBOX_PENDING && --remaining) goto next_packet;
    }
    return sandbox->state;
}

sulfur_status sulfur_sandbox_submit(sulfur_sandbox *sandbox, const void *request, size_t size)
{
    if (sandbox == NULL || (request == NULL && size != 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sandbox->state != SULFUR_SANDBOX_IDLE) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    windows_channel *channel = &sandbox->channel;
    if (size > channel->capacity) return SULFUR_STATUS_INVALID_RANGE;
    if (!windows_budget(sandbox)) return SULFUR_STATUS_INITIALIZATION_FAILED;
    sandbox->phase = GetTickCount64();
    sandbox->phase_cpu = sandbox->usage.process_cpu_ns;
    windows_phase(sandbox, sandbox->policy->session.request_wall_ns, sandbox->policy->session.request_cpu_ns);
    sandbox->phase_output = sandbox->request_broker_calls = 0;
    ++sandbox->usage.requests;
    sandbox->state = SULFUR_SANDBOX_PENDING;
    *channel->message = (windows_message){SANDBOX_PACKET_REQUEST, ++sandbox->sequence, SULFUR_STATUS_SUCCESS, size};
    if (size) memcpy(channel->message->data, request, size);
    if (!SetEvent(channel->request)) {
        windows_stop(sandbox, SULFUR_SANDBOX_PROTOCOL);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sandbox_take_reply(sulfur_sandbox *sandbox, sulfur_sandbox_reply *reply)
{
    if (sandbox == NULL || reply == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sandbox->state != SULFUR_SANDBOX_REPLY) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    *reply = (sulfur_sandbox_reply){.status = sandbox->reply_status, .data = sandbox->reply_data,
        .size = sandbox->reply_size};
    sandbox->state = SULFUR_SANDBOX_IDLE;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sandbox_set_broker(sulfur_sandbox *sandbox, sulfur_sandbox_handler_function broker, void *user)
{
    if (sandbox == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sandbox->broker = broker;
    sandbox->broker_user = user;
    return SULFUR_STATUS_SUCCESS;
}

static void windows_dispatch(void *user)
{
    sulfur_sandbox *sandbox = user;
    sulfur_sandbox_state before = sandbox->state;
    sulfur_sandbox_state after = sulfur_sandbox_poll(sandbox);
    if (after != before) sandbox->ready(sandbox, after, sandbox->ready_user);
}

sulfur_status sulfur_sandbox_attach(sulfur_sandbox *sandbox, sulfur_event_loop *loop,
    sulfur_sandbox_ready_function ready, void *user)
{
    if (sandbox == NULL || ready == NULL || !sulfur_event_loop_is_owner_thread(loop)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sandbox->loop) return SULFUR_STATUS_RESOURCE_BUSY;
    sulfur_status status = sulfur_event_loop_every(loop, 2000000, windows_dispatch, sandbox, &sandbox->timer);
    if (status == SULFUR_STATUS_SUCCESS) {
        sandbox->loop = loop;
        sandbox->ready = ready;
        sandbox->ready_user = user;
    }
    return status;
}

sulfur_status sulfur_sandbox_detach(sulfur_sandbox *sandbox)
{
    if (sandbox == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sandbox->loop) {
        sulfur_status status = sulfur_event_loop_cancel_timer(sandbox->loop, sandbox->timer);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    sandbox->loop = NULL;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_sandbox_cancel(sulfur_sandbox *sandbox)
{
    if (sandbox != NULL && sandbox->state != SULFUR_SANDBOX_STOPPED) {
        windows_stop(sandbox, SULFUR_SANDBOX_CANCELLED);
    }
}

sulfur_status sulfur_sandbox_close(sulfur_sandbox *sandbox)
{
    if (sandbox == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sandbox->state != SULFUR_SANDBOX_IDLE && sandbox->state != SULFUR_SANDBOX_REPLY) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (!windows_budget(sandbox)) return SULFUR_STATUS_INITIALIZATION_FAILED;
    sandbox->state = SULFUR_SANDBOX_CLOSING;
    sandbox->phase = GetTickCount64();
    windows_phase(sandbox, sandbox->policy->session.shutdown_wall_ns, 0);
    sandbox->channel.message->type = SANDBOX_PACKET_CLOSE;
    if (!SetEvent(sandbox->channel.request)) {
        windows_stop(sandbox, SULFUR_SANDBOX_PROTOCOL);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    DWORD code;
    if (WaitForSingleObject(sandbox->process, INFINITE) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(sandbox->process, &code) || code != 0) {
        if (windows_budget(sandbox)) windows_stop(sandbox, SULFUR_SANDBOX_WORKER_EXIT);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    windows_stop(sandbox, SULFUR_SANDBOX_OK);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_sandbox_diagnostic sulfur_sandbox_last_diagnostic(const sulfur_sandbox *sandbox)
{
    return sandbox == NULL ? (sulfur_sandbox_diagnostic){0} : sandbox->diagnostic;
}

sulfur_sandbox_usage sulfur_sandbox_get_usage(const sulfur_sandbox *sandbox)
{
    return sandbox == NULL ? (sulfur_sandbox_usage){0} : sandbox->usage;
}

void sulfur_sandbox_destroy(sulfur_sandbox *sandbox)
{
    if (sandbox == NULL) {
        return;
    }
    if (sandbox->watchdog) {
        SetThreadpoolTimer(sandbox->watchdog, NULL, 0, 0);
        WaitForThreadpoolTimerCallbacks(sandbox->watchdog, TRUE);
        CloseThreadpoolTimer(sandbox->watchdog);
        sandbox->watchdog = NULL;
    }
    if (sandbox->loop) (void)sulfur_sandbox_detach(sandbox);
    if (sandbox->process) {
        if (sandbox->state != SULFUR_SANDBOX_STOPPED) windows_stop(sandbox, SULFUR_SANDBOX_CANCELLED);
        CloseHandle(sandbox->process);
    }
    if (sandbox->job) CloseHandle(sandbox->job);
    if (sandbox->profile[0]) DeleteAppContainerProfile(sandbox->profile);
    windows_release(&sandbox->channel);
    sandbox_budget_destroy(&sandbox->budget);
    sulfur_execution_policy_destroy(sandbox->policy);
    if (sandbox->release_request_state != NULL) {
        sandbox->release_request_state(sandbox->request_state);
    }
    free(sandbox->broker_reply);
    free(sandbox->reply_data);
    free(sandbox);
}

void sandbox_worker_value_limits(const sulfur_sandbox_worker *worker, sulfur_embed_value_limits *limits)
{
    *limits = worker->limits.values;
}

void *sandbox_worker_reply(sulfur_sandbox_worker *worker, size_t size)
{
    return size <= worker->channel.capacity ? worker->channel.message->data : NULL;
}

sulfur_status sandbox_worker_call_payload(sulfur_sandbox_worker *worker, const void *request, size_t request_size,
    void **reply, size_t *reply_size)
{
    windows_channel *channel = &worker->channel;
    windows_message *message = channel->message;
    if (request_size > channel->capacity) return SULFUR_STATUS_INVALID_ARGUMENT;
    *message = (windows_message){SANDBOX_PACKET_CALL, worker->sequence, SULFUR_STATUS_SUCCESS, request_size};
    if (request_size) memcpy(message->data, request, request_size);
    if (!SetEvent(channel->response) || WaitForSingleObject(channel->request, INFINITE) != WAIT_OBJECT_0 ||
        message->type != SANDBOX_PACKET_RETURN || message->sequence != worker->sequence ||
        message->size > channel->capacity) return SULFUR_STATUS_INITIALIZATION_FAILED;
    *reply = malloc(message->size + 1);
    if (!*reply) return SULFUR_STATUS_ALLOCATION_FAILED;
    memcpy(*reply, message->data, message->size);
    *reply_size = message->size;
    return message->status;
}

sulfur_status sulfur_sandbox_worker_call(sulfur_sandbox_worker *worker, const void *request, size_t request_size,
    void *reply, size_t capacity, size_t *reply_size)
{
    if (!worker || !reply_size || (!request && request_size) || (!reply && capacity))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    void *payload = NULL;
    *reply_size = 0;
    sulfur_status status = sandbox_worker_call_payload(worker, request, request_size, &payload, reply_size);
    if (*reply_size > capacity) status = SULFUR_STATUS_INVALID_ARGUMENT;
    else if (*reply_size) memcpy(reply, payload, *reply_size);
    free(payload);
    return status;
}

int sulfur_sandbox_worker_run_with_runtime_threads(int argc, char **argv, sulfur_sandbox_setup_function setup,
    sulfur_sandbox_runtime_fd_function runtime_fd, sulfur_sandbox_worker_function handle, void *user)
{
    (void)runtime_fd;
    if (argc != 5 || !handle) return 1;
    DWORD isolated = 0, size_needed;
    BOOL assigned = FALSE;
    if (!GetTokenInformation(GetCurrentProcessToken(), TokenIsAppContainer, &isolated, sizeof(isolated),
            &size_needed) || !isolated || !IsProcessInJob(GetCurrentProcess(), NULL, &assigned) || !assigned)
        return 1;
    sulfur_sandbox_worker worker = {0};
    windows_channel *channel = &worker.channel;
    channel->mapping = (HANDLE)strtoull(argv[1], NULL, 16);
    channel->request = (HANDLE)strtoull(argv[2], NULL, 16);
    channel->response = (HANDLE)strtoull(argv[3], NULL, 16);
    channel->capacity = strtoull(argv[4], NULL, 10);
    if (channel->capacity < sizeof(worker.limits) || channel->capacity > MAXDWORD) return 1;
    windows_message *message = MapViewOfFile(channel->mapping, FILE_MAP_ALL_ACCESS, 0, 0,
        sizeof(windows_message) + channel->capacity);
    if (!message) return 1;
    channel->message = message;
    memcpy(&worker.limits, message->data, sizeof(worker.limits));
    if (setup && setup(&worker.limits, user)) {
        windows_release(channel);
        return 2;
    }
    message->type = SANDBOX_PACKET_READY;
    while (SetEvent(channel->response) && WaitForSingleObject(channel->request, INFINITE) == WAIT_OBJECT_0) {
        if (message->type == SANDBOX_PACKET_CLOSE) {
            windows_release(channel);
            return 0;
        }
        if (message->type != SANDBOX_PACKET_REQUEST || message->size > channel->capacity) break;
        worker.sequence = message->sequence;
        size_t size = 0;
        void *input = malloc(message->size + 1);
        if (!input) break;
        memcpy(input, message->data, message->size);
        sulfur_status status = handle(&worker, input, message->size, message->data, channel->capacity,
            &size, user);
        free(input);
        if (size > channel->capacity) break;
        *message = (windows_message){SANDBOX_PACKET_REPLY, worker.sequence, status, size};
    }
    windows_release(channel);
    return 3;
}

int sulfur_sandbox_worker_run_with_setup(int argc, char **argv, sulfur_sandbox_setup_function setup,
    sulfur_sandbox_worker_function handle, void *user)
{
    return sulfur_sandbox_worker_run_with_runtime_threads(argc, argv, setup, NULL, handle, user);
}

int sulfur_sandbox_worker_run(int argc, char **argv, sulfur_sandbox_worker_function handle, void *user)
{
    return sulfur_sandbox_worker_run_with_setup(argc, argv, NULL, handle, user);
}
#else

#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/landlock.h>
#include <limits.h>
#include <linux/seccomp.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

struct sulfur_sandbox {
    int socket, pidfd;
    pid_t pid;
    sulfur_sandbox_state state;
    sulfur_sandbox_diagnostic diagnostic;
    sulfur_sandbox_usage usage;
    sulfur_execution_policy *policy;
    sandbox_budget budget;
    uint64_t request_broker_calls, request_output_bytes;
    uint64_t launched_ns;
    uint32_t sequence;
    sulfur_sandbox_handler_function broker;
    void *broker_user;
    sulfur_event_loop *loop;
    sulfur_event_source source;
    sulfur_sandbox_ready_function ready;
    void *ready_user;
    void *request_state;
    void (*release_request_state)(void *);
    int reply_fd;
    size_t payload_capacity;
    void *reply_payload;
    sandbox_packet packet;
};

sulfur_sandbox_capabilities sulfur_sandbox_discover(void)
{
    const long abi = syscall(SYS_landlock_create_ruleset, NULL, 0, LANDLOCK_CREATE_RULESET_VERSION);
    uint32_t action = SECCOMP_RET_ERRNO;
    const bool seccomp = syscall(SYS_seccomp, SECCOMP_GET_ACTION_AVAIL, 0, &action) == 0;
    const int pidfd = (int)syscall(SYS_pidfd_open, getpid(), 0);
    const bool can_signal = pidfd >= 0 && syscall(SYS_pidfd_send_signal, pidfd, 0, NULL, 0) == 0;
    if (pidfd >= 0) {
        close(pidfd);
    }
    return (sulfur_sandbox_capabilities){.landlock_abi = abi > 0 ? (unsigned)abi : 0,
        .seccomp_filter = seccomp, .pidfd = can_signal};
}

static int launch_worker(const char *path, const char *runtime_directory,
    const sulfur_execution_policy *policy, int worker_fd, pid_t *pid)
{
    posix_spawn_file_actions_t files;
    int error = posix_spawn_file_actions_init(&files);
    if (error != 0) {
        return error;
    }
    error = posix_spawn_file_actions_adddup2(&files, worker_fd, SANDBOX_WORKER_FD);
    for (int fd = 0; error == 0 && fd < SANDBOX_WORKER_FD; ++fd) {
        error = posix_spawn_file_actions_addopen(&files, fd, "/dev/null", O_RDWR, 0);
    }
    if (error == 0) {
        error = posix_spawn_file_actions_addclosefrom_np(&files, SANDBOX_WORKER_FD + 1);
    }
    posix_spawnattr_t attr;
    const int attr_error = posix_spawnattr_init(&attr);
    if (error == 0) {
        error = attr_error;
    }
    if (error == 0) {
        sigset_t empty, defaults;
        sigemptyset(&empty);
        sigemptyset(&defaults);
        sigaddset(&defaults, SIGALRM);
        sigaddset(&defaults, SIGXCPU);
        error = posix_spawnattr_setsigmask(&attr, &empty);
        if (error == 0) {
            error = posix_spawnattr_setsigdefault(&attr, &defaults);
        }
        if (error == 0) {
            error = posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
        }
    }
    if (error == 0) {
        char parent[32], memory[32], cpu[32], wall[32], output[32], nodes[32], depth[32], encoded[32], decoded[32];
        const sulfur_execution_limits *limits = &policy->limits;
        sulfur_embed_value_limits values;
        sulfur_execution_policy_value_limits(policy, &values);
        snprintf(nodes, sizeof(nodes), "%zu", values.max_nodes);
        snprintf(depth, sizeof(depth), "%zu", values.max_depth);
        snprintf(encoded, sizeof(encoded), "%zu", values.max_encoded_bytes);
        snprintf(decoded, sizeof(decoded), "%zu", values.max_decoded_bytes);
        const bool persistent = policy->lifetime == SULFUR_EXECUTION_PERSISTENT;
        snprintf(parent, sizeof(parent), "%jd", (intmax_t)getpid());
        snprintf(memory, sizeof(memory), "%zu", limits->memory_bytes);
        snprintf(cpu, sizeof(cpu), "%" PRIu64, limits->cpu_time_ns);
        snprintf(wall, sizeof(wall), "%" PRIu64, limits->wall_time_ns);
        snprintf(output, sizeof(output), "%zu",
            persistent ? policy->session.output_bytes_per_request : limits->output_bytes);
        char *argv[] = {(char *)path, parent, memory, cpu, wall, output, nodes, depth, encoded, decoded,
            persistent ? "persistent" : NULL, NULL};
        char search[sizeof("LD_LIBRARY_PATH=") + PATH_MAX];
        if (runtime_directory != NULL) {
            snprintf(search, sizeof(search), "LD_LIBRARY_PATH=%s", runtime_directory);
        }
        char *environment[] = {"LANG=C", runtime_directory != NULL ? search : NULL, NULL};
        error = posix_spawn(pid, path, &files, &attr, argv, environment);
    }
    if (attr_error == 0) {
        posix_spawnattr_destroy(&attr);
    }
    posix_spawn_file_actions_destroy(&files);
    return error;
}

static uint64_t duration_ns(struct timeval time)
{
    return (uint64_t)time.tv_sec * UINT64_C(1000000000) + (uint64_t)time.tv_usec * 1000U;
}

static void reap(sulfur_sandbox *sandbox, int options)
{
    if (sandbox->usage.reaped) {
        return;
    }
    int status = 0;
    struct rusage usage;
    pid_t result;
    do {
        result = wait4(sandbox->pid, &status, options, &usage);
    } while (result < 0 && errno == EINTR);
    if (result == 0) {
        return;
    }
    sandbox->usage.reaped = true;
    if (result < 0) {
        if (sandbox->diagnostic.failure == SULFUR_SANDBOX_OK) {
            sandbox->diagnostic.failure = SULFUR_SANDBOX_WORKER_EXIT;
            sandbox->diagnostic.system_error = errno;
        }
        return;
    }
    sandbox->usage.user_time_ns = duration_ns(usage.ru_utime);
    sandbox->usage.system_time_ns = duration_ns(usage.ru_stime);
    sandbox->usage.process_cpu_ns = sandbox->usage.user_time_ns + sandbox->usage.system_time_ns;
    sandbox->usage.peak_memory_bytes = (size_t)usage.ru_maxrss * 1024U;
    if (sandbox->diagnostic.failure == SULFUR_SANDBOX_OK) {
        sandbox->diagnostic = sandbox_budget_status(&sandbox->budget, NULL);
    }
    sandbox->diagnostic.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 0;
    sandbox->diagnostic.signal = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
    if (sandbox->diagnostic.failure == SULFUR_SANDBOX_OK &&
        (sandbox->state != SULFUR_SANDBOX_CLOSING || !WIFEXITED(status) || WEXITSTATUS(status) != 0)) {
        sandbox->diagnostic.failure = sandbox->diagnostic.signal == SIGALRM ? SULFUR_SANDBOX_WALL_TIMEOUT :
            sandbox->diagnostic.signal == SIGXCPU ? SULFUR_SANDBOX_CPU_TIMEOUT : SULFUR_SANDBOX_WORKER_EXIT;
        if (sandbox->diagnostic.signal == SIGKILL) {
            const sulfur_execution_limits *limits = &sandbox->policy->limits;
            if (limits->cpu_time_ns != 0 && sandbox->usage.process_cpu_ns >= limits->cpu_time_ns) {
                sandbox->diagnostic.failure = SULFUR_SANDBOX_CPU_TIMEOUT;
            } else if (sandbox->policy->lifetime == SULFUR_EXECUTION_FINITE &&
                sandbox_monotonic_ns() - sandbox->launched_ns >= limits->wall_time_ns) {
                sandbox->diagnostic.failure = SULFUR_SANDBOX_WALL_TIMEOUT;
            }
        }
        const sulfur_execution_limits *limits = &sandbox->policy->limits;
        if (sandbox->diagnostic.failure == SULFUR_SANDBOX_CPU_TIMEOUT) {
            sandbox->diagnostic.scope = SULFUR_SANDBOX_SCOPE_LIFETIME;
            sandbox->diagnostic.allowance = limits->cpu_time_ns;
            sandbox->diagnostic.consumption = sandbox->usage.process_cpu_ns;
        } else if (sandbox->diagnostic.failure == SULFUR_SANDBOX_WALL_TIMEOUT) {
            sandbox->diagnostic.scope = SULFUR_SANDBOX_SCOPE_LIFETIME;
            sandbox->diagnostic.allowance = limits->wall_time_ns;
            sandbox->diagnostic.consumption = sandbox_monotonic_ns() - sandbox->launched_ns;
        }
        sandbox->diagnostic.state = sandbox->state;
        sandbox->diagnostic.request_sequence = sandbox->sequence;
        sandbox->diagnostic.profile = sandbox->policy->profile;
    }
}

static void stop_with_limit(sulfur_sandbox *sandbox, sulfur_sandbox_failure failure, int error,
    sulfur_sandbox_limit_scope scope, uint64_t allowance, uint64_t consumption)
{
    const sulfur_sandbox_diagnostic watchdog = sandbox_budget_stop(&sandbox->budget);
    sandbox->diagnostic = watchdog.failure != SULFUR_SANDBOX_OK ? watchdog : (sulfur_sandbox_diagnostic){
        .failure = failure, .system_error = error, .scope = scope, .allowance = allowance,
        .consumption = consumption, .request_sequence = sandbox->sequence, .state = sandbox->state,
        .profile = sandbox->policy->profile};
    sandbox->state = SULFUR_SANDBOX_STOPPED;
    if (!sandbox->usage.reaped) {
        (void)syscall(SYS_pidfd_send_signal, sandbox->pidfd, SIGKILL, NULL, 0);
    }
    shutdown(sandbox->socket, SHUT_RDWR);
    reap(sandbox, WNOHANG);
}

static void stop(sulfur_sandbox *sandbox, sulfur_sandbox_failure failure, int error)
{
    stop_with_limit(sandbox, failure, error, SULFUR_SANDBOX_SCOPE_NONE, 0, 0);
}

/* Gives the worker a sealed, fixed-size memfd for replies and broker calls larger than a packet. The worker can
 * write within it but cannot resize it; the host keeps its own descriptor and reads announced payloads from it. */
static int send_reply_buffer(sulfur_sandbox *sandbox, int socket)
{
    const int fd = memfd_create("sulfur-sandbox-reply", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0) {
        return errno;
    }
    int error = ftruncate(fd, (off_t)sandbox->payload_capacity) != 0 ||
        fcntl(fd, F_ADD_SEALS, F_SEAL_SEAL | F_SEAL_GROW | F_SEAL_SHRINK) != 0 ? errno : 0;
    if (error == 0) {
        const sandbox_packet packet = {.type = SANDBOX_PACKET_REPLY_BUFFER, .size = sandbox->payload_capacity,
            .payload_fd = fd};
        error = sandbox_packet_send(socket, &packet, MSG_DONTWAIT);
    }
    if (error != 0) {
        close(fd);
        return error;
    }
    sandbox->reply_fd = fd;
    return 0;
}

/* Copies a payload the worker announced from the reply memfd and releases the memfd's pages. */
static int read_reply_payload(sulfur_sandbox *sandbox, size_t size, void **data)
{
    if (sandbox->reply_fd < 0 || size <= SULFUR_SANDBOX_PACKET_BYTES || size > sandbox->payload_capacity) {
        return EPROTO;
    }
    const int error = sandbox_payload_read(sandbox->reply_fd, size, data);
    (void)fallocate(sandbox->reply_fd, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, 0, (off_t)size);
    return error;
}

sulfur_status sulfur_sandbox_create_with_runtime(const char *worker_path, const char *library_directory,
    const sulfur_execution_policy *policy,
    sulfur_sandbox **out, sulfur_sandbox_diagnostic *diagnostic)
{
    sulfur_sandbox_diagnostic local;
    if (diagnostic == NULL) {
        diagnostic = &local;
    }
    *diagnostic = (sulfur_sandbox_diagnostic){0};
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (worker_path == NULL || worker_path[0] != '/') {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    char canonical[PATH_MAX];
    if (library_directory != NULL) {
        if (library_directory[0] != '/' || strpbrk(library_directory, ":;$") != NULL) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        struct stat info;
        if (realpath(library_directory, canonical) == NULL || stat(canonical, &info) != 0) {
            diagnostic->failure = SULFUR_SANDBOX_LAUNCH;
            diagnostic->system_error = errno;
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        if (!S_ISDIR(info.st_mode) || strpbrk(canonical, ":;$") != NULL) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    const sulfur_status status = validate_policy(policy, diagnostic);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    diagnostic->profile = policy->profile;
    const sulfur_sandbox_capabilities caps = sulfur_sandbox_discover();
    if (caps.landlock_abi < 3 || !caps.seccomp_filter || !caps.pidfd) {
        diagnostic->failure = caps.landlock_abi < 3 ? SULFUR_SANDBOX_LANDLOCK :
            !caps.seccomp_filter ? SULFUR_SANDBOX_SECCOMP : SULFUR_SANDBOX_LAUNCH;
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_sandbox *sandbox = calloc(1, sizeof(*sandbox));
    if (sandbox == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status copied = sulfur_execution_policy_copy(policy, &sandbox->policy);
    if (copied != SULFUR_STATUS_SUCCESS) {
        free(sandbox);
        return copied;
    }
    int pair[2];
    sandbox->pidfd = -1;
    sandbox->reply_fd = -1;
    sulfur_embed_value_limits values;
    sulfur_execution_policy_value_limits(policy, &values);
    sandbox->payload_capacity = sandbox_payload_capacity(policy->limits.memory_bytes,
        policy->lifetime == SULFUR_EXECUTION_PERSISTENT ? policy->session.output_bytes_per_request :
        policy->limits.output_bytes, &values);
    sandbox->launched_ns = sandbox_monotonic_ns();
    int error = sandbox->launched_ns == 0 ? EIO : 0;
    if (error == 0 && policy->lifetime == SULFUR_EXECUTION_PERSISTENT) {
        error = sandbox_budget_reserve(&sandbox->budget, sandbox->policy, sandbox->launched_ns);
    }
    if (error == 0 && socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair) != 0) {
        error = errno;
    }
    if (error == 0) {
        const int send_buffer = SULFUR_SANDBOX_PACKET_BYTES + 4096;
        int worker_fd = -1;
        if (setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &send_buffer, sizeof(send_buffer)) != 0 ||
            setsockopt(pair[1], SOL_SOCKET, SO_SNDBUF, &send_buffer, sizeof(send_buffer)) != 0) {
            error = errno;
        } else {
            worker_fd = fcntl(pair[1], F_DUPFD_CLOEXEC, SANDBOX_WORKER_FD + 1);
            error = worker_fd < 0 ? errno : launch_worker(worker_path,
                library_directory != NULL ? canonical : NULL, policy, worker_fd, &sandbox->pid);
        }
        if (worker_fd >= 0) {
            close(worker_fd);
        }
        close(pair[1]);
        if (error == 0 && sandbox->payload_capacity > SULFUR_SANDBOX_PACKET_BYTES) {
            error = send_reply_buffer(sandbox, pair[0]);
        }
        if (error == 0) {
            sandbox->pidfd = (int)syscall(SYS_pidfd_open, sandbox->pid, 0);
            error = sandbox->pidfd < 0 ? errno : 0;
        }
        if (error == 0 && sandbox->budget.reserved) {
            error = sandbox_budget_watch(&sandbox->budget, sandbox->pid, sandbox->pidfd, pair[0]);
        }
        if (error != 0) {
            close(pair[0]);
        }
    }
    if (error != 0) {
        if (sandbox->pid > 0) {
            if (sandbox->pidfd >= 0) {
                (void)syscall(SYS_pidfd_send_signal, sandbox->pidfd, SIGKILL, NULL, 0);
                close(sandbox->pidfd);
            } else {
                (void)kill(sandbox->pid, SIGKILL);
            }
            reap(sandbox, 0);
        }
        diagnostic->failure = SULFUR_SANDBOX_LAUNCH;
        diagnostic->system_error = error;
        const bool worker_limit = sandbox->budget.failure.failure == SULFUR_SANDBOX_WORKER_LIMIT;
        if (worker_limit) {
            *diagnostic = sandbox->budget.failure;
        }
        sandbox_budget_destroy(&sandbox->budget);
        sulfur_execution_policy_destroy(sandbox->policy);
        if (sandbox->reply_fd >= 0) {
            close(sandbox->reply_fd);
        }
        free(sandbox);
        return worker_limit ? SULFUR_STATUS_RESOURCE_BUSY : SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sandbox->socket = pair[0];
    *out = sandbox;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sandbox_create(const char *worker_path, const sulfur_execution_policy *policy,
    sulfur_sandbox **out, sulfur_sandbox_diagnostic *diagnostic)
{
    return sulfur_sandbox_create_with_runtime(worker_path, NULL, policy, out, diagnostic);
}

int sulfur_sandbox_fd(const sulfur_sandbox *sandbox)
{
    return sandbox == NULL ? -1 : sandbox->socket;
}

static bool charge_output(sulfur_sandbox *sandbox, uint64_t amount, bool broker_response)
{
    const uint64_t packet = sandbox->payload_capacity > SULFUR_SANDBOX_PACKET_BYTES ? sandbox->payload_capacity :
        SULFUR_SANDBOX_PACKET_BYTES;
    const sulfur_execution_policy *policy = sandbox->policy;
    const bool persistent = policy->lifetime == SULFUR_EXECUTION_PERSISTENT;
    const uint64_t total = persistent ?
        sandbox_saturating_add(sandbox->usage.reply_bytes, sandbox->usage.broker_response_bytes) : sandbox->usage.reply_bytes;
    const uint64_t request = sandbox_saturating_add(sandbox->request_output_bytes, amount);
    const uint64_t lifetime = sandbox_saturating_add(total, amount);
    if (amount > packet) {
        stop_with_limit(sandbox, SULFUR_SANDBOX_OUTPUT_LIMIT, EMSGSIZE, SULFUR_SANDBOX_SCOPE_PACKET, packet, amount);
    } else if (persistent && amount > policy->session.output_bytes_per_request - sandbox->request_output_bytes) {
        stop_with_limit(sandbox, SULFUR_SANDBOX_OUTPUT_LIMIT, 0, SULFUR_SANDBOX_SCOPE_REQUEST,
            policy->session.output_bytes_per_request, request);
    } else if (policy->limits.output_bytes != 0 && amount > policy->limits.output_bytes - total) {
        stop_with_limit(sandbox, SULFUR_SANDBOX_OUTPUT_LIMIT, 0, SULFUR_SANDBOX_SCOPE_LIFETIME,
            policy->limits.output_bytes, lifetime);
    } else if (!sandbox_budget_charge(&sandbox->budget, SULFUR_SANDBOX_OUTPUT_LIMIT, amount)) {
        stop(sandbox, SULFUR_SANDBOX_OUTPUT_LIMIT, 0);
    } else {
        sandbox->request_output_bytes = request;
        if (broker_response) {
            sandbox->usage.broker_response_bytes = sandbox_saturating_add(sandbox->usage.broker_response_bytes, amount);
        } else {
            sandbox->usage.reply_bytes = sandbox_saturating_add(sandbox->usage.reply_bytes, amount);
        }
        return true;
    }
    return false;
}

/* Charges the message of a failed broker call. Messages may use at most half of an allowance, so that a script which
 * handles many failures is not stopped by their text; beyond that the script receives the status alone. */
static bool charge_message(sulfur_sandbox *sandbox, uint64_t amount)
{
    const sulfur_execution_policy *policy = sandbox->policy;
    const uint64_t total = sandbox_saturating_add(sandbox->usage.reply_bytes, sandbox->usage.broker_response_bytes);
    if (sandbox_saturating_add(sandbox->request_output_bytes, amount) > policy->session.output_bytes_per_request / 2 ||
        (policy->limits.output_bytes != 0 && sandbox_saturating_add(total, amount) > policy->limits.output_bytes / 2) ||
        !sandbox_budget_charge_optional(&sandbox->budget, amount)) {
        return false;
    }
    sandbox->request_output_bytes += amount;
    sandbox->usage.broker_response_bytes = sandbox_saturating_add(sandbox->usage.broker_response_bytes, amount);
    return true;
}

static void broker_call(sulfur_sandbox *sandbox)
{
    const sulfur_execution_policy *policy = sandbox->policy;
    const bool persistent = policy->lifetime == SULFUR_EXECUTION_PERSISTENT;
    const bool exhausted_lifetime = (!persistent || policy->limits.events != 0) &&
        sandbox->usage.broker_calls >= policy->limits.events;
    sandbox->usage.broker_calls = sandbox_saturating_add(sandbox->usage.broker_calls, 1);
    sandbox->request_broker_calls = sandbox_saturating_add(sandbox->request_broker_calls, 1);
    if (!sandbox_budget_charge(&sandbox->budget, SULFUR_SANDBOX_BROKER_LIMIT, 1)) {
        stop(sandbox, SULFUR_SANDBOX_BROKER_LIMIT, 0);
        return;
    }
    if (exhausted_lifetime) {
        stop_with_limit(sandbox, SULFUR_SANDBOX_BROKER_LIMIT, 0, SULFUR_SANDBOX_SCOPE_LIFETIME,
            policy->limits.events, sandbox->usage.broker_calls);
        return;
    }
    if (persistent && sandbox->request_broker_calls > policy->session.broker_calls_per_request) {
        stop_with_limit(sandbox, SULFUR_SANDBOX_BROKER_LIMIT, 0, SULFUR_SANDBOX_SCOPE_REQUEST,
            policy->session.broker_calls_per_request, sandbox->request_broker_calls);
        return;
    }
    const sandbox_packet *request = &sandbox->packet;
    if (!charge_output(sandbox, request->size, false)) {
        return;
    }
    void *staged = NULL;
    if (request->type == SANDBOX_PACKET_CALL_PAYLOAD) {
        const int error = read_reply_payload(sandbox, request->size, &staged);
        if (error != 0) {
            stop(sandbox, SULFUR_SANDBOX_PROTOCOL, error);
            return;
        }
    }
    const void *arguments = staged != NULL ? staged : request->data;
    sandbox_packet reply = {.type = SANDBOX_PACKET_RETURN, .sequence = request->sequence,
        .status = SULFUR_STATUS_UNSUPPORTED, .payload_fd = -1};
    void *large = NULL;
    if (sandbox->broker != NULL) {
        reply.status = sandbox->broker(arguments, request->size, reply.data, sizeof(reply.data),
            &reply.size, sandbox->broker_user);
        /* A broker reports a result larger than its buffer as INVALID_RANGE with the size it needs, and is asked
         * once more for the same request with a buffer of exactly that size. */
        if (reply.status == SULFUR_STATUS_INVALID_RANGE && reply.size > sizeof(reply.data) &&
            reply.size <= sandbox->payload_capacity && (large = malloc(reply.size)) != NULL) {
            const size_t needed = reply.size;
            reply.status = sandbox->broker(arguments, request->size, large, needed, &reply.size, sandbox->broker_user);
        }
    }
    free(staged);
    if (reply.status > SULFUR_STATUS_COMPUTE_FAILED) {
        free(large);
        stop(sandbox, SULFUR_SANDBOX_PROTOCOL, EPROTO);
        return;
    }
    const bool external = large != NULL && reply.size > sizeof(reply.data);
    if (large != NULL && !external && reply.size != 0) {
        memcpy(reply.data, large, reply.size);
    }
    const bool message = persistent && reply.status != SULFUR_STATUS_SUCCESS && reply.size != 0 &&
        reply.size <= sizeof(reply.data);
    if (message && !charge_message(sandbox, reply.size)) {
        reply.size = 0;
    }
    if ((persistent && !message && !charge_output(sandbox, reply.size, true)) ||
        (reply.size > sizeof(reply.data) && !external)) {
        free(large);
        if (sandbox->state != SULFUR_SANDBOX_STOPPED) {
            stop(sandbox, SULFUR_SANDBOX_PROTOCOL, EPROTO);
        }
        return;
    }
    if (external) {
        reply.type = SANDBOX_PACKET_RETURN_PAYLOAD;
        reply.payload_fd = sandbox_payload_stage(large, reply.size);
    }
    free(large);
    const int error = external && reply.payload_fd < 0 ? (errno != 0 ? errno : EIO) :
        sandbox_packet_send(sandbox->socket, &reply, MSG_DONTWAIT);
    if (reply.payload_fd >= 0) {
        close(reply.payload_fd);
    }
    if (error != 0) {
        stop(sandbox, SULFUR_SANDBOX_PROTOCOL, error);
    } else if (!persistent) {
        sandbox->usage.broker_response_bytes = sandbox_saturating_add(sandbox->usage.broker_response_bytes, reply.size);
    }
}

static bool worker_exited(const sulfur_sandbox *sandbox)
{
    struct pollfd pid = {.fd = sandbox->pidfd, .events = POLLIN};
    return poll(&pid, 1, 0) > 0;
}

sulfur_sandbox_state sulfur_sandbox_poll(sulfur_sandbox *sandbox)
{
    if (sandbox == NULL) {
        return SULFUR_SANDBOX_STOPPED;
    }
    if (sandbox->state == SULFUR_SANDBOX_STOPPED) {
        reap(sandbox, WNOHANG);
        return sandbox->state;
    }
    if (sandbox_budget_status(&sandbox->budget, NULL).failure != SULFUR_SANDBOX_OK) {
        stop(sandbox, SULFUR_SANDBOX_LIMITS, 0);
        return sandbox->state;
    }
    if (sandbox->state == SULFUR_SANDBOX_REPLY) {
        return sandbox->state;
    }
    sandbox_packet *packet = &sandbox->packet;
    int error = sandbox_budget_receive(&sandbox->budget, sandbox->socket, packet);
    const bool exited = error == EAGAIN && worker_exited(sandbox);
    if (exited) {
        /* The worker may have sent its last packet between the receive and its exit. */
        error = sandbox_budget_receive(&sandbox->budget, sandbox->socket, packet);
    }
    if (error == EAGAIN && !exited) {
        return sandbox->state;
    }
    if (error == EAGAIN || error == EPIPE) {
        reap(sandbox, WNOHANG);
        if (sandbox->usage.reaped) {
            sandbox_budget_stop(&sandbox->budget);
            sandbox->state = SULFUR_SANDBOX_STOPPED;
        }
    } else if (error == EMSGSIZE) {
        stop_with_limit(sandbox, SULFUR_SANDBOX_OUTPUT_LIMIT, error, SULFUR_SANDBOX_SCOPE_PACKET,
            SULFUR_SANDBOX_PACKET_BYTES, packet->size);
    } else if (error != 0) {
        stop(sandbox, SULFUR_SANDBOX_PROTOCOL, error);
    } else if (sandbox->budget.reserved && sandbox->state == SULFUR_SANDBOX_PENDING &&
        packet->type == SANDBOX_PACKET_FAILURE && packet->status == SULFUR_SANDBOX_OUTPUT_LIMIT &&
        packet->sequence == sandbox->sequence && packet->size == sizeof(uint64_t)) {
        uint64_t attempted;
        memcpy(&attempted, packet->data, sizeof(attempted));
        if (charge_output(sandbox, le64toh(attempted), false)) {
            stop(sandbox, SULFUR_SANDBOX_PROTOCOL, EPROTO);
        }
    } else if (packet->type == SANDBOX_PACKET_FAILURE && packet->size == sizeof(uint32_t) &&
        packet->sequence == sandbox->sequence && packet->status > SULFUR_SANDBOX_OK &&
        packet->status <= SULFUR_SANDBOX_OUTPUT_LIMIT) {
        uint32_t detail;
        memcpy(&detail, packet->data, sizeof(detail));
        stop(sandbox, packet->status, (int)le32toh(detail));
    } else if (sandbox_packet_ends_phase(packet, sandbox->state, sandbox->sequence)) {
        if (sandbox->state == SULFUR_SANDBOX_STARTING) {
            sandbox->state = SULFUR_SANDBOX_IDLE;
        } else if (charge_output(sandbox, packet->size, false)) {
            const int read = packet->type == SANDBOX_PACKET_REPLY_PAYLOAD ?
                read_reply_payload(sandbox, packet->size, &sandbox->reply_payload) : 0;
            if (read != 0) {
                stop(sandbox, SULFUR_SANDBOX_PROTOCOL, read);
            } else {
                sandbox->state = SULFUR_SANDBOX_REPLY;
            }
        }
    } else if (sandbox->state == SULFUR_SANDBOX_PENDING && packet->sequence == sandbox->sequence &&
        (packet->type == SANDBOX_PACKET_CALL || packet->type == SANDBOX_PACKET_CALL_PAYLOAD) && packet->status == 0) {
        broker_call(sandbox);
    } else {
        stop(sandbox, SULFUR_SANDBOX_PROTOCOL, EPROTO);
    }
    return sandbox->state;
}

sulfur_status sulfur_sandbox_submit(sulfur_sandbox *sandbox, const void *request, size_t size)
{
    if (sandbox == NULL || (request == NULL && size != 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_embed_value_limits values;
    sandbox_value_limits(sandbox, &values);
    if (size > values.max_encoded_bytes || size > UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (sandbox->state != SULFUR_SANDBOX_IDLE) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    free(sandbox->reply_payload);
    sandbox->reply_payload = NULL;
    if (!sandbox->budget.reserved && sandbox->sequence == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const bool external = size > SULFUR_SANDBOX_PACKET_BYTES;
    if (external && size > sandbox->policy->limits.memory_bytes / 2) return SULFUR_STATUS_INVALID_RANGE;
    const int fd = external ? sandbox_payload_stage(request, size) : -1;
    if (external && fd < 0) return SULFUR_STATUS_TRANSFER_FAILED;
    sandbox_packet *packet = &sandbox->packet;
    packet->type = external ? SANDBOX_PACKET_REQUEST_PAYLOAD : SANDBOX_PACKET_REQUEST;
    packet->size = size;
    packet->sequence = sandbox->sequence + 1;
    packet->status = 0;
    packet->payload_fd = fd;
    if (size != 0 && !external) {
        memmove(packet->data, request, size);
    }
    const int error = sandbox_budget_submit(&sandbox->budget, sandbox->socket, packet);
    if (fd >= 0) close(fd);
    if (error != 0) {
        if (error == ECANCELED) {
            stop(sandbox, SULFUR_SANDBOX_LIMITS, 0);
        }
        return error == EAGAIN ? SULFUR_STATUS_RESOURCE_BUSY : SULFUR_STATUS_TRANSFER_FAILED;
    }
    sandbox->sequence = packet->sequence;
    sandbox->usage.requests = sandbox_saturating_add(sandbox->usage.requests, 1);
    sandbox->request_broker_calls = 0;
    sandbox->request_output_bytes = 0;
    sandbox->state = SULFUR_SANDBOX_PENDING;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sandbox_take_reply(sulfur_sandbox *sandbox, sulfur_sandbox_reply *reply)
{
    if (sandbox == NULL || reply == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sandbox->state != SULFUR_SANDBOX_REPLY) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (!sandbox_budget_phase(&sandbox->budget, SULFUR_SANDBOX_IDLE, sandbox->sequence,
        sandbox->policy->session.idle_wall_ns)) {
        stop(sandbox, SULFUR_SANDBOX_LIMITS, 0);
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    *reply = (sulfur_sandbox_reply){.status = sandbox->packet.status, .size = sandbox->packet.size,
        .data = sandbox->reply_payload != NULL ? sandbox->reply_payload : sandbox->packet.data};
    sandbox->state = SULFUR_SANDBOX_IDLE;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sandbox_set_broker(sulfur_sandbox *sandbox, sulfur_sandbox_handler_function broker, void *user)
{
    if (sandbox == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sandbox->state != SULFUR_SANDBOX_STARTING && sandbox->state != SULFUR_SANDBOX_IDLE) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sandbox->broker = broker;
    sandbox->broker_user = user;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status socket_ready(void *user, uint32_t readiness)
{
    (void)readiness;
    sulfur_sandbox *sandbox = user;
    const sulfur_sandbox_state before = sandbox->state;
    const sulfur_sandbox_state after = sulfur_sandbox_poll(sandbox);
    if (after == SULFUR_SANDBOX_STOPPED) {
        sulfur_sandbox_ready_function ready = sandbox->ready;
        void *ready_user = sandbox->ready_user;
        const sulfur_status status = sulfur_sandbox_detach(sandbox);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        ready(sandbox, after, ready_user);
    } else if (after != before) {
        sandbox->ready(sandbox, after, sandbox->ready_user);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sandbox_attach(sulfur_sandbox *sandbox, sulfur_event_loop *loop,
    sulfur_sandbox_ready_function ready, void *user)
{
    if (sandbox == NULL || ready == NULL || !sulfur_event_loop_is_owner_thread(loop)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sandbox->loop != NULL || sandbox->state == SULFUR_SANDBOX_REPLY || sandbox->state == SULFUR_SANDBOX_STOPPED) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    const sulfur_status status = sulfur_event_loop_add_source(loop, sandbox->socket, SULFUR_EVENT_READABLE,
        NULL, socket_ready, NULL, sandbox, &sandbox->source);
    if (status == SULFUR_STATUS_SUCCESS) {
        sandbox->loop = loop;
        sandbox->ready = ready;
        sandbox->ready_user = user;
    }
    return status;
}

sulfur_status sulfur_sandbox_detach(sulfur_sandbox *sandbox)
{
    if (sandbox == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sandbox->loop == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_status status = sulfur_event_loop_remove_source(sandbox->loop, sandbox->source);
    if (status == SULFUR_STATUS_SUCCESS) {
        sandbox->loop = NULL;
        sandbox->ready = NULL;
        sandbox->ready_user = NULL;
    }
    return status;
}

void sulfur_sandbox_cancel(sulfur_sandbox *sandbox)
{
    if (sandbox != NULL && sandbox->state != SULFUR_SANDBOX_STOPPED) {
        reap(sandbox, WNOHANG);
        if (sandbox->usage.reaped) {
            sandbox_budget_stop(&sandbox->budget);
            sandbox->state = SULFUR_SANDBOX_STOPPED;
        } else {
            stop(sandbox, SULFUR_SANDBOX_CANCELLED, 0);
        }
    }
}

sulfur_status sulfur_sandbox_close(sulfur_sandbox *sandbox)
{
    if (sandbox == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sandbox->state != SULFUR_SANDBOX_IDLE && sandbox->state != SULFUR_SANDBOX_REPLY) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (!sandbox_budget_phase(&sandbox->budget, SULFUR_SANDBOX_CLOSING, sandbox->sequence,
        sandbox->policy->session.shutdown_wall_ns)) {
        stop(sandbox, SULFUR_SANDBOX_LIMITS, 0);
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    sandbox->state = SULFUR_SANDBOX_CLOSING;
    if (shutdown(sandbox->socket, SHUT_WR) != 0) {
        stop(sandbox, SULFUR_SANDBOX_PROTOCOL, errno);
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_sandbox_diagnostic sulfur_sandbox_last_diagnostic(const sulfur_sandbox *sandbox)
{
    if (sandbox == NULL) {
        return (sulfur_sandbox_diagnostic){0};
    }
    if (sandbox->diagnostic.failure != SULFUR_SANDBOX_OK || sandbox->usage.reaped) {
        return sandbox->diagnostic;
    }
    return sandbox_budget_status((sandbox_budget *)&sandbox->budget, NULL);
}

sulfur_sandbox_usage sulfur_sandbox_get_usage(const sulfur_sandbox *sandbox)
{
    if (sandbox == NULL) {
        return (sulfur_sandbox_usage){0};
    }
    sulfur_sandbox_usage usage = sandbox->usage;
    if (!usage.reaped) {
        (void)sandbox_budget_status((sandbox_budget *)&sandbox->budget, &usage.process_cpu_ns);
    }
    return usage;
}

bool sulfur_sandbox_allows(const sulfur_sandbox *sandbox, sulfur_execution_access access,
    const char *name, uint64_t identity)
{
    return sandbox != NULL && sulfur_execution_policy_allows(sandbox->policy, access, name, identity);
}

void sandbox_value_limits(const sulfur_sandbox *sandbox, sulfur_embed_value_limits *limits)
{
    sulfur_execution_policy_value_limits(sandbox->policy, limits);
}

size_t sandbox_resource_limit(const sulfur_sandbox *sandbox)
{
    return sandbox->policy->limits.resources;
}

void *sandbox_request_state(const sulfur_sandbox *sandbox)
{
    return sandbox->request_state;
}

void sandbox_set_request_state(sulfur_sandbox *sandbox, void *state, void (*release)(void *))
{
    sandbox->request_state = state;
    sandbox->release_request_state = release;
}

void sulfur_sandbox_destroy(sulfur_sandbox *sandbox)
{
    if (sandbox == NULL || sulfur_sandbox_detach(sandbox) != SULFUR_STATUS_SUCCESS) {
        return;
    }
    sulfur_sandbox_cancel(sandbox);
    reap(sandbox, 0);
    sandbox_budget_destroy(&sandbox->budget);
    close(sandbox->pidfd);
    close(sandbox->socket);
    if (sandbox->reply_fd >= 0) {
        close(sandbox->reply_fd);
    }
    free(sandbox->reply_payload);
    sulfur_execution_policy_destroy(sandbox->policy);
    if (sandbox->release_request_state != NULL) {
        sandbox->release_request_state(sandbox->request_state);
    }
    free(sandbox);
}

#endif
