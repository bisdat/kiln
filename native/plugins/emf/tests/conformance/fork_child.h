// SPDX-License-Identifier: MIT
// Runs the body of a conformance case in a child process (kiln#215), for the cases whose production code keeps module
// statics that have no reset (a layout read once, a list of registered programs, a "worlds are set up" latch). The child
// starts from the parent's state before any case ran, so each case sees a new process, whatever order doctest picks.
//
// Checks inside the body are CK(...) (doctest's own assertions cannot report from a child). The child counts them, prints
// each failed one to stderr with its line, and sends the counts back through a pipe; the parent asserts that the child
// exited normally and that no check failed. A crash or a sanitizer error in the child is a nonzero exit, so it fails the
// parent's assertion. Set KEMF_CHILD_VERBOSE=1 to see how many checks each child made.
#pragma once
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>

struct ChildChecks {
    int made = 0, failed = 0;
};

#define CK(cond)                                                                                  \
    do {                                                                                          \
        ++ck.made;                                                                                \
        if (!(cond)) {                                                                            \
            ++ck.failed;                                                                          \
            std::fprintf(stderr, "%s:%d: child check failed: %s\n", __FILE__, __LINE__, #cond);   \
        }                                                                                         \
    } while (0)

inline void in_child(const char* what, const std::function<void(ChildChecks&)>& body) {
    int fds[2];
    REQUIRE(pipe(fds) == 0);
    std::fflush(nullptr);
    const pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
        close(fds[0]);
        ChildChecks ck;
        body(ck);
        const ssize_t n = write(fds[1], &ck, sizeof ck);
        std::fflush(nullptr);
        _exit(n == static_cast<ssize_t>(sizeof ck) ? 0 : 99);
    }
    close(fds[1]);
    ChildChecks ck;
    const ssize_t n = read(fds[0], &ck, sizeof ck);
    close(fds[0]);
    int status = 0;
    REQUIRE(waitpid(pid, &status, 0) == pid);
    const bool exited = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    const bool got = n == static_cast<ssize_t>(sizeof ck);
    INFO(what << ": the child process did not finish normally, or sent no result, or " << ck.failed
              << " of its checks failed (see stderr)");
    CHECK(exited);
    CHECK(got);
    CHECK(ck.failed == 0);
    if (std::getenv("KEMF_CHILD_VERBOSE")) std::fprintf(stderr, "[child checks] %s: %d\n", what, ck.made);
}
