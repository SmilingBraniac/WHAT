// Physical memory allocator, for user processes,
// kernel stacks, page-table pages,
// and pipe buffers. Allocates whole 4096-byte pages.

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "riscv.h"
#include "defs.h"

void freerange(void *pa_start, void *pa_end);

extern char end[]; // first address after kernel.
                   // defined by kernel.ld.

struct run {
  struct run *next;
};

struct {
  struct spinlock lock;
  struct run *freelist;
} kmem[NCPU];

void
kinit()
{
  for (int i = 0; i < NCPU; i++) {
    // char *tmpname = "kmem ";
    // tmpname[4] = '0' + i;
    initlock(&kmem[i].lock, "kmem");
  }
  freerange(end, (void*)PHYSTOP);
}

void
freerange(void *pa_start, void *pa_end)
{
  char *p;
  p = (char*)PGROUNDUP((uint64)pa_start);
  for(; p + PGSIZE <= (char*)pa_end; p += PGSIZE)
    kfree(p);
}

// attempts to steal some memory from a different cpu, if successful returns the stolen page, else NULL
// interrrupts must be turned off when called, they will remain turned off, it is important not to hold any locks when
// calling in order to avoid deadlocks
struct run *attempt_steal(void) {
  // int mycpu = cpuid();
  struct run *r;
  for (int cpu = 0; cpu < NCPU; cpu++) { // iterate over all cpus
    // if (cpu == mycpu) // skip this cpu
    //   continue;
    acquire(&kmem[cpu].lock);
    r = kmem[cpu].freelist;
    if (r) { // if we found a page
      kmem[cpu].freelist = r->next;
    }
    release(&kmem[cpu].lock);
    if (r) // if we found a page
      return r;
  }
  return r;
}

// Free the page of physical memory pointed at by pa,
// which normally should have been returned by a
// call to kalloc().  (The exception is when
// initializing the allocator; see kinit above.)
void
kfree(void *pa)
{
  struct run *r;

  if(((uint64)pa % PGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("kfree");

  // Fill with junk to catch dangling refs.
  memset(pa, 1, PGSIZE);

  r = (struct run*)pa;

  push_off(); // turn off interrupts
  int mycpu = cpuid();
  acquire(&kmem[mycpu].lock);
  r->next = kmem[mycpu].freelist;
  kmem[mycpu].freelist = r;
  release(&kmem[mycpu].lock);
  pop_off(); // turn interrupts back on
}

// Allocate one 4096-byte page of physical memory.
// Returns a pointer that the kernel can use.
// Returns 0 if the memory cannot be allocated.
void *
kalloc(void)
{
  struct run *r;

  push_off(); // turn off interrupts
  int mycpu = cpuid();
  acquire(&kmem[mycpu].lock);
  r = kmem[mycpu].freelist;
  if(r) {
    kmem[mycpu].freelist = r->next;  
    release(&kmem[mycpu].lock);
  }
  else {
    release(&kmem[mycpu].lock);
    r = attempt_steal(); // try to steal from another cpu  
  }

  pop_off(); // turn interrupts back on

  if(r)
    memset((char*)r, 5, PGSIZE); // fill with junk
  return (void*)r;
}
