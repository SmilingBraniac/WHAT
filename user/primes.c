#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

void create_new_proccess(int p[2], int fd_to_close);

void run_proccess(int fd_in) {
    int fd_out = -1;
    int prime = -1;
    int num;
    while (read(fd_in, &num, 4) == 4) {
        if (prime == -1) { // first input
            prime = num;
            printf("prime %d\n", prime);
            continue;
        }
        // not first input
        if (num % prime == 0) continue;
        if (fd_out == -1) { // opening a new pipe and creating the next proccess
            int p[2];
            pipe(p);
            create_new_proccess(p, fd_in);
            close(p[0]);
            fd_out = p[1];
        }
        write(fd_out, &num, 4);
    } // exits when fd_in write side is closed
    close(fd_in);
    if (fd_out != -1) {
        close(fd_out);
    }
    wait(0);
    exit(0);
}

int main(int argc, char *argv[]) {
    int p[2];
    pipe(p);

    create_new_proccess(p, 0);
    close(p[0]);

    for (int i = 2; i <= 35; i++) {
        write(p[1], &i, 4);
    }

    close(p[1]);
    wait(0);
    exit(0);
}

// p is the pipe connecting this proccess and the new proccess, fd_to_close is a fd that the new proccess will immidiately close if
// it's not 0, used to close a fd (of a pipe) that this proccess uses but the new one doens't need
void create_new_proccess(int p[2], int fd_to_close) {
    int pid = fork();
    if (pid) { // parent
        return;
    }
    else { // child
        close(p[1]);
        if (fd_to_close) {
            close(fd_to_close);
        }
        run_proccess(p[0]);
    }
}