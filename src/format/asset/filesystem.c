#define _XOPEN_SOURCE 700
#include "platform/platform_internal.h"
#ifndef _WIN32
#include <strings.h>
#include <unistd.h>
#endif
#include "../asset_io_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

bool asset_same_version(const struct stat *a, const struct stat *b)
{
    if (a->st_dev != b->st_dev || a->st_ino != b->st_ino || a->st_size != b->st_size) return false;
#ifdef _WIN32
    return a->st_mtime == b->st_mtime && a->st_ctime == b->st_ctime;
#else
    return a->st_mtim.tv_sec == b->st_mtim.tv_sec && a->st_mtim.tv_nsec == b->st_mtim.tv_nsec &&
        a->st_ctim.tv_sec == b->st_ctim.tv_sec && a->st_ctim.tv_nsec == b->st_ctim.tv_nsec;
#endif
}

const char *asset_relative_path(const char *root, const char *canonical)
{
    const size_t length = strlen(root);
    if (strncmp(canonical, root, length) != 0) {
        return NULL;
    }
    if (length == 1 && root[0] == '/') {
        return canonical + 1;
    }
    if (canonical[length] == '/') {
        return canonical + length + 1;
    }
    return canonical[length] == 0 ? canonical + length : NULL;
}

char *asset_parent_directory(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash == NULL ? strdup(".") : strndup(path, slash == path ? 1 : (size_t)(slash - path));
}

asset_path_result asset_normalize_path(char *output, const char *path, size_t prefix,
    bool parent_components, bool backslash_separator)
{
    if (*path == '\0' || *path == '/' || *path == '\\') return ASSET_PATH_INVALID;
    for (const char *p = path; *p != '\0'; ++p) {
        if (*p == ':' || (!backslash_separator && *p == '\\') ||
            (backslash_separator && (unsigned char)*p < 32U)) return ASSET_PATH_INVALID;
    }
    size_t written = prefix;
    for (const char *start = path; *start != '\0';) {
        const size_t length = strcspn(start,backslash_separator ? "/\\" : "/");
        const bool more = start[length] != '\0';
        if (length == 2U && start[0] == '.' && start[1] == '.') {
            if (!parent_components || written == 0U) return ASSET_PATH_ESCAPES_ROOT;
            --written;
            while (written != 0U && output[written-1U] != '/') --written;
        } else if (length != 0U && (length != 1U || *start != '.')) {
            memmove(output+written,start,length);
            written += length;
            output[written++] = '/';
        }
        if (!more) break;
        start += length+1U;
    }
    if (written == 0U) return ASSET_PATH_EMPTY;
    output[written-1U] = '\0';
    return ASSET_PATH_VALID;
}

void asset_release_buffer(const void *data, void *user)
{
    (void)user;
    free((void *)data);
}

static asset_read_error read_until(int fd, size_t limit, bool allow_empty,
    void **out, size_t *size, const asset_deadline *deadline)
{
    *out = NULL;
    *size = 0U;
    if (fd < 0) return ASSET_READ_OPEN;
    struct stat info;
    asset_read_error error = ASSET_READ_OK;
    if (fstat(fd,&info) != 0 || !S_ISREG(info.st_mode) || info.st_size < 0 || (!allow_empty && info.st_size == 0)) {
        error = ASSET_READ_REGULAR;
    } else if ((uintmax_t)info.st_size > limit) {
        error = ASSET_READ_LIMIT;
    }
    size_t wanted = 0U;
    unsigned char *buffer = NULL;
    if (error == ASSET_READ_OK) {
        wanted = (size_t)info.st_size;
        buffer = malloc(wanted != 0U ? wanted : 1U);
        if (buffer == NULL) error = ASSET_READ_ALLOCATE;
    }
    if (error == ASSET_READ_OK) {
        size_t read_bytes = 0U;
        while (read_bytes < wanted && asset_deadline_check(deadline) == SULFUR_ASSET_FAILURE_NONE) {
            const size_t left = wanted-read_bytes, chunk = left > (1U<<20U) ? (1U<<20U) : left;
            const ssize_t count = read(fd,buffer+read_bytes,chunk);
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) break;
            read_bytes += (size_t)count;
        }
        unsigned char extra;
        ssize_t tail;
        do {
            tail = read(fd,&extra,1U);
        } while (tail < 0 && errno == EINTR);
        struct stat after;
        if (read_bytes == wanted && tail == 0 && fstat(fd, &after) == 0 &&
            asset_same_version(&info, &after)) {
            *out = buffer;
            *size = wanted;
        } else {
            free(buffer);
            error = ASSET_READ_CHANGED;
        }
    }
    close(fd);
    return error;
}

#ifdef _WIN32
#include <winternl.h>

static int asset_descriptor(HANDLE handle, bool directory, bool nofollow)
{
    BY_HANDLE_FILE_INFORMATION info;
    if (handle == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        errno = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ENOENT : EACCES;
        return -1;
    }
    if (!GetFileInformationByHandle(handle, &info) ||
        directory != ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) ||
        (nofollow && (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))) {
        CloseHandle(handle);
        errno = EACCES;
        return -1;
    }
    int fd = _open_osfhandle((intptr_t)handle, _O_RDONLY | _O_BINARY | _O_NOINHERIT);
    if (fd < 0) CloseHandle(handle);
    return fd;
}

int asset_open_windows(const char *path, int flags)
{
    wchar_t wide[4096];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, 4096)) {
        errno = EINVAL;
        return -1;
    }
    bool directory = (flags & O_DIRECTORY) != 0;
    bool nofollow = (flags & O_NOFOLLOW) != 0;
    HANDLE handle = CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, (directory ? FILE_FLAG_BACKUP_SEMANTICS : 0) |
        (nofollow ? FILE_FLAG_OPEN_REPARSE_POINT : 0), NULL);
    return asset_descriptor(handle, directory, nofollow);
}

char *asset_canonical_windows(const char *path, char *buffer)
{
    wchar_t wide[4096];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, 4096)) return NULL;
    HANDLE handle = CreateFileW(wide, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (handle == INVALID_HANDLE_VALUE) return NULL;
    DWORD size = GetFinalPathNameByHandleW(handle, wide, 4096, FILE_NAME_NORMALIZED);
    CloseHandle(handle);
    if (size == 0 || size >= 4096) return NULL;
    const wchar_t *start = wide;
    if (wcsncmp(wide, L"\\\\?\\UNC\\", 8) == 0) {
        wide[6] = L'\\';
        start += 6;
    } else if (wcsncmp(wide, L"\\\\?\\", 4) == 0) {
        start += 4;
    }
    char utf8[4096];
    int bytes = WideCharToMultiByte(CP_UTF8, 0, start, -1, utf8, sizeof(utf8), NULL, NULL);
    if (bytes == 0) return NULL;
    for (char *cursor = utf8; *cursor; ++cursor) {
        if (*cursor == '\\') *cursor = '/';
    }
    return buffer == NULL ? strdup(utf8) : memcpy(buffer, utf8, (size_t)bytes);
}

static int openat(int root, const char *name, int flags)
{
    wchar_t wide[256];
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, -1, wide, 256);
    if (count < 2 || strpbrk(name, "\\/:") != NULL) {
        errno = EINVAL;
        return -1;
    }
    UNICODE_STRING component = {
        .Length = (USHORT)((count - 1) * sizeof(wchar_t)),
        .MaximumLength = (USHORT)(count * sizeof(wchar_t)),
        .Buffer = wide,
    };
    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes, &component, OBJ_CASE_INSENSITIVE,
        (HANDLE)_get_osfhandle(root), NULL);
    HANDLE handle;
    IO_STATUS_BLOCK status;
    bool directory = (flags & O_DIRECTORY) != 0;
    NTSTATUS result = NtCreateFile(&handle, GENERIC_READ | SYNCHRONIZE, &attributes, &status,
        NULL, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
        FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_REPARSE_POINT |
        (directory ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE), NULL, 0);
    if (result < 0) {
        SetLastError(RtlNtStatusToDosError(result));
        handle = INVALID_HANDLE_VALUE;
    }
    return asset_descriptor(handle, directory, true);
}
#endif

int open_asset(int root, char *path)
{
    int directory = root;
    char *start = path;
    for (char *slash = strchr(start, '/'); slash != NULL; slash = strchr(start, '/')) {
        *slash = '\0';
        const bool valid = *start != '\0' && strcmp(start,".") != 0 && strcmp(start,"..") != 0;
        int next = valid ? openat(directory, start, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC) : -1;
        *slash = '/';
        const int open_error = valid ? errno : EINVAL;
        if (directory != root) {
            close(directory);
        }
        if (next < 0) {
            errno = open_error;
            return -1;
        }
        directory = next;
        start = slash + 1;
    }
    const bool valid = *start != '\0' && strcmp(start,".") != 0 && strcmp(start,"..") != 0;
    int fd = valid ? openat(directory, start, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK) : -1;
    const int open_error = valid ? errno : EINVAL;
    if (directory != root) {
        close(directory);
    }
    if (fd < 0) {
        errno = open_error;
    }
    return fd;
}


asset_read_error asset_read_file(int fd, size_t limit, bool allow_empty, void **out, size_t *size)
{
    return read_until(fd, limit, allow_empty, out, size, NULL);
}

sulfur_status asset_file_resource(int fd, size_t limit, bool allow_empty,
    const asset_deadline *deadline, sulfur_asset_resource *resource, sulfur_asset_diagnostic *diagnostic)
{
    *resource = (sulfur_asset_resource){0};
    const int open_error = errno;
    void *data;
    size_t size;
    const asset_read_error result = read_until(fd, limit, allow_empty, &data, &size, deadline);
    const sulfur_asset_failure interrupted = asset_deadline_check(deadline);
    if (interrupted != SULFUR_ASSET_FAILURE_NONE) {
        free(data);
        return asset_diagnostic(diagnostic, interrupted,
            interrupted == SULFUR_ASSET_CANCELLED ? SULFUR_STATUS_RESOURCE_BUSY : SULFUR_STATUS_INVALID_RANGE,
            "Resource load interrupted");
    }
    switch (result) {
    case ASSET_READ_OK:
        *resource = (sulfur_asset_resource){data, size, asset_release_buffer, NULL};
        return SULFUR_STATUS_SUCCESS;
    case ASSET_READ_OPEN:
        if (open_error == ENOENT || open_error == ENOTDIR) {
            return asset_diagnostic(diagnostic, SULFUR_ASSET_NOT_FOUND, SULFUR_STATUS_TRANSFER_FAILED,
                "Asset file or directory was not found");
        }
        return asset_diagnostic(diagnostic, SULFUR_ASSET_UNAUTHORIZED, SULFUR_STATUS_TRANSFER_FAILED,
            "Could not open asset file");
    case ASSET_READ_LIMIT:
        return asset_diagnostic(diagnostic, SULFUR_ASSET_RESOURCE_LIMIT, SULFUR_STATUS_INVALID_RANGE,
            "File exceeds byte limit");
    case ASSET_READ_ALLOCATE:
        return asset_diagnostic(diagnostic, SULFUR_ASSET_ALLOCATION_FAILED, SULFUR_STATUS_ALLOCATION_FAILED,
            "Cannot allocate file buffer");
    case ASSET_READ_REGULAR:
        return asset_diagnostic(diagnostic, SULFUR_ASSET_UNAUTHORIZED, SULFUR_STATUS_TRANSFER_FAILED,
            "Expected a regular asset file");
    case ASSET_READ_CHANGED:
        return asset_diagnostic(diagnostic, SULFUR_ASSET_TRANSFER_FAILED, SULFUR_STATUS_TRANSFER_FAILED,
            "Asset file changed or could not be read");
    }
    return SULFUR_STATUS_TRANSFER_FAILED;
}

static asset_path_result decode_path(char *out, const char *uri, size_t prefix)
{
    size_t length = prefix;
    for (const char *p = uri; *p != 0; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c == '%') {
            if (p[1] == 0 || p[2] == 0 || asset_hex_digit((unsigned char)p[1]) < 0 || asset_hex_digit((unsigned char)p[2]) < 0) {
                return ASSET_PATH_INVALID;
            }
            c = (unsigned char)(asset_hex_digit((unsigned char)p[1]) * 16 + asset_hex_digit((unsigned char)p[2]));
            p += 2;
            if (c == '/') {
                return ASSET_PATH_INVALID;
            }
        }
        if (c < 32 || c == 127 || c == '\\' || c == ':' || c == '?' || c == '#') {
            return ASSET_PATH_INVALID;
        }
        out[length++] = (char)c;
    }
    out[length] = 0;
    return asset_normalize_path(out, out + prefix, prefix, true, false);
}

sulfur_status asset_file_uri_path(const char *uri, char **path)
{
    *path = NULL;
    if (strncasecmp(uri, "file://", 7) != 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const char *absolute = uri + 7;
    if (strncasecmp(absolute, "localhost/", 10) == 0) {
        absolute += 9;
    }
    if (*absolute != '/') {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    char *decoded = strdup(absolute);
    if (decoded == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (decode_path(decoded + 1, absolute + 1, 0) != ASSET_PATH_VALID) {
        free(decoded);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *path = decoded;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status filesystem_resource(asset_budget *budget, const asset_uri_policy *policy,
    const char *uri, size_t limit, asset_uri_resource *destination, sulfur_asset_diagnostic *diagnostic)
{
    const char *source = policy->source;
    const char *slash = strrchr(source, '/');
    const size_t dir_size = slash == NULL ? 1U : slash == source ? 1U : (size_t)(slash - source);
    if (dir_size >= sizeof(diagnostic->resolved) || strlen(uri) >= sizeof(diagnostic->resolved)) {
        return asset_diagnostic(diagnostic, SULFUR_ASSET_INVALID_PATH, SULFUR_STATUS_INVALID_RANGE,
            "Asset path is too long");
    }
    char dir[sizeof(diagnostic->resolved)];
    memcpy(dir, slash == NULL ? "." : source, dir_size);
    dir[dir_size] = 0;
    const char *root = dir;
    const char *prefix = "";
    char canonical_dir[4096], canonical_root[4096];
    if (policy->root != NULL) {
        if (realpath(policy->root, canonical_root) == NULL || realpath(dir, canonical_dir) == NULL) {
            return asset_diagnostic(diagnostic, SULFUR_ASSET_NOT_FOUND, SULFUR_STATUS_TRANSFER_FAILED,
                "Asset root or source directory was not found");
        }
        root = canonical_root;
        prefix = asset_relative_path(root, canonical_dir);
        if (prefix == NULL) {
            return asset_diagnostic(diagnostic, SULFUR_ASSET_UNAUTHORIZED, SULFUR_STATUS_INVALID_ARGUMENT,
                "Document is outside the configured asset root");
        }
    }
    const size_t prefix_size = strlen(prefix);
    if (prefix_size + strlen(uri) + 2 > sizeof(diagnostic->resolved)) {
        return asset_diagnostic(diagnostic, SULFUR_ASSET_INVALID_PATH, SULFUR_STATUS_INVALID_RANGE,
            "Asset path is too long");
    }
    memcpy(diagnostic->resolved, prefix, prefix_size);
    if (prefix_size != 0) {
        diagnostic->resolved[prefix_size] = '/';
    }
    const asset_path_result path = decode_path(diagnostic->resolved, uri, prefix_size + (prefix_size != 0));
    if (path != ASSET_PATH_VALID) {
        return asset_diagnostic(diagnostic, path == ASSET_PATH_ESCAPES_ROOT ? SULFUR_ASSET_UNAUTHORIZED :
            SULFUR_ASSET_INVALID_PATH, SULFUR_STATUS_INVALID_ARGUMENT, "Expected a relative path inside the asset root");
    }
    const int directory = open(root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    int fd = -1;
    if (directory >= 0) {
        fd = open_asset(directory, diagnostic->resolved);
        const int error = errno;
        close(directory);
        errno = error;
    }
    char path_location[sizeof(canonical_root) + sizeof(diagnostic->resolved) + 1U];
    snprintf(path_location, sizeof(path_location), "%s%s%s", root, strcmp(root, "/") == 0 ? "" : "/",
        diagnostic->resolved);
    sulfur_status status = asset_file_resource_cached(fd, path_location, limit, true, &budget->deadline,
        &destination->resource, diagnostic);
    if (status == SULFUR_STATUS_SUCCESS) {
        const size_t bytes = strlen(root) + strlen(diagnostic->resolved) + 2;
        const size_t remaining = budget->limits.max_retained_bytes - budget->retained - destination->resource.size;
        if (bytes > remaining) {
            return asset_diagnostic(diagnostic, SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE,
                "Resource path exceeds retained memory budget");
        }
        destination->local_location = malloc(bytes);
        if (destination->local_location == NULL) {
            return asset_diagnostic(diagnostic, SULFUR_ASSET_ALLOCATION_FAILED, SULFUR_STATUS_ALLOCATION_FAILED,
                "Cannot retain resource location");
        }
        snprintf(destination->local_location, bytes, "%s%s%s", root, strcmp(root, "/") == 0 ? "" : "/",
            diagnostic->resolved);
        destination->resolved = destination->effective = destination->local_location;
        budget->retained += bytes;
    }
    return status;
}

sulfur_status asset_external_uri(asset_budget *budget, const asset_uri_policy *policy,
    const char *uri, size_t minimum, size_t capacity, asset_uri_resource *destination, sulfur_asset_diagnostic *diagnostic)
{
    const bool relative = policy->relative != NULL || asset_location_is_remote(policy->source) ||
        asset_location_available(uri);
    const bool http = strncasecmp(uri, "https://", 8) == 0 || strncasecmp(uri, "http://", 7) == 0;
    if (asset_location_is_uri(uri) && !http && !relative) {
        return asset_diagnostic(diagnostic, SULFUR_ASSET_UNSUPPORTED_SCHEME, SULFUR_STATUS_UNSUPPORTED,
            "Unsupported external resource URI scheme");
    }
    if (uri[0] == '\0' || (!relative && (uri[0] == '/' || uri[0] == '\\' || http))) {
        return asset_diagnostic(diagnostic, SULFUR_ASSET_UNAUTHORIZED, SULFUR_STATUS_UNSUPPORTED,
            "External resource needs an authorized resolver or relative asset path");
    }
    const size_t external = budget->limits.max_external_bytes - budget->external;
    const size_t retained = budget->limits.max_retained_bytes - budget->retained;
    if (!asset_charge(&budget->requests, 1, budget->limits.max_external_requests) ||
        minimum > external || minimum > retained) {
        return asset_diagnostic(diagnostic, SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE,
            "External resource exceeds aggregate limits");
    }
    const size_t limit = budget->limits.max_resource_bytes < external ? budget->limits.max_resource_bytes : external;
    size_t request_limit = limit < retained ? limit : retained;
    if (request_limit > capacity) {
        request_limit = capacity;
    }
    sulfur_asset_location location = {0};
    sulfur_status status;
    if (relative && (policy->relative != NULL || policy->legacy == NULL)) {
        status = asset_resolve(policy->source, uri, request_limit, true,
            policy->relative != NULL ? policy->relative : asset_resolve_location, policy->legacy,
            policy->relative != NULL ? policy->user : &budget->deadline, &destination->resource, &location, diagnostic);
    } else if (policy->legacy != NULL) {
        char path[sizeof(diagnostic->resolved)];
        if (strlen(uri) >= sizeof(path) || decode_path(path, uri, 0) != ASSET_PATH_VALID) {
            return asset_diagnostic(diagnostic, SULFUR_ASSET_INVALID_PATH, SULFUR_STATUS_INVALID_ARGUMENT,
                "Legacy resolver requires a safe relative asset path");
        }
        status = asset_resolve(policy->source, path, request_limit, true, NULL,
            policy->legacy, policy->user, &destination->resource, &location, diagnostic);
        snprintf(diagnostic->reference, sizeof(diagnostic->reference), "%s", uri);
        snprintf(diagnostic->resolved, sizeof(diagnostic->resolved), "%s", path);
    } else if (policy->filesystem) {
        status = filesystem_resource(budget, policy, uri, request_limit, destination, diagnostic);
    } else {
        return asset_diagnostic(diagnostic, SULFUR_ASSET_UNAUTHORIZED, SULFUR_STATUS_UNSUPPORTED,
            "Memory input needs a resolver for external resources");
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (destination->resource.size < minimum) {
        return asset_diagnostic(diagnostic, SULFUR_ASSET_INVALID_RESPONSE, SULFUR_STATUS_INVALID_RANGE,
            "External resource is shorter than its declared byte length");
    }
    budget->external += destination->resource.size;
    budget->retained += destination->resource.size;
    if (destination->local_location == NULL) {
        destination->resolved = location.resolved;
        destination->effective = location.effective;
    }
    return SULFUR_STATUS_SUCCESS;
}
