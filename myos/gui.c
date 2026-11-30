#include "kernel.h"
#include "include/display.h"
#include "filesystem_new.h"

#define GUI_GRAY 0xC0C0C0
#define GUI_DARK 0x808080
#define GUI_LIGHT 0xFFFFFF
#define GUI_BLACK 0x000000
#define GUI_DESKTOP 0x008080
#define GUI_BLUE 0x000080
#define GUI_TOPBAR_HEIGHT 48
#define GUI_MAX_WINDOWS 8
#define GUI_TEXT_CAPACITY 2048
#define GUI_WALLPAPER_CAPACITY 12288
#define GUI_TERMINAL_INPUT_CAPACITY 2048
#define GUI_TERMINAL_OUTPUT_CAPACITY 8192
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
} GuiWindow;

typedef struct {
    char text[GUI_TEXT_CAPACITY];
    char filename[64];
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
static char gui_wallpaper[GUI_WALLPAPER_CAPACITY];
static int gui_wallpaper_length = 0;

extern int fs_runtime_ensure_newfs(void);

static void gui_load_wallpaper(void) {
    gui_wallpaper_length = 0;

    if (!fs_runtime_ensure_newfs()) return;

    int fd = vfs_open("/nixon.txt", FS_O_READ);
    if (fd < 0) return;

    int count = vfs_read(fd, gui_wallpaper,
                         GUI_WALLPAPER_CAPACITY - 1);

    vfs_close(fd);

    if (count <= 0) return;

    gui_wallpaper[count] = '\0';
    gui_wallpaper_length = count;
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
         command[4] == ' ')) {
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
static int gui_save_as_document(int index, const char* filename) {
    GuiDocument* doc = &documents[index];

    if (filename[0] == '\0') return 0;

    char path[80];
    int len = 0;

    while (filename[len] != '\0' && len < 59) {
        path[len] = filename[len];
        len++;
    }

    path[len] = '\0';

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
    while (doc->filename[old_length] != '\0' && old_length < 63)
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
    int h = 64;

    display_draw_rect(x, y, w, h, GUI_GRAY);
    gui_draw_beveled_rect(x, y, w, h, GUI_LIGHT, GUI_BLACK);

    display_draw_text(x + 10, y + 9, "Notepad", GUI_BLACK);
    display_draw_text(x + 10, y + 33, "Terminal", GUI_BLACK);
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

    gui_draw_button(wx + 16, wy + h - 34, 96, 20);
    gui_draw_button(wx + 116, wy + h - 34, 96, 20);
    display_draw_text((uint32_t)(wx + 38), (uint32_t)(wy + h - 30),
                      "OK", GUI_BLACK);
    display_draw_text((uint32_t)(wx + 128), (uint32_t)(wy + h - 30),
                      "Cancel", GUI_BLACK);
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
static void gui_draw_open_dialog(int screen_width, int screen_height,const char* filename) {
    int x = screen_width / 2 - 130;
    int y = screen_height / 2 - 65;

    display_draw_rect(x, y, 260, 130, GUI_GRAY);
    gui_draw_beveled_rect(x, y, 260, 130, GUI_LIGHT, GUI_BLACK);

    display_draw_text(x + 12, y + 12, "Open", GUI_BLACK);
    display_draw_text(x + 12, y + 40, "Filename:", GUI_BLACK);

    display_draw_rect(x + 12, y + 58, 236, 22, GUI_LIGHT);
    gui_draw_beveled_rect(x + 12, y + 58, 236, 22, GUI_DARK, GUI_LIGHT);

    display_draw_text(x + 17, y + 62, filename, GUI_BLACK);

    display_draw_rect(x + 155, y + 94, 40, 24, GUI_GRAY);
    gui_draw_beveled_rect(x + 155, y + 94, 40, 24, GUI_LIGHT, GUI_DARK);
    display_draw_text(x + 164, y + 99, "Open", GUI_BLACK);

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
    gui_load_wallpaper();

    GuiWindow windows[GUI_MAX_WINDOWS];
    for (int i = 0; i < GUI_MAX_WINDOWS; i++) {
        windows[i].used = 0;
        documents[i].length = 0;
        documents[i].cursor = 0;
        documents[i].text[0] = '\0';
        documents[i].filename[0] = '\0';
        documents[i].modified = 0;
    }
    int active = 0;
    int next_z = 1;
    windows[0].used = 1;
    windows[0].type = 0;
    windows[0].x = (int)screen_width / 4;
    windows[0].y = (int)screen_height / 4;
    windows[0].w = 320;
    windows[0].h = 200;
    if (windows[0].w > (int)screen_width) windows[0].w = (int)screen_width;
    if (windows[0].h > (int)screen_height) windows[0].h = (int)screen_height;
    windows[0].maximized = 0;
    windows[0].z = next_z++;
    int dragging = 0;
    int resizing = 0;
    int drag_dx = 0;
    int drag_dy = 0;
    int resize_start_x = 0;
    int resize_start_y = 0;
    int resize_start_w = 0;
    int resize_start_h = 0;
    int start_menu_open = 0;
    int cursor_blink_counter = 0;
    int cursor_visible = 1;
    int applications_menu_open = 0;
    int file_menu_open = 0;
    int save_as_open = 0;
    char save_as_name[64] = "";
    int open_dialog = 0;
    char open_name[64] = "";
    int open_length = 0;
    int save_as_length = 0;
    int shift = 0;
    int ctrl = 0;
    int extended_key = 0;
    int mouse_x = (int)screen_width / 2;
    int mouse_y = (int)screen_height / 2;

    while (1) {
        cursor_blink_counter++;
        if (cursor_blink_counter >= 9) {
            cursor_blink_counter = 0;
            cursor_visible = !cursor_visible;
        }
        MouseState mouse;
        unsigned char scancode;

        display_draw_rect(0u, 0u, screen_width, screen_height, 0x000000);
        if (gui_wallpaper_length > 0)
            display_draw_ascii_wallpaper(gui_wallpaper,(uint32_t)gui_wallpaper_length,0x00FF00);
        gui_draw_topbar(screen_width);
        for (int z = 1; z < next_z; z++) {
            for (int i = 0; i < GUI_MAX_WINDOWS; i++) {
                if (windows[i].used && windows[i].z == z) {
                    if (windows[i].type == 0)
                        gui_draw_window(windows[i].x, windows[i].y,windows[i].w, windows[i].h,screen_width, screen_height);
                    else if (windows[i].type == 1) {
                        gui_draw_notepad(windows[i].x, windows[i].y,windows[i].w, windows[i].h,screen_width, screen_height,&documents[i], i == active && cursor_visible);
                        if (i == active && file_menu_open)
                            gui_draw_file_menu(windows[i].x, windows[i].y);
                    } else if (windows[i].type == 2) {
                        gui_draw_terminal(windows[i].x, windows[i].y,windows[i].w, windows[i].h,screen_width, screen_height, &terminals[i], i == active && cursor_visible);
                    }
                }
            }
        }
        gui_draw_start_menu(start_menu_open);
        gui_draw_applications_menu(applications_menu_open);
        if (save_as_open)
            gui_draw_save_as_dialog(screen_width, screen_height, save_as_name);
        if (open_dialog)
            gui_draw_open_dialog(screen_width, screen_height, open_name);
        gui_draw_cursor(mouse_x, mouse_y);
        display_present_framebuffer();

        if (mouse_poll_state(&mouse)) {
            mouse_x = mouse.x;
            mouse_y = mouse.y;

            if ((mouse.changed_buttons & 1u) &&
                (mouse.buttons & 1u)) {
                if (save_as_open) {
                    int dialog_x = (int)screen_width / 2 - 130;
                    int dialog_y = (int)screen_height / 2 - 65;
                    if (gui_rect_contains(mouse_x, mouse_y,dialog_x + 155, dialog_y + 94, 40, 24)) {
                        if (active >= 0 && windows[active].used && windows[active].type == 1) {
                            if (gui_save_as_document(active, save_as_name))
                                save_as_open = 0;
                        }
                    } else if (gui_rect_contains(mouse_x, mouse_y,dialog_x + 200, dialog_y + 94, 48, 24)) {
                        save_as_open = 0;
                    }
                }
                else if (open_dialog) {
                    int dialog_x = (int)screen_width / 2 - 130;
                    int dialog_y = (int)screen_height / 2 - 65;

                    if (gui_rect_contains(mouse_x, mouse_y,dialog_x + 155, dialog_y + 94,40, 24)) {
                        if (gui_open_document_window(windows,&active,&next_z,screen_width,screen_height,open_name))
                            open_dialog = 0;
                    } else if (gui_rect_contains(mouse_x, mouse_y,dialog_x + 200, dialog_y + 94,48, 24)) {
                        open_dialog = 0;
                    }
                }
                else {
                if (gui_rect_contains(mouse_x, mouse_y, 8, 10, 82, 28)) {
                    start_menu_open = !start_menu_open;
                    applications_menu_open = 0;
                } else if (gui_rect_contains(mouse_x, mouse_y, 224, 10, 126, 28)) {
                    applications_menu_open = !applications_menu_open;
                    start_menu_open = 0;
                } else if (applications_menu_open &&gui_rect_contains(mouse_x, mouse_y, 220, GUI_TOPBAR_HEIGHT, 176, 64)) {
                    int app_type = mouse_y < GUI_TOPBAR_HEIGHT + 32 ? 1 : 2;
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
                            } else {
                                terminals[i].input_length = 0;
                                terminals[i].input[0] = '\0';
                                terminals[i].output_length = 0;
                                terminals[i].output[0] = '\0';
                            }
                            active = i;
                            cursor_visible = 1;
                            cursor_blink_counter = 0;
                            break;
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
                        if (file_dropdown_hit) {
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
                                open_dialog = 1;
                                open_length = 0;
                                open_name[0] = '\0';
                            } else if (item_y < 72) {
                                if (documents[active].filename[0] != '\0')
                                    gui_save_document(active);
                                else {
                                    save_as_open = 1;
                                    save_as_length = 0;
                                    save_as_name[0] = '\0';
                                }
                            } else {
                                save_as_open = 1;
                                save_as_length = 0;
                                save_as_name[0] = '\0';
                            }
                        file_menu_open = 0;
                        } else if (file_button_hit) {
                            file_menu_open = !file_menu_open;
                        } else if (file_menu_open) {
                            file_menu_open = 0;
                        }
                        else if (close_hit)
                            w->used = 0;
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
                if (w->w < 180) w->w = 180;
                if (w->h < 120) w->h = 120;
                if (w->x + w->w > (int)screen_width) w->w = (int)screen_width - w->x;
                if (w->y + w->h > (int)screen_height) w->h = (int)screen_height - w->y;
            }
        }
        if (keyboard_pop_scancode(&scancode)) {
            int was_extended = extended_key;
            if (scancode == 0xE0) 
                extended_key = 1;
            else if (extended_key)
                extended_key = 0;
            else if (scancode == 0x01) {
                if (save_as_open)
                    save_as_open = 0;
                else
                    break;
            }
            if (was_extended) {
                if (!(scancode & 0x80) &&
                    active >= 0 && windows[active].used &&
                    windows[active].type == 1 &&!save_as_open && !open_dialog) {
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
                    if (documents[active].filename[0] != '\0')
                        gui_save_document(active);
                    else {
                        save_as_open = 1;
                        save_as_length = 0;
                        save_as_name[0] = '\0';
                    }
                }
            }
            else if (save_as_open && !(scancode & 0x80)) {
                if (scancode == 0x0E) {
                    if (save_as_length > 0) {
                        save_as_length--;
                        save_as_name[save_as_length] = '\0';
                    }
                } else if (scancode != 0x1C) {
                    char c = scancode_to_char(scancode, shift);

                    if (c >= 32 && c <= 126 &&
                        save_as_length < 63) {
                        save_as_name[save_as_length] = c;
                        save_as_length++;
                        save_as_name[save_as_length] = '\0';
                    }
                }
            }
            else if (open_dialog && !(scancode & 0x80)) {
                if (scancode == 0x0E) {
                    if (open_length > 0) {
                        open_length--;
                        open_name[open_length] = '\0';
                    }
                } else if (scancode != 0x1C) {
                    char c = scancode_to_char(scancode, shift);
                    if (c >= 32 && c <= 126 && open_length < 63) {
                        open_name[open_length] = c;
                        open_length++;
                        open_name[open_length] = '\0';
                    }
                }
            }
            else if (!(scancode & 0x80) && active >= 0 && windows[active].used && windows[active].type == 2) {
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
    display_clear_framebuffer();
    display_flush_framebuffer();
    display_sync_live_screen(video);
    display_refresh_mouse(video);
}
