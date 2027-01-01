#ifndef MUSIC_PLAYER_H
#define MUSIC_PLAYER_H

#include <stdint.h>

typedef enum {
    MUSIC_PLAYER_STOPPED = 0,
    MUSIC_PLAYER_PLAYING,
    MUSIC_PLAYER_PAUSED,
    MUSIC_PLAYER_FINISHED,
    MUSIC_PLAYER_ERROR
} MusicPlayerState;

typedef struct {
    MusicPlayerState state;
    uint32_t position_bytes;
    uint32_t total_bytes;
    uint32_t byte_rate;
    int volume_percent;
    int error_code;
} MusicPlayerStatus;

enum {
    MUSIC_PLAYER_OK = 0,
    MUSIC_PLAYER_FILE_ERROR = -1,
    MUSIC_PLAYER_FORMAT_ERROR = -2,
    MUSIC_PLAYER_MEMORY_ERROR = -3,
    MUSIC_PLAYER_DEVICE_ERROR = -4,
    MUSIC_PLAYER_STREAM_ERROR = -5
};

int music_player_open(const char* path);
void music_player_close(void);
void music_player_play(void);
void music_player_pause(void);
void music_player_stop(void);
void music_player_seek(uint32_t position_bytes);
void music_player_set_volume(int volume_percent);
void music_player_update(void);
void music_player_get_status(MusicPlayerStatus* status);

#endif
