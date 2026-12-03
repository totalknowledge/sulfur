#define _POSIX_C_SOURCE 200809L
#include "../asset_io_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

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
            info.st_size == after.st_size && info.st_mtim.tv_sec == after.st_mtim.tv_sec &&
            info.st_mtim.tv_nsec == after.st_mtim.tv_nsec && info.st_ctim.tv_sec == after.st_ctim.tv_sec &&
            info.st_ctim.tv_nsec == after.st_ctim.tv_nsec) {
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
