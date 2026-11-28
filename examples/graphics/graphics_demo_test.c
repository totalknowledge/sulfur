#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static bool run_case(const char *demo, char *const args[], int expected)
{
    pid_t child = fork();
    if (child < 0) {
        return false;
    }
    if (child == 0) {
        execv(demo, args);
        _exit(127);
    }
    int result = 0;
    while (waitpid(child, &result, 0) < 0) {
        if (errno != EINTR) {
            return false;
        }
    }
    return WIFEXITED(result) && WEXITSTATUS(result) == expected;
}

int main(int argc, char **argv)
{
    const char *runfiles = getenv("TEST_SRCDIR");
    if (argc != 2 || runfiles == NULL) {
        return 1;
    }
    char demo[PATH_MAX];
    int length = snprintf(demo, sizeof(demo), "%s/_main/%s", runfiles, argv[1]);
    if (length < 0 || (size_t)length >= sizeof(demo)) {
        return 1;
    }
    char *direct[] = {demo, "--headless", "--frames", "12",
                      "--retention", "0.0", NULL};
    char *buffered[] = {demo, "--headless", "--frames", "12",
                        "--retention", "1.0", NULL};
    char *invalid[] = {demo, "--headless", "--retention", "1.1", NULL};
    if (!run_case(demo, direct, 0) || !run_case(demo, buffered, 0) ||
        !run_case(demo, invalid, 2)) {
        fprintf(stderr, "Graphics demo integration cases failed: %s\n",
                strerror(errno));
        return 1;
    }
    return 0;
}
