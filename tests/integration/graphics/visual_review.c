#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

typedef enum review_status {
    REVIEW_UNREVIEWED,
    REVIEW_PASSED,
    REVIEW_FAILED,
    REVIEW_SKIPPED,
} review_status;

static const char *const reviews[] = {
    "examples/graphics/graphics_demo",
    "examples/graphics/obj",
    "examples/graphics/fbx",
    "examples/graphics/x3d",
    "examples/graphics/images",
    "examples/graphics/geometry",
    "examples/ui/buttons",
    "examples/ui/checkboxes",
    "examples/ui/sliders",
    "examples/ui/panes",
    "examples/ui/controls",
    "examples/ui/layout",
    "examples/ui/selection_controls",
    "examples/ui/dropdowns",
    "examples/ui/pane_decorations",
    "examples/ui/modal_variations",
    "examples/ui/collections",
    "examples/ui/progress",
    "examples/ui/showcase",
    "examples/ui/modals",
    "examples/window/window",
    "examples/window/geometry",
    "examples/window/spatial",
    "examples/window/textures",
    "examples/window/virtual_pane",
};

static void print_usage(const char *argv0)
{
    fprintf(stderr,
        "Usage: %s [--directory graphics|ui|window] [--example NAME] [--list]\n"
        "During review: p=passed f=failed s=skip r=restart n=next b=back q=quit\n",
        argv0);
}

static bool matches_filter(const char *example, int argc, char **argv)
{
    bool directory_match = true;
    bool example_match = true;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--directory") == 0 && i + 1 < argc) {
            directory_match = strstr(example, argv[i + 1]) != NULL;
            ++i;
        } else if (strcmp(argv[i], "--example") == 0 && i + 1 < argc) {
            example_match = strstr(example, argv[i + 1]) != NULL;
            ++i;
        }
    }
    return directory_match && example_match;
}

static bool resolve_binary(const char *relative, char path[PATH_MAX])
{
    if (access(relative, X_OK) == 0) {
        snprintf(path, PATH_MAX, "%s", relative);
        return true;
    }
    const char *test_src = getenv("TEST_SRCDIR");
    if (test_src != NULL) {
        snprintf(path, PATH_MAX, "%s/_main/%s", test_src, relative);
        if (access(path, X_OK) == 0) return true;
    }
    const char *runfiles = getenv("RUNFILES_DIR");
    if (runfiles != NULL) {
        snprintf(path, PATH_MAX, "%s/_main/%s", runfiles, relative);
        if (access(path, X_OK) == 0) return true;
    }
    return false;
}

static pid_t launch_demo(const char *path)
{
    pid_t pid = fork();
    if (pid == 0) {
        char *args[] = {(char *)path, NULL};
        execv(path, args);
        _exit(127);
    }
    return pid;
}

static void wait_for_review(pid_t pid)
{
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return;
    }
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        print_usage(argv[0]);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--list") == 0) {
        for (size_t i = 0U; i < sizeof(reviews) / sizeof(reviews[0]); ++i)
            if (matches_filter(reviews[i], argc, argv)) puts(reviews[i]);
        return 0;
    }

    review_status statuses[sizeof(reviews) / sizeof(reviews[0])] = {REVIEW_UNREVIEWED};
    size_t index = 0U;
    size_t reviewed_count = 0U;

    for (;;) {
        while (index < sizeof(reviews) / sizeof(reviews[0]) &&
               !matches_filter(reviews[index], argc, argv)) ++index;
        if (index >= sizeof(reviews) / sizeof(reviews[0])) {
            puts("No demonstrations matched the review filters.");
            return 1;
        }

        char path[PATH_MAX];
        if (!resolve_binary(reviews[index], path)) {
            fprintf(stderr, "SKIP: executable unavailable: %s\n", reviews[index]);
            statuses[index] = REVIEW_SKIPPED;
            ++reviewed_count;
            ++index;
            continue;
        }

        printf("\nVisual review %zu/%zu: %s\n", index + 1U,
               sizeof(reviews) / sizeof(reviews[0]), reviews[index]);
        puts("[p] passed [f] failed [s] skip [r] restart [n] next [b] back [q] quit");
        pid_t pid = launch_demo(path);
        if (pid < 0) {
            perror("fork");
            statuses[index] = REVIEW_SKIPPED;
            ++reviewed_count;
            ++index;
            continue;
        }

        char command = '\0';
        while (command != 'p' && command != 'f' && command != 's' &&
               command != 'r' && command != 'n' && command != 'b' && command != 'q') {
            fputs("Review action: ", stdout);
            fflush(stdout);
            int value = getchar();
            if (value == EOF) command = 'q';
            else command = (char)tolower((unsigned char)value);
            if (value == '\n') continue;
        }

        if (command == 'r') {
            wait_for_review(pid);
            continue;
        }
        if (command != 'n') {
            if (kill(pid, SIGTERM) == 0) wait_for_review(pid);
            else wait_for_review(pid);
        } else {
            kill(pid, SIGTERM);
            wait_for_review(pid);
        }

        if (command == 'p') statuses[index] = REVIEW_PASSED;
        else if (command == 'f') statuses[index] = REVIEW_FAILED;
        else if (command == 's') statuses[index] = REVIEW_SKIPPED;
        else if (command == 'q') break;
        if (command != 'n' && command == 'b' && index > 0U) --index;
        else if (command != 'n') {
            if (statuses[index] != REVIEW_UNREVIEWED) ++reviewed_count;
            ++index;
        } else {
            if (statuses[index] != REVIEW_UNREVIEWED) ++reviewed_count;
            ++index;
        }
    }

    size_t passed = 0U, failed = 0U, skipped = 0U, unreviewed = 0U;
    for (size_t i = 0U; i < sizeof(reviews) / sizeof(reviews[0]); ++i) {
        if (!matches_filter(reviews[i], argc, argv)) continue;
        if (statuses[i] == REVIEW_PASSED) ++passed;
        else if (statuses[i] == REVIEW_FAILED) ++failed;
        else if (statuses[i] == REVIEW_SKIPPED) ++skipped;
        else ++unreviewed;
    }
    printf("\nVisual review summary: passed=%zu failed=%zu skipped=%zu unreviewed=%zu total_reviewed=%zu\n",
           passed, failed, skipped, unreviewed, reviewed_count);
    return failed != 0U ? 1 : 0;
}
