// SPDX-License-Identifier: AGPL-3.0-only
// Init of the test image: run a program as a normal process and report on it.
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

int main(int argc, char **argv) {
    if (argc < 2)
        return 2;
    mkdir("/tmp", 01777);
    setenv("HOME", "/tmp", 1);
    setenv("PATH", "/usr/bin:/bin", 1);
    pid_t child = fork();
    if (child < 0)
        return 2;
    if (child == 0) {
        execv(argv[1], argv + 1);
        perror(argv[1]);
        _exit(127);
    }
    int status;
    while (wait(&status) != child) {
    }
    if (WIFSIGNALED(status))
        printf("games-test: signal %d\n", WTERMSIG(status));
    else
        printf("games-test: status %d\n", WEXITSTATUS(status));
    if (status == 0)
        puts("games-test: PASS");
    return status != 0;
}
