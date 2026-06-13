#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"
#include "kernel/param.h"

void run_command(char* argv[]) {
    int pid = fork();
    if (pid == 0) { // child
        exec(argv[0], argv);
        // never returns
    }
    else { // parent
        wait(0);
    }
}

int main(int argc, char *argv[]) {
    char *args[MAXARG];
    for (int i = 0; i < argc - 1; i++) {
        args[i] = argv[i + 1];
    }
    args[argc] = 0;
    char buf[512];
    int i = 0;
    while (i < 512) {
        if (read(0, &buf[i], 1) < 1) {
            exit(0);
        }
        if (buf[i] != '\n') {
            i++;
            continue;
        }
        buf[i] = 0;
        args[argc - 1] = buf;
        run_command(args);
        i = 0;
    }
    exit(0);
}