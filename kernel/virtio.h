/* Virtio devices over MMIO (modern, version 2), as found on QEMU "virt".
 * A device is hostile: nothing it reports is used before virtq_poll has checked it. */
#ifndef SE_OPENOS_VIRTIO_H
#define SE_OPENOS_VIRTIO_H
#include "kernel.h"

#define VIRTIO_ID_NET   1u
#define VIRTIO_ID_BLOCK 2u
#define VIRTIO_ID_GPU   16u
#define VIRTIO_ID_INPUT 18u
#define VIRTIO_CONFIG   0x100u
#define VIRTQ_MAX       64u

struct virtio_dev { uint64_t regs; int slot; };     /* regs: kernel address */
struct virtq_seg { const void *addr; uint32_t len; bool device_writes; };   /* addr: kernel linear address */
struct virtq {
    uint64_t regs, page;                    /* page: kernel address of the shared rings */
    uint32_t index;
    uint16_t num, avail, seen;
    uint8_t chain[VIRTQ_MAX];               /* our own record: descriptors in a request, at its first one */
    uint8_t next[VIRTQ_MAX];
    bool busy[VIRTQ_MAX];
    uint32_t room[VIRTQ_MAX];               /* most bytes the device may report for a request */
};
enum virtq_result { VIRTQ_BROKEN = -1, VIRTQ_EMPTY = 0, VIRTQ_DONE = 1 };

/* Normal order: find, start, queue_init for each queue, ready. All need thread context. */
bool virtio_find(uint32_t device_id, int nth, struct virtio_dev *out);
bool virtio_start(struct virtio_dev *d, uint64_t want, uint64_t *got);  /* resets; got = accepted features */
bool virtio_queue_init(struct virtio_dev *d, uint32_t index, uint16_t num, struct virtq *q);
void virtio_ready(struct virtio_dev *d);
void virtio_reset(struct virtio_dev *d);    /* the device stops using memory */

void virtq_setup(struct virtq *q, uint64_t page, uint16_t num);         /* rings only, no device */
int virtq_add(struct virtq *q, const struct virtq_seg *seg, int count); /* request id, or -1 when full */
void virtq_notify(struct virtq *q);
/* DONE: request id has finished and its descriptors are free again; len is never more than the
 * device was allowed to write. BROKEN: the device broke the rules; reset it. */
enum virtq_result virtq_poll(struct virtq *q, uint32_t *id, uint32_t *len);
/* Interrupts are off unless asked for. After switching them on, poll once more. */
void virtq_interrupts(struct virtq *q, bool on);
bool virtq_waiting(struct virtq *q);         /* would virtq_poll find something? */
uint32_t virtio_irq(const struct virtio_dev *d);            /* number for irq_attach */
void virtio_quiet(struct virtio_dev *d);    /* the interrupt has been noticed */
#endif
