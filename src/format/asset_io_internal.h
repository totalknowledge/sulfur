#ifndef SULFUR_FORMAT_ASSET_IO_INTERNAL_H
#define SULFUR_FORMAT_ASSET_IO_INTERNAL_H

#include <sulfur/format/image.h>

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <string.h>
#include <unistd.h>

typedef enum asset_path_result {
    ASSET_PATH_VALID,
    ASSET_PATH_INVALID,
    ASSET_PATH_ESCAPES_ROOT,
    ASSET_PATH_EMPTY,
} asset_path_result;

static inline asset_path_result asset_normalize_path(char *output, const char *path, size_t prefix,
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

typedef enum asset_read_error {
    ASSET_READ_OK,
    ASSET_READ_OPEN,
    ASSET_READ_REGULAR,
    ASSET_READ_LIMIT,
    ASSET_READ_ALLOCATE,
    ASSET_READ_CHANGED,
} asset_read_error;

static inline void asset_release_buffer(const void *data, void *user)
{
    (void)user;
    free((void *)data);
}

static inline asset_read_error asset_read_file(int fd, size_t limit, bool allow_empty,
    void **out, size_t *size)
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
        while (read_bytes < wanted) {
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
        if (read_bytes == wanted && tail == 0) {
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

static inline sulfur_status asset_image_info(const sulfur_image *image, sulfur_image_info *info, bool *has_alpha)
{
    sulfur_status status = sulfur_image_get_info(image,info);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const uint8_t *pixels;
    status = sulfur_image_get_pixels(image,&pixels);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    *has_alpha = false;
    for (uint32_t y = 0U; y < info->height && !*has_alpha; ++y) {
        const uint8_t *row = pixels+(size_t)y*info->stride;
        for (size_t i = 3U; i < (size_t)info->width*4U; i += 4U) {
            if (row[i] != 255U) {
                *has_alpha = true;
                break;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static inline int open_asset(int root, char *path)
{
    int directory = root;
    char *start = path;
    for (char *slash = strchr(start, '/'); slash != NULL; slash = strchr(start, '/')) {
        *slash = '\0';
        const bool valid = *start != '\0' && strcmp(start,".") != 0 && strcmp(start,"..") != 0;
        int next = valid ? openat(directory, start, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC) : -1;
        *slash = '/';
        if (directory != root) {
            close(directory);
        }
        if (next < 0) {
            return -1;
        }
        directory = next;
        start = slash + 1;
    }
    const bool valid = *start != '\0' && strcmp(start,".") != 0 && strcmp(start,"..") != 0;
    int fd = valid ? openat(directory, start, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK) : -1;
    if (directory != root) {
        close(directory);
    }
    return fd;
}

#endif
