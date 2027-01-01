#include "kernel.h"
#include "include/music_player.h"

int vfs_open(const char* path, int flags);
int vfs_read(int fd, char* buf, int count);
int vfs_write(int fd, const char* buf, int count);
int vfs_close(int fd);
void sb16_set_sample_rate(uint32_t rate);
void sb16_set_stream_rate(uint32_t rate);
int sb16_async_start(const uint8_t* samples, uint32_t length,
                     uint32_t sample_rate, uint32_t position,
                     int volume_percent);
void sb16_async_pause(void);
void sb16_async_resume(void);
void sb16_async_stop(void);
int sb16_async_seek(uint32_t position, int resume);
void sb16_async_set_volume(int volume_percent);
uint32_t sb16_async_get_position(void);
int sb16_async_is_active(void);
int sb16_async_has_failed(void);

enum {
    PLAY_WAV_OK = 0,
    PLAY_WAV_FILE_ERROR = -1,
    PLAY_WAV_FORMAT_ERROR = -2,
    PLAY_WAV_DEVICE_ERROR = -3,
    PLAY_WAV_STREAM_ERROR = -4
};

static int read_exact(int fd, void* buffer, uint32_t length) {
    char* out = (char*)buffer;
    uint32_t total = 0;
    while (total < length) {
        int n = vfs_read(fd, out + total, (int)(length - total));
        if (n <= 0) return 0;
        total += (uint32_t)n;
    }
    return 1;
}

static int skip_bytes(int fd, uint32_t length) {
    char scratch[128];
    while (length > 0) {
        uint32_t chunk = length > sizeof(scratch)
            ? sizeof(scratch) : length;
        if (!read_exact(fd, scratch, chunk)) return 0;
        length -= chunk;
    }
    return 1;
}

static uint16_t read_le16(const uint8_t* bytes) {
    return (uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8);
}

static uint32_t read_le32(const uint8_t* bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

typedef struct {
    uint32_t sample_rate;
    uint32_t byte_rate;
    uint32_t data_size;
} WavInfo;

static int read_wav_header(int fd, WavInfo* info) {
    char riff_header[12];
    if (!read_exact(fd, riff_header, sizeof(riff_header)) ||
        riff_header[0] != 'R' || riff_header[1] != 'I' ||
        riff_header[2] != 'F' || riff_header[3] != 'F' ||
        riff_header[8] != 'W' || riff_header[9] != 'A' ||
        riff_header[10] != 'V' || riff_header[11] != 'E') {
        return PLAY_WAV_FORMAT_ERROR;
    }

    uint32_t sample_rate = 0;
    uint32_t byte_rate = 0;
    uint16_t audio_format = 0;
    uint16_t channels = 0;
    uint16_t block_align = 0;
    uint16_t bits_per_sample = 0;
    uint32_t data_size = 0;
    int have_format = 0;
    int have_data = 0;

    while (!have_data) {
        uint8_t chunk_header[8];
        if (!read_exact(fd, chunk_header, sizeof(chunk_header)))
            return PLAY_WAV_FORMAT_ERROR;

        uint32_t chunk_size = read_le32(chunk_header + 4);
        uint32_t padded_size = chunk_size + (chunk_size & 1u);
        if (padded_size < chunk_size) return PLAY_WAV_FORMAT_ERROR;

        if (chunk_header[0] == 'f' && chunk_header[1] == 'm' &&
            chunk_header[2] == 't' && chunk_header[3] == ' ') {
            uint8_t format[16];
            if (chunk_size < sizeof(format) ||
                !read_exact(fd, format, sizeof(format))) {
                return PLAY_WAV_FORMAT_ERROR;
            }
            audio_format = read_le16(format);
            channels = read_le16(format + 2);
            sample_rate = read_le32(format + 4);
            byte_rate = read_le32(format + 8);
            block_align = read_le16(format + 12);
            bits_per_sample = read_le16(format + 14);
            have_format = 1;
            if (!skip_bytes(fd,
                            padded_size - (uint32_t)sizeof(format))) {
                return PLAY_WAV_FORMAT_ERROR;
            }
        } else if (chunk_header[0] == 'd' && chunk_header[1] == 'a' &&
                   chunk_header[2] == 't' && chunk_header[3] == 'a') {
            if (!have_format || chunk_size == 0)
                return PLAY_WAV_FORMAT_ERROR;
            data_size = chunk_size;
            have_data = 1;
        } else if (!skip_bytes(fd, padded_size)) {
            return PLAY_WAV_FORMAT_ERROR;
        }
    }

    if (audio_format != 1 || channels != 1 || bits_per_sample != 16 ||
        sample_rate == 0 || block_align != 2 || byte_rate == 0 ||
        data_size % block_align != 0) {
        return PLAY_WAV_FORMAT_ERROR;
    }

    info->sample_rate = sample_rate;
    info->byte_rate = byte_rate;
    info->data_size = data_size;
    return PLAY_WAV_OK;
}

int play_wav_file_resolved(const char* resolved_path) {
    static char chunk_buf[32768];
    int file_fd = vfs_open(resolved_path, FS_O_READ);
    if (file_fd < 0) return PLAY_WAV_FILE_ERROR;

    WavInfo wav;
    int result = read_wav_header(file_fd, &wav);
    if (result != PLAY_WAV_OK) goto cleanup;

    int audio_fd = vfs_open("/dev/sound", 0);
    if (audio_fd < 0) {
        result = PLAY_WAV_DEVICE_ERROR;
        goto cleanup;
    }
    sb16_set_sample_rate(wav.sample_rate);
    sb16_set_stream_rate(wav.byte_rate);
    result = PLAY_WAV_STREAM_ERROR;

    uint32_t remaining = wav.data_size;
    while (remaining > 0) {
        int chunk = remaining > sizeof(chunk_buf)
            ? (int)sizeof(chunk_buf) : (int)remaining;
        if (!read_exact(file_fd, chunk_buf, (uint32_t)chunk) ||
            vfs_write(audio_fd, chunk_buf, chunk) != chunk) {
            vfs_close(audio_fd);
            goto cleanup;
        }
        remaining -= (uint32_t)chunk;
    }

    result = PLAY_WAV_OK;
    if (vfs_close(audio_fd) != 0) result = PLAY_WAV_STREAM_ERROR;

cleanup:
    if (vfs_close(file_fd) != 0 && result == PLAY_WAV_OK) {
        result = PLAY_WAV_STREAM_ERROR;
    }
    return result;
}

#define MUSIC_PLAYER_MAX_PCM_BYTES (8u * 1024u * 1024u)

static uint8_t* music_pcm_data;
static unsigned int music_pcm_order;
static uint32_t music_pcm_size;
static uint32_t music_sample_rate;
static uint32_t music_byte_rate;
static uint32_t music_position;
static int music_audio_fd = -1;
static int music_volume = 75;
static int music_error;
static MusicPlayerState music_state = MUSIC_PLAYER_STOPPED;

static void music_player_release_pcm(void) {
    if (music_pcm_data) {
        free_pages(music_pcm_data, music_pcm_order);
        music_pcm_data = 0;
    }
    music_pcm_order = 0;
    music_pcm_size = 0;
    music_sample_rate = 0;
    music_byte_rate = 0;
    music_position = 0;
}

void music_player_close(void) {
    if (music_audio_fd >= 0) {
        sb16_async_stop();
        vfs_close(music_audio_fd);
        music_audio_fd = -1;
    }
    music_player_release_pcm();
    music_state = MUSIC_PLAYER_STOPPED;
    music_error = 0;
}

static int music_player_read_wav(int fd, uint32_t* sample_rate_out,
                                 uint32_t* byte_rate_out,
                                 uint32_t* data_size_out) {
    WavInfo wav;
    if (read_wav_header(fd, &wav) != PLAY_WAV_OK)
        return MUSIC_PLAYER_FORMAT_ERROR;
    if (wav.sample_rate < 4000 || wav.sample_rate > 48000 ||
        wav.byte_rate != wav.sample_rate * 2u) {
        return MUSIC_PLAYER_FORMAT_ERROR;
    }
    if (wav.data_size > MUSIC_PLAYER_MAX_PCM_BYTES) {
        return MUSIC_PLAYER_MEMORY_ERROR;
    }

    *sample_rate_out = wav.sample_rate;
    *byte_rate_out = wav.byte_rate;
    *data_size_out = wav.data_size;
    return MUSIC_PLAYER_OK;
}

int music_player_open(const char* path) {
    music_player_close();
    if (!path) {
        music_error = MUSIC_PLAYER_FILE_ERROR;
        music_state = MUSIC_PLAYER_ERROR;
        return music_error;
    }

    int file_fd = vfs_open(path, FS_O_READ);
    if (file_fd < 0) {
        music_error = MUSIC_PLAYER_FILE_ERROR;
        music_state = MUSIC_PLAYER_ERROR;
        return music_error;
    }

    uint32_t sample_rate = 0;
    uint32_t byte_rate = 0;
    uint32_t data_size = 0;
    int result = music_player_read_wav(
        file_fd, &sample_rate, &byte_rate, &data_size);
    if (result != MUSIC_PLAYER_OK) {
        vfs_close(file_fd);
        music_error = result;
        music_state = MUSIC_PLAYER_ERROR;
        return result;
    }

    uint32_t page_count = (data_size + 4095u) / 4096u;
    uint32_t block_pages = 1;
    music_pcm_order = 0;
    while (block_pages < page_count) {
        block_pages <<= 1;
        music_pcm_order++;
    }
    music_pcm_data = (uint8_t*)alloc_pages(music_pcm_order);
    if (!music_pcm_data) {
        vfs_close(file_fd);
        music_pcm_order = 0;
        music_error = MUSIC_PLAYER_MEMORY_ERROR;
        music_state = MUSIC_PLAYER_ERROR;
        return music_error;
    }

    uint32_t offset = 0;
    while (offset < data_size) {
        uint32_t chunk = data_size - offset;
        if (chunk > 4096u) chunk = 4096u;
        if (!read_exact(file_fd, music_pcm_data + offset, chunk)) {
            result = MUSIC_PLAYER_FILE_ERROR;
            goto music_open_failed;
        }
        offset += chunk;
    }
    if (vfs_close(file_fd) != 0) {
        result = MUSIC_PLAYER_FILE_ERROR;
        goto music_open_failed_no_file;
    }

    music_pcm_size = data_size;
    music_sample_rate = sample_rate;
    music_byte_rate = byte_rate;
    music_position = 0;
    music_audio_fd = vfs_open("/dev/sound", 0);
    if (music_audio_fd < 0) {
        result = MUSIC_PLAYER_DEVICE_ERROR;
        goto music_open_failed_no_file;
    }
    if (sb16_async_start(
            music_pcm_data, music_pcm_size, music_sample_rate, 0,
            music_volume) != 0) {
        vfs_close(music_audio_fd);
        music_audio_fd = -1;
        result = MUSIC_PLAYER_DEVICE_ERROR;
        goto music_open_failed_no_file;
    }

    music_state = MUSIC_PLAYER_PLAYING;
    music_error = 0;
    return MUSIC_PLAYER_OK;

music_open_failed:
    vfs_close(file_fd);
music_open_failed_no_file:
    music_player_release_pcm();
    music_state = MUSIC_PLAYER_ERROR;
    music_error = result;
    return result;
}

void music_player_play(void) {
    if (!music_pcm_data || music_audio_fd < 0) return;
    if (music_state == MUSIC_PLAYER_PLAYING) return;
    if (music_state == MUSIC_PLAYER_PAUSED) {
        sb16_async_resume();
        music_state = MUSIC_PLAYER_PLAYING;
        return;
    }

    if (music_position >= music_pcm_size) music_position = 0;
    if (sb16_async_start(
            music_pcm_data, music_pcm_size, music_sample_rate,
            music_position, music_volume) != 0) {
        music_state = MUSIC_PLAYER_ERROR;
        music_error = MUSIC_PLAYER_DEVICE_ERROR;
        return;
    }
    music_state = MUSIC_PLAYER_PLAYING;
    music_error = 0;
}

void music_player_pause(void) {
    if (music_state != MUSIC_PLAYER_PLAYING) return;
    sb16_async_pause();
    music_player_update();
    if (music_state == MUSIC_PLAYER_PLAYING)
        music_state = MUSIC_PLAYER_PAUSED;
}

void music_player_stop(void) {
    if (music_audio_fd >= 0) sb16_async_stop();
    music_position = 0;
    if (music_pcm_data) music_state = MUSIC_PLAYER_STOPPED;
}

void music_player_seek(uint32_t position_bytes) {
    if (!music_pcm_data) return;
    if (position_bytes > music_pcm_size) position_bytes = music_pcm_size;
    position_bytes &= ~1u;
    int resume = music_state == MUSIC_PLAYER_PLAYING;
    int stay_paused = music_state == MUSIC_PLAYER_PAUSED;

    if (resume || stay_paused) {
        if (sb16_async_seek(position_bytes, resume) != 0) {
            music_state = MUSIC_PLAYER_ERROR;
            music_error = MUSIC_PLAYER_DEVICE_ERROR;
            return;
        }
    } else if (music_audio_fd >= 0) {
        sb16_async_stop();
    }
    music_position = position_bytes;
    if (position_bytes == music_pcm_size) {
        music_state = MUSIC_PLAYER_FINISHED;
    } else if (resume) {
        music_state = MUSIC_PLAYER_PLAYING;
    } else if (stay_paused) {
        music_state = MUSIC_PLAYER_PAUSED;
    } else {
        music_state = MUSIC_PLAYER_STOPPED;
    }
}

void music_player_set_volume(int volume_percent) {
    if (volume_percent < 0) volume_percent = 0;
    if (volume_percent > 100) volume_percent = 100;
    music_volume = volume_percent;
    sb16_async_set_volume(volume_percent);
}

void music_player_update(void) {
    if (music_state != MUSIC_PLAYER_PLAYING) return;
    music_position = sb16_async_get_position();
    if (sb16_async_has_failed()) {
        music_state = MUSIC_PLAYER_ERROR;
        music_error = MUSIC_PLAYER_DEVICE_ERROR;
    } else if (!sb16_async_is_active()) {
        music_position = music_pcm_size;
        music_state = MUSIC_PLAYER_FINISHED;
    }
}

void music_player_get_status(MusicPlayerStatus* status) {
    if (!status) return;
    music_player_update();
    status->state = music_state;
    status->position_bytes = music_position;
    status->total_bytes = music_pcm_size;
    status->byte_rate = music_byte_rate;
    status->volume_percent = music_volume;
    status->error_code = music_error;
}
