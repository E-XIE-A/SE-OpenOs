/* The devices behind the pointer. Only app_pointer.c and its tests need to know them. */
#ifndef SE_OPENOS_APP_POINTER_H
#define SE_OPENOS_APP_POINTER_H
#include "app.h"
#include "virtio.h"

#define APP_POINTERS 4
#define APP_POINTER_EVENTS VIRTQ_MAX        /* all that QEMU offers: what does not fit while the PC is busy is lost */
struct app_pointer_input { uint16_t type, code; uint32_t value; };
struct app_pointer_device {
    bool on;
    struct virtio_dev device;
    struct virtq queue;
    struct app_pointer_input *events;       /* one page shared with the device */
    uint8_t buffer_of[VIRTQ_MAX];           /* request id to buffer */
    int32_t max[2];                         /* largest place of a tablet */
};
bool app_pointer_drain(struct app_pointer_device *d, struct app_pointer_state *s, bool *any);
#endif
