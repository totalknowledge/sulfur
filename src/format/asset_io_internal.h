#ifndef SULFUR_FORMAT_ASSET_IO_INTERNAL_H
#define SULFUR_FORMAT_ASSET_IO_INTERNAL_H

#include <fcntl.h>
#include <string.h>
#include <unistd.h>

static inline int open_asset(int root, char *path)
{
    int directory = root;
    char *start = path;
    for (char *slash = strchr(start, '/'); slash != NULL; slash = strchr(start, '/')) {
        *slash = '\0';
        int next = openat(directory, start, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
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
    int fd = openat(directory, start, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (directory != root) {
        close(directory);
    }
    return fd;
}

#endif
