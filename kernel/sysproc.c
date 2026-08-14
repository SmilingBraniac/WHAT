#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "fcntl.h"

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

uint64 helper_filewrite_offset(struct file *f, uint64 addr, int n, int offset) {
  int r, ret = 0;
  
  int max = ((MAXOPBLOCKS-1-1-2) / 2) * BSIZE;
  int i = 0;
  while(i < n){
    int n1 = n - i;
    if(n1 > max)
      n1 = max;

    begin_op();
    ilock(f->ip);
    if ((r = writei(f->ip, 1, addr + i, offset, n1)) > 0)
      offset += r;
    iunlock(f->ip);
    end_op();

    if(r != n1){
      // error from writei
      break;
    }
    i += r;
  }
  ret = (i == n ? n : -1);
  return ret;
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

  if (!myproc()->ofile[fd]->writable && (prot & PROT_WRITE) && (flags == MAP_SHARED)) { // cant write to a non writable if mapped shared
    release(&myproc()->lock);
    return -1;
  }

  prot <<= 1; // because we take PROT_READ but we will need PTE_R

  int i = 0;
  uint64 first_taken_addr = MAXVA - 3 * PGSIZE; // a bit less for trampoline etc
  for (; i < 16; ++i)
    if (myproc()->VMAs[i].in_use && myproc()->VMAs[i].curr_start < first_taken_addr)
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
  acquiresleep(&myproc()->ofile[fd]->ip->lock);
  myproc()->VMAs[i].curr_end = start + myproc()->ofile[fd]->ip->size;
  releasesleep(&myproc()->ofile[fd]->ip->lock);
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
  
  uint64 addr;
  int length;

  argaddr(0, &addr);
  argint(1, &length);

  acquire(&myproc()->lock);

  int i = 0;
  for (; i < 16; i++) {
    if (myproc()->VMAs[i].in_use && myproc()->VMAs[i].curr_start <= addr && addr + length <= myproc()->VMAs[i].end)
      break;
  }
  if (i == 16) { // no matching VMA found
    release(&myproc()->lock);
    return -1;
  }

  if (addr == myproc()->VMAs[i].curr_start) // if deleting a prefix
     myproc()->VMAs[i].curr_start = addr + length;
  if (addr + length == myproc()->VMAs[i].end) // if deleting a suffix
    myproc()->VMAs[i].end = addr;

  if (myproc()->VMAs[i].curr_end > myproc()->VMAs[i].end) // adjusting the curr_end if needed
    myproc()->VMAs[i].curr_end = myproc()->VMAs[i].end;

  if (myproc()->VMAs[i].curr_start == myproc()->VMAs[i].end) { // now the VMA is empty
    myproc()->VMAs[i].in_use = 0; // free it
    fileclose(myproc()->VMAs[i].open_file); // decrease ref_cnt and maybe close
  }

  // unmap and free the underlying memory
  for (int num_pages = 0; num_pages < length / PGSIZE; num_pages++) {
    pte_t *pte = walk(myproc()->pagetable, addr + num_pages * PGSIZE, 0); // 0 for not allocating
    if (*pte & PTE_V) { // this page is mapped
      if (myproc()->VMAs[i].flags == MAP_SHARED) { // we need to write back to the file
        int n = PGSIZE;
        if ((addr + num_pages * PGSIZE) + n > myproc()->VMAs[i].curr_end) {
          n = myproc()->VMAs[i].curr_end - (addr + num_pages * PGSIZE);
        }
        int offset = (addr + num_pages * PGSIZE) - myproc()->VMAs[i].start;
        struct file *f = myproc()->VMAs[i].open_file;
        release(&myproc()->lock);
        if (helper_filewrite_offset(f, (addr + num_pages * PGSIZE), n, offset) < n) { // couldn't write everything
          return -1;
        }
        acquire(&myproc()->lock);
      }

      uvmunmap(myproc()->pagetable, (addr + num_pages * PGSIZE), 1, 1); // 1 for freeing the memory
    }
  }
  
  release(&myproc()->lock);
  return 0;
}
