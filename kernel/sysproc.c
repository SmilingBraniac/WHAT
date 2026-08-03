#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"

uint64
sys_exit(void)
{
  int n;
  argint(0, &n);
  exit(n);
  return 0;  // not reached
}

uint64
sys_getpid(void)
{
  return myproc()->pid;
}

uint64
sys_fork(void)
{
  return fork();
}

uint64
sys_wait(void)
{
  uint64 p;
  argaddr(0, &p);
  return wait(p);
}

uint64
sys_sbrk(void)
{
  uint64 addr;
  int n;

  argint(0, &n);
  addr = myproc()->sz;
  if(growproc(n) < 0)
    return -1;
  return addr;
}

uint64
sys_sleep(void)
{
  int n;
  uint ticks0;

  argint(0, &n);
  if(n < 0)
    n = 0;
  acquire(&tickslock);
  ticks0 = ticks;
  while(ticks - ticks0 < n){
    if(killed(myproc())){
      release(&tickslock);
      return -1;
    }
    sleep(&ticks, &tickslock);
  }
  release(&tickslock);
  return 0;
}

uint64
sys_kill(void)
{
  int pid;

  argint(0, &pid);
  return kill(pid);
}

// return how many clock tick interrupts have occurred
// since start.
uint64
sys_uptime(void)
{
  uint xticks;

  acquire(&tickslock);
  xticks = ticks;
  release(&tickslock);
  return xticks;
}

// void *mmap(void *addr, int length, int prot, int flags, int fd, int offset);
uint64
sys_mmap(void)
{
  uint64 addr;
  int length;
  int prot;
  int flags;
  int fd;
  int offset;

  argaddr(0, &addr);
  argint(1, &length);
  argint(2, &prot);
  argint(3, &flags);
  argint(4, &fd);
  argint(5, &offset);
  
  acquire(&myproc()->lock);

  int i = 0;
  uint64 first_taken_addr = MAXVA - 3 * PGSIZE; // a bit less for trampoline etc
  for (; i < 16; ++i)
    if (myproc()->VMAs[i].curr_start < first_taken_addr)
      first_taken_addr = myproc()->VMAs[i].curr_start;
  i = 0;
  while (i < 16 && myproc()->VMAs[i].in_use)
    i++;
  if (i == 16) { // no place left in the VMA struct
    release(&myproc()->lock);
    return -1;
  }
  uint64 start = PGROUNDDOWN(first_taken_addr - length - PGSIZE);

  if (start <= myproc()->sz) { // no space is virtual memory
    release(&myproc()->lock);
    return -1;
  }

  myproc()->VMAs[i].start = start;
  myproc()->VMAs[i].curr_start = start;
  myproc()->VMAs[i].end = start + length;
  myproc()->VMAs[i].curr_end = start + length;
  myproc()->VMAs[i].open_file = myproc()->ofile[fd];
  myproc()->VMAs[i].prot = prot;
  myproc()->VMAs[i].flags = flags;
  myproc()->VMAs[i].in_use = 1;

  filedup(myproc()->ofile[fd]); // adding a reference so it doesnt close while still in use

  release(&myproc()->lock);
  return start;
}

uint64
sys_munmap(void)
{
  return -1;
}
