#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"

struct spinlock tickslock;
uint ticks;

extern char trampoline[], uservec[], userret[];

// in kernelvec.S, calls kerneltrap().
void kernelvec();

extern int devintr();

void
trapinit(void)
{
  initlock(&tickslock, "time");
}

// set up to take exceptions and traps while in the kernel.
void
trapinithart(void)
{
  w_stvec((uint64)kernelvec);
}

//
// handle an interrupt, exception, or system call from user space.
// called from trampoline.S
//
void
usertrap(void)
{
  int which_dev = 0;

  if((r_sstatus() & SSTATUS_SPP) != 0)
    panic("usertrap: not from user mode");

  // send interrupts and exceptions to kerneltrap(),
  // since we're now in the kernel.
  w_stvec((uint64)kernelvec);

  struct proc *p = myproc();
  
  // save user program counter.
  p->trapframe->epc = r_sepc();
  
  if(r_scause() == 8){
    // system call

    if(killed(p))
      exit(-1);

    // sepc points to the ecall instruction,
    // but we want to return to the next instruction.
    p->trapframe->epc += 4;

    // an interrupt will change sepc, scause, and sstatus,
    // so enable only now that we're done with those registers.
    intr_on();

    syscall();
  } else if((which_dev = devintr()) != 0){
    // ok
  } else {
    // a page fault of a store type or a load type, perhaps writing to or reading from a VMA page
    if (r_scause() == 15 || r_scause() == 13) {
      uint64 va = r_stval(); // the faulting va
      if (va >= MAXVA) {
        goto err;
      }
      acquire(&p->lock);
      int i = 0;
      for (; i < 16; i++) {
        if (p->VMAs[i].in_use && p->VMAs[i].curr_start <= va && va <= p->VMAs[i].curr_end)
          break;
      }
      if (i == 16) { // no match found
        release(&p->lock);
        goto err;
      }
      // now i is the index of the relevant VMA of our proc and we can use p->VMAs[i]
      // to finish

      char *mem = kalloc(); // a page of physical memory
      if (!mem) { // kalloc() failed
        release(&p->lock);
        goto err;
      }
      memset(mem, 0, PGSIZE); // fill it with zeroes in case we dont read the whol thing

      //// read the file at the relevant offset into physical memory

      uint64 off = va - p->VMAs[i].start; // not curr_start but the real start to calculate correct offset
      uint64 n = PGSIZE;
      if (va + n > p->VMAs[i].curr_end) {
        n = p->VMAs[i].curr_end - va;/////////////////
      }

      ilock(p->VMAs[i].open_file->ip);

      if (readi(p->VMAs[i].open_file->ip, 0, (uint64)mem, off, n) < n) {
        iunlock(p->VMAs[i].open_file->ip);
        kfree(mem);
        release(&p->lock);
        goto err;
      }

      iunlock(p->VMAs[i].open_file->ip);
          
      //// map the pt at va to point to the physical memory we just mapped
      if(mappages(p->pagetable, va, n, (uint64)mem, p->VMAs[i].prot | PTE_V | PTE_U) != 0){
        kfree(mem); // couldn't map for some reason
        release(&p->lock);
        goto err;
      }

// //////////////
//       pte_t *pte = walk(p->pagetable, va, 0); // the faulting pte
// //////////////

//       if (*pte & PTE_RSW1) { // if it is a COW page
//         int ref_cnt = get_ref((void *)PTE2PA(*pte));
//         if (ref_cnt == 1) { // we are the last reference to it, we can change it to a W file
//           *pte ^= PTE_RSW1; // remove the COW bit
//           *pte ^= PTE_W; // add the W bit
//           sfence_vma();
//           usertrapret(); // return
//         }
//         // else, we are not the only reference to the page, must copy it
//         dec_ref((void *)PTE2PA(*pte)); // we aren't using the page anymore
//         uint flags = PTE_FLAGS(*pte);
//         flags ^= PTE_RSW1; // remove the COW bit
//         flags ^= PTE_W; // add the W bit
//         char *mem;
//         if((mem = kalloc()) == 0)
//           goto err; // no memory to allocate
//         memmove(mem, (char*)PTE2PA(*pte), PGSIZE); // copy the page to mem
//         // uvmunmap(p->pagetable, PGROUNDDOWN(va), 1, 0); // unmap before remap
//         *pte = PA2PTE(mem) | flags;
        // if(mappages(p->pagetable, va, PGSIZE, (uint64)mem, flags) != 0){
        //   kfree(mem); // couldn't map for some reason
        //   goto err;
        // }
        release(&p->lock);
        sfence_vma();
        usertrapret(); // return
      }
      //else continue, its an error
  err:
    printf("usertrap(): unexpected scause %p pid=%d\n", r_scause(), p->pid);
    printf("            sepc=%p stval=%p\n", r_sepc(), r_stval());
    setkilled(p);
  }

  if(killed(p))
    exit(-1);

  // give up the CPU if this is a timer interrupt.
  if(which_dev == 2)
    yield();

  usertrapret();
}

//
// return to user space
//
void
usertrapret(void)
{
  struct proc *p = myproc();

  // we're about to switch the destination of traps from
  // kerneltrap() to usertrap(), so turn off interrupts until
  // we're back in user space, where usertrap() is correct.
  intr_off();

  // send syscalls, interrupts, and exceptions to uservec in trampoline.S
  uint64 trampoline_uservec = TRAMPOLINE + (uservec - trampoline);
  w_stvec(trampoline_uservec);

  // set up trapframe values that uservec will need when
  // the process next traps into the kernel.
  p->trapframe->kernel_satp = r_satp();         // kernel page table
  p->trapframe->kernel_sp = p->kstack + PGSIZE; // process's kernel stack
  p->trapframe->kernel_trap = (uint64)usertrap;
  p->trapframe->kernel_hartid = r_tp();         // hartid for cpuid()

  // set up the registers that trampoline.S's sret will use
  // to get to user space.
  
  // set S Previous Privilege mode to User.
  unsigned long x = r_sstatus();
  x &= ~SSTATUS_SPP; // clear SPP to 0 for user mode
  x |= SSTATUS_SPIE; // enable interrupts in user mode
  w_sstatus(x);

  // set S Exception Program Counter to the saved user pc.
  w_sepc(p->trapframe->epc);

  // tell trampoline.S the user page table to switch to.
  uint64 satp = MAKE_SATP(p->pagetable);

  // jump to userret in trampoline.S at the top of memory, which 
  // switches to the user page table, restores user registers,
  // and switches to user mode with sret.
  uint64 trampoline_userret = TRAMPOLINE + (userret - trampoline);
  ((void (*)(uint64))trampoline_userret)(satp);
}

// interrupts and exceptions from kernel code go here via kernelvec,
// on whatever the current kernel stack is.
void 
kerneltrap()
{
  int which_dev = 0;
  uint64 sepc = r_sepc();
  uint64 sstatus = r_sstatus();
  uint64 scause = r_scause();
  
  if((sstatus & SSTATUS_SPP) == 0)
    panic("kerneltrap: not from supervisor mode");
  if(intr_get() != 0)
    panic("kerneltrap: interrupts enabled");

  if((which_dev = devintr()) == 0){
    printf("scause %p\n", scause);
    printf("sepc=%p stval=%p\n", r_sepc(), r_stval());
    panic("kerneltrap");
  }

  // give up the CPU if this is a timer interrupt.
  if(which_dev == 2 && myproc() != 0 && myproc()->state == RUNNING)
    yield();

  // the yield() may have caused some traps to occur,
  // so restore trap registers for use by kernelvec.S's sepc instruction.
  w_sepc(sepc);
  w_sstatus(sstatus);
}

void
clockintr()
{
  acquire(&tickslock);
  ticks++;
  wakeup(&ticks);
  release(&tickslock);
}

// check if it's an external interrupt or software interrupt,
// and handle it.
// returns 2 if timer interrupt,
// 1 if other device,
// 0 if not recognized.
int
devintr()
{
  uint64 scause = r_scause();

  if((scause & 0x8000000000000000L) &&
     (scause & 0xff) == 9){
    // this is a supervisor external interrupt, via PLIC.

    // irq indicates which device interrupted.
    int irq = plic_claim();

    if(irq == UART0_IRQ){
      uartintr();
    } else if(irq == VIRTIO0_IRQ){
      virtio_disk_intr();
    } else if(irq){
      printf("unexpected interrupt irq=%d\n", irq);
    }

    // the PLIC allows each device to raise at most one
    // interrupt at a time; tell the PLIC the device is
    // now allowed to interrupt again.
    if(irq)
      plic_complete(irq);

    return 1;
  } else if(scause == 0x8000000000000001L){
    // software interrupt from a machine-mode timer interrupt,
    // forwarded by timervec in kernelvec.S.

    if(cpuid() == 0){
      clockintr();
    }
    
    // acknowledge the software interrupt by clearing
    // the SSIP bit in sip.
    w_sip(r_sip() & ~2);

    return 2;
  } else {
    return 0;
  }
}

