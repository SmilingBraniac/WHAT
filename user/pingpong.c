#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

int main(int argc, char *argv[]) {
    int p1[2], p2[2]; // p1 is from parent to child, p2 is reversed
    pipe(p1);
    pipe(p2);
    int pid = fork();

    if (pid) { // parent
        close(p1[0]);
        close(p2[1]);

        write(p1[1], "1", 1);
        close(p1[1]);

        char buf[512];
        read(p2[0], buf, 1);
        close(p2[0]);

        pid = getpid();
        printf("%d: received pong\n", pid);
    }
    else { // child
        close(p1[1]);
        close(p2[0]);

        char buf[512];
        read(p1[0], buf, 1);
        close(p1[0]);

        pid = getpid();
        printf("%d: received ping\n", pid);

        write(p2[1], "2", 1);
        close(p2[1]);
    }


    exit(0);
}