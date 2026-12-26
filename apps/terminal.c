#include "kernel.h"

/* GOROS Terminal Uygulaması */

#define TERMINAL_MAX_LINES 128
#define TERMINAL_LINE_LEN  96
#define TERMINAL_INPUT_LEN 80

typedef struct
{
    char lines[TERMINAL_MAX_LINES][TERMINAL_LINE_LEN];
    int line_count;
    int scroll_offset; /* 0 = en yeni satirlar */
    char input[TERMINAL_INPUT_LEN];
    int input_length;
} terminal_state_t;

static void terminal_push_line(terminal_state_t* state, const char* line)
{
    if (state->line_count >= TERMINAL_MAX_LINES)
    {
        for (int i = 1; i < TERMINAL_MAX_LINES; i++)
            memcpy(state->lines[i - 1], state->lines[i], TERMINAL_LINE_LEN);
        state->line_count = TERMINAL_MAX_LINES - 1;
    }

    strncpy(state->lines[state->line_count], line, TERMINAL_LINE_LEN - 1);
    state->lines[state->line_count][TERMINAL_LINE_LEN - 1] = '\0';
    state->line_count++;

    /* Kullanici eski ciktiyi inceliyorsa yeni satir eklenince gorunumu koru. */
    if (state->scroll_offset > 0)
    {
        state->scroll_offset++;
        int max_scroll = state->line_count - 1;
        if (state->scroll_offset > max_scroll) state->scroll_offset = max_scroll;
    }
}

static void terminal_execute(terminal_state_t* state, const char* command)
{
    while (*command == ' ')
        command++;

    if (*command == '\0')
        return;

    if (strcmp(command, "help") == 0)
    {
        terminal_push_line(state, "Komutlar: help, clear, version, uname, ls, cat, echo,");
        terminal_push_line(state, "          ps, uptime, theme, whoami, users, reboot, shutdown");
    }
    else if (strcmp(command, "clear") == 0)
    {
        state->line_count = 0;
        state->scroll_offset = 0;
    }
    else if (strcmp(command, "version") == 0 || strcmp(command, "uname") == 0)
    {
        terminal_push_line(state, "GOROS 2.4 x86_64");
    }
    else if (strcmp(command, "ls") == 0)
    {
        vfs_node_t* entries[32];
        int count = vfs_list("/", entries, 32);

        if (count <= 0)
        {
            terminal_push_line(state, "(empty)");
        }
        else
        {
            char line[TERMINAL_LINE_LEN];
            line[0] = '\0';

            for (int i = 0; i < count; i++)
            {
                if (strlen(line) + strlen(entries[i]->name) + 3 >= sizeof(line))
                {
                    terminal_push_line(state, line);
                    line[0] = '\0';
                }

                strcat(line, entries[i]->name);

                if (entries[i]->type == VFS_TYPE_DIRECTORY)
                    strcat(line, "/");

                strcat(line, "  ");
            }

            if (line[0] != '\0')
                terminal_push_line(state, line);
        }
    }
    else if (strncmp(command, "cat ", 4) == 0)
    {
        const char* path = command + 4;

        while (*path == ' ')
            path++;

        vfs_node_t* node = vfs_lookup(path);

        if (node == NULL)
        {
            char line[TERMINAL_LINE_LEN];
            snprintf(line, sizeof(line), "File not found: %s", path);
            terminal_push_line(state, line);
        }
        else if (node->type == VFS_TYPE_DIRECTORY)
        {
            terminal_push_line(state, "Hedef bir dizin.");
        }
        else
        {
            char buffer[256];
            int read = vfs_read(node, buffer, sizeof(buffer) - 1, 0);

            if (read <= 0)
            {
                terminal_push_line(state, "(empty file)");
            }
            else
            {
                buffer[read] = '\0';
                char* line_start = buffer;

                for (int i = 0; i <= read; i++)
                {
                    if (buffer[i] == '\n' || buffer[i] == '\0')
                    {
                        buffer[i] = '\0';

                        if (line_start[0] != '\0')
                            terminal_push_line(state, line_start);

                        line_start = buffer + i + 1;
                    }
                }
            }
        }
    }
    else if (strncmp(command, "echo ", 5) == 0)
    {
        terminal_push_line(state, command + 5);
    }
    else if (strcmp(command, "ps") == 0)
    {
        char line[TERMINAL_LINE_LEN];

        for (uint32_t i = 0; i < PROCESS_MAX; i++)
        {
            process_t* process = process_get_by_index(i);

            if (process == NULL || process->state == PROCESS_STATE_UNUSED)
                continue;

            snprintf(line, sizeof(line), "PID %u  %s  %s",
                     process->pid, process->name, process_state_name(process->state));
            terminal_push_line(state, line);
        }
    }
    else if (strcmp(command, "uptime") == 0)
    {
        char line[TERMINAL_LINE_LEN];
        uint64_t seconds = scheduler_get_ticks() / 1000;
        snprintf(line, sizeof(line), "Calisma suresi: %llu sn (%llu ms)",
                 seconds, scheduler_get_ticks());
        terminal_push_line(state, line);
    }
    else if (strcmp(command, "theme") == 0)
    {
        terminal_push_line(state, theme_get_mode() == THEME_MODE_DARK
                                     ? "Theme: dark"
                                     : "Theme: light");
    }
    else if (strcmp(command, "theme dark") == 0)
    {
        theme_set_mode(THEME_MODE_DARK);
        terminal_push_line(state, "Theme set to dark.");
    }
    else if (strcmp(command, "theme light") == 0)
    {
        theme_set_mode(THEME_MODE_LIGHT);
        terminal_push_line(state, "Theme set to light.");
    }
    else if (strcmp(command, "whoami") == 0)
    {
        char line[TERMINAL_LINE_LEN];
        snprintf(line, sizeof(line), "User: %s", security_current_user());
        terminal_push_line(state, line);
    }
    else if (strcmp(command, "users") == 0)
    {
        char line[TERMINAL_LINE_LEN];
        snprintf(line, sizeof(line), "Registered users: %u",
                 security_get_user_count());
        terminal_push_line(state, line);
    }
    else if (strcmp(command, "reboot") == 0)
    {
        terminal_push_line(state, "Restarting...");
        compositor_render();
        power_reboot();
    }
    else if (strcmp(command, "shutdown") == 0)
    {
        terminal_push_line(state, "Shutting down...");
        compositor_render();
        power_shutdown();
    }
    else
    {
        char line[TERMINAL_LINE_LEN];
        snprintf(line, sizeof(line), "Unknown command: %s", command);
        terminal_push_line(state, line);
    }
}

static void terminal_draw(gui_window_t* window)
{
    terminal_state_t* state = (terminal_state_t*)window->user_data;
    int32_t ox = window->x;
    int32_t oy = window->y + GUI_TITLEBAR_HEIGHT;
    uint32_t height = window->height - GUI_TITLEBAR_HEIGHT;

    graphics_fill_rect(ox, oy, window->width, height, 0xFF000000U);

    int32_t text_top = oy + 10;
    int32_t text_bottom = oy + (int32_t)height - 34;
    int visible_lines = (text_bottom > text_top) ? (text_bottom - text_top) / 14 : 1;
    if (visible_lines < 1) visible_lines = 1;
    int max_scroll = state->line_count - visible_lines;
    if (max_scroll < 0) max_scroll = 0;
    if (state->scroll_offset > max_scroll) state->scroll_offset = max_scroll;
    int first_line = state->line_count - visible_lines - state->scroll_offset;
    if (first_line < 0) first_line = 0;
    int last_line = first_line + visible_lines;
    if (last_line > state->line_count) last_line = state->line_count;

    int32_t y = text_top;
    for (int i = first_line; i < last_line; i++)
    {
        graphics_draw_string(ox + 10, y, state->lines[i], 0xFFFFFFFFU, 0, 1);
        y += 14;
    }

    if (state->line_count > visible_lines)
    {
        char scroll_info[48];
        snprintf(scroll_info, sizeof(scroll_info), "%d/%d lines", first_line + 1, state->line_count);
        graphics_draw_string(ox + (int32_t)window->width - 100,
                             oy + (int32_t)height - 42, scroll_info, 0xFFB0B0B0U, 0, 1);
    }

    int32_t input_y = oy + (int32_t)height - 24;

    graphics_fill_rect(ox + 4, input_y - 4, window->width - 8, 22, 0xFF0A0A0AU);
    graphics_draw_rect(ox + 4, input_y - 4, window->width - 8, 22, 0xFF3A3A3AU);

    char prompt[TERMINAL_INPUT_LEN + 16];
    snprintf(prompt, sizeof(prompt), "goros> %s_", state->input);
    graphics_draw_string(ox + 10, input_y, prompt, 0xFFFFFFFFU, 0, 1);
}

static void terminal_key(gui_window_t* window, char key)
{
    terminal_state_t* state = (terminal_state_t*)window->user_data;

    if (key == '\n' || key == '\r')
    {
        char echo[TERMINAL_LINE_LEN];
        snprintf(echo, sizeof(echo), "goros> %s", state->input);
        terminal_push_line(state, echo);

        terminal_execute(state, state->input);
        state->input[0] = '\0';
        state->input_length = 0;
    }
    else if (key == '\b')
    {
        if (state->input_length > 0)
        {
            state->input_length--;
            state->input[state->input_length] = '\0';
        }
    }
    else if (key >= 32 && key <= 126)
    {
        if (state->input_length < TERMINAL_INPUT_LEN - 1)
        {
            state->input[state->input_length++] = key;
            state->input[state->input_length] = '\0';
        }
    }

    compositor_invalidate();
}

static void terminal_scroll(gui_window_t* window, int32_t x, int32_t y, int8_t wheel)
{
    terminal_state_t* state = (terminal_state_t*)window->user_data;
    if (state == NULL || wheel == 0) return;
    if (x < 4 || x >= (int32_t)window->width - 4 || y < 8 ||
        y >= (int32_t)window->height - GUI_TITLEBAR_HEIGHT - 30)
        return;

    int32_t height = (int32_t)window->height - GUI_TITLEBAR_HEIGHT;
    int visible = (height > 44) ? (height - 44) / 14 : 1;
    if (visible < 1) visible = 1;
    int max_scroll = state->line_count - visible;
    if (max_scroll < 0) max_scroll = 0;

    int next = state->scroll_offset + (int)wheel * 3;
    if (next < 0) next = 0;
    if (next > max_scroll) next = max_scroll;
    if (next != state->scroll_offset)
    {
        state->scroll_offset = next;
        compositor_invalidate();
    }
}

static gui_cursor_shape_t terminal_cursor(gui_window_t* window, int32_t x, int32_t y)
{
    if (x >= 4 && x < (int32_t)window->width - 4 &&
        y >= 4 && y < (int32_t)window->height - GUI_TITLEBAR_HEIGHT - 4)
        return GUI_CURSOR_IBEAM;
    return GUI_CURSOR_ARROW;
}

static void terminal_close(gui_window_t* window)
{
    kfree(window->user_data);
    window->user_data = NULL;
}

gui_window_t* terminal_open(void)
{
    terminal_state_t* state = (terminal_state_t*)kcalloc(1, sizeof(terminal_state_t));

    if (state == NULL)
        return NULL;

    terminal_push_line(state, "GOROS 2.4 Terminal");
    terminal_push_line(state, "Type 'help' for help.");

    gui_window_t* window = window_create("Terminal", 180, 90, 640, 440, terminal_draw);

    if (window == NULL)
    {
        kfree(state);
        return NULL;
    }

    window->user_data = state;
    window->on_key = terminal_key;
    window->on_scroll = terminal_scroll;
    window->on_cursor = terminal_cursor;
    window->on_close = terminal_close;
    window->background = 0xFF000000U;
    return window;
}
