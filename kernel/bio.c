// Buffer cache.
//
// The buffer cache is a linked list of buf structures holding
// cached copies of disk block contents.  Caching disk blocks
// in memory reduces the number of disk reads and also provides
// a synchronization point for disk blocks used by multiple processes.
//
// Interface:
// * To get a buffer for a particular disk block, call bread.
// * After changing buffer data, call bwrite to write it to disk.
// * When done with the buffer, call brelse.
// * Do not use the buffer after calling brelse.
// * Only one process at a time can use a buffer,
//     so do not keep them longer than necessary.


#include "types.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "riscv.h"
#include "defs.h"
#include "fs.h"
#include "buf.h"

#define NBBUCKET 13

struct {
  struct spinlock lock;
  struct buf buf[NBUF];

  // Linked list of all buffers, through prev/next.
  // Sorted by how recently the buffer was used.
  // head.next is most recent, head.prev is least.
  struct buf head;
} bcache[NBBUCKET];

// a simple hash function to calculate the bucket to store each block
int bhash(uint dev, uint blockno) {
  return (dev + blockno) % NBBUCKET;
}

void
binit(void)
{
  struct buf *b;
  for (int i = 0; i < NBBUCKET; i++) {
    initlock(&bcache[i].lock, "bcache");

    // Create linked list of buffers
    bcache[i].head.prev = &bcache[i].head;
    bcache[i].head.next = &bcache[i].head;
    for(b = bcache[i].buf; b < bcache[i].buf+NBUF; b++){
      b->next = bcache[i].head.next;
      b->prev = &bcache[i].head;
      initsleeplock(&b->lock, "buffer");
      bcache[i].head.next->prev = b;
      bcache[i].head.next = b;
    }
  }
}

// Look through buffer cache for block on device dev.
// If not found, allocate a buffer.
// In either case, return locked buffer.
static struct buf*
bget(uint dev, uint blockno)
{
  struct buf *b;

  int bucket = bhash(dev, blockno);

  acquire(&bcache[bucket].lock);

  // Is the block already cached?
  for(b = bcache[bucket].head.next; b != &bcache[bucket].head; b = b->next){
    if(b->dev == dev && b->blockno == blockno){
      b->refcnt++;
      release(&bcache[bucket].lock);
      acquiresleep(&b->lock);
      return b;
    }
  }
  
  release(&bcache[bucket].lock);

  // Not cached.
  // Recycle the least recently used (LRU) unused buffer.
  for (int i = 0; i < NBBUCKET; i++) {
    acquire(&bcache[i].lock);
    for(b = bcache[i].head.prev; b != &bcache[i].head; b = b->prev){
      if (b->refcnt) continue; // skip pinned or used blocks
      b->dev = dev;
      b->blockno = blockno;
      b->valid = 0;
      b->refcnt = 1;
      acquiresleep(&b->lock); // should be immidiate because refcnt is 0 
      if (i == bucket) { // already the correct bucket
        release(&bcache[i].lock);
        return b;
      }
      else if (i < bucket) { // obtained lock is in the correct order
        acquire(&bcache[bucket].lock);
      }
      else { // obtained lock is in the wrong order
        release(&bcache[i].lock);
        acquire(&bcache[bucket].lock);
        acquire(&bcache[i].lock);
      }
      // now that  have both locks we can perform the replace
      // remove b from ith bucket
      b->prev->next = b->next;
      b->next->prev = b->prev;
      // move b to bucket
      b->next = bcache[bucket].head.next;
      b->prev = &bcache[bucket].head;
      bcache[bucket].head.next->prev = b;
      bcache[bucket].head.next = b;
      // release the locks in the reseverse order
      if (i < bucket) {
        release(&bcache[bucket].lock);
        release(&bcache[i].lock);
      }
      else {
        release(&bcache[i].lock);
        release(&bcache[bucket].lock);
      }
      return b;
    }
    release(&bcache[i].lock);
  }
  panic("bget: no buffers");
}

// Return a locked buf with the contents of the indicated block.
struct buf*
bread(uint dev, uint blockno)
{
  struct buf *b;

  b = bget(dev, blockno);
  if(!b->valid) {
    virtio_disk_rw(b, 0);
    b->valid = 1;
  }
  return b;
}

// Write b's contents to disk.  Must be locked.
void
bwrite(struct buf *b)
{
  if(!holdingsleep(&b->lock))
    panic("bwrite");
  virtio_disk_rw(b, 1);
}

// Release a locked buffer.
// Move to the head of the most-recently-used list.
void
brelse(struct buf *b)
{
  if(!holdingsleep(&b->lock))
    panic("brelse");

  releasesleep(&b->lock);

  // i was told not to implement LRU, so this whole part is useless

  // acquire(&bcache.lock);
  b->refcnt--;
  // if (b->refcnt == 0) {
  //   // no one is waiting for it.
  //   b->next->prev = b->prev;
  //   b->prev->next = b->next;
  //   b->next = bcache.head.next;
  //   b->prev = &bcache.head;
  //   bcache.head.next->prev = b;
  //   bcache.head.next = b;
  // }
  
  // release(&bcache.lock);
}

void
bpin(struct buf *b) {
  int bucket = bhash(b->dev, b->blockno);
  acquire(&bcache[bucket].lock);
  b->refcnt++;
  release(&bcache[bucket].lock);
}

void
bunpin(struct buf *b) {
  int bucket = bhash(b->dev, b->blockno);
  acquire(&bcache[bucket].lock);
  b->refcnt--;
  release(&bcache[bucket].lock);
}


