#include "kernel.h"
#include <stdint.h>

#define VIRTIO_RNG_QUEUE_SIZE 8
#define VIRTIO_RNG_BUFFER_SIZE 4096

#define VIRTIO_REG_DEVICE_FEATURES 0x00
#define VIRTIO_REG_GUEST_FEATURES  0x04
#define VIRTIO_REG_QUEUE_PFN       0x08
#define VIRTIO_REG_QUEUE_SIZE      0x0C
#define VIRTIO_REG_QUEUE_SELECT    0x0E
#define VIRTIO_REG_QUEUE_NOTIFY    0x10
#define VIRTIO_REG_STATUS          0x12

#define VIRTIO_STATUS_ACKNOWLEDGE  1
#define VIRTIO_STATUS_DRIVER       2
#define VIRTIO_STATUS_DRIVER_OK    4
#define VIRTIO_STATUS_FEATURES_OK  8
#define VIRTIO_STATUS_FAILED      128

#define VIRTQ_DESC_F_WRITE 2

typedef struct __attribute__((packed)) {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
} VirtioRngDescriptor;

static uint16_t rng_io_base;
static uint8_t* rng_queue;
static uint8_t* rng_buffer;
static uint16_t rng_avail_idx;
static int rng_ready;

static void rng_zero_memory(void* ptr, uint32_t size) {
    uint8_t* p = (uint8_t*)ptr;
    for (uint32_t i = 0; i < size; i++) p[i] = 0;
}

static int rng_fail(void) {
    if (rng_io_base) {
        outb(rng_io_base + VIRTIO_REG_STATUS, 0);
    }

    if (rng_buffer) {
        free_pages(rng_buffer, 0);
        rng_buffer = 0;
    }

    if (rng_queue) {
        free_pages(rng_queue, 1);
        rng_queue = 0;
    }

    rng_io_base = 0;
    rng_ready = 0;
    return -1;
}

int virtio_rng_init(void) {
    if (rng_ready) return 0;

    PciVirtioRngInfo info;

    rng_io_base = 0;
    rng_queue = 0;
    rng_buffer = 0;
    rng_avail_idx = 0;

    if (!pci_find_virtio_rng(&info) || !info.found) return -1;
    if (!info.io_base || info.io_base > 0xFFE0u) return -1;

    if (!pci_enable_device_io_busmaster(
            info.bus, info.slot, info.function)) {
        return -1;
    }

    rng_io_base = (uint16_t)info.io_base;

    outb(rng_io_base + VIRTIO_REG_STATUS, 0);
    outb(rng_io_base + VIRTIO_REG_STATUS, VIRTIO_STATUS_ACKNOWLEDGE);
    outb(rng_io_base + VIRTIO_REG_STATUS,
         VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER);

    /* This driver requires no optional VirtIO features. */
    (void)inl(rng_io_base + VIRTIO_REG_DEVICE_FEATURES);
    outl(rng_io_base + VIRTIO_REG_GUEST_FEATURES, 0);

    outb(rng_io_base + VIRTIO_REG_STATUS,
         VIRTIO_STATUS_ACKNOWLEDGE |
         VIRTIO_STATUS_DRIVER |
         VIRTIO_STATUS_FEATURES_OK);

    if (!(inb(rng_io_base + VIRTIO_REG_STATUS) &
          VIRTIO_STATUS_FEATURES_OK)) {
        return rng_fail();
    }

    outw(rng_io_base + VIRTIO_REG_QUEUE_SELECT, 0);

    uint16_t queue_size = inw(rng_io_base + VIRTIO_REG_QUEUE_SIZE);
    if (queue_size != VIRTIO_RNG_QUEUE_SIZE) {
        return rng_fail();
    }

    rng_queue = (uint8_t*)alloc_pages(1);
    if (!rng_queue) return rng_fail();

    rng_buffer = (uint8_t*)alloc_page();
    if (!rng_buffer) return rng_fail();

    /* Two contiguous pages: descriptor/available ring, then used ring. */
    rng_zero_memory(rng_queue, 8192);
    rng_zero_memory(rng_buffer, VIRTIO_RNG_BUFFER_SIZE);

    uint32_t queue_phys = (uint32_t)(uintptr_t)rng_queue;
    uint32_t buffer_phys = (uint32_t)(uintptr_t)rng_buffer;

    if ((queue_phys & 0xFFFu) != 0 || (buffer_phys & 0xFFFu) != 0) {
        return rng_fail();
    }

    /* Descriptor zero points to a writable 4 KiB buffer. */
    VirtioRngDescriptor* desc = (VirtioRngDescriptor*)rng_queue;
    desc[0].addr = (uint64_t)buffer_phys;
    desc[0].len = VIRTIO_RNG_BUFFER_SIZE;
    desc[0].flags = VIRTQ_DESC_F_WRITE;
    desc[0].next = 0;

    /* Available ring begins immediately after the descriptor table. */
    volatile uint16_t* avail_flags =
        (volatile uint16_t*)(rng_queue + 128);
    volatile uint16_t* avail_idx =
        (volatile uint16_t*)(rng_queue + 130);
    volatile uint16_t* avail_ring =
        (volatile uint16_t*)(rng_queue + 132);

    *avail_flags = 0;
    *avail_idx = 0;
    avail_ring[0] = 0;

    /* For an eight-entry queue, the used ring begins at page two. */
    uint8_t* used = rng_queue + 4096;
    volatile uint16_t* used_flags = (volatile uint16_t*)used;
    volatile uint16_t* used_idx = (volatile uint16_t*)(used + 2);

    *used_flags = 0;
    *used_idx = 0;

    outl(rng_io_base + VIRTIO_REG_QUEUE_PFN, queue_phys >> 12);

    outb(rng_io_base + VIRTIO_REG_STATUS,
         VIRTIO_STATUS_ACKNOWLEDGE |
         VIRTIO_STATUS_DRIVER |
         VIRTIO_STATUS_FEATURES_OK |
         VIRTIO_STATUS_DRIVER_OK);

    rng_ready = 1;
    return 0;
}

int virtio_rng_is_ready(void) {
    return rng_ready;
}

int virtio_rng_read(uint8_t* output, uint32_t length) {
    if (!rng_ready) return -1;
    if (length == 0) return 0;
    if (!output) return -1;

    uint32_t total = 0;

    while (total < length) {
        uint32_t requested = length - total;
        if (requested > VIRTIO_RNG_BUFFER_SIZE) {
            requested = VIRTIO_RNG_BUFFER_SIZE;
        }

        rng_zero_memory(rng_buffer, VIRTIO_RNG_BUFFER_SIZE);

        VirtioRngDescriptor* desc = (VirtioRngDescriptor*)rng_queue;
        desc[0].len = requested;

        volatile uint16_t* avail_idx =
            (volatile uint16_t*)(rng_queue + 130);
        volatile uint16_t* avail_ring =
            (volatile uint16_t*)(rng_queue + 132);

        uint8_t* used = rng_queue + 4096;
        volatile uint16_t* used_idx =
            (volatile uint16_t*)(used + 2);

        uint16_t old_used = *used_idx;

        avail_ring[rng_avail_idx % VIRTIO_RNG_QUEUE_SIZE] = 0;
        rng_avail_idx++;

        __asm__ volatile("" ::: "memory");
        *avail_idx = rng_avail_idx;
        __asm__ volatile("" ::: "memory");

        outw(rng_io_base + VIRTIO_REG_QUEUE_NOTIFY, 0);

        uint32_t start_ticks = (uint32_t)ticks;
        uint32_t loops = 0;

        while (*used_idx == old_used) {
            __asm__ volatile("" ::: "memory");

            if ((uint32_t)ticks - start_ticks > 200u ||
                ++loops > 10000000u) {
                return rng_fail();
            }
        }

        __asm__ volatile("" ::: "memory");

        if ((uint16_t)(*used_idx - old_used) != 1u) {
            return rng_fail();
        }

        uint16_t used_slot =
            old_used % VIRTIO_RNG_QUEUE_SIZE;

        volatile uint8_t* used_element =
            used + 4 + ((uint32_t)used_slot * 8u);

        volatile uint32_t* used_element_id =
            (volatile uint32_t*)used_element;

        volatile uint32_t* used_element_len =
            (volatile uint32_t*)(used_element + 4);

        uint32_t completed_id = *used_element_id;
        uint32_t received = *used_element_len;

        if (completed_id != 0 ||
            received == 0 ||
            received > requested) {
            return rng_fail();
        }

        for (uint32_t i = 0; i < received; i++) {
            output[total + i] = rng_buffer[i];
        }

        total += received;
    }

    return (int)total;
}
