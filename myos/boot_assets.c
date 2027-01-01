#include "kernel.h"
#include "filesystem_new.h"
#include <stdint.h>

#define MB2_BOOTLOADER_MAGIC 0x36D76289u
#define MB2_TAG_END 0u
#define MB2_TAG_MODULE 3u
#define BOOT_AUDIO_PREFIX "smiggles-audio:"
#define BOOT_AUDIO_MAX_SIZE \
    ((12u + FS_BLOCK_SIZE / sizeof(uint32_t)) * FS_BLOCK_SIZE)

extern int newfs_rmdir(const char* path);

typedef struct __attribute__((packed)) {
    uint32_t total_size;
    uint32_t reserved;
} MultibootInfo;

typedef struct __attribute__((packed)) {
    uint32_t type;
    uint32_t size;
} MultibootTag;

typedef struct __attribute__((packed)) {
    uint32_t type;
    uint32_t size;
    uint32_t start;
    uint32_t end;
    char command_line[1];
} MultibootModule;

static const char* boot_png_name(const MultibootModule* module,
                                 uint32_t tag_size) {
    static const char prefix[] = "smiggles-image:";
    uint32_t prefix_length = sizeof(prefix) - 1u;
    if (tag_size < 16u) return 0;

    uint32_t command_capacity = tag_size - 16u;
    if (command_capacity <= prefix_length) return 0;
    for (uint32_t i = 0; i < prefix_length; i++) {
        if (module->command_line[i] != prefix[i]) return 0;
    }

    const char* name = module->command_line + prefix_length;
    uint32_t name_capacity = command_capacity - prefix_length;
    uint32_t name_length = 0;
    while (name_length < name_capacity && name[name_length]) {
        char c = name[name_length];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
            return 0;
        name_length++;
    }
    if (name_length == 0 || name_length == name_capacity ||
        name_length <= 4 ||
        name[name_length - 4] != '.' || name[name_length - 3] != 'p' ||
        name[name_length - 2] != 'n' || name[name_length - 1] != 'g')
        return 0;
    return name;
}

static int boot_install_png(const MultibootModule* module,
                            const char* name) {
    char path[256] = "/Pictures/";
    int path_length = 10;
    int name_length = 0;
    while (name[name_length] && path_length < (int)sizeof(path) - 1) {
        path[path_length++] = name[name_length++];
    }
    if (name[name_length]) return 0;
    path[path_length] = '\0';

    FInode inode;
    int stat_result = vfs_stat(path, &inode);
    uint32_t module_size = module->end - module->start;
    if (stat_result == 0) {
        if (inode.mode & INODE_MODE_DIR) return 0;
        if (inode.size == module_size) return 1;
    }
    if (module_size > 0x7FFFFFFFu) return 0;

    int fd = vfs_open(path, FS_O_WRITE | FS_O_CREATE | FS_O_TRUNC);
    if (fd < 0) return 0;

    const char* contents = (const char*)(uintptr_t)module->start;
    int success = vfs_write(fd, contents, (int)module_size) ==
                  (int)module_size;
    if (vfs_close(fd) != 0) success = 0;
    return success;
}

static const char* boot_audio_name(const MultibootModule* module,
                                   uint32_t tag_size) {
    static const char prefix[] = BOOT_AUDIO_PREFIX;
    uint32_t prefix_length = sizeof(prefix) - 1u;
    if (tag_size < 16u) return 0;

    uint32_t command_capacity = tag_size - 16u;
    if (command_capacity <= prefix_length) return 0;
    for (uint32_t i = 0; i < prefix_length; i++) {
        if (module->command_line[i] != prefix[i]) return 0;
    }

    const char* name = module->command_line + prefix_length;
    uint32_t name_capacity = command_capacity - prefix_length;
    uint32_t name_length = 0;
    while (name_length < name_capacity && name[name_length]) {
        char c = name[name_length];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
            return 0;
        name_length++;
    }
    if (name_length == 0 || name_length == name_capacity ||
        name_length <= 4 ||
        name[name_length - 4] != '.' || name[name_length - 3] != 'w' ||
        name[name_length - 2] != 'a' || name[name_length - 1] != 'v')
        return 0;
    return name;
}

static int boot_install_audio(const MultibootModule* module,
                              const char* name) {
    char path[256] = "/";
    int path_length = 1;
    int name_length = 0;
    while (name[name_length] && path_length < (int)sizeof(path) - 1) {
        path[path_length++] = name[name_length++];
    }
    if (name[name_length]) return 0;

    uint32_t module_size = module->end - module->start;
    if (module_size == 0 || module_size > BOOT_AUDIO_MAX_SIZE ||
        module_size > 0x7FFFFFFFu) return 0;

    FInode inode;
    int stat_result = vfs_stat(path, &inode);
    if (stat_result == 0) {
        if (inode.mode & INODE_MODE_DIR) return 0;
        if (inode.size == module_size) return 1;
    }

    int fd = vfs_open(path, FS_O_WRITE | FS_O_CREATE | FS_O_TRUNC);
    if (fd < 0) return 0;

    const char* contents = (const char*)(uintptr_t)module->start;
    int success = vfs_write(fd, contents, (int)module_size) ==
                  (int)module_size;
    if (vfs_close(fd) != 0) success = 0;
    return success;
}

int install_boot_pngs(unsigned int mb_magic, unsigned int mb_info_addr) {
    if (mb_magic != MB2_BOOTLOADER_MAGIC || mb_info_addr == 0) return 1;

    const MultibootInfo* info =
        (const MultibootInfo*)(uintptr_t)mb_info_addr;
    if (info->total_size < 16u) return 0;

    const uint8_t* cursor = (const uint8_t*)info + 8;
    const uint8_t* end = (const uint8_t*)info + info->total_size;
    unsigned int found_images = 0;

    while (cursor + sizeof(MultibootTag) <= end) {
        const MultibootTag* tag = (const MultibootTag*)cursor;
        if (tag->size < sizeof(MultibootTag) ||
            cursor + tag->size > end) return 0;
        if (tag->type == MB2_TAG_END) break;
        if (tag->type == MB2_TAG_MODULE &&
            tag->size >= sizeof(MultibootModule)) {
            const MultibootModule* module =
                (const MultibootModule*)tag;
            const char* name = boot_png_name(module, tag->size);
            if (name) {
                if (module->end <= module->start) return 0;
                found_images++;
            }
        }
        uint32_t aligned_size = (tag->size + 7u) & ~7u;
        if (aligned_size > (uint32_t)(end - cursor)) return 0;
        cursor += aligned_size;
    }

    if (found_images == 0) return 1;

    FInode pictures_inode;
    if (vfs_stat("/Pictures", &pictures_inode) < 0) {
        if (vfs_mkdir("/Pictures") < 0) return 0;
    } else if ((pictures_inode.mode & INODE_MODE_DIR) == 0) {
        return 0;
    }

    cursor = (const uint8_t*)info + 8;
    while (cursor + sizeof(MultibootTag) <= end) {
        const MultibootTag* tag = (const MultibootTag*)cursor;
        if (tag->type == MB2_TAG_END) break;
        if (tag->type == MB2_TAG_MODULE &&
            tag->size >= sizeof(MultibootModule)) {
            const MultibootModule* module =
                (const MultibootModule*)tag;
            const char* name = boot_png_name(module, tag->size);
            if (name && !boot_install_png(module, name)) return 0;
        }
        cursor += (tag->size + 7u) & ~7u;
    }

    FInode old_tools;
    if (vfs_stat("/tools", &old_tools) == 0 &&
        (old_tools.mode & INODE_MODE_DIR)) {
        vfs_unlink("/tools/test.png");
        vfs_unlink("/tools/test2.png");
        newfs_rmdir("/tools");
    }
    return disk_fs_flush() == 0;
}

int install_boot_audio(unsigned int mb_magic, unsigned int mb_info_addr) {
    if (mb_magic != MB2_BOOTLOADER_MAGIC || mb_info_addr == 0) return 1;

    const MultibootInfo* info =
        (const MultibootInfo*)(uintptr_t)mb_info_addr;
    if (info->total_size < 16u) return 0;

    const uint8_t* cursor = (const uint8_t*)info + 8;
    const uint8_t* end = (const uint8_t*)info + info->total_size;
    unsigned int found_audio = 0;

    while (cursor + sizeof(MultibootTag) <= end) {
        const MultibootTag* tag = (const MultibootTag*)cursor;
        if (tag->size < sizeof(MultibootTag) ||
            cursor + tag->size > end) return 0;
        if (tag->type == MB2_TAG_END) break;
        if (tag->type == MB2_TAG_MODULE &&
            tag->size >= sizeof(MultibootModule)) {
            const MultibootModule* module =
                (const MultibootModule*)tag;
            if (boot_audio_name(module, tag->size)) {
                if (module->end <= module->start) return 0;
                found_audio++;
            }
        }
        uint32_t aligned_size = (tag->size + 7u) & ~7u;
        if (aligned_size > (uint32_t)(end - cursor)) return 0;
        cursor += aligned_size;
    }

    if (found_audio == 0) return 1;

    cursor = (const uint8_t*)info + 8;
    while (cursor + sizeof(MultibootTag) <= end) {
        const MultibootTag* tag = (const MultibootTag*)cursor;
        if (tag->type == MB2_TAG_END) break;
        if (tag->type == MB2_TAG_MODULE &&
            tag->size >= sizeof(MultibootModule)) {
            const MultibootModule* module =
                (const MultibootModule*)tag;
            const char* name = boot_audio_name(module, tag->size);
            if (name && !boot_install_audio(module, name)) return 0;
        }
        cursor += (tag->size + 7u) & ~7u;
    }

    return disk_fs_flush() == 0;
}
