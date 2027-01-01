#include "kernel.h"
#include "include/display.h"
#include "include/png.h"
#include "include/music_player.h"
#include "filesystem_new.h"

#define GUI_GRAY 0xC0C0C0
#define GUI_DARK 0x808080
#define GUI_LIGHT 0xFFFFFF
#define GUI_BLACK 0x000000
#define GUI_DESKTOP 0x009D9D
#define GUI_BLUE 0x000080
#define GUI_MUSIC_ICON_DARK 0x4A4F55
#define GUI_MUSIC_ICON_LIGHT 0xE6E8EA
#define GUI_MUSIC_SEEK_FILL GUI_BLUE
#define GUI_MUSIC_VOLUME_WIDTH 60
#define GUI_MUSIC_BUTTON_WIDTH 40
#define GUI_MUSIC_BUTTON_HEIGHT 36
#define GUI_TOPBAR_HEIGHT 48
#define GUI_MAX_WINDOWS 8
#define GUI_TEXT_CAPACITY 2048
#define GUI_TERMINAL_INPUT_CAPACITY 2048
#define GUI_TERMINAL_OUTPUT_CAPACITY 8192
#define GUI_BROWSER_ENTRIES 128

#define GUI_BROWSER_ROW_HEIGHT 18
#define GUI_BROWSER_CONTENT_Y 70
#define GUI_BROWSER_BOTTOM_SPACE 142


typedef struct {
    int used;
    int type;
    int x;
    int y;
    int w;
    int h;
    int maximized;
    int restore_x;
    int restore_y;
    int restore_w;
    int restore_h;
    int z;
    char title[24];
    char browser_path[256];
    int browser_selected;
    int browser_scroll;
    char image_path[256];
    char image_status[80];
    char music_path[256];
    char music_status[80];
} GuiWindow;

typedef struct {
    char text[GUI_TEXT_CAPACITY];
    char filename[256];
    int length;
    int cursor;
    int modified;
} GuiDocument;
typedef struct {
    char input[GUI_TERMINAL_INPUT_CAPACITY];
    int input_length;
    char output[GUI_TERMINAL_OUTPUT_CAPACITY];
    int output_length;
} GuiTerminal;

static GuiDocument documents[GUI_MAX_WINDOWS];
static GuiTerminal terminals[GUI_MAX_WINDOWS];
static PngImage gui_images[GUI_MAX_WINDOWS];
static PngImage gui_desktop_wallpaper;
static char gui_browser_status[80];
static DirectoryEntry gui_browser_entries[GUI_BROWSER_ENTRIES];
static int gui_browser_entry_count = 0;
static char gui_browser_cached_path[256];

extern int fs_runtime_ensure_newfs(void);

static void gui_draw_desktop_wallpaper(uint32_t screen_width,
                                       uint32_t screen_height) {
    if (!gui_desktop_wallpaper.pixels ||
        gui_desktop_wallpaper.width == 0 ||
        gui_desktop_wallpaper.height == 0) {
        display_draw_rect(0u, 0u, screen_width, screen_height, GUI_DESKTOP);
        return;
    }

    for (uint32_t y = 0; y < screen_height; y++) {
        uint32_t source_y =
            (y * gui_desktop_wallpaper.height) / screen_height;
        for (uint32_t x = 0; x < screen_width; x++) {
            uint32_t source_x =
                (x * gui_desktop_wallpaper.width) / screen_width;
            display_draw_pixel(
                x, y,
                gui_desktop_wallpaper.pixels[
                    source_y * gui_desktop_wallpaper.width + source_x]);
        }
    }
}
static void gui_terminal_append(GuiTerminal* terminal, const char* text) {
    if (!text) return;

    while (*text) {
        if (terminal->output_length >= GUI_TERMINAL_OUTPUT_CAPACITY - 2) {
            int remove = 0;

            while (remove < terminal->output_length &&
                   terminal->output[remove] != '\n')
                remove++;

            if (remove < terminal->output_length) remove++;

            for (int i = remove; i < terminal->output_length; i++)
                terminal->output[i - remove] = terminal->output[i];

            terminal->output_length -= remove;
        }

        terminal->output[terminal->output_length++] = *text++;
    }

    terminal->output[terminal->output_length] = '\0';
}

static void gui_terminal_execute(GuiTerminal* terminal) {
    char command[GUI_TERMINAL_INPUT_CAPACITY];
    char captured[GUI_TERMINAL_OUTPUT_CAPACITY];

    int length = terminal->input_length;

    for (int i = 0; i < length; i++)
        command[i] = terminal->input[i];

    command[length] = '\0';

    terminal->input_length = 0;
    terminal->input[0] = '\0';

    gui_terminal_append(terminal, "smiggles@os:~$ ");
    gui_terminal_append(terminal, command);
    gui_terminal_append(terminal, "\n");

    if (command[0] == '\0') return;

    if (mini_strcmp(command, "clear") == 0 ||
        mini_strcmp(command, "cls") == 0) {
        terminal->output_length = 0;
        terminal->output[0] = '\0';
        return;
    }

    if (mini_strcmp(command, "gui") == 0 ||
        mini_strcmp(command, "edit") == 0 ||
        (command[0] == 'e' && command[1] == 'd' &&
         command[2] == 'i' && command[3] == 't' &&
         command[4] == ' ') || 
         mini_strcmp(command, "playgif") == 0 || 
         (command[0] == 'p' && command[1] == 'l' && command[2] == 'a' && 
          command[3] == 'y' && command[4] == 'g' && command[5] == 'i' && command[6] == 'f' && command[7] == ' ')) {
        gui_terminal_append(terminal,
            "This interactive command is not supported here yet.\n");
        return;
    }

    char video[80 * 25 * 2];
    int cursor = 0;

    for (int i = 0; i < 80 * 25; i++) {
        video[i * 2] = ' ';
        video[i * 2 + 1] = 0x07;
    }

    display_begin_terminal_output(captured, sizeof(captured));
    dispatch_command(command, video, &cursor);
    // invalidate file browser cache so that it'll update correctly
    if (mini_strcmp(command, "mkdir") == 0 ||
        (command[0] == 'm' && command[1] == 'k' &&
        command[2] == 'd' && command[3] == 'i' &&
        command[4] == 'r' && command[5] == ' ')) {
        gui_browser_cached_path[0] = '\0';
    }

    display_end_terminal_output();

    int captured_length = 0;
    while (captured[captured_length])
        captured_length++;
    gui_terminal_append(terminal, captured);

    if (captured_length > 0 &&
        captured[captured_length - 1] != '\n') {
        gui_terminal_append(terminal, "\n");
    }
}
static int gui_save_document(int index) {
    GuiDocument* doc = &documents[index];
    if (doc->filename[0] == '\0') return 0;
    int fd = vfs_open(doc->filename,FS_O_WRITE | FS_O_CREATE | FS_O_TRUNC);
    if (fd < 0) return 0;
    int result = 0;
    if (doc->length > 0)
        result = vfs_write(fd, doc->text, doc->length);
    vfs_close(fd);
    if (result != doc->length)
        return 0;
    doc->modified = 0;
    return 1;
}
static int gui_load_document(int index, const char* filename) {
    GuiDocument* doc = &documents[index];

    int fd = vfs_open(filename, FS_O_READ);
    if (fd < 0) return 0;

    int length = vfs_read(fd, doc->text, GUI_TEXT_CAPACITY - 1);
    vfs_close(fd);

    if (length < 0) return 0;

    doc->text[length] = '\0';
    doc->length = length;
    doc->cursor = 0;
    doc->modified = 0;

    int i = 0;
    while (filename[i] != '\0' && i < 63) {
        doc->filename[i] = filename[i];
        i++;
    }
    doc->filename[i] = '\0';

    return 1;
}

static int gui_browser_is_dot(const DirectoryEntry* entry) {
    return (entry->name_len == 1 && entry->name[0] == '.') ||
           (entry->name_len == 2 && entry->name[0] == '.' &&
            entry->name[1] == '.');
}

static int gui_browser_visible_entry(const DirectoryEntry* entries,
                                     int count, int visible_index) {
    for (int i = 0; i < count; i++) {
        if (entries[i].inode == 0 || gui_browser_is_dot(&entries[i])) continue;
        if (visible_index-- == 0) return i;
    }
    return -1;
}

static int gui_browser_visible_count(const DirectoryEntry* entries, int count) {
    int visible = 0;
    for (int i = 0; i < count; i++)
        if (entries[i].inode != 0 && !gui_browser_is_dot(&entries[i])) visible++;
    return visible;
}

static void gui_browser_reload(const char* path) {
    if (mini_strcmp(gui_browser_cached_path, path) == 0) return;
    gui_browser_cached_path[0] = '\0';
    gui_browser_entry_count = 0;
    if (!fs_runtime_ensure_newfs()) {
        str_copy(gui_browser_status, "Filesystem unavailable",
                 sizeof(gui_browser_status));
        return;
    }
    int count = vfs_readdir(path, gui_browser_entries, GUI_BROWSER_ENTRIES);
    if (count < 0) {
        str_copy(gui_browser_status, "Cannot read directory",
                 sizeof(gui_browser_status));
        return;
    }
    gui_browser_entry_count = count;
    str_copy(gui_browser_cached_path, path, sizeof(gui_browser_cached_path));
    gui_browser_status[0] = '\0';
}

static int gui_browser_join_path(char* out, const char* directory,
                                 const char* name) {
    int length = 0;
    while (directory[length] && length < 254) {
        out[length] = directory[length];
        length++;
    }
    if (length == 0 || out[length - 1] != '/') out[length++] = '/';
    for (int i = 0; name[i] && length < 255; i++)
        out[length++] = name[i];
    if (name[0] && length >= 255) return 0;
    out[length] = '\0';
    return 1;
}

static void gui_browser_parent(char* path) {
    int length = 0;
    while (path[length]) length++;
    if (length <= 1) return;
    if (path[length - 1] == '/') path[--length] = '\0';
    while (length > 1 && path[length - 1] != '/') length--;
    if (length > 1) length--;
    path[length] = '\0';
}

static int gui_rect_contains(int px, int py, int x, int y, int w, int h);
static int gui_browser_rows(int height);

static int gui_browser_row_at(int x, int y, int w, int h,
                              int scroll, int mouse_x, int mouse_y,
                              const DirectoryEntry* entries, int count) {
    int tree_w = (w - 18) / 3;
    int list_x = x + 9 + tree_w + 4;
    int list_y = y + GUI_BROWSER_CONTENT_Y + 18;
    int list_w = w - (list_x - x) - 9;
    int rows = gui_browser_rows(h);

    if (!gui_rect_contains(mouse_x, mouse_y, list_x, list_y,
                           list_w, rows * GUI_BROWSER_ROW_HEIGHT))
        return -1;

    int row = (mouse_y - list_y) / GUI_BROWSER_ROW_HEIGHT;

    return gui_browser_visible_entry(entries, count, scroll + row);
}

static int gui_browser_list_contains(int x, int y, int w, int h,
                                     int mouse_x, int mouse_y) {
    int tree_w = (w - 18) / 3;
    int list_x = x + 9 + tree_w + 4;
    int list_y = y + GUI_BROWSER_CONTENT_Y + 18;
    int list_w = w - (list_x - x) - 9;
    return gui_rect_contains(mouse_x, mouse_y, list_x, list_y, list_w,
                             gui_browser_rows(h) * GUI_BROWSER_ROW_HEIGHT);
}

static int gui_browser_is_text_file(const char* name) {
    int length = 0;
    while (name[length]) length++;
    return length >= 4 && name[length - 4] == '.' &&
           (name[length - 3] == 't' || name[length - 3] == 'T') &&
           (name[length - 2] == 'x' || name[length - 2] == 'X') &&
           (name[length - 1] == 't' || name[length - 1] == 'T');
}

static int gui_browser_is_png_file(const char* name) {
    int length = 0;
    while (name[length]) length++;
    return length >= 4 && name[length - 4] == '.' &&
           (name[length - 3] == 'p' || name[length - 3] == 'P') &&
           (name[length - 2] == 'n' || name[length - 2] == 'N') &&
           (name[length - 1] == 'g' || name[length - 1] == 'G');
}

static int gui_browser_is_wav_file(const char* name) {
    int length = 0;
    while (name[length]) length++;
    return length >= 4 && name[length - 4] == '.' &&
           (name[length - 3] == 'w' || name[length - 3] == 'W') &&
           (name[length - 2] == 'a' || name[length - 2] == 'A') &&
           (name[length - 1] == 'v' || name[length - 1] == 'V');
}

static int gui_open_document_window(GuiWindow* windows, int* active,
                                    int* next_z, int screen_width,
                                    int screen_height, const char* filename);
static int gui_open_image_window(GuiWindow* windows, int* active,
                                 int* next_z, const char* filename);
static int gui_create_music_window(GuiWindow* windows, int* active,
                                   int* next_z, int screen_width,
                                   int screen_height);
static int gui_open_music_file(GuiWindow* windows, int* active, int* next_z,
                               int screen_width, int screen_height,
                               const char* filename);

static int gui_browser_activate(char* path, int* selected, int* scroll,
                                GuiWindow* windows, int* active, int* next_z,
                                int screen_width, int screen_height) {
    gui_browser_reload(path);
    int index = *selected;
    if (index < 0 || index >= gui_browser_entry_count) {
        str_copy(gui_browser_status, "Select a file or folder",
                 sizeof(gui_browser_status));
        return 0;
    }
    DirectoryEntry* entry = &gui_browser_entries[index];
    char target[256];
    if (!gui_browser_join_path(target, path, entry->name)) {
        str_copy(gui_browser_status, "Path is too long",
                 sizeof(gui_browser_status));
        return 0;
    }
    if (entry->file_type == DIRENT_TYPE_DIR) {
        str_copy(path, target, 256);
        *selected = -1;
        *scroll = 0;
        gui_browser_reload(path);
        return 0;
    }
    if (*active >= 0 && *active < GUI_MAX_WINDOWS &&
        windows[*active].used && windows[*active].type == 5 &&
        !gui_browser_is_wav_file(entry->name)) {
        str_copy(windows[*active].music_status,
                 "Choose a .wav file", sizeof(windows[*active].music_status));
        str_copy(gui_browser_status, "Choose a .wav file",
                 sizeof(gui_browser_status));
        return 0;
    }
    if (gui_browser_is_wav_file(entry->name)) {
        if (!gui_open_music_file(windows, active, next_z,
                                 screen_width, screen_height, target)) {
            str_copy(gui_browser_status, "Could not play WAV file",
                     sizeof(gui_browser_status));
            return 0;
        }
        gui_browser_status[0] = '\0';
        return 1;
    }
    if (gui_browser_is_png_file(entry->name)) {
        if (!gui_open_image_window(windows, active, next_z,
                                   target)) {
            str_copy(gui_browser_status, "Could not open PNG image",
                     sizeof(gui_browser_status));
            return 0;
        }
        gui_browser_status[0] = '\0';
        return 1;
    }
    if (!gui_browser_is_text_file(entry->name)) {
        str_copy(gui_browser_status, "Only .txt files open in Notepad",
                 sizeof(gui_browser_status));
        return 0;
    }
    int path_length = 0;
    while (target[path_length]) path_length++;
    if (path_length >= (int)sizeof(documents[0].filename)) {
        str_copy(gui_browser_status, "File path is too long for Notepad",
                 sizeof(gui_browser_status));
        return 0;
    }
    if (!gui_open_document_window(windows, active, next_z,
                                  screen_width, screen_height, target)) {
        str_copy(gui_browser_status, "Could not open file",
                 sizeof(gui_browser_status));
        return 0;
    }
    gui_browser_status[0] = '\0';
    return 1;
}

static int gui_browser_copy_file(const char* source, const char* target) {
    char buffer[512];
    int input = vfs_open(source, FS_O_READ);
    if (input < 0) return 0;
    int output = vfs_open(target, FS_O_WRITE | FS_O_CREATE | FS_O_TRUNC);
    if (output < 0) {
        vfs_close(input);
        return 0;
    }

    int success = 1;
    for (;;) {
        int count = vfs_read(input, buffer, sizeof(buffer));
        if (count == 0) break;
        if (count < 0) {
            success = 0;
            break;
        }
        int written = 0;
        while (written < count) {
            int result = vfs_write(output, buffer + written, count - written);
            if (result <= 0) {
                success = 0;
                break;
            }
            written += result;
        }
        if (!success) break;
    }
    if (vfs_close(input) < 0) success = 0;
    if (vfs_close(output) < 0) success = 0;
    if (!success) vfs_unlink(target);
    return success;
}

static int gui_browser_copy_name(const char* name, char* copy, int capacity) {
    int length = 0;
    while (name[length] && length < capacity - 1) length++;
    if (name[length]) return 0;
    int extension = length;
    for (int i = 0; i < length; i++)
        if (name[i] == '.' && i > 0) extension = i;
    const char* suffix = " copy";
    int suffix_length = 5;
    if (length + suffix_length >= capacity) return 0;
    int out = 0;
    for (int i = 0; i < extension; i++) copy[out++] = name[i];
    for (int i = 0; i < suffix_length; i++) copy[out++] = suffix[i];
    for (int i = extension; i < length; i++) copy[out++] = name[i];
    copy[out] = '\0';
    return 1;
}

static int gui_browser_copy_entry(const char* directory,
                                 const DirectoryEntry* entry) {
    char source[256];
    char target[256];
    char name[252];
    if (entry->file_type == DIRENT_TYPE_DIR ||
        !gui_browser_copy_name(entry->name, name, sizeof(name)) ||
        !gui_browser_join_path(source, directory, entry->name) ||
        !gui_browser_join_path(target, directory, name)) return 0;
    FInode stat;
    if (vfs_stat(target, &stat) >= 0) return 0;
    return gui_browser_copy_file(source, target);
}

static int gui_browser_rename_entry(const char* directory,
                                    const DirectoryEntry* entry,
                                    const char* new_name) {
    if (!new_name[0] || mini_strcmp(new_name, ".") == 0 ||
        mini_strcmp(new_name, "..") == 0) return 0;
    for (int i = 0; new_name[i]; i++)
        if (new_name[i] == '/' || i >= DIRENT_NAME_MAX) return 0;
    char source[256];
    char target[256];
    if (!gui_browser_join_path(source, directory, entry->name) ||
        !gui_browser_join_path(target, directory, new_name)) return 0;
    if (mini_strcmp(entry->name, new_name) == 0) return 1;
    FInode stat;
    if (vfs_stat(target, &stat) >= 0) return 0;
    return vfs_rename(source, target) == 0;
}

static int gui_browser_create_folder(const char* directory,
                                    const char* name) {
    if (!name[0] || mini_strcmp(name, ".") == 0 ||
        mini_strcmp(name, "..") == 0) return 0;
    for (int i = 0; name[i]; i++)
        if (name[i] == '/' || i >= DIRENT_NAME_MAX) return 0;
    char target[256];
    if (!gui_browser_join_path(target, directory, name)) return 0;
    FInode stat;
    if (vfs_stat(target, &stat) >= 0) return 0;
    return vfs_mkdir(target) >= 0;
}

static int gui_browser_register_click(unsigned int frame, int picker,
                                      int window, int entry,
                                      const char* path,
                                      unsigned int* last_frame,
                                      int* last_picker, int* last_window,
                                      int* last_entry, char* last_path,
                                      int* last_valid) {
    int is_double = *last_valid && frame - *last_frame <= 50 &&
                    picker == *last_picker && window == *last_window &&
                    entry == *last_entry &&
                    mini_strcmp(path, last_path) == 0;
    *last_frame = frame;
    *last_picker = picker;
    *last_window = window;
    *last_entry = entry;
    str_copy(last_path, path, 256);
    *last_valid = !is_double;
    return is_double;
}

static int gui_browser_apply_rename(GuiWindow* windows, int window_index,
                                    int entry_index, const char* new_name) {
    if (window_index < 0 || window_index >= GUI_MAX_WINDOWS ||
        !windows[window_index].used || entry_index < 0) return 0;
    GuiWindow* window = &windows[window_index];
    gui_browser_reload(window->browser_path);
    if (entry_index >= gui_browser_entry_count) return 0;
    int result = gui_browser_rename_entry(window->browser_path,
                                          &gui_browser_entries[entry_index],
                                          new_name);
    gui_browser_cached_path[0] = '\0';
    gui_browser_reload(window->browser_path);
    if (result) {
        window->browser_selected = -1;
        str_copy(gui_browser_status, "Renamed", sizeof(gui_browser_status));
    } else {
        str_copy(gui_browser_status, "Rename failed", sizeof(gui_browser_status));
    }
    return result;
}
static int gui_open_document_window(
    GuiWindow* windows,
    int* active,
    int* next_z,
    int screen_width,
    int screen_height,
    const char* filename
) {
    int slot = -1;

    for (int i = 0; i < GUI_MAX_WINDOWS; i++) {
        if (windows[i].used &&
            windows[i].type == 1 &&
            documents[i].filename[0] == '\0' &&
            documents[i].length == 0 &&
            !documents[i].modified) {
            slot = i;
            break;
        }
    }

    if (slot < 0) {
        for (int i = 0; i < GUI_MAX_WINDOWS; i++) {
            if (!windows[i].used) {
                slot = i;
                break;
            }
        }
    }

    if (slot < 0) return 0;

    if (!windows[slot].used) {
        windows[slot].used = 1;
        windows[slot].type = 1;
        windows[slot].x = 100 + slot * 18;
        windows[slot].y = 80 + slot * 18;
        windows[slot].w = 320;
        windows[slot].h = 200;
        windows[slot].maximized = 0;
    }

    if (!gui_load_document(slot, filename)) {
        if (documents[slot].filename[0] == '\0' &&
            documents[slot].length == 0) {
            windows[slot].used = 0;
        }
        return 0;
    }

    windows[slot].z = (*next_z)++;
    *active = slot;

    return 1;
}

static int gui_open_image_window(
    GuiWindow* windows,
    int* active,
    int* next_z,
    const char* filename
) {
    PngImage loaded;
    if (!png_load(filename, &loaded)) return 0;

    int slot = -1;
    if (*active >= 0 && *active < GUI_MAX_WINDOWS &&
        windows[*active].used && windows[*active].type == 4) {
        slot = *active;
    } else {
        for (int i = 0; i < GUI_MAX_WINDOWS; i++) {
            if (!windows[i].used) {
                slot = i;
                break;
            }
        }
    }
    if (slot < 0) {
        png_release(&loaded);
        return 0;
    }

    if (!windows[slot].used) {
        windows[slot].used = 1;
        windows[slot].type = 4;
        windows[slot].x = 100 + slot * 18;
        windows[slot].y = 80 + slot * 18;
        windows[slot].w = 480;
        windows[slot].h = 360;
        windows[slot].maximized = 0;
    } else {
        png_release(&gui_images[slot]);
    }
    gui_images[slot] = loaded;
    str_copy(windows[slot].image_path, filename,
             sizeof(windows[slot].image_path));
    windows[slot].image_status[0] = '\0';
    windows[slot].z = (*next_z)++;
    *active = slot;
    return 1;
}

static int gui_create_music_window(GuiWindow* windows, int* active,
                                   int* next_z, int screen_width,
                                   int screen_height) {
    int slot = -1;
    for (int i = 0; i < GUI_MAX_WINDOWS; i++) {
        if (windows[i].used && windows[i].type == 5) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        for (int i = 0; i < GUI_MAX_WINDOWS; i++) {
            if (!windows[i].used) {
                slot = i;
                break;
            }
        }
    }
    if (slot < 0) return -1;

    if (!windows[slot].used) {
        int width = screen_width < 784
            ? (int)screen_width - 16 : 768;
        int height = screen_height < 286
            ? (int)screen_height - GUI_TOPBAR_HEIGHT - 8 : 230;
        if (width < 240) width = (int)screen_width;
        if (height < 180) height = (int)screen_height - GUI_TOPBAR_HEIGHT;
        windows[slot].used = 1;
        windows[slot].type = 5;
        windows[slot].x = ((int)screen_width - width) / 2;
        windows[slot].y = GUI_TOPBAR_HEIGHT +
            ((int)screen_height - GUI_TOPBAR_HEIGHT - height) / 2;
        windows[slot].w = width;
        windows[slot].h = height;
        windows[slot].maximized = 0;
        windows[slot].music_path[0] = '\0';
        str_copy(windows[slot].music_status,
                 "Open a WAV file from File > Open",
                 sizeof(windows[slot].music_status));
    }
    windows[slot].z = (*next_z)++;
    *active = slot;
    return slot;
}

static const char* gui_music_open_error(int result) {
    if (result == MUSIC_PLAYER_FILE_ERROR) return "Could not open WAV file";
    if (result == MUSIC_PLAYER_FORMAT_ERROR)
        return "Unsupported WAV: use mono 16-bit PCM";
    if (result == MUSIC_PLAYER_MEMORY_ERROR)
        return "WAV too large or memory unavailable";
    if (result == MUSIC_PLAYER_DEVICE_ERROR)
        return "Audio device unavailable";
    if (result == MUSIC_PLAYER_STREAM_ERROR)
        return "Audio playback failed";
    return "Could not play WAV file";
}

static int gui_open_music_file(GuiWindow* windows, int* active, int* next_z,
                               int screen_width, int screen_height,
                               const char* filename) {
    int slot = gui_create_music_window(
        windows, active, next_z, screen_width, screen_height);
    if (slot < 0) return 0;

    int result = music_player_open(filename);
    if (result != MUSIC_PLAYER_OK) {
        windows[slot].music_path[0] = '\0';
        str_copy(windows[slot].music_status, gui_music_open_error(result),
                 sizeof(windows[slot].music_status));
        return 0;
    }
    str_copy(windows[slot].music_path, filename,
             sizeof(windows[slot].music_path));
    windows[slot].music_status[0] = '\0';
    return 1;
}

static int gui_save_as_document(int index, const char* filename) {
    GuiDocument* doc = &documents[index];

    if (filename[0] == '\0') return 0;

    char path[256];
    int len = 0;

    while (filename[len] != '\0' && len < 251) {
        path[len] = filename[len];
        len++;
    }

    path[len] = '\0';

    if (filename[len] != '\0')
        return 0;

    int has_extension = 0;

    if (len >= 4 &&
        path[len - 4] == '.' &&
        path[len - 3] == 't' &&
        path[len - 2] == 'x' &&
        path[len - 1] == 't') {
        has_extension = 1;
    }

    if (!has_extension) {
        path[len++] = '.';
        path[len++] = 't';
        path[len++] = 'x';
        path[len++] = 't';
        path[len] = '\0';
    }

    int old_length = 0;
    while (doc->filename[old_length] != '\0' && old_length < 255)
        old_length++;

    for (int i = 0; i <= len; i++)
        doc->filename[i] = path[i];

    if (!gui_save_document(index)) {
        for (int i = 0; i <= old_length; i++)
            doc->filename[i] = '\0';
        return 0;
    }

    return 1;
}

static void gui_draw_beveled_rect(int x, int y, int w, int h,
                                  uint32_t light, uint32_t dark) {
    display_draw_rect((uint32_t)x, (uint32_t)y,
                      (uint32_t)w, 1u, light);
    display_draw_rect((uint32_t)x, (uint32_t)y,
                      1u, (uint32_t)h, light);
    display_draw_rect((uint32_t)(x + w - 1), (uint32_t)y,
                      1u, (uint32_t)h, dark);
    display_draw_rect((uint32_t)x, (uint32_t)(y + h - 1),
                      (uint32_t)w, 1u, dark);
}

static void gui_draw_inset(int x, int y, int w, int h) {
    gui_draw_beveled_rect(x, y, w, h, GUI_DARK, GUI_LIGHT);
}

static void gui_draw_button(int x, int y, int w, int h) {
    display_draw_rect((uint32_t)x, (uint32_t)y,
                      (uint32_t)w, (uint32_t)h, GUI_GRAY);
    gui_draw_beveled_rect(x, y, w, h, GUI_LIGHT, GUI_BLACK);
    gui_draw_beveled_rect(x + 1, y + 1, w - 2, h - 2,
                          GUI_GRAY, GUI_DARK);
}

static void gui_music_draw_triangle(int x, int y, int direction,
                                    uint32_t color) {
    for (int row = 0; row < 13; row++) {
        int half = row <= 6 ? row : 12 - row;
        int start = direction > 0 ? x : x + 12 - half;
        display_draw_rect((uint32_t)start, (uint32_t)(y + row),
                          (uint32_t)(half + 1), 1u, color);
    }
}

static void gui_music_draw_icon_color(int x, int y, int button,
                                      int playing, uint32_t color) {
    int icon_y = y + 8;

    switch (button) {
        case 0:
            gui_music_draw_triangle(x + 5, icon_y, -1, color);
            gui_music_draw_triangle(x + 19, icon_y, -1, color);
            break;
        case 1:
            if (playing) {
                display_draw_rect((uint32_t)(x + 12), (uint32_t)icon_y,
                                  4u, 13u, color);
                display_draw_rect((uint32_t)(x + 23), (uint32_t)icon_y,
                                  4u, 13u, color);
            } else {
                gui_music_draw_triangle(x + 13, icon_y, 1, color);
            }
            break;
        case 2:
            gui_music_draw_triangle(x + 5, icon_y, 1, color);
            gui_music_draw_triangle(x + 19, icon_y, 1, color);
            break;
    }
}

static void gui_music_draw_icon(int x, int y, int button, int playing) {
    gui_music_draw_icon_color(x - 1, y - 1, button, playing,
                              GUI_MUSIC_ICON_LIGHT);
    gui_music_draw_icon_color(x, y, button, playing,
                              GUI_MUSIC_ICON_DARK);
}

static void gui_music_draw_speaker(int x, int y, int enabled) {
    uint32_t color = GUI_MUSIC_ICON_DARK;
    display_draw_rect((uint32_t)x, (uint32_t)(y + 9), 4u, 10u, color);
    display_draw_rect((uint32_t)(x + 4), (uint32_t)(y + 5),
                      5u, 18u, color);
    display_draw_line((uint32_t)(x + 9), (uint32_t)(y + 6),
                      (uint32_t)(x + 14), (uint32_t)(y + 2), color);
    display_draw_line((uint32_t)(x + 14), (uint32_t)(y + 2),
                      (uint32_t)(x + 14), (uint32_t)(y + 26), color);
    display_draw_line((uint32_t)(x + 14), (uint32_t)(y + 26),
                      (uint32_t)(x + 9), (uint32_t)(y + 22), color);
    if (enabled) {
        display_draw_line((uint32_t)(x + 17), (uint32_t)(y + 9),
                          (uint32_t)(x + 20), (uint32_t)(y + 12), color);
        display_draw_line((uint32_t)(x + 20), (uint32_t)(y + 12),
                          (uint32_t)(x + 20), (uint32_t)(y + 16), color);
        display_draw_line((uint32_t)(x + 20), (uint32_t)(y + 16),
                          (uint32_t)(x + 17), (uint32_t)(y + 19), color);
    }
}

static int gui_rect_contains(int px, int py, int x, int y, int w, int h) {
    return px >= x && py >= y && px < x + w && py < y + h;
}

static void gui_draw_topbar(uint32_t screen_width) {
    display_draw_rect(0u, 0u, screen_width, GUI_TOPBAR_HEIGHT, GUI_GRAY);
    display_draw_rect(0u, 0u, screen_width, 2u, GUI_LIGHT);
    display_draw_rect(0u, GUI_TOPBAR_HEIGHT - 2,
                      screen_width, 2u, GUI_DARK);

    gui_draw_button(8, 10, 82, 28);
    display_draw_text(18u, 19u, "Start", GUI_BLACK);
    display_draw_text(106u, 19u, "Smiggles", GUI_BLACK);
    display_draw_text(488u, 19u, "Wallpaper", GUI_BLACK);
    display_draw_text(234u, 19u, "Applications", GUI_BLACK);
    display_draw_text(400u, 19u, "Help", GUI_BLACK);

    char time_buf[16];
    time_buf[0] = 0;
    get_time_string(time_buf);
    if (time_buf[0]) {
        int len = 0;
        while (time_buf[len]) len++;
        int text_x = (int)screen_width - len * 9 - 56;
        if (text_x > 500) display_draw_text((uint32_t)text_x, 19u,
                                            time_buf, GUI_BLACK);
    }
}

static void gui_draw_start_menu(int open) {
    if (!open) return;
    int x = 8;
    int y = GUI_TOPBAR_HEIGHT;
    int w = 176;
    int h = 72;
    display_draw_rect((uint32_t)x, (uint32_t)y,
                      (uint32_t)w, (uint32_t)h, GUI_GRAY);
    gui_draw_beveled_rect(x, y, w, h, GUI_LIGHT, GUI_BLACK);
    display_draw_text((uint32_t)(x + 10), (uint32_t)(y + 10),
                      "New Window", GUI_BLACK);
    display_draw_text((uint32_t)(x + 10), (uint32_t)(y + 29),
                      "Exit GUI", GUI_BLACK);
    display_draw_line((uint32_t)(x + 4), (uint32_t)(y + 44),
                      (uint32_t)(x + w - 4), (uint32_t)(y + 44),
                      GUI_DARK);
}
static void gui_draw_applications_menu(int open) {
    if (!open) return;

    int x = 220;
    int y = GUI_TOPBAR_HEIGHT;
    int w = 176;
    int h = 128;

    display_draw_rect(x, y, w, h, GUI_GRAY);
    gui_draw_beveled_rect(x, y, w, h, GUI_LIGHT, GUI_BLACK);

    display_draw_text(x + 10, y + 9, "Notepad", GUI_BLACK);
    display_draw_text(x + 10, y + 33, "Terminal", GUI_BLACK);
    display_draw_text(x + 10, y + 57, "File Browser", GUI_BLACK);
    display_draw_text(x + 10, y + 81, "Image Viewer", GUI_BLACK);
    display_draw_text(x + 10, y + 105, "Music Player", GUI_BLACK);
}

static void gui_draw_wallpaper_menu(int open, int selected,
                                    const char* status) {
    if (!open) return;

    int x = 480;
    int y = GUI_TOPBAR_HEIGHT;
    display_draw_rect(x, y, 150, 124, GUI_GRAY);
    gui_draw_beveled_rect(x, y, 150, 124, GUI_LIGHT, GUI_BLACK);

    static const char* const options[] = {
        "Default", "Bliss", "Peasa Cuddy"
    };
    for (int i = 0; i < 4; i++) {
        display_draw_text(x + 10, y + 8 + i * 22,
                          i == selected ? ">" : " ", GUI_BLACK);
        display_draw_text(x + 28, y + 8 + i * 22, options[i], GUI_BLACK);
    }
    if (status && status[0])
        display_draw_text(x + 8, y + 100, status, 0xAA0000);
}

static int gui_select_wallpaper(int selection) {
    static const char* const paths[] = {
        0, "/Pictures/bliss.png", "/Pictures/peasa.png",
    };
    if (selection == 0) {
        png_release(&gui_desktop_wallpaper);
        return 1;
    }
    if (selection < 1 || selection >= 4) return 0;

    PngImage loaded = {0, 0, 0};
    if (!fs_runtime_ensure_newfs()) return 0;
    if (!png_load(paths[selection], &loaded)) return 0;
    png_release(&gui_desktop_wallpaper);
    gui_desktop_wallpaper = loaded;
    return 1;
}

static void gui_draw_cursor(int x, int y) {
    for (int row = 0; row <= 11; row++) 
        display_draw_rect((uint32_t)x, (uint32_t)(y + row),(uint32_t)(row + 1), 1u, GUI_LIGHT);
    for (int row = 12; row <= 15; row++) {
        int width = 8 - ((row - 11) * 7 / 4);
        display_draw_rect((uint32_t)x, (uint32_t)(y + row),(uint32_t)width, 1u, GUI_LIGHT);
    }
    display_draw_line((uint32_t)x, (uint32_t)y,(uint32_t)x, (uint32_t)(y + 15), GUI_BLACK);
    display_draw_line((uint32_t)x, (uint32_t)y,(uint32_t)(x + 11), (uint32_t)(y + 11), GUI_BLACK);
    display_draw_line((uint32_t)(x + 11), (uint32_t)(y + 11),(uint32_t)(x + 7), (uint32_t)(y + 11), GUI_BLACK);
    display_draw_line((uint32_t)(x + 7), (uint32_t)(y + 11),(uint32_t)x, (uint32_t)(y + 15), GUI_BLACK);
}
static void gui_draw_window(int wx, int wy, int w, int h,
                            uint32_t screen_width, uint32_t screen_height) {
    if (wx + w + 3 < (int)screen_width && wy + h + 3 < (int)screen_height) {
        display_draw_rect((uint32_t)(wx + 3), (uint32_t)(wy + 3),
                          (uint32_t)w, (uint32_t)h, 0x404040);
    }

    display_draw_rect((uint32_t)wx, (uint32_t)wy,
                      (uint32_t)w, (uint32_t)h, GUI_GRAY);
    gui_draw_beveled_rect(wx, wy, w, h, GUI_LIGHT, GUI_BLACK);
    gui_draw_beveled_rect(wx + 2, wy + 2, w - 4, h - 4,
                          GUI_LIGHT, GUI_DARK);

    display_draw_rect((uint32_t)(wx + 4), (uint32_t)(wy + 4),
                      (uint32_t)(w - 8), 18u, GUI_BLUE);
    display_draw_text((uint32_t)(wx + 8), (uint32_t)(wy + 5),
                      "Smiggles", GUI_LIGHT);

    int close_x = wx + w - 20;
    gui_draw_button(close_x, wy + 4, 16, 14);
    display_draw_line((uint32_t)(close_x + 4), (uint32_t)(wy + 8),
                      (uint32_t)(close_x + 11), (uint32_t)(wy + 11), GUI_BLACK);
    display_draw_line((uint32_t)(close_x + 11), (uint32_t)(wy + 8),
                      (uint32_t)(close_x + 4), (uint32_t)(wy + 11), GUI_BLACK);

    int max_x = wx + w - 38;
    gui_draw_button(max_x, wy + 4, 16, 14);
    gui_draw_inset(max_x + 4, wy + 7, 8, 7);

    int resize_grip_x = wx + w - 10;
    int resize_grip_y = wy + h - 10;
    for (int i = 0; i < 3; i++) {
        display_draw_line((uint32_t)(resize_grip_x + i * 3),
                          (uint32_t)(resize_grip_y + 6),
                          (uint32_t)(resize_grip_x + 6),
                          (uint32_t)(resize_grip_y + i * 3),
                          GUI_DARK);
    }

    gui_draw_inset(wx + 8, wy + 34, w - 16, h - 42);
    display_draw_rect((uint32_t)(wx + 9), (uint32_t)(wy + 35),
                      (uint32_t)(w - 18), (uint32_t)(h - 44), 0xF4F4F4);

    display_draw_rect((uint32_t)(wx + 16), (uint32_t)(wy + 42),
                      (uint32_t)(w - 32), 2u, GUI_DARK);
    display_draw_rect((uint32_t)(wx + 16), (uint32_t)(wy + 52),
                      (uint32_t)(w - 32), 2u, GUI_DARK);

}
static void gui_draw_notepad(int wx, int wy, int w, int h,
                             uint32_t screen_width,
                             uint32_t screen_height,
                             GuiDocument* document,
                             int focused) {
    gui_draw_window(wx, wy, w, h, screen_width, screen_height);
    char window_title[96];
    int title_length = 0;
    if (document->filename[0] == '\0') {
        const char* name = "Untitled document";
        while (name[title_length] != '\0') {
            window_title[title_length] = name[title_length];
            title_length++;
        }
    } else {
        while (document->filename[title_length] != '\0' && title_length < 63) {
            window_title[title_length] = document->filename[title_length];
            title_length++;
        }
    }
    const char* suffix = " - Notepad";
    for (int i = 0; suffix[i] != '\0'; i++)
        window_title[title_length++] = suffix[i];
    window_title[title_length] = '\0';
    display_draw_rect(wx + 6, wy + 3, w - 50, 18, GUI_BLUE);
    display_draw_text(wx + 10, wy + 5, window_title, GUI_LIGHT);
    if (document->modified) {
        int dot_x = wx + 10 + title_length * 9 + 6;
        display_draw_rect(dot_x, wy + 9, 6, 6, 0xFF0000);
    }
    display_draw_rect((uint32_t)(wx + 9),
                  (uint32_t)(wy + 24),
                  (uint32_t)(w - 18),
                  18u,
                  GUI_GRAY);
    display_draw_text((uint32_t)(wx + 16),
                  (uint32_t)(wy + 26),
                  "File", GUI_BLACK);
    display_draw_rect((uint32_t)(wx + 9),
                  (uint32_t)(wy + 43),
                  (uint32_t)(w - 18),
                  (uint32_t)(h - 52),
                  0xFFFFFF);
    int text_x = wx + 14;
    int text_y = wy + 47;
    int max_columns = (w - 32) / 9;
    int max_rows = (h - 60) / 16;
    if (max_columns > 127) max_columns = 127;

    if (max_columns <= 0 || max_rows <= 0) return;

    char line[128];
    int column = 0;
    int row = 0;

    for (int i = 0; i <= document->length && row < max_rows; i++) {
        char c = document->text[i];

        if (c == '\n' || c == '\0' || column >= max_columns) {
            line[column] = '\0';

            display_draw_text((uint32_t)text_x,
                              (uint32_t)(text_y + row * 16),
                              line, GUI_BLACK);

            column = 0;
            row++;

            if (c == '\0') break;
            if (c == '\n') continue;
        }

        if (row < max_rows && c != '\n' && c != '\0') {
            line[column++] = c;
        }
    }
    if (focused) {
        int cursor_row = 0;
        int cursor_column = 0;

        for (int i = 0; i < document->cursor; i++) {
            char c = document->text[i];

            if (c == '\n') {
                cursor_row++;
                cursor_column = 0;
            } else {
                if (cursor_column >= max_columns) {
                    cursor_row++;
                    cursor_column = 0;
                }

                cursor_column++;
            }
        }

        if (cursor_column >= max_columns) {
            cursor_row++;
            cursor_column = 0;
        }

        if (cursor_row < max_rows) {
            int cursor_x = text_x + cursor_column * 9;
            int cursor_y = text_y + cursor_row * 16;

            display_draw_rect((uint32_t)cursor_x,(uint32_t)cursor_y,2u, 16u, GUI_BLACK);
        }
    }
}
static void gui_draw_terminal(int wx, int wy, int w, int h,uint32_t screen_width,uint32_t screen_height,GuiTerminal* terminal,int focused) {
    gui_draw_window(wx, wy, w, h, screen_width, screen_height);

    display_draw_rect(wx + 6, wy + 3, w - 50, 18, GUI_BLUE);
    display_draw_text(wx + 10, wy + 5, "Terminal", GUI_LIGHT);

    int area_x = wx + 9;
    int area_y = wy + 24;
    int area_w = w - 18;
    int area_h = h - 33;

    display_draw_rect(area_x, area_y, area_w, area_h, GUI_BLACK);

    int max_columns = (area_w - 12) / 9;
    int max_rows = (area_h - 12) / 16;

    if (max_columns <= 0 || max_rows <= 0) return;

    int output_rows = max_rows - 1;
    int total_lines = terminal->output_length > 0 ? 1 : 0;
    int column = 0;

    for (int i = 0; i < terminal->output_length; i++) {
        if (terminal->output[i] == '\n' || ++column >= max_columns) {
            total_lines++;
            column = 0;
        }
    }

    int skip_lines = total_lines > output_rows
        ? total_lines - output_rows : 0;

    int row = 0;
    column = 0;
    char line[160];
    int line_length = 0;
    int current_line = 0;

    for (int i = 0; i < terminal->output_length; i++) {
        char c = i < terminal->output_length
            ? terminal->output[i] : '\n';

        if (c == '\n' || column >= max_columns) {
            line[line_length] = '\0';

            if (current_line >= skip_lines && row < output_rows) {
                int is_prompt = 1;
                const char* prefix = "smiggles@os:~$ ";
                for (int p = 0; prefix[p]; p++) {
                    if (p >= line_length || line[p] != prefix[p]) {
                        is_prompt = 0;
                        break;
                    }
                }
                display_draw_text(area_x + 6,area_y + 6 + row * 16,line,is_prompt ? GUI_LIGHT : 0x00FF00);
                row++;
            }

            line_length = 0;
            column = 0;
            current_line++;

            if (c == '\n') continue;
        }

        if (c != '\n' && line_length < 159) {
            line[line_length++] = c;
            column++;
        }
    }

    char prompt[GUI_TERMINAL_INPUT_CAPACITY + 32];
    int prompt_length = 0;
    const char* prefix = "smiggles@os:~$ ";

    while (prefix[prompt_length]) {
        prompt[prompt_length] = prefix[prompt_length];
        prompt_length++;
    }

    for (int i = 0; i < terminal->input_length; i++)
        prompt[prompt_length++] = terminal->input[i];

    prompt[prompt_length] = '\0';

    display_draw_text(area_x + 6,area_y + 6 + row * 16,prompt, GUI_LIGHT);

    if (focused) {
        int cursor_x = area_x + 6 + (15 + terminal->input_length) * 9;
        int cursor_y = area_y + 6 + row * 16;
        display_draw_rect(cursor_x, cursor_y + 2, 2, 13, GUI_LIGHT);
    }
}
static void gui_get_cursor_position(const GuiDocument* doc, int max_columns,int* target_row, int* target_column) {
    int row = 0;
    int column = 0;

    for (int i = 0; i < doc->cursor; i++) {
        char c = doc->text[i];

        if (c == '\n') {
            row++;
            column = 0;
        } else {
            if (column >= max_columns) {
                row++;
                column = 0;
            }
            column++;
        }
    }

    if (column >= max_columns) {
        row++;
        column = 0;
    }

    *target_row = row;
    *target_column = column;
}

static int gui_get_cursor_index(const GuiDocument* doc, int max_columns,int target_row, int target_column) {
    int row = 0;
    int column = 0;

    for (int i = 0; i <= doc->length; i++) {
        if (row == target_row && column >= target_column)
            return i;

        if (i == doc->length)
            break;

        char c = doc->text[i];

        if (c == '\n') {
            if (row == target_row)
                return i;
            row++;
            column = 0;
        } else {
            if (column >= max_columns) {
                if (row == target_row)
                    return i;
                row++;
                column = 0;
            }
            column++;
        }
    }

    return doc->length;
}
static void gui_draw_file_menu(int wx, int wy) {
    int x = wx + 9;
    int y = wy + 42;

    display_draw_rect(x, y, 112, 116, GUI_GRAY);
    gui_draw_beveled_rect(x, y, 112, 116, GUI_LIGHT, GUI_BLACK);

    display_draw_text(x + 10, y + 9, "New", GUI_BLACK);
    display_draw_text(x + 10, y + 29, "Open...", GUI_BLACK);

    display_draw_rect(x + 5, y + 53, 102, 1, GUI_DARK);

    display_draw_text(x + 10, y + 64, "Save", GUI_BLACK);
    display_draw_text(x + 10, y + 84, "Save As...", GUI_BLACK);

    display_draw_rect(x + 5, y + 106, 102, 1, GUI_DARK);
}

static void gui_draw_image_file_menu(int wx, int wy) {
    int x = wx + 9;
    int y = wy + 42;
    display_draw_rect(x, y, 112, 32, GUI_GRAY);
    gui_draw_beveled_rect(x, y, 112, 32, GUI_LIGHT, GUI_BLACK);
    display_draw_text(x + 10, y + 9, "Open...", GUI_BLACK);
}

static void gui_music_seek_geometry(int wx, int wy, int w, int h,
                                    int* x, int* y, int* width) {
    *x = wx + 30;
    *y = wy + h * 40 / 100;
    *width = w - 60;
    if (*width < 1) *width = 1;
}

static int gui_music_button_x(int wx, int button) {
    return wx + 12 + button * 44;
}

static int gui_music_volume_x(int wx, int w) {
    return wx + w - 90;
}

static int gui_music_position_from_x(int x, int width, int mouse_x,
                                     uint32_t total_bytes) {
    if (width <= 0 || total_bytes == 0) return 0;
    int delta = mouse_x - x;
    if (delta < 0) delta = 0;
    if (delta > width) delta = width;
    uint32_t span = (uint32_t)width;
    uint32_t position = (total_bytes / span) * (uint32_t)delta +
        ((total_bytes % span) * (uint32_t)delta) / span;
    return (int)(position & ~1u);
}

static uint32_t gui_music_progress_ratio(uint32_t position,
                                         uint32_t total_bytes) {
    if (total_bytes == 0 || position == 0) return 0;
    if (position >= total_bytes) return 1000;

    uint32_t low = 0;
    uint32_t high = 1000;
    while (low < high) {
        uint32_t middle = (low + high + 1u) / 2u;
        uint32_t threshold = (total_bytes / 1000u) * middle +
            ((total_bytes % 1000u) * middle + 999u) / 1000u;
        if (position >= threshold)
            low = middle;
        else
            high = middle - 1u;
    }
    return low;
}

static void gui_music_format_time(uint32_t position, uint32_t byte_rate,
                                  char* output) {
    uint32_t seconds = byte_rate ? position / byte_rate : 0;
    char minutes_text[12];
    char seconds_text[12];
    int_to_str((int)(seconds / 60u), minutes_text);
    int_to_str((int)(seconds % 60u), seconds_text);
    int out = 0;
    for (int i = 0; minutes_text[i]; i++) output[out++] = minutes_text[i];
    output[out++] = ':';
    if (seconds % 60u < 10u) output[out++] = '0';
    for (int i = 0; seconds_text[i]; i++) output[out++] = seconds_text[i];
    output[out] = '\0';
}

static void gui_draw_music_player(int wx, int wy, int w, int h,
                                  uint32_t screen_width,
                                  uint32_t screen_height,
                                  const GuiWindow* window) {
    gui_draw_window(wx, wy, w, h, screen_width, screen_height);
    display_draw_rect(wx + 6, wy + 3, w - 50, 18, GUI_BLUE);
    display_draw_rect((uint32_t)(wx + 9), (uint32_t)(wy + 5),
                      14u, 14u, 0x006080);
    display_draw_rect((uint32_t)(wx + 11), (uint32_t)(wy + 7),
                      10u, 10u, GUI_LIGHT);
    display_draw_rect((uint32_t)(wx + 13), (uint32_t)(wy + 9),
                      2u, 6u, GUI_BLUE);
    display_draw_rect((uint32_t)(wx + 17), (uint32_t)(wy + 10),
                      2u, 5u, GUI_BLUE);
    display_draw_text(wx + 28, wy + 5, "Music Player", GUI_LIGHT);
    display_draw_rect((uint32_t)(wx + 9), (uint32_t)(wy + 24),
                      (uint32_t)(w - 18), 18u, GUI_GRAY);
    display_draw_text((uint32_t)(wx + 16), (uint32_t)(wy + 26),
                      "File", GUI_BLACK);
    display_draw_rect((uint32_t)(wx + 16), (uint32_t)(wy + 52),
                      (uint32_t)(w - 32), 2u, 0xF4F4F4);

    MusicPlayerStatus status;
    music_player_get_status(&status);
    int seek_x;
    int seek_y;
    int seek_width;
    gui_music_seek_geometry(wx, wy, w, h, &seek_x, &seek_y, &seek_width);
    int info_y = wy + 49;
    if (window->music_path[0]) {
        int name_start = 0;
        for (int i = 0; window->music_path[i]; i++)
            if (window->music_path[i] == '/') name_start = i + 1;
        display_draw_text((uint32_t)(wx + 16), (uint32_t)info_y,
                          window->music_path + name_start, GUI_BLACK);
    } else {
        display_draw_text(
            (uint32_t)(wx + 16), (uint32_t)info_y,
            window->music_status[0]
                ? window->music_status
                : "Open a WAV file from File > Open",
            GUI_DARK);
    }

    const char* playback_text = "";
    uint32_t playback_color = GUI_DARK;
    if (status.state == MUSIC_PLAYER_PLAYING) {
        playback_text = "Playing";
    } else if (status.state == MUSIC_PLAYER_PAUSED) {
        playback_text = "Paused";
    } else if (status.state == MUSIC_PLAYER_FINISHED) {
        playback_text = "Finished";
    } else if (status.state == MUSIC_PLAYER_ERROR) {
        playback_text = "Error";
        playback_color = 0x800000;
    } else if (window->music_path[0]) {
        playback_text = "Stopped";
    }
    if (playback_text[0])
        display_draw_text((uint32_t)(wx + w - 84), (uint32_t)info_y,
                          playback_text, playback_color);

    char elapsed[16];
    char duration[16];
    gui_music_format_time(status.position_bytes, status.byte_rate, elapsed);
    gui_music_format_time(status.total_bytes, status.byte_rate, duration);
    display_draw_text((uint32_t)seek_x, (uint32_t)(seek_y - 17), elapsed,
                      GUI_BLACK);
    int duration_x = seek_x + seek_width - 45;
    if (duration_x < seek_x) duration_x = seek_x;
    display_draw_text((uint32_t)duration_x, (uint32_t)(seek_y - 17),
                      duration, GUI_BLACK);

    gui_draw_inset(seek_x, seek_y, seek_width, 18);
    display_draw_rect((uint32_t)(seek_x + 2), (uint32_t)(seek_y + 2),
                      (uint32_t)(seek_width - 4), 14u, GUI_LIGHT);
    uint32_t ratio = gui_music_progress_ratio(
        status.position_bytes, status.total_bytes);
    int inner_width = seek_width - 4;
    int filled = (int)((uint32_t)inner_width * ratio / 1000u);
    if (filled > 0)
        display_draw_rect((uint32_t)(seek_x + 2), (uint32_t)(seek_y + 2),
                          (uint32_t)filled, 14u, GUI_MUSIC_SEEK_FILL);
    int seek_thumb_width = 14;
    int seek_thumb_x = seek_x + 2 + filled - seek_thumb_width / 2;
    if (seek_thumb_x < seek_x + 1) seek_thumb_x = seek_x + 1;
    if (seek_thumb_x > seek_x + seek_width - seek_thumb_width - 1)
        seek_thumb_x = seek_x + seek_width - seek_thumb_width - 1;
    gui_draw_button(seek_thumb_x, seek_y - 6,
                    seek_thumb_width, 30);
    display_draw_line((uint32_t)(seek_thumb_x + 5),
                      (uint32_t)(seek_y - 2),
                      (uint32_t)(seek_thumb_x + 5),
                      (uint32_t)(seek_y + 20), GUI_DARK);
    display_draw_line((uint32_t)(seek_thumb_x + 8),
                      (uint32_t)(seek_y - 2),
                      (uint32_t)(seek_thumb_x + 8),
                      (uint32_t)(seek_y + 20), GUI_LIGHT);

    int divider_y = wy + h - 67;
    display_draw_rect((uint32_t)(wx + 6), (uint32_t)divider_y,
                      (uint32_t)(w - 12), 1u, GUI_DARK);
    display_draw_rect((uint32_t)(wx + 6), (uint32_t)(divider_y + 1),
                      (uint32_t)(w - 12), 1u, GUI_LIGHT);

    int controls_y = wy + h - 53;
    int playing = status.state == MUSIC_PLAYER_PLAYING;
    for (int i = 0; i < 3; i++) {
        int button_x = gui_music_button_x(wx, i);
        gui_draw_button(button_x, controls_y,
                        GUI_MUSIC_BUTTON_WIDTH, GUI_MUSIC_BUTTON_HEIGHT);
        gui_music_draw_icon(button_x, controls_y, i, playing);
    }

    int volume_x = gui_music_volume_x(wx, w);
    gui_music_draw_speaker(volume_x - 42, controls_y + 4,
                           status.volume_percent > 0);
    gui_draw_inset(volume_x, controls_y + 13,
                   GUI_MUSIC_VOLUME_WIDTH, 10);
    display_draw_rect((uint32_t)(volume_x + 2),
                      (uint32_t)(controls_y + 15),
                      GUI_MUSIC_VOLUME_WIDTH - 4, 6u, GUI_LIGHT);
    int volume_fill =
        (GUI_MUSIC_VOLUME_WIDTH - 4) * status.volume_percent / 100;
    if (volume_fill > 0)
        display_draw_rect((uint32_t)(volume_x + 2),
                          (uint32_t)(controls_y + 15),
                          (uint32_t)volume_fill, 6u,
                          GUI_MUSIC_SEEK_FILL);
    int volume_thumb_x = volume_x + 2 + volume_fill - 5;
    if (volume_thumb_x < volume_x + 1)
        volume_thumb_x = volume_x + 1;
    if (volume_thumb_x > volume_x + GUI_MUSIC_VOLUME_WIDTH - 11)
        volume_thumb_x = volume_x + GUI_MUSIC_VOLUME_WIDTH - 11;
    gui_draw_button(volume_thumb_x, controls_y + 5, 10, 26);
}

static void gui_music_seek_to_mouse(int wx, int wy, int w, int h,
                                    int mouse_x) {
    MusicPlayerStatus status;
    music_player_get_status(&status);
    int seek_x;
    int seek_y;
    int seek_width;
    gui_music_seek_geometry(wx, wy, w, h, &seek_x, &seek_y, &seek_width);
    music_player_seek((uint32_t)gui_music_position_from_x(
        seek_x, seek_width, mouse_x, status.total_bytes));
}

static void gui_music_volume_to_mouse(int wx, int w, int mouse_x) {
    int volume_x = gui_music_volume_x(wx, w);
    int delta = mouse_x - volume_x;
    if (delta < 0) delta = 0;
    if (delta > GUI_MUSIC_VOLUME_WIDTH)
        delta = GUI_MUSIC_VOLUME_WIDTH;
    music_player_set_volume(delta * 100 / GUI_MUSIC_VOLUME_WIDTH);
}

static void gui_music_step(int direction) {
    MusicPlayerStatus status;
    music_player_get_status(&status);
    if (!status.total_bytes || !status.byte_rate) return;
    uint32_t step = status.byte_rate * 5u;
    uint32_t position = status.position_bytes;
    if (direction < 0) {
        position = position > step ? position - step : 0;
    } else if (position + step < position ||
               position + step > status.total_bytes) {
        position = status.total_bytes;
    } else {
        position += step;
    }
    music_player_seek(position);
}

static void gui_draw_image_view(int wx, int wy, int w, int h,
                                uint32_t screen_width,
                                uint32_t screen_height,
                                const GuiWindow* window,
                                const PngImage* image) {
    gui_draw_window(wx, wy, w, h, screen_width, screen_height);

    char title[96] = "Image Viewer";
    int title_length = 12;
    if (window->image_path[0]) {
        int name_start = 0;
        for (int i = 0; window->image_path[i]; i++)
            if (window->image_path[i] == '/') name_start = i + 1;
        const char* suffix = " - ";
        for (int i = 0; suffix[i] && title_length < 80; i++)
            title[title_length++] = suffix[i];
        for (int i = name_start;
             window->image_path[i] && title_length < 88; i++)
            title[title_length++] = window->image_path[i];
        title[title_length] = '\0';
    }
    display_draw_rect(wx + 6, wy + 3, w - 50, 18, GUI_BLUE);
    display_draw_text(wx + 10, wy + 5, title, GUI_LIGHT);
    display_draw_rect((uint32_t)(wx + 9), (uint32_t)(wy + 24),
                      (uint32_t)(w - 18), 18u, GUI_GRAY);
    display_draw_text((uint32_t)(wx + 16), (uint32_t)(wy + 26),
                      "File", GUI_BLACK);

    int view_x = wx + 10;
    int view_y = wy + 44;
    int view_w = w - 20;
    int view_h = h - 54;
    if (view_w <= 0 || view_h <= 0) return;
    display_draw_rect((uint32_t)view_x, (uint32_t)view_y,
                      (uint32_t)view_w, (uint32_t)view_h, GUI_LIGHT);

    if (!image->pixels || image->width == 0 || image->height == 0) {
        display_draw_text((uint32_t)(view_x + 12),
                          (uint32_t)(view_y + 12),
                          window->image_status[0]
                              ? window->image_status
                              : "",
                          GUI_BLACK);
        return;
    }

    uint32_t draw_w = (uint32_t)view_w;
    uint32_t draw_h = (uint32_t)view_h;
    if (image->width * draw_h > image->height * draw_w) {
        draw_h = image->height * draw_w / image->width;
    } else {
        draw_w = image->width * draw_h / image->height;
    }
    if (draw_w == 0) draw_w = 1;
    if (draw_h == 0) draw_h = 1;

    uint32_t start_x = (uint32_t)(view_x + (view_w - (int)draw_w) / 2);
    uint32_t start_y = (uint32_t)(view_y + (view_h - (int)draw_h) / 2);
    for (uint32_t y = 0; y < draw_h; y++) {
        uint32_t source_y = y * image->height / draw_h;
        for (uint32_t x = 0; x < draw_w; x++) {
            uint32_t source_x = x * image->width / draw_w;
            display_draw_pixel(start_x + x, start_y + y,
                               image->pixels[source_y * image->width +
                                             source_x]);
        }
    }
}

static int gui_browser_rows(int height) {
    int rows = (height - GUI_BROWSER_BOTTOM_SPACE) /
               GUI_BROWSER_ROW_HEIGHT;
    return rows > 0 ? rows : 1;
}

static void gui_browser_draw_icon(int x, int y,
                                  const DirectoryEntry* entry) {
    if (entry->file_type == DIRENT_TYPE_DIR) {
        /* Yellow folder */
        display_draw_rect(x + 2, y + 1, 7, 3, 0xFFFF00);
        display_draw_rect(x + 1, y + 4, 13, 9, 0xD6A500);
        display_draw_rect(x + 2, y + 5, 11, 7, 0xFFFF00);
        display_draw_line(x + 1, y + 4, x + 13, y + 4,
                          0x806000);
        return;
    }

    /* Determine the file extension */
    int length = 0;
    while (entry->name[length]) length++;

    int executable = 0;
    int config = 0;

    if (length >= 4) {
        int dot = length - 4;

        if (entry->name[dot] == '.') {
            char a = entry->name[dot + 1];
            char b = entry->name[dot + 2];
            char c = entry->name[dot + 3];

            if ((a == 'e' || a == 'E') &&
                (b == 'x' || b == 'X') &&
                (c == 'e' || c == 'E'))
                executable = 1;

            if ((a == 'c' || a == 'C') &&
                (b == 'f' || b == 'F') &&
                (c == 'g' || c == 'G'))
                config = 1;
        }
    }

    if (length >= 4 &&
        entry->name[length - 4] == '.' &&
        (entry->name[length - 3] == 'c' ||
         entry->name[length - 3] == 'C') &&
        (entry->name[length - 2] == 'o' ||
         entry->name[length - 2] == 'O') &&
        (entry->name[length - 1] == 'm' ||
         entry->name[length - 1] == 'M'))
        executable = 1;

    if (executable) {
        /* Application icon */
        display_draw_rect(x + 1, y + 2, 14, 11, GUI_DARK);
        display_draw_rect(x + 2, y + 3, 12, 9, GUI_LIGHT);
        display_draw_rect(x + 2, y + 3, 12, 3, GUI_BLUE);
        display_draw_rect(x + 5, y + 8, 6, 2, GUI_BLUE);
    } else {
        /* Document icon */
        display_draw_rect(x + 2, y + 1, 11, 13, GUI_DARK);
        display_draw_rect(x + 3, y + 2, 9, 11, GUI_LIGHT);

        if (config) {
            display_draw_rect(x + 4, y + 4, 7, 1, GUI_BLUE);
            display_draw_rect(x + 4, y + 7, 7, 1, GUI_BLUE);
            display_draw_rect(x + 4, y + 10, 5, 1, GUI_BLUE);
        } else {
            display_draw_rect(x + 4, y + 5, 7, 1, GUI_DARK);
            display_draw_rect(x + 4, y + 8, 7, 1, GUI_DARK);
            display_draw_rect(x + 4, y + 11, 5, 1, GUI_DARK);
        }
    }
}

static void gui_browser_draw_tree(int x, int y, int w, int h,
                                  const char* path) {
    display_draw_rect(x, y, w, h, GUI_LIGHT);
    gui_draw_inset(x, y, w, h);

    display_draw_rect(x + 1, y + 1, w - 2, 17, GUI_GRAY);
    display_draw_text(x + 6, y + 2, "Directories", GUI_BLACK);

    int row_y = y + 22;
    int indent = 5;

    /* Root */
    display_draw_rect(x + indent, row_y + 3, 10, 9, 0xD6A500);
    display_draw_text(x + 22, row_y, "ROOT", GUI_BLUE);

    row_y += 20;

    /* Parse each component of the current path */
    char component[32];
    int pos = 0;

    while (*path && row_y + 16 < y + h) {
        if (*path == '/') {
            if (pos > 0) {
                component[pos] = '\0';

                display_draw_line(x + 10, row_y - 9,
                                  x + 10, row_y + 6, GUI_DARK);
                display_draw_line(x + 10, row_y + 6,
                                  x + 19, row_y + 6, GUI_DARK);

                display_draw_rect(x + 19, row_y + 2,
                                  11, 10, 0xD6A500);

                display_draw_text(x + 35, row_y,
                                  component, GUI_BLACK);

                row_y += 19;
                pos = 0;
            }
        } else if (pos < (int)sizeof(component) - 1) {
            component[pos++] = *path;
        }

        path++;
    }

    if (pos > 0 && row_y + 16 < y + h) {
        component[pos] = '\0';

        display_draw_line(x + 10, row_y - 9,
                          x + 10, row_y + 6, GUI_DARK);
        display_draw_line(x + 10, row_y + 6,
                          x + 19, row_y + 6, GUI_DARK);

        display_draw_rect(x + 19, row_y + 2,
                          11, 10, 0xD6A500);

        display_draw_text(x + 35, row_y,
                          component, GUI_BLUE);
    }
}


static void gui_draw_browser_view(int x, int y, int w, int h,
                                  uint32_t screen_width,
                                  uint32_t screen_height,
                                  const char* path,
                                  const DirectoryEntry* entries, int count,
                                  int selected, int scroll,
                                  int picker, int save_mode,
                                  const char* filename, int filename_cursor,
                                  int filename_focused, int caret_visible) {

    gui_draw_window(x, y, w, h, screen_width, screen_height);
    /* Title bar */
    display_draw_rect(x + 6, y + 3, w - 50, 18, GUI_BLUE);
    display_draw_text(x + 10, y + 5,
                      picker ? (save_mode ? "Save File" : "Open File") : "File Manager",
                      GUI_LIGHT);

    /* Menu bar */
    display_draw_rect(x + 9, y + 24, w - 18, 19, GUI_GRAY);

    const char* menus[] = {
        "File", "Disk", "Tree", "View",
        "Options", "Window", "Help"
    };

    int menu_x = x + 14;

    for (int i = 0; i < 7; i++) {
        display_draw_text(menu_x, y + 26, menus[i], GUI_BLACK);
        int length = 0;
        while (menus[i][length]) length++;
        menu_x += length * 9 + 13;
    }

    /* Toolbar */
    int toolbar_y = y + 44;

    display_draw_rect(x + 9, toolbar_y, w - 18, 24, GUI_GRAY);
    gui_draw_inset(x + 9, toolbar_y, w - 18, 24);

    /* Location field */
    display_draw_rect(x + 14, toolbar_y + 3, w - 100, 17,
                      GUI_LIGHT);
    gui_draw_inset(x + 14, toolbar_y + 3, w - 100, 17);

    display_draw_text(x + 19, toolbar_y + 5,
                      picker && save_mode && gui_browser_status[0]
                          ? gui_browser_status : path,
                      GUI_BLACK);

    /* Toolbar buttons */
    int tool_x = x + w - 80;

    gui_draw_button(tool_x, toolbar_y + 2, 20, 20);
    display_draw_text(tool_x + 5, toolbar_y + 4, "A", GUI_BLACK);

    gui_draw_button(tool_x + 24, toolbar_y + 2, 20, 20);
    display_draw_rect(tool_x + 29, toolbar_y + 7,
                      10, 2, GUI_BLACK);
    display_draw_rect(tool_x + 29, toolbar_y + 11,
                      10, 2, GUI_BLACK);

    /* Main content area */
    int content_y = y + GUI_BROWSER_CONTENT_Y;
    int content_h = h - GUI_BROWSER_BOTTOM_SPACE + 18;
    if (content_h < 18) content_h = 18;

    int tree_w = (w - 18) / 3;
    int tree_x = x + 9;

    int list_x = tree_x + tree_w + 4;
    int list_w = w - (list_x - x) - 9;

    gui_browser_draw_tree(tree_x, content_y,
                          tree_w, content_h, path);

    /* File listing */
    display_draw_rect(list_x, content_y, list_w, content_h,
                      GUI_LIGHT);
    gui_draw_inset(list_x, content_y, list_w, content_h);

    /* Column header */
    display_draw_rect(list_x + 1, content_y + 1,
                      list_w - 2, 17, GUI_GRAY);

    display_draw_text(list_x + 6, content_y + 2,
                      "Name", GUI_BLACK);

    display_draw_line(list_x + list_w - 1, content_y + 1,
                      list_x + list_w - 1, content_y + 18,
                      GUI_DARK);

    /* Entries */
    int rows = gui_browser_rows(h);
    int visible_count = gui_browser_visible_count(entries, count);

    int first_row_y = content_y + 18;

    for (int row = 0; row < rows; row++) {
        int entry_index = gui_browser_visible_entry(
            entries, count, scroll + row);

        if (entry_index < 0) break;

        const DirectoryEntry* entry = &entries[entry_index];
        int row_y = first_row_y + row * GUI_BROWSER_ROW_HEIGHT;

        if (entry_index == selected) {
            display_draw_rect(list_x + 1, row_y,
                              list_w - 2, GUI_BROWSER_ROW_HEIGHT,
                              GUI_BLUE);
        }

        uint32_t color = entry_index == selected
            ? GUI_LIGHT : GUI_BLACK;

        if (entry->file_type == DIRENT_TYPE_DIR &&
            entry_index != selected)
            color = GUI_BLUE;

        /* Icon */
        gui_browser_draw_icon(list_x + 5, row_y + 1, entry);

        /* Filename */
        char label[64];
        int length = 0;

        int max_length = (list_w - 34) / 9;
        if (max_length > 63) max_length = 63;

        while (entry->name[length] &&
               length < max_length &&
               length < 63) {
            label[length] = entry->name[length];
            length++;
        }

        label[length] = '\0';

        display_draw_text(list_x + 24, row_y + 1,
                          label, color);
    }

    if (visible_count == 0) {
        display_draw_text(list_x + 8, first_row_y + 2,
                          "(This folder is empty)", GUI_DARK);
    }


    /* Status bar / filename field */
    int status_y = y + h - 56;

    display_draw_rect(x + 8, status_y, w - 16, 18, GUI_GRAY);
    gui_draw_inset(x + 8, status_y, w - 16, 18);

    if (save_mode) {
        display_draw_text(x + 14, status_y + 2,
                        "Filename:", GUI_BLACK);

        display_draw_rect(x + 88, status_y + 2,
                        w - 112, 14, GUI_LIGHT);
        gui_draw_inset(x + 88, status_y + 2,
                    w - 112, 14);

        display_draw_text(x + 93, status_y + 3,
                        filename, GUI_BLACK);
        if (picker && filename_focused && caret_visible)
            display_draw_rect(x + 93 + filename_cursor * 9,
                              status_y + 3, 2u, 12u, GUI_BLACK);
    } else {
        char status[64];
        int status_pos = 0;

        int digits = visible_count;
        char number[12];
        int number_len = 0;

        if (digits == 0) {
            number[number_len++] = '0';
        } else {
            char reversed[12];

            while (digits > 0 && number_len < 11) {
                reversed[number_len++] = '0' + digits % 10;
                digits /= 10;
            }

            for (int i = 0; i < number_len; i++)
                number[i] = reversed[number_len - i - 1];
        }

        const char* prefix = "Objects: ";

        while (*prefix)
            status[status_pos++] = *prefix++;

        for (int i = 0; i < number_len; i++)
            status[status_pos++] = number[i];

        const char* suffix = " items";

        while (*suffix)
            status[status_pos++] = *suffix++;

        status[status_pos] = '\0';

        display_draw_text(x + 14, status_y + 2,
                        gui_browser_status[0]
                            ? gui_browser_status : status,
                        GUI_BLACK);
    }    /* Bottom buttons */
    int button_y = y + h - 30;

    gui_draw_button(x + 10, button_y, 58, 22);
    display_draw_text(x + 19, button_y + 4,
                      "Up", GUI_BLACK);

    gui_draw_button(x + 76, button_y, 70, 22);
    display_draw_text(x + 87, button_y + 4,
                    save_mode ? "Save" : "Open", GUI_BLACK);
    gui_draw_button(x + 154, button_y, 74, 22);
    display_draw_text(x + 161, button_y + 4,
                      picker ? "Cancel" : "Close", GUI_BLACK);
}


static void gui_draw_context_menu(int x, int y, int new_folder_only) {
    int height = new_folder_only ? 28 : 88;
    display_draw_rect(x, y, 112, height, GUI_GRAY);
    gui_draw_beveled_rect(x, y, 112, height, GUI_LIGHT, GUI_BLACK);
    if (new_folder_only) {
        display_draw_text(x + 10, y + 7, "New Folder", GUI_BLACK);
        return;
    }
    display_draw_text(x + 10, y + 7, "Open", GUI_BLACK);
    display_draw_text(x + 10, y + 26, "Copy", GUI_BLACK);
    display_draw_text(x + 10, y + 45, "Rename", GUI_BLACK);
    display_draw_text(x + 10, y + 64, "Delete", GUI_BLACK);
}

static void gui_draw_rename_dialog(int screen_width, int screen_height,
                                   const char* name, int create_folder,
                                   int name_cursor, int caret_visible) {
    int x = screen_width / 2 - 150;
    int y = screen_height / 2 - 65;
    display_draw_rect(x, y, 300, 130, GUI_GRAY);
    gui_draw_beveled_rect(x, y, 300, 130, GUI_LIGHT, GUI_BLACK);
    display_draw_text(x + 12, y + 12,
                      create_folder ? "New folder" : "Rename item",
                      GUI_BLACK);
    display_draw_rect(x + 12, y + 42, 276, 22, GUI_LIGHT);
    gui_draw_beveled_rect(x + 12, y + 42, 276, 22, GUI_DARK, GUI_LIGHT);
    display_draw_text(x + 17, y + 46, name, GUI_BLACK);
    if (caret_visible)
        display_draw_rect(x + 17 + name_cursor * 9, y + 46,
                          2u, 14u, GUI_BLACK);
    gui_draw_button(x + 172, y + 92, 52, 24);
    display_draw_text(x + 183, y + 97, "OK", GUI_BLACK);
    gui_draw_button(x + 230, y + 92, 58, 24);
    display_draw_text(x + 235, y + 97, "Cancel", GUI_BLACK);
}

static void gui_draw_save_as_dialog(int screen_width, int screen_height,
                                    const char* filename) {
    int x = screen_width / 2 - 130;
    int y = screen_height / 2 - 65;

    display_draw_rect(x, y, 260, 130, GUI_GRAY);
    gui_draw_beveled_rect(x, y, 260, 130, GUI_LIGHT, GUI_BLACK);

    display_draw_text(x + 12, y + 12, "Save As", GUI_BLACK);
    display_draw_text(x + 12, y + 40, "Filename:", GUI_BLACK);

    display_draw_rect(x + 12, y + 58, 236, 22, GUI_LIGHT);
    gui_draw_beveled_rect(x + 12, y + 58, 236, 22, GUI_DARK, GUI_LIGHT);

    display_draw_text(x + 17, y + 62, filename, GUI_BLACK);

    display_draw_rect(x + 155, y + 94, 40, 24, GUI_GRAY);
    gui_draw_beveled_rect(x + 155, y + 94, 40, 24, GUI_LIGHT, GUI_DARK);
    display_draw_text(x + 164, y + 99, "Save", GUI_BLACK);

    display_draw_rect(x + 200, y + 94, 48, 24, GUI_GRAY);
    gui_draw_beveled_rect(x + 200, y + 94, 48, 24, GUI_LIGHT, GUI_DARK);
    display_draw_text(x + 205, y + 99, "Cancel", GUI_BLACK);
}
void gui_run_test_window(void) {
    char* video = display_text_buffer();
    display_hide_mouse(video);

    uint32_t screen_width = 0;
    uint32_t screen_height = 0;
    uint32_t pitch = 0;
    uint32_t bpp = 0;
    display_get_framebuffer_info(&screen_width, &screen_height, &pitch, &bpp);
    if (screen_width == 0u || screen_height == 0u || bpp == 0u) {
        return;
    }
    music_player_close();
    gui_browser_cached_path[0] = '\0';
    gui_browser_status[0] = '\0';
    png_release(&gui_desktop_wallpaper);

    GuiWindow windows[GUI_MAX_WINDOWS];
    for (int i = 0; i < GUI_MAX_WINDOWS; i++) {
        png_release(&gui_images[i]);
        windows[i].used = 0;
        documents[i].length = 0;
        documents[i].cursor = 0;
        documents[i].text[0] = '\0';
        documents[i].filename[0] = '\0';
        documents[i].modified = 0;
        windows[i].browser_path[0] = '\0';
        windows[i].browser_selected = -1;
        windows[i].browser_scroll = 0;
        windows[i].image_path[0] = '\0';
        windows[i].image_status[0] = '\0';
        windows[i].music_path[0] = '\0';
        windows[i].music_status[0] = '\0';
    }
    int active = 0;
    int next_z = 1;
    int dragging = 0;
    int resizing = 0;
    int music_seek_dragging = 0;
    int music_volume_dragging = 0;
    int drag_dx = 0;
    int drag_dy = 0;
    int resize_start_x = 0;
    int resize_start_y = 0;
    int resize_start_w = 0;
    int resize_start_h = 0;
    int start_menu_open = 0;
    int wallpaper_menu_open = 0;
    int wallpaper_selection = 0;
    char wallpaper_status[24] = "";
    int cursor_blink_counter = 0;
    int cursor_visible = 1;
    int applications_menu_open = 0;
    int file_menu_open = 0;
    int save_as_open = 0;
    char save_as_name[64] = "";
    int open_dialog = 0;
    int picker_save_mode = 0;    char picker_path[256] = "/";
    int picker_selected = -1;
    int picker_scroll = 0;
    int picker_w = screen_width < 476 ? (int)screen_width - 16 : 460;
    int picker_h = screen_height < 356 ? (int)screen_height - 16 : 340;
    int picker_x = ((int)screen_width - picker_w) / 2;
    int picker_y = ((int)screen_height - picker_h) / 2;
    int picker_dragging = 0;
    int picker_resizing = 0;
    int picker_drag_dx = 0;
    int picker_drag_dy = 0;
    int picker_resize_start_x = 0;
    int picker_resize_start_y = 0;
    int picker_resize_start_w = 0;
    int picker_resize_start_h = 0;
    int context_open = 0;
    int context_x = 0;
    int context_y = 0;
    int context_window = -1;
    int context_entry = -1;
    int context_picker = 0;
    int rename_open = 0;
    int create_folder_open = 0;
    char rename_name[64] = "";
    int rename_length = 0;
    int save_as_length = 0;
    int rename_cursor = 0;
    int save_as_cursor = 0;
    unsigned int gui_frame = 0;
    unsigned int last_click_frame = 0;
    int last_click_picker = 0;
    int last_click_window = -1;
    int last_click_entry = -1;
    int last_click_valid = 0;
    char last_click_path[256] = "";
    int shift = 0;
    int ctrl = 0;
    int extended_key = 0;
    int mouse_x = (int)screen_width / 2;
    int mouse_y = (int)screen_height / 2;

    while (1) {
        music_player_update();
        gui_frame++;
        cursor_blink_counter++;
        if (cursor_blink_counter >= 9) {
            cursor_blink_counter = 0;
            cursor_visible = !cursor_visible;
        }
        MouseState mouse;
        unsigned char scancode;

        display_draw_rect(0u, 0u, screen_width, screen_height, 0x000000);
        gui_draw_desktop_wallpaper(screen_width, screen_height);
        gui_draw_topbar(screen_width);
        for (int z = 1; z < next_z; z++) {
            for (int i = 0; i < GUI_MAX_WINDOWS; i++) {
                if (windows[i].used && windows[i].z == z) {
                    if (windows[i].type == 0)
                        gui_draw_window(windows[i].x, windows[i].y,windows[i].w, windows[i].h,screen_width, screen_height);
                    else if (windows[i].type == 1) {
                        gui_draw_notepad(windows[i].x, windows[i].y,windows[i].w, windows[i].h,screen_width, screen_height,&documents[i], i == active && cursor_visible &&
                                          !open_dialog && !rename_open);
                        if (i == active && file_menu_open)
                            gui_draw_file_menu(windows[i].x, windows[i].y);
                    } else if (windows[i].type == 2) {
                        gui_draw_terminal(windows[i].x, windows[i].y,windows[i].w, windows[i].h,screen_width, screen_height, &terminals[i], i == active && cursor_visible &&
                                           !open_dialog && !rename_open);
                    } else if (windows[i].type == 3) {
                        gui_browser_reload(windows[i].browser_path);
                        gui_draw_browser_view(
                            windows[i].x, windows[i].y, windows[i].w,
                            windows[i].h, screen_width, screen_height,
                            windows[i].browser_path, gui_browser_entries,
                            gui_browser_entry_count,
                            windows[i].browser_selected,
                            windows[i].browser_scroll, 0, 0, "", 0, 0, 0);
                    } else if (windows[i].type == 4) {
                        gui_draw_image_view(
                            windows[i].x, windows[i].y, windows[i].w,
                            windows[i].h, screen_width, screen_height,
                            &windows[i], &gui_images[i]);
                        if (i == active && file_menu_open)
                            gui_draw_image_file_menu(windows[i].x,
                                                     windows[i].y);
                    } else if (windows[i].type == 5) {
                        gui_draw_music_player(
                            windows[i].x, windows[i].y, windows[i].w,
                            windows[i].h, screen_width, screen_height,
                            &windows[i]);
                        if (i == active && file_menu_open)
                            gui_draw_image_file_menu(windows[i].x,
                                                     windows[i].y);
                    }
                }
            }
        }
        gui_draw_start_menu(start_menu_open);
        gui_draw_applications_menu(applications_menu_open);
        gui_draw_wallpaper_menu(wallpaper_menu_open, wallpaper_selection,
                                wallpaper_status);
        if (context_open)
            gui_draw_context_menu(context_x, context_y, context_entry < 0);
        if (rename_open)
            gui_draw_rename_dialog(screen_width, screen_height, rename_name,
                                   create_folder_open, rename_cursor, cursor_visible);
        if (open_dialog) {
            gui_browser_reload(picker_path);
            gui_draw_browser_view(picker_x, picker_y, picker_w, picker_h,
                                  screen_width, screen_height, picker_path,
                                  gui_browser_entries, gui_browser_entry_count,
                                  picker_selected, picker_scroll, 1, picker_save_mode, save_as_name,
                                  save_as_cursor, picker_save_mode, cursor_visible);
        }
        gui_draw_cursor(mouse_x, mouse_y);
        display_present_framebuffer();

        if (mouse_poll_state(&mouse)) {
            mouse_x = mouse.x;
            mouse_y = mouse.y;
            if (active >= 0 && windows[active].used &&
                windows[active].type == 3 && mouse.wheel_delta != 0 &&
                !open_dialog && !rename_open) {
                GuiWindow* browser = &windows[active];
                gui_browser_reload(browser->browser_path);
                browser->browser_scroll += mouse.wheel_delta > 0 ? -2 : 2;
                int max_scroll = gui_browser_visible_count(
                    gui_browser_entries, gui_browser_entry_count) -
                    gui_browser_rows(browser->h);
                if (max_scroll < 0) max_scroll = 0;
                if (browser->browser_scroll < 0) browser->browser_scroll = 0;
                if (browser->browser_scroll > max_scroll)
                    browser->browser_scroll = max_scroll;
                context_open = 0;
            } else if (open_dialog && mouse.wheel_delta != 0) {
                gui_browser_reload(picker_path);
                picker_scroll += mouse.wheel_delta > 0 ? -2 : 2;
                int max_scroll = gui_browser_visible_count(
                    gui_browser_entries, gui_browser_entry_count) -
                    gui_browser_rows(picker_h);
                if (max_scroll < 0) max_scroll = 0;
                if (picker_scroll < 0) picker_scroll = 0;
                if (picker_scroll > max_scroll) picker_scroll = max_scroll;
            }

            if ((mouse.changed_buttons & 2u) && (mouse.buttons & 2u) &&
                !rename_open) {
                context_open = 0;
                if (open_dialog) {
                    gui_browser_reload(picker_path);
                    int row = gui_browser_row_at(
                        picker_x, picker_y, picker_w, picker_h, picker_scroll,
                        mouse_x, mouse_y, gui_browser_entries,
                        gui_browser_entry_count);
                    if (row < 0 && gui_browser_list_contains(
                            picker_x, picker_y, picker_w, picker_h,
                            mouse_x, mouse_y)) {
                        context_picker = 1;
                        context_window = -1;
                        context_entry = -1;
                        context_x = mouse_x + 2;
                        context_y = mouse_y + 2;
                        if (context_x + 112 > (int)screen_width)
                            context_x = (int)screen_width - 112;
                        if (context_y + (row < 0 ? 28 : 88) >
                            (int)screen_height)
                            context_y = (int)screen_height -
                                        (row < 0 ? 28 : 88);
                        context_open = 1;
                    }
                } else {
                    for (int z = next_z - 1; z >= 1; z--) {
                        int hit = -1;
                        for (int i = 0; i < GUI_MAX_WINDOWS; i++) {
                            if (windows[i].used && windows[i].z == z &&
                                gui_rect_contains(mouse_x, mouse_y,
                                    windows[i].x, windows[i].y,
                                    windows[i].w, windows[i].h)) {
                                hit = i;
                                break;
                            }
                        }
                        if (hit < 0) continue;
                        if (windows[hit].type == 3) {
                            active = hit;
                            windows[hit].z = next_z++;
                            gui_browser_reload(windows[hit].browser_path);
                            int row = gui_browser_row_at(
                                windows[hit].x, windows[hit].y,
                                windows[hit].w, windows[hit].h,
                                windows[hit].browser_scroll, mouse_x, mouse_y,
                                gui_browser_entries, gui_browser_entry_count);
                            if (row >= 0 || gui_browser_list_contains(
                                    windows[hit].x, windows[hit].y,
                                    windows[hit].w, windows[hit].h,
                                    mouse_x, mouse_y)) {
                                context_picker = 0;
                                context_window = hit;
                                context_entry = row;
                                if (row >= 0)
                                    windows[hit].browser_selected = row;
                                context_x = mouse_x + 2;
                                context_y = mouse_y + 2;
                                if (context_x + 112 > (int)screen_width)
                                    context_x = (int)screen_width - 112;
                                if (context_y + (row < 0 ? 28 : 88) >
                                    (int)screen_height)
                                    context_y = (int)screen_height -
                                                (row < 0 ? 28 : 88);
                                context_open = 1;
                            }
                        }
                        break;
                    }
                }
            }

            if ((mouse.changed_buttons & 1u) &&
                (mouse.buttons & 1u)) {
                if (rename_open) {
                    int dialog_x = (int)screen_width / 2 - 150;
                    int dialog_y = (int)screen_height / 2 - 65;
                    if (gui_rect_contains(mouse_x, mouse_y,
                                          dialog_x + 172, dialog_y + 92, 52, 24)) {
                        if (create_folder_open) {
                            const char* directory = context_picker
                                ? picker_path : windows[context_window].browser_path;
                            int created = gui_browser_create_folder(
                                directory, rename_name);
                            gui_browser_cached_path[0] = '\0';
                            gui_browser_reload(directory);
                            str_copy(gui_browser_status,
                                     created ? "Folder created"
                                             : "Create folder failed",
                                     sizeof(gui_browser_status));
                        } else {
                            gui_browser_apply_rename(windows, context_window,
                                                     context_entry, rename_name);
                        }
                        rename_open = 0;
                        create_folder_open = 0;
                    } else if (gui_rect_contains(mouse_x, mouse_y,
                                                 dialog_x + 230, dialog_y + 92, 58, 24)) {
                        rename_open = 0;
                        create_folder_open = 0;
                    } else if (gui_rect_contains(mouse_x, mouse_y,
                                                 dialog_x + 12, dialog_y + 42, 276, 22)) {
                        int pos = (mouse_x - (dialog_x + 17) + 4) / 9;
                        if (pos < 0) pos = 0;
                        if (pos > rename_length) pos = rename_length;
                        rename_cursor = pos;
                        cursor_visible = 1;
                        cursor_blink_counter = 0;
                    }
                }

                    else if (open_dialog && !context_open) {
                        int button_y = picker_y + picker_h - 30;

                        if (gui_rect_contains(mouse_x, mouse_y,
                                              picker_x + picker_w - 14,
                                              picker_y + picker_h - 14, 14, 14)) {
                            picker_resizing = 1;
                            picker_resize_start_x = mouse_x;
                            picker_resize_start_y = mouse_y;
                            picker_resize_start_w = picker_w;
                            picker_resize_start_h = picker_h;
                        }
                        else if (gui_rect_contains(mouse_x, mouse_y,
                                                   picker_x, picker_y,
                                                   picker_w - 42, 22)) {
                            picker_dragging = 1;
                            picker_drag_dx = mouse_x - picker_x;
                            picker_drag_dy = mouse_y - picker_y;
                        }
                        else if (gui_rect_contains(mouse_x, mouse_y,
                                            picker_x + 10, button_y, 58, 22)) {
                            gui_browser_parent(picker_path);
                            picker_selected = -1;
                            picker_scroll = 0;
                            gui_browser_cached_path[0] = '\0';
                            gui_browser_status[0] = '\0';
                        }
                        else if (gui_rect_contains(mouse_x, mouse_y,
                                                picker_x + 76, button_y, 70, 22)) {

                            if (picker_save_mode) {
                                gui_browser_reload(picker_path);

                                if (picker_selected >= 0 &&
                                    picker_selected < gui_browser_entry_count &&
                                    gui_browser_entries[picker_selected].file_type
                                        == DIRENT_TYPE_DIR) {

                                    gui_browser_activate(
                                        picker_path, &picker_selected,
                                        &picker_scroll, windows, &active,
                                        &next_z, screen_width, screen_height);

                                } else if (active >= 0 &&
                                        windows[active].used &&
                                        windows[active].type == 1) {

                                    char target[256];

                                    if (gui_browser_join_path(
                                            target, picker_path, save_as_name)) {

                                        if (gui_save_as_document(active, target)) {
                                            open_dialog = 0;
                                            save_as_open = 0;
                                            picker_save_mode = 0;
                                        } else {
                                            str_copy(gui_browser_status,
                                                    "Could not save file",
                                                    sizeof(gui_browser_status));
                                        }
                                    } else {
                                        str_copy(gui_browser_status,
                                                "Path is too long",
                                                sizeof(gui_browser_status));
                                    }
                                }
                            } else {
                                if (gui_browser_activate(
                                        picker_path, &picker_selected,
                                        &picker_scroll, windows, &active,
                                        &next_z, screen_width, screen_height)) {
                                    open_dialog = 0;
                                }
                            }
                        }
                        else if (gui_rect_contains(mouse_x, mouse_y,
                                                picker_x + 154, button_y, 74, 22)) {
                            open_dialog = 0;
                            save_as_open = 0;
                            picker_save_mode = 0;
                        }
                        else if (picker_save_mode &&
                                 gui_rect_contains(mouse_x, mouse_y,
                                     picker_x + 88, picker_y + picker_h - 54,
                                     picker_w - 112, 14)) {
                            int pos = (mouse_x - (picker_x + 93) + 4) / 9;
                            if (pos < 0) pos = 0;
                            if (pos > save_as_length) pos = save_as_length;
                            save_as_cursor = pos;
                            cursor_visible = 1;
                            cursor_blink_counter = 0;
                        }
                        else {
                            int row = gui_browser_row_at(
                                picker_x, picker_y, picker_w, picker_h,
                                picker_scroll, mouse_x, mouse_y,
                                gui_browser_entries, gui_browser_entry_count);

                            if (row >= 0) {
                                gui_browser_reload(picker_path);
                                int is_folder = gui_browser_entries[row].file_type
                                    == DIRENT_TYPE_DIR;
                                int is_double = gui_browser_register_click(
                                    gui_frame, 1, -1, row, picker_path,
                                    &last_click_frame, &last_click_picker,
                                    &last_click_window, &last_click_entry,
                                    last_click_path, &last_click_valid);
                                picker_selected = row;
                                if (is_folder && is_double)
                                    gui_browser_activate(
                                        picker_path, &picker_selected,
                                        &picker_scroll, windows, &active,
                                        &next_z, screen_width, screen_height);
                            }
                        }
                    }
                    else if (context_open) {
                    int item = (mouse_y - context_y - 4) / 19;
                    if (!context_picker && context_window >= 0 &&
                        context_window < GUI_MAX_WINDOWS &&
                        windows[context_window].used)
                        gui_browser_reload(
                            windows[context_window].browser_path);
                    if (context_picker)
                        gui_browser_reload(picker_path);
                    if (context_entry < 0 &&
                        gui_rect_contains(mouse_x, mouse_y, context_x,
                                          context_y, 112, 28)) {
                        create_folder_open = 1;
                        rename_length = 0;
                        rename_cursor = 0;
                        rename_name[0] = '\0';
                        if (context_picker)
                            picker_selected = -1;
                        else if (context_window >= 0 &&
                                 context_window < GUI_MAX_WINDOWS)
                            windows[context_window].browser_selected = -1;
                        rename_open = 1;
                        context_open = 0;
                    } else if (!context_picker &&
                        context_window >= 0 &&
                        context_window < GUI_MAX_WINDOWS &&
                        windows[context_window].used &&
                        gui_rect_contains(mouse_x, mouse_y,
                                          context_x, context_y, 112, 88) &&
                        context_entry >= 0 &&
                        context_entry < gui_browser_entry_count) {
                        GuiWindow* browser = &windows[context_window];
                        if (item == 0) {
                            active = context_window;
                            if (gui_browser_activate(
                                    browser->browser_path,
                                    &browser->browser_selected,
                                    &browser->browser_scroll,
                                    windows, &active, &next_z,
                                    screen_width, screen_height)) {
                                context_open = 0;
                            } else {
                                context_open = 0;
                            }
                        } else if (item == 1) {
                            int copied = gui_browser_copy_entry(
                                browser->browser_path,
                                &gui_browser_entries[context_entry]);
                            gui_browser_cached_path[0] = '\0';
                            gui_browser_reload(browser->browser_path);
                            str_copy(gui_browser_status,
                                     copied ? "Copied" : "Copy failed",
                                     sizeof(gui_browser_status));
                            context_open = 0;
                        } else if (item == 2) {
                            create_folder_open = 0;
                            rename_length = 0;
                            while (gui_browser_entries[context_entry].name[rename_length] &&
                                   rename_length < (int)sizeof(rename_name) - 1) {
                                rename_name[rename_length] =
                                    gui_browser_entries[context_entry].name[rename_length];
                                rename_length++;
                            }
                            rename_name[rename_length] = '\0';
                            rename_cursor = rename_length;
                            rename_open = 1;
                            context_open = 0;
                        } else if (item == 3) {
                            char target[256];
                            int deleted = gui_browser_join_path(
                                target, browser->browser_path,
                                gui_browser_entries[context_entry].name) &&
                                vfs_unlink(target) == 0;
                            gui_browser_cached_path[0] = '\0';
                            gui_browser_reload(browser->browser_path);
                            str_copy(gui_browser_status,
                                     deleted ? "Deleted" : "Delete failed",
                                     sizeof(gui_browser_status));
                            context_open = 0;
                        } else {
                            context_open = 0;
                        }
                    } else {
                        context_open = 0;
                    }
                }
                else {
                if (gui_rect_contains(mouse_x, mouse_y, 8, 10, 82, 28)) {
                    start_menu_open = !start_menu_open;
                    applications_menu_open = 0;
                    wallpaper_menu_open = 0;
                } else if (gui_rect_contains(mouse_x, mouse_y, 224, 10, 126, 28)) {
                    applications_menu_open = !applications_menu_open;
                    start_menu_open = 0;
                    wallpaper_menu_open = 0;
                } else if (gui_rect_contains(mouse_x, mouse_y, 480, 10,
                                             112, 28)) {
                    wallpaper_menu_open = !wallpaper_menu_open;
                    start_menu_open = 0;
                    applications_menu_open = 0;
                } else if (wallpaper_menu_open) {
                    if (gui_rect_contains(mouse_x, mouse_y, 480,
                                          GUI_TOPBAR_HEIGHT, 150, 96)) {
                        int selection =
                            (mouse_y - GUI_TOPBAR_HEIGHT - 4) / 22;
                        if (selection >= 0 && selection < 4) {
                            if (gui_select_wallpaper(selection)) {
                                wallpaper_selection = selection;
                                wallpaper_status[0] = '\0';
                                wallpaper_menu_open = 0;
                            } else {
                                str_copy(wallpaper_status, "Load failed",
                                         sizeof(wallpaper_status));
                            }
                        }
                    } else {
                        wallpaper_menu_open = 0;
                    }
                } else if (applications_menu_open &&
                           gui_rect_contains(mouse_x, mouse_y, 220,
                               GUI_TOPBAR_HEIGHT, 176, 128)) {
                    int app_type = mouse_y < GUI_TOPBAR_HEIGHT + 24 ? 1 :
                                   mouse_y < GUI_TOPBAR_HEIGHT + 48 ? 2 :
                                   mouse_y < GUI_TOPBAR_HEIGHT + 72 ? 3 :
                                   mouse_y < GUI_TOPBAR_HEIGHT + 96 ? 4 : 5;
                    file_menu_open = 0;
                    if (app_type == 5) {
                        if (gui_create_music_window(
                                windows, &active, &next_z,
                                screen_width, screen_height) >= 0) {
                            cursor_visible = 1;
                            cursor_blink_counter = 0;
                        }
                    } else {
                        for (int i = 0; i < GUI_MAX_WINDOWS; i++) {
                            if (!windows[i].used) {
                                windows[i].used = 1;
                                windows[i].type = app_type;
                                windows[i].x = 100 + i * 18;
                                windows[i].y = 80 + i * 18;
                                windows[i].w = 480;
                                windows[i].h = 320;
                                windows[i].maximized = 0;
                                windows[i].z = next_z++;
                                if (app_type == 1) {
                                    documents[i].length = 0;
                                    documents[i].cursor = 0;
                                    documents[i].text[0] = '\0';
                                    documents[i].modified = 0;
                                    documents[i].filename[0] = '\0';
                                } else if (app_type == 2) {
                                    terminals[i].input_length = 0;
                                    terminals[i].input[0] = '\0';
                                    terminals[i].output_length = 0;
                                    terminals[i].output[0] = '\0';
                                } else if (app_type == 3) {
                                    str_copy(windows[i].browser_path, "/",
                                             sizeof(windows[i].browser_path));
                                    windows[i].browser_selected = -1;
                                    windows[i].browser_scroll = 0;
                                } else {
                                    windows[i].image_path[0] = '\0';
                                    windows[i].image_status[0] = '\0';
                                }
                                active = i;
                                cursor_visible = 1;
                                cursor_blink_counter = 0;
                                break;
                            }
                        }
                    }
                    applications_menu_open = 0;
                }
                else if (applications_menu_open) {
                    applications_menu_open = 0;
                } else if (start_menu_open) {
                    if (gui_rect_contains(mouse_x, mouse_y, 8,GUI_TOPBAR_HEIGHT, 176, 72)) {
                        if (mouse_y < GUI_TOPBAR_HEIGHT + 38) {
                            for (int i = 0; i < GUI_MAX_WINDOWS; i++) {
                                if (!windows[i].used) {
                                    windows[i].used = 1;
                                    windows[i].type = 0;
                                    windows[i].x = 100 + i * 18;
                                    windows[i].y = 80 + i * 18;
                                    windows[i].w = 320;
                                    windows[i].h = 200;
                                    windows[i].maximized = 0;
                                    windows[i].z = next_z++;
                                    active = i;
                                    break;
                                }
                            }
                        } else {
                            break;
                        }
                    }
                    start_menu_open = 0;
                } else {
                    start_menu_open = 0;
                    active = -1;
                    for (int z = next_z - 1; z >= 1 && active < 0; z--) {
                        for (int i = GUI_MAX_WINDOWS - 1; i >= 0; i--) {
                            if (!windows[i].used || windows[i].z != z) continue;
                            GuiWindow* w = &windows[i];
                            if (gui_rect_contains(mouse_x, mouse_y,
                                                  w->x, w->y, w->w, w->h)) {
                                active = i;
                                w->z = next_z++;
                                if (w->type == 1) {
                                    cursor_visible = 1;
                                    cursor_blink_counter = 0;
                                }
                            }
                        }
                    }
                    if (active >= 0) {
                        GuiWindow* w = &windows[active];
                        int close_hit = gui_rect_contains(mouse_x, mouse_y,
                                                          w->x + w->w - 20,
                                                          w->y + 4, 16, 14);
                        int max_hit = gui_rect_contains(mouse_x, mouse_y,
                                                        w->x + w->w - 38,
                                                        w->y + 4, 16, 14);
                        int resize_hit = !w->maximized &&
                                         gui_rect_contains(mouse_x, mouse_y,
                                                           w->x + w->w - 14,
                                                           w->y + w->h - 14, 14, 14);
                        int title_hit = gui_rect_contains(mouse_x, mouse_y,w->x, w->y, w->w, 22);
                        int file_button_hit = w->type == 1 && gui_rect_contains(mouse_x, mouse_y,w->x + 9, w->y + 24, 40, 18);
                        int file_dropdown_hit = w->type == 1 && file_menu_open &&gui_rect_contains(mouse_x, mouse_y,w->x + 9, w->y + 42, 112, 116);
                        int image_file_button_hit = w->type == 4 &&
                            gui_rect_contains(mouse_x, mouse_y, w->x + 9,
                                              w->y + 24, 40, 18);
                        int image_file_dropdown_hit = w->type == 4 &&
                            file_menu_open &&
                            gui_rect_contains(mouse_x, mouse_y, w->x + 9,
                                              w->y + 42, 112, 32);
                        int music_file_button_hit = w->type == 5 &&
                            gui_rect_contains(mouse_x, mouse_y, w->x + 9,
                                              w->y + 24, 40, 18);
                        int music_file_dropdown_hit = w->type == 5 &&
                            file_menu_open &&
                            gui_rect_contains(mouse_x, mouse_y, w->x + 9,
                                              w->y + 42, 112, 32);
                        if (w->type == 3 && !close_hit && !max_hit &&
                            !resize_hit && !title_hit) {
                            int button_y = w->y + w->h - 30;
                            if (gui_rect_contains(mouse_x, mouse_y,
                                                  w->x + 10, button_y, 58, 22)) {
                                gui_browser_parent(w->browser_path);
                                w->browser_selected = -1;
                                w->browser_scroll = 0;
                                gui_browser_cached_path[0] = '\0';
                                gui_browser_status[0] = '\0';
                            } else if (gui_rect_contains(mouse_x, mouse_y,
                                                         w->x + 76, button_y, 70, 22)) {
                                gui_browser_activate(
                                    w->browser_path, &w->browser_selected,
                                    &w->browser_scroll, windows, &active,
                                    &next_z, screen_width, screen_height);
                            } else if (gui_rect_contains(mouse_x, mouse_y,
                                                         w->x + 154, button_y, 74, 22)) {
                                w->used = 0;
                            } else {
                                gui_browser_reload(w->browser_path);
                                int row = gui_browser_row_at(
                                    w->x, w->y, w->w, w->h,
                                    w->browser_scroll, mouse_x, mouse_y,
                                    gui_browser_entries, gui_browser_entry_count);
                                if (row >= 0) {
                                    int is_folder = gui_browser_entries[row].file_type
                                        == DIRENT_TYPE_DIR;
                                    int is_double = gui_browser_register_click(
                                        gui_frame, 0, active, row, w->browser_path,
                                        &last_click_frame, &last_click_picker,
                                        &last_click_window, &last_click_entry,
                                        last_click_path, &last_click_valid);
                                    w->browser_selected = row;
                                    gui_browser_status[0] = '\0';
                                    if (is_folder && is_double)
                                        gui_browser_activate(
                                            w->browser_path,
                                            &w->browser_selected,
                                            &w->browser_scroll, windows,
                                            &active, &next_z, screen_width,
                                            screen_height);
                                }
                            }
                        } else if (image_file_dropdown_hit) {
                            open_dialog = 1;
                            picker_save_mode = 0;
                            save_as_open = 0;
                            str_copy(picker_path, "/", sizeof(picker_path));
                            picker_selected = -1;
                            picker_scroll = 0;
                            gui_browser_cached_path[0] = '\0';
                            gui_browser_status[0] = '\0';
                            file_menu_open = 0;
                        } else if (music_file_dropdown_hit) {
                            open_dialog = 1;
                            picker_save_mode = 0;
                            save_as_open = 0;
                            str_copy(picker_path, "/", sizeof(picker_path));
                            picker_selected = -1;
                            picker_scroll = 0;
                            gui_browser_cached_path[0] = '\0';
                            gui_browser_status[0] = '\0';
                            file_menu_open = 0;
                        } else if (file_dropdown_hit) {
                            int item_y = mouse_y - (w->y + 42);
                            if (item_y < 24) {
                                for (int i = 0; i < GUI_MAX_WINDOWS; i++) {
                                    if (!windows[i].used) {
                                        windows[i].used = 1;
                                        windows[i].type = 1;
                                        windows[i].x = 100 + i * 18;
                                        windows[i].y = 80 + i * 18;
                                        windows[i].w = 320;
                                        windows[i].h = 200;
                                        windows[i].maximized = 0;
                                        windows[i].z = next_z++;
                                        documents[i].length = 0;
                                        documents[i].cursor = 0;
                                        documents[i].text[0] = '\0';
                                        documents[i].filename[0] = '\0';
                                        active = i;
                                        cursor_visible = 1;
                                        cursor_blink_counter = 0;
                                        documents[i].modified = 0;
                                        break;
                                    }
                                }
                            } else if (item_y < 48) {
                                /* Open */
                                open_dialog = 1;
                                picker_save_mode = 0;
                                save_as_open = 0;

                                str_copy(picker_path, "/", sizeof(picker_path));
                                picker_selected = -1;
                                picker_scroll = 0;

                                gui_browser_cached_path[0] = '\0';
                                gui_browser_status[0] = '\0';

                            } else if (item_y < 72) {
                                /* Save */
                                if (documents[active].filename[0] != '\0') {
                                    gui_save_document(active);
                                } else {
                                    /* Unsaved document: use Save As */
                                    open_dialog = 1;
                                    picker_save_mode = 1;
                                    save_as_open = 1;

                                    save_as_length = 0;
                                    save_as_cursor = 0;
                                    save_as_name[0] = '\0';

                                    str_copy(picker_path, "/", sizeof(picker_path));
                                    picker_selected = -1;
                                    picker_scroll = 0;

                                    gui_browser_cached_path[0] = '\0';
                                    gui_browser_status[0] = '\0';
                                }

                            } else {
                                /* Save As */
                                open_dialog = 1;
                                picker_save_mode = 1;
                                save_as_open = 1;

                                save_as_length = 0;
                                save_as_cursor = 0;
                                save_as_name[0] = '\0';

                                str_copy(picker_path, "/", sizeof(picker_path));
                                picker_selected = -1;
                                picker_scroll = 0;

                                gui_browser_cached_path[0] = '\0';
                                gui_browser_status[0] = '\0';
                            }
                        file_menu_open = 0;
                        } else if (file_button_hit) {
                            file_menu_open = !file_menu_open;
                        } else if (image_file_button_hit) {
                            file_menu_open = !file_menu_open;
                        } else if (music_file_button_hit) {
                            file_menu_open = !file_menu_open;
                        } else if (file_menu_open) {
                            file_menu_open = 0;
                        }
                        else if (w->type == 5 && !close_hit && !max_hit &&
                                 !resize_hit && !title_hit) {
                            int seek_x;
                            int seek_y;
                            int seek_width;
                            gui_music_seek_geometry(
                                w->x, w->y, w->w, w->h,
                                &seek_x, &seek_y, &seek_width);
                            int controls_y = w->y + w->h - 53;
                            int volume_x = gui_music_volume_x(w->x, w->w);
                            if (gui_rect_contains(mouse_x, mouse_y,
                                                  seek_x - 2, seek_y - 7,
                                                  seek_width + 4, 32)) {
                                music_seek_dragging = 1;
                                music_volume_dragging = 0;
                                gui_music_seek_to_mouse(
                                    w->x, w->y, w->w, w->h, mouse_x);
                            } else if (gui_rect_contains(
                                           mouse_x, mouse_y, volume_x,
                                           controls_y + 3,
                                           GUI_MUSIC_VOLUME_WIDTH, 28)) {
                                music_volume_dragging = 1;
                                music_seek_dragging = 0;
                                gui_music_volume_to_mouse(
                                    w->x, w->w, mouse_x);
                            } else {
                                for (int button = 0; button < 3; button++) {
                                    int button_x = gui_music_button_x(
                                        w->x, button);
                                    if (!gui_rect_contains(
                                            mouse_x, mouse_y, button_x,
                                            controls_y,
                                            GUI_MUSIC_BUTTON_WIDTH,
                                            GUI_MUSIC_BUTTON_HEIGHT)) {
                                        continue;
                                    }
                                    music_seek_dragging = 0;
                                    music_volume_dragging = 0;
                                    if (button == 0) {
                                        gui_music_step(-1);
                                    } else if (button == 1) {
                                        MusicPlayerStatus status;
                                        music_player_get_status(&status);
                                        if (status.state ==
                                            MUSIC_PLAYER_PLAYING)
                                            music_player_pause();
                                        else
                                            music_player_play();
                                    } else {
                                        gui_music_step(1);
                                    }
                                    break;
                                }
                            }
                        }
                        else if (close_hit) {
                            if (w->type == 4) png_release(&gui_images[active]);
                            if (w->type == 5) music_player_close();
                            w->used = 0;
                        }
                        else if (max_hit) {
                            if (w->maximized) {
                                w->x = w->restore_x;
                                w->y = w->restore_y;
                                w->w = w->restore_w;
                                w->h = w->restore_h;
                                w->maximized = 0;
                            } else {
                                w->restore_x = w->x;
                                w->restore_y = w->y;
                                w->restore_w = w->w;
                                w->restore_h = w->h;
                                w->x = 0;
                                w->y = GUI_TOPBAR_HEIGHT;
                                w->w = (int)screen_width;
                                w->h = (int)screen_height - GUI_TOPBAR_HEIGHT;
                                w->maximized = 1;
                            }
                        } else if (resize_hit) {
                            resizing = 1;
                            resize_start_x = mouse_x;
                            resize_start_y = mouse_y;
                            resize_start_w = w->w;
                            resize_start_h = w->h;
                        } else if (title_hit) {
                            dragging = 1;
                            drag_dx = mouse_x - w->x;
                            drag_dy = mouse_y - w->y;
                        }
                    }
                }
            }
        }
            if ((mouse.changed_buttons & 1u) &&
                !(mouse.buttons & 1u)) {
                dragging = 0;
                resizing = 0;
                music_seek_dragging = 0;
                music_volume_dragging = 0;
                picker_dragging = 0;
                picker_resizing = 0;
            }
            if (active >= 0 && dragging && !windows[active].maximized && (mouse.buttons & 1u)) {
                GuiWindow* w = &windows[active];
                w->x = mouse_x - drag_dx;
                w->y = mouse_y - drag_dy;
                if (w->x < 0) w->x = 0;
                if (w->y < GUI_TOPBAR_HEIGHT) w->y = GUI_TOPBAR_HEIGHT;
                if (w->x + w->w > (int)screen_width) w->x = (int)screen_width - w->w;
                if (w->y + w->h > (int)screen_height) w->y = (int)screen_height - w->h;
            }
            if (active >= 0 && resizing && (mouse.buttons & 1u)) {
                GuiWindow* w = &windows[active];
                w->w = resize_start_w + mouse_x - resize_start_x;
                w->h = resize_start_h + mouse_y - resize_start_y;
                int min_width = w->type == 5 ? 420 : 180;
                int min_height = w->type == 5 ? 190 : 120;
                if (w->w < min_width) w->w = min_width;
                if (w->h < min_height) w->h = min_height;
                if (w->x + w->w > (int)screen_width) w->w = (int)screen_width - w->x;
                if (w->y + w->h > (int)screen_height) w->h = (int)screen_height - w->y;
            }
            if (active >= 0 && windows[active].used &&
                windows[active].type == 5 && !open_dialog &&
                (mouse.buttons & 1u)) {
                if (music_seek_dragging)
                    gui_music_seek_to_mouse(
                        windows[active].x, windows[active].y,
                        windows[active].w, windows[active].h, mouse_x);
                if (music_volume_dragging)
                    gui_music_volume_to_mouse(
                        windows[active].x, windows[active].w, mouse_x);
            }
            if (open_dialog && picker_dragging && (mouse.buttons & 1u)) {
                picker_x = mouse_x - picker_drag_dx;
                picker_y = mouse_y - picker_drag_dy;
                if (picker_x < 0) picker_x = 0;
                if (picker_y < GUI_TOPBAR_HEIGHT) picker_y = GUI_TOPBAR_HEIGHT;
                if (picker_x + picker_w > (int)screen_width)
                    picker_x = (int)screen_width - picker_w;
                if (picker_y + picker_h > (int)screen_height)
                    picker_y = (int)screen_height - picker_h;
            }
            if (open_dialog && picker_resizing && (mouse.buttons & 1u)) {
                picker_w = picker_resize_start_w + mouse_x - picker_resize_start_x;
                picker_h = picker_resize_start_h + mouse_y - picker_resize_start_y;
                if (picker_w < 300) picker_w = 300;
                if (picker_h < 220) picker_h = 220;
                if (picker_x + picker_w > (int)screen_width)
                    picker_w = (int)screen_width - picker_x;
                if (picker_y + picker_h > (int)screen_height)
                    picker_h = (int)screen_height - picker_y;
            }
        }
        if (keyboard_pop_scancode(&scancode)) {
            int was_extended = extended_key;
            if (scancode == 0xE0) 
                extended_key = 1;
            else if (extended_key)
                extended_key = 0;
            else if (scancode == 0x01) {
                if (rename_open) {
                    rename_open = 0;
                    create_folder_open = 0;
                }
                else if (open_dialog) {
                    open_dialog = 0;
                    save_as_open = 0;
                    picker_save_mode = 0;
                }
                else if (context_open) {
                    context_open = 0;
                }
                else {
                    break;
                }
            }
            if (was_extended) {
                if (!(scancode & 0x80) && rename_open &&
                    (scancode == 0x4B || scancode == 0x4D)) {
                    if (scancode == 0x4B && rename_cursor > 0) rename_cursor--;
                    if (scancode == 0x4D && rename_cursor < rename_length) rename_cursor++;
                    cursor_visible = 1;
                    cursor_blink_counter = 0;
                    scancode = 0xFF;
                } else if (!(scancode & 0x80) && open_dialog && picker_save_mode &&
                           (scancode == 0x4B || scancode == 0x4D)) {
                    if (scancode == 0x4B && save_as_cursor > 0) save_as_cursor--;
                    if (scancode == 0x4D && save_as_cursor < save_as_length) save_as_cursor++;
                    cursor_visible = 1;
                    cursor_blink_counter = 0;
                    scancode = 0xFF;
                } else if (!(scancode & 0x80) && !rename_open && !open_dialog &&
                    active >= 0 && windows[active].used &&
                    windows[active].type == 1) {
                    GuiDocument* doc = &documents[active];

                    int max_columns = (windows[active].w - 32) / 9;
                    if (max_columns > 127) max_columns = 127;

                    if (max_columns > 0) {
                        int row;
                        int column;
                        gui_get_cursor_position(doc, max_columns, &row, &column);

                        cursor_visible = 1;
                        cursor_blink_counter = 0;
                        if (scancode == 0x4B && doc->cursor > 0) {
                            doc->cursor--;
                        } else if (scancode == 0x4D && doc->cursor < doc->length) {
                            doc->cursor++;
                        } else if (scancode == 0x48 && row > 0) {
                            doc->cursor = gui_get_cursor_index(
                                doc, max_columns, row - 1, column);
                        } else if (scancode == 0x50) {
                            doc->cursor = gui_get_cursor_index(
                                doc, max_columns, row + 1, column);
                        }
                    }
                }
                scancode = 0xFF;
            }
            if (scancode == 0x2A || scancode == 0x36) 
                shift = 1;
            else if (scancode == 0xAA || scancode == 0xB6) 
                shift = 0;
            else if (scancode == 0x1D)
                ctrl = 1;
            else if (scancode == 0x9D)
                ctrl = 0;
            else if (ctrl && scancode == 0x1F) {
                if (active >= 0 && windows[active].used &&
                    windows[active].type == 1) {

                    if (documents[active].filename[0] != '\0') {
                        gui_save_document(active);
                    } else {
                        open_dialog = 1;
                        picker_save_mode = 1;
                        save_as_open = 1;

                        save_as_length = 0;
                        save_as_cursor = 0;
                        save_as_name[0] = '\0';

                        str_copy(picker_path, "/", sizeof(picker_path));
                        picker_selected = -1;
                        picker_scroll = 0;

                        gui_browser_cached_path[0] = '\0';
                        gui_browser_status[0] = '\0';
                    }
                }
            }
            else if (!(scancode & 0x80) && scancode == 0x39 &&
                     !rename_open && !open_dialog && active >= 0 &&
                     windows[active].used && windows[active].type == 5) {
                MusicPlayerStatus status;
                music_player_get_status(&status);
                if (status.state == MUSIC_PLAYER_PLAYING)
                    music_player_pause();
                else
                    music_player_play();
            }
            else if (rename_open && !(scancode & 0x80)) {
                cursor_visible = 1;
                cursor_blink_counter = 0;
                if (scancode == 0x0E) {
                    if (rename_cursor > 0) {
                        for (int j = rename_cursor - 1; j < rename_length - 1; j++)
                            rename_name[j] = rename_name[j + 1];
                        rename_cursor--;
                        rename_length--;
                        rename_name[rename_length] = '\0';
                    }
                } else if (scancode == 0x1C) {
                    if (create_folder_open) {
                        const char* directory = context_picker
                            ? picker_path : windows[context_window].browser_path;
                        int created = gui_browser_create_folder(directory, rename_name);
                        gui_browser_cached_path[0] = '\0';
                        gui_browser_reload(directory);
                        str_copy(gui_browser_status, created ? "Folder created" : "Create folder failed", sizeof(gui_browser_status));
                    } else {
                        gui_browser_apply_rename(windows, context_window, context_entry, rename_name);
                    }
                    rename_open = 0;
                    create_folder_open = 0;
                } else {
                    char c = scancode_to_char(scancode, shift);
                    if (c >= 32 && c <= 126 && rename_length < (int)sizeof(rename_name) - 1) {
                        for (int j = rename_length; j > rename_cursor; j--)
                            rename_name[j] = rename_name[j - 1];
                        rename_name[rename_cursor++] = c;
                        rename_length++;
                        rename_name[rename_length] = '\0';
                    }
                }
            }
            else if (open_dialog && !(scancode & 0x80)) {
                if (picker_save_mode) {
                    if (scancode == 0x0E) {
                        if (save_as_cursor > 0) {
                            for (int j = save_as_cursor - 1; j < save_as_length - 1; j++)
                                save_as_name[j] = save_as_name[j + 1];
                            save_as_cursor--;
                            save_as_length--;
                            save_as_name[save_as_length] = '\0';
                        }
                    }
                    else if (scancode == 0x1C) {
                        gui_browser_reload(picker_path);
                        if (picker_selected >= 0 &&
                            picker_selected < gui_browser_entry_count &&
                            gui_browser_entries[picker_selected].file_type ==
                                DIRENT_TYPE_DIR) {
                            gui_browser_activate(
                                picker_path, &picker_selected, &picker_scroll,
                                windows, &active, &next_z, screen_width,
                                screen_height);
                        } else if (active >= 0 && windows[active].used &&
                            windows[active].type == 1 &&
                            save_as_name[0] != '\0') {

                            char target[256];

                            if (gui_browser_join_path(
                                    target, picker_path, save_as_name)) {

                                if (gui_save_as_document(active, target)) {
                                    open_dialog = 0;
                                    save_as_open = 0;
                                    picker_save_mode = 0;
                                } else {
                                    str_copy(gui_browser_status,
                                            "Could not save file",
                                            sizeof(gui_browser_status));
                                }
                            }
                        }
                    }
                    else {
                        char c = scancode_to_char(scancode, shift);

                        if (c >= 32 && c <= 126 &&
                            save_as_length < (int)sizeof(save_as_name) - 1) {
                            for (int j = save_as_length; j > save_as_cursor; j--)
                                save_as_name[j] = save_as_name[j - 1];
                            save_as_name[save_as_cursor++] = c;
                            save_as_length++;
                            save_as_name[save_as_length] = '\0';
                        }
                    }
                }
                else {
                    if (scancode == 0x0E) {
                        gui_browser_parent(picker_path);
                        picker_selected = -1;
                        picker_scroll = 0;
                        gui_browser_cached_path[0] = '\0';
                    }
                    else if (scancode == 0x1C &&
                            gui_browser_activate(
                                picker_path, &picker_selected,
                                &picker_scroll, windows, &active,
                                &next_z, screen_width, screen_height)) {
                        open_dialog = 0;
                    }
                }
            }            else if (!(scancode & 0x80) && active >= 0 && windows[active].used && windows[active].type == 2) {
                GuiTerminal* terminal = &terminals[active];
                cursor_visible = 1;
                cursor_blink_counter = 0;
                if (scancode == 0x0E) {
                    if (terminal->input_length > 0) {
                        terminal->input_length--;
                        terminal->input[terminal->input_length] = '\0';
                    }
                } else if (scancode == 0x1C) {
                    gui_terminal_execute(terminal);
                } else {
                    char c = scancode_to_char(scancode, shift);
                    if (c >= 32 && c <= 126 &&
                        terminal->input_length < GUI_TERMINAL_INPUT_CAPACITY - 1) {
                        terminal->input[terminal->input_length] = c;
                        terminal->input_length++;
                        terminal->input[terminal->input_length] = '\0';
                    }
                }
            }
            else if (!(scancode & 0x80) && active >= 0 && windows[active].used && windows[active].type == 1) {
                cursor_visible = 1;
                cursor_blink_counter = 0;
                GuiDocument* doc = &documents[active];
                if (scancode == 0x0E) {
                    if (doc->cursor > 0) {
                        doc->cursor--;
                        doc->length--;
                        for (int j = doc->cursor; j < doc->length; j++) 
                            doc->text[j] = doc->text[j + 1];
                        doc->text[doc->length] = '\0';
                        doc->modified = 1;
                }
                } else if (scancode == 0x1C) {
                    if (doc->length < GUI_TEXT_CAPACITY - 1) {
                        for (int j = doc->length; j > doc->cursor; j--) 
                            doc->text[j] = doc->text[j - 1];
                        doc->text[doc->cursor] = '\n';
                        doc->cursor++;
                        doc->length++;
                        doc->text[doc->length] = '\0';
                        doc->modified = 1;
                    }
                } else {
                    char c = scancode_to_char(scancode, shift);
                    if (c >= 32 && c <= 126 && doc->length < GUI_TEXT_CAPACITY - 1) {
                        for (int j = doc->length; j > doc->cursor; j--) 
                            doc->text[j] = doc->text[j - 1];
                        doc->text[doc->cursor] = c;
                        doc->cursor++;
                        doc->length++;
                        doc->text[doc->length] = '\0';
                        doc->modified = 1;
                    }   
                }
            }
        }
    asm volatile("hlt");
    }
    music_player_close();
    for (int i = 0; i < GUI_MAX_WINDOWS; i++)
        png_release(&gui_images[i]);
    png_release(&gui_desktop_wallpaper);
    display_clear_framebuffer();
    display_flush_framebuffer();
    display_sync_live_screen(video);
    display_refresh_mouse(video);
}