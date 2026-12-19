#ifndef SULFUR_PLATFORM_INTERNAL_H
#define SULFUR_PLATFORM_INTERNAL_H

#include <time.h>

#if defined(_WIN32) && defined(_MSC_VER)
#include <errno.h>
#include <process.h>
#include <locale.h>
#include <stdint.h>
#include <stdlib.h>
#include <io.h>
#include <direct.h>
#include <string.h>

#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#define R_OK 4

static inline char *strndup(const char *source, size_t limit)
{
    size_t length = strnlen(source, limit);
    char *copy = malloc(length + 1);
    if (copy != NULL) {
        memcpy(copy, source, length);
        copy[length] = 0;
    }
    return copy;
}
typedef _locale_t locale_t;
#define newlocale(mask, name, base) _create_locale(LC_NUMERIC, name)
#define freelocale _free_locale
#define strtof_l _strtof_l
#define strtod_l _strtod_l

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef far
#undef near
#undef small

static inline int nanosleep(const struct timespec *duration, struct timespec *remaining)
{
    (void)remaining;
    Sleep((DWORD)(duration->tv_sec * 1000 + (duration->tv_nsec + 999999) / 1000000));
    return 0;
}

typedef struct {
    HANDLE handle;
    DWORD id;
} pthread_t;

typedef struct {
    SRWLOCK lock;
    CRITICAL_SECTION recursive_lock;
    bool recursive;
} pthread_mutex_t;

typedef bool pthread_mutexattr_t;
typedef CONDITION_VARIABLE pthread_cond_t;
typedef INIT_ONCE pthread_once_t;

#define PTHREAD_MUTEX_INITIALIZER {0}
#define PTHREAD_MUTEX_RECURSIVE 1
#define PTHREAD_ONCE_INIT INIT_ONCE_STATIC_INIT

static inline int pthread_mutexattr_init(pthread_mutexattr_t *attr)
{
    *attr = false;
    return 0;
}

static inline int pthread_mutexattr_settype(pthread_mutexattr_t *attr, int type)
{
    if (type != PTHREAD_MUTEX_RECURSIVE) {
        return EINVAL;
    }
    *attr = true;
    return 0;
}

static inline void pthread_mutexattr_destroy(pthread_mutexattr_t *attr)
{
    (void)attr;
}

static inline int pthread_mutex_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *attr)
{
    mutex->recursive = attr != NULL && *attr;
    if (mutex->recursive) {
        return InitializeCriticalSectionEx(&mutex->recursive_lock, 0U, 0U) ? 0 : ENOMEM;
    }
    InitializeSRWLock(&mutex->lock);
    return 0;
}

static inline void pthread_mutex_destroy(pthread_mutex_t *mutex)
{
    if (mutex->recursive) {
        DeleteCriticalSection(&mutex->recursive_lock);
    }
}

static inline void pthread_mutex_lock(pthread_mutex_t *mutex)
{
    if (mutex->recursive) {
        EnterCriticalSection(&mutex->recursive_lock);
    } else {
        AcquireSRWLockExclusive(&mutex->lock);
    }
}

static inline int pthread_mutex_trylock(pthread_mutex_t *mutex)
{
    bool locked = mutex->recursive ? TryEnterCriticalSection(&mutex->recursive_lock) != 0
                                    : TryAcquireSRWLockExclusive(&mutex->lock) != 0;
    return locked ? 0 : EBUSY;
}

static inline void pthread_mutex_unlock(pthread_mutex_t *mutex)
{
    if (mutex->recursive) {
        LeaveCriticalSection(&mutex->recursive_lock);
    } else {
        ReleaseSRWLockExclusive(&mutex->lock);
    }
}

static inline int pthread_cond_init(pthread_cond_t *condition, const void *attr)
{
    (void)attr;
    InitializeConditionVariable(condition);
    return 0;
}

static inline void pthread_cond_destroy(pthread_cond_t *condition)
{
    (void)condition;
}

static inline int pthread_cond_wait(pthread_cond_t *condition, pthread_mutex_t *mutex)
{
    BOOL awakened = mutex->recursive
        ? SleepConditionVariableCS(condition, &mutex->recursive_lock, INFINITE)
        : SleepConditionVariableSRW(condition, &mutex->lock, INFINITE, 0U);
    return awakened ? 0 : EINVAL;
}

static inline void pthread_cond_signal(pthread_cond_t *condition)
{
    WakeConditionVariable(condition);
}

static inline void pthread_cond_broadcast(pthread_cond_t *condition)
{
    WakeAllConditionVariable(condition);
}

static inline pthread_t pthread_self(void)
{
    return (pthread_t){.id = GetCurrentThreadId()};
}

static inline int pthread_equal(pthread_t left, pthread_t right)
{
    return left.id == right.id;
}

typedef struct {
    void *(*procedure)(void *);
    void *user;
} sulfur_thread_start;

static inline unsigned __stdcall sulfur_thread_entry(void *data)
{
    sulfur_thread_start start = *(sulfur_thread_start *)data;
    free(data);
    (void)start.procedure(start.user);
    return 0U;
}

static inline int pthread_create(pthread_t *thread, const void *attr,
                                 void *(*procedure)(void *), void *user)
{
    (void)attr;
    sulfur_thread_start *start = malloc(sizeof(*start));
    if (start == NULL) {
        return ENOMEM;
    }
    *start = (sulfur_thread_start){procedure, user};
    unsigned id;
    uintptr_t handle = _beginthreadex(NULL, 0U, sulfur_thread_entry, start, 0U, &id);
    if (handle == 0U) {
        int error = errno;
        free(start);
        return error != 0 ? error : EAGAIN;
    }
    *thread = (pthread_t){.handle = (HANDLE)handle, .id = id};
    return 0;
}

static inline int pthread_join(pthread_t thread, void **result)
{
    if (result != NULL || WaitForSingleObject(thread.handle, INFINITE) != WAIT_OBJECT_0) {
        return EINVAL;
    }
    return CloseHandle(thread.handle) ? 0 : EINVAL;
}

static inline BOOL CALLBACK sulfur_once_entry(PINIT_ONCE once, PVOID parameter, PVOID *context)
{
    (void)once;
    (void)context;
    void (*procedure)(void) = *(void (**)(void))parameter;
    procedure();
    return TRUE;
}

static inline int pthread_once(pthread_once_t *once, void (*procedure)(void))
{
    return InitOnceExecuteOnce(once, sulfur_once_entry, &procedure, NULL) ? 0 : EINVAL;
}

static inline int sulfur_monotonic_time(struct timespec *time)
{
    LARGE_INTEGER counter, frequency;
    if (!QueryPerformanceCounter(&counter) || !QueryPerformanceFrequency(&frequency)) {
        return -1;
    }
    time->tv_sec = (time_t)(counter.QuadPart / frequency.QuadPart);
    time->tv_nsec = (long)((counter.QuadPart % frequency.QuadPart) * 1000000000.0 /
                           frequency.QuadPart);
    return 0;
}
#else
#include <pthread.h>

#define sulfur_monotonic_time(time) clock_gettime(CLOCK_MONOTONIC, (time))
#endif

#endif
