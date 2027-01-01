#include "kernel.h"

#define SB_DSP_RESET  0x226
#define SB_DSP_READ   0x22A
#define SB_DSP_WRITE  0x22C
#define SB_DSP_STATUS 0x22C

static __attribute__((section(".dma"), aligned(131072))) uint8_t dma_buffer[16384];
static uint8_t ring_buffer[65536];
static volatile uint32_t ring_head = 0;
static volatile uint32_t ring_tail = 0;
static int initial_skip_count = 0;
static int playback_active = 0;
static int current_buffer_half = 0;
static uint32_t current_sample_rate = 8000;
static uint32_t current_byte_rate = 8000;
static volatile uint32_t dma_irq_count = 0;
static const uint8_t* async_samples;
static uint32_t async_total_bytes;
static uint32_t async_sample_rate;
static uint32_t async_chunk_bytes;
static volatile uint32_t async_position_bytes;
static volatile int async_active;
static volatile int async_paused;
static volatile int async_chunk_active;
static volatile int async_failed;
static volatile int async_ignore_next_irq;
static volatile int async_volume_percent = 100;

void sb16_async_stop(void);

static int sb16_write_dsp(uint8_t val) {
    for (uint32_t i = 0; i < 1000000; i++) {
        if (!(inb(SB_DSP_STATUS) & 0x80)) {
            outb(SB_DSP_WRITE, val);
            return 0;
        }
    }

    return -1;
}

static void isa_dma_setup_channel5(uint32_t buffer_phys, uint32_t length) {
    uint32_t words = length / 2;
    uint32_t count = words - 1;
    outb(0xD4, 0x04 | 1);
    outb(0xD8, 0x00);
    outb(0xD6, 0x49); // Memory-to-device, single transfer on DMA channel 5.
    outb(0xC4, (buffer_phys >> 1) & 0xFF);
    outb(0xC4, ((buffer_phys >> 1) >> 8) & 0xFF);
    outb(0x8B, (buffer_phys >> 16) & 0xFF);
    outb(0xC6, count & 0xFF);
    outb(0xC6, (count >> 8) & 0xFF);
    outb(0xD4, 0x00 | 1);
}

static uint32_t sb16_irq_save(void) {
    uint32_t flags;
    asm volatile("pushfl; popl %0; cli" : "=r"(flags) : : "memory");
    return flags;
}

static void sb16_irq_restore(uint32_t flags) {
    if (flags & (1u << 9)) asm volatile("sti" : : : "memory");
}

static int sb16_async_start_chunk(void) {
    if (!async_active || async_position_bytes >= async_total_bytes) return 0;
    uint32_t length = async_total_bytes - async_position_bytes;
    if (length > 8192u) length = 8192u;
    length &= ~1u;
    if (length < 2u) return -1;

    for (uint32_t i = 0; i < length; i += 2) {
        uint16_t raw = (uint16_t)async_samples[async_position_bytes + i] |
                       ((uint16_t)async_samples[async_position_bytes + i + 1]
                        << 8);
        int32_t sample = (int16_t)raw;
        sample = sample * async_volume_percent / 100;
        uint16_t output = (uint16_t)(int16_t)sample;
        dma_buffer[i] = (uint8_t)(output & 0xFF);
        dma_buffer[i + 1] = (uint8_t)(output >> 8);
    }

    inb(0x22F);
    isa_dma_setup_channel5((uint32_t)dma_buffer, length);
    async_chunk_bytes = length;
    async_chunk_active = 1;
    if (sb16_write_dsp(0xB0) != 0 ||
        sb16_write_dsp(0x10) != 0 ||
        sb16_write_dsp((uint8_t)((length / 2u - 1u) & 0xFF)) != 0 ||
        sb16_write_dsp((uint8_t)((length / 2u - 1u) >> 8)) != 0) {
        async_chunk_active = 0;
        return -1;
    }
    return 0;
}

static int sb16_open(const char* path, int flags) {
    (void)path;
    (void)flags;
    outb(SB_DSP_RESET, 1);
    for (volatile int i = 0; i < 2000; i++);
    outb(SB_DSP_RESET, 0);
    volatile int timeout = 10000;
    while ((inb(0x22E) & 0x80) == 0 && timeout > 0) {
        timeout--;
    }
    if (inb(SB_DSP_READ) != 0xAA) return -1;
    if (sb16_write_dsp(0xD1) != 0) return -1;
    initial_skip_count = 0;
    ring_head = 0;
    ring_tail = 0;
    playback_active = 0;
    current_buffer_half = 0;
    current_sample_rate = 8000;
    current_byte_rate = 8000;
    async_samples = 0;
    async_total_bytes = 0;
    async_sample_rate = 0;
    async_chunk_bytes = 0;
    async_position_bytes = 0;
    async_active = 0;
    async_paused = 0;
    async_chunk_active = 0;
    async_failed = 0;
    async_ignore_next_irq = 0;
    
    inb(0x22F); // Flush any stale hardware bits
    return 0;
}

static uint32_t sb16_ring_available(void) {
    uint32_t available = (ring_head >= ring_tail) ? (ring_head - ring_tail) : (65536 - ring_tail + ring_head);
    return available;
}
static int sb16_wait_for_irq(uint32_t previous_count) {
    unsigned int start_ticks = (unsigned int)ticks;

    while (dma_irq_count == previous_count) {
        if ((unsigned int)ticks - start_ticks >= 36u) {
            return -1;
        }

        asm volatile("pause");
    }

    return 0;
}
static int sb16_pump_hardware(void) {
    uint32_t available = sb16_ring_available();
    if (available < 8192) return 0;
    int target_offset = (current_buffer_half == 0) ? 0 : 8192;
    for (int i = 0; i < 8192; i++) {
        dma_buffer[target_offset + i] = ring_buffer[ring_tail];
        ring_tail = (ring_tail + 1) % 65536;
    }
    inb(0x22F);

    uint32_t active_phys_addr = (uint32_t)dma_buffer + target_offset;
    isa_dma_setup_channel5(active_phys_addr, 8192);
    
    if (sb16_write_dsp(0x41) != 0) return -1;
    if (sb16_write_dsp((current_sample_rate >> 8) & 0xFF) != 0) return -1;
    if (sb16_write_dsp(current_sample_rate & 0xFF) != 0) return -1;
    uint32_t irq_start = dma_irq_count;
    if (sb16_write_dsp(0xB0) != 0) return -1;
    if (sb16_write_dsp(0x10) != 0) return -1;
    if (sb16_write_dsp(0xFF) != 0) return -1;
    if (sb16_write_dsp(0x0F) != 0) return -1;
    if (sb16_wait_for_irq(irq_start) != 0) return -1;

    current_buffer_half = (current_buffer_half == 0) ? 1 : 0;
    return 1;
}


static int sb16_write(int backend_fd, const char* buf, int size) {
    (void)backend_fd;
    if (size <= 0) return size;
    int start_offset = 0;
    if (initial_skip_count > 0) {
        if (size >= initial_skip_count) {
            start_offset = initial_skip_count;
            initial_skip_count = 0;
        } else {
            initial_skip_count -= size;
            return size;
        }
    }
    int incoming_bytes = size - start_offset;
    const char* src_ptr = buf + start_offset;
    for (int i = 0; i < incoming_bytes; i++) {
        uint32_t next_head = (ring_head + 1) % 65536;
        while (next_head == ring_tail) {
            sb16_pump_hardware();
        }
        ring_buffer[ring_head] = (uint8_t)src_ptr[i];
        ring_head = next_head;
    }
    uint32_t loaded = sb16_ring_available();
    if (!playback_active && loaded >= 8192) {
        playback_active = 1;
    }
    while (playback_active && sb16_ring_available() >= 8192) {
        if (sb16_pump_hardware() < 0) {
            return -1;
        }
    }
    return size;
}

void sb16_set_sample_rate(uint32_t rate) {
    if (rate > 0) current_sample_rate = rate;
}

void sb16_set_stream_rate(uint32_t rate) {
    if (rate > 0) current_byte_rate = rate;
}
void sb16_irq_handler(void) {
    inb(0x22F);
    dma_irq_count++;
    if (async_ignore_next_irq) {
        async_ignore_next_irq = 0;
    } else if (async_active && async_chunk_active) {
        async_position_bytes += async_chunk_bytes;
        async_chunk_active = 0;
        if (async_position_bytes >= async_total_bytes) {
            async_position_bytes = async_total_bytes;
            outb(0xD4, 0x05);
            async_active = 0;
            async_paused = 0;
        } else if (!async_paused && sb16_async_start_chunk() != 0) {
            outb(0xD4, 0x05);
            async_failed = 1;
            async_active = 0;
        }
    }
    outb(PIC_EOI, PIC1_COMMAND);
}

int sb16_async_start(const uint8_t* samples, uint32_t length,
                     uint32_t sample_rate, uint32_t position,
                     int volume_percent) {
    if (!samples || length < 2u || (length & 1u) != 0 ||
        sample_rate < 4000u || sample_rate > 48000u) {
        return -1;
    }
    if (position > length) position = length;
    position &= ~1u;
    sb16_async_stop();

    uint32_t flags = sb16_irq_save();
    async_samples = samples;
    async_total_bytes = length;
    async_sample_rate = sample_rate;
    async_position_bytes = position;
    async_volume_percent = volume_percent < 0 ? 0 :
                           (volume_percent > 100 ? 100 : volume_percent);
    async_failed = 0;
    async_paused = 0;
    async_chunk_active = 0;
    async_active = position < length;

    int result = 0;
    if (async_active &&
        (sb16_write_dsp(0x41) != 0 ||
         sb16_write_dsp((uint8_t)((async_sample_rate >> 8) & 0xFF)) != 0 ||
         sb16_write_dsp((uint8_t)(async_sample_rate & 0xFF)) != 0 ||
         sb16_async_start_chunk() != 0)) {
        async_failed = 1;
        async_active = 0;
        result = -1;
    }
    sb16_irq_restore(flags);
    return result;
}

void sb16_async_pause(void) {
    uint32_t flags = sb16_irq_save();
    if (async_active && !async_paused) {
        sb16_write_dsp(0xD5);
        async_paused = 1;
    }
    sb16_irq_restore(flags);
}

void sb16_async_resume(void) {
    uint32_t flags = sb16_irq_save();
    if (async_active && async_paused) {
        async_paused = 0;
        if (async_chunk_active) {
            if (sb16_write_dsp(0xD6) != 0) {
                outb(0xD4, 0x05);
                async_failed = 1;
                async_active = 0;
            }
        } else if (sb16_async_start_chunk() != 0) {
            outb(0xD4, 0x05);
            async_failed = 1;
            async_active = 0;
        }
    }
    sb16_irq_restore(flags);
}

void sb16_async_stop(void) {
    uint32_t flags = sb16_irq_save();
    if (async_active || async_chunk_active) sb16_write_dsp(0xD5);
    outb(0xD4, 0x05);
    inb(0x22F);
    async_active = 0;
    async_paused = 0;
    async_chunk_active = 0;
    async_failed = 0;
    async_samples = 0;
    async_total_bytes = 0;
    async_chunk_bytes = 0;
    async_position_bytes = 0;
    sb16_irq_restore(flags);
}

int sb16_async_seek(uint32_t position, int resume) {
    if (!async_samples || !async_total_bytes) return -1;
    if (position > async_total_bytes) position = async_total_bytes;
    position &= ~1u;

    uint32_t flags = sb16_irq_save();
    if (async_active && !async_paused) sb16_write_dsp(0xD5);
    outb(0xD4, 0x05);
    inb(0x22F);
    outb(PIC1_COMMAND, 0x0A);
    if (inb(PIC1_COMMAND) & (1u << 5))
        async_ignore_next_irq = 1;
    outb(PIC1_COMMAND, 0x0B);
    async_chunk_active = 0;
    async_position_bytes = position;
    async_failed = 0;
    async_active = position < async_total_bytes;
    async_paused = !resume && async_active;

    int result = 0;
    if (async_active && resume && sb16_async_start_chunk() != 0) {
        outb(0xD4, 0x05);
        async_failed = 1;
        async_active = 0;
        result = -1;
    }
    sb16_irq_restore(flags);
    return result;
}

void sb16_async_set_volume(int volume_percent) {
    if (volume_percent < 0) volume_percent = 0;
    if (volume_percent > 100) volume_percent = 100;
    async_volume_percent = volume_percent;
}

uint32_t sb16_async_get_position(void) {
    return async_position_bytes;
}

int sb16_async_is_active(void) {
    return async_active;
}

int sb16_async_has_failed(void) {
    return async_failed;
}

static int sb16_close(int backend_fd) {
    (void)backend_fd;
    sb16_async_stop();
    if (sb16_ring_available() > 0) {
        playback_active = 1;
        while (sb16_ring_available() > 0) {
            uint32_t available = sb16_ring_available();
            if (available >= 8192) {
                sb16_pump_hardware();
                continue;
            }
            uint32_t padding = 8192 - available;
            for (uint32_t i = 0; i < padding; i++) {
                uint32_t next_head = (ring_head + 1) % 65536;
                while (next_head == ring_tail) {
                    sb16_pump_hardware();
                }
                ring_buffer[ring_head] = 0;
                ring_head = next_head;
            }
            sb16_pump_hardware();
        }
    }
    char debug[64] = "SB16 IRQ count: ";
    char count[16];
    int_to_str((int)dma_irq_count, count);
    str_concat(debug, count);
    log_write(LOG_LEVEL_INFO, debug);
    playback_active = 0;
    ring_head = 0;
    ring_tail = 0;
    current_buffer_half = 0;
    return 0;
}

static VFS_Operations sb16_vfs_ops = {
    .open = sb16_open,
    .close = sb16_close,
    .read = (void*)0,
    .write = sb16_write
};

void sb16_init() {
}

int vfs_mount_audio_device() {
    return vfs_mount("/dev/sound", &sb16_vfs_ops);
}
