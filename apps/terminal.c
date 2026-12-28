#include "kernel.h"
#include "pe64.h"
#include "clr.h"

/* GOROS PowerShell / Terminal */

#define TERMINAL_MAX_LINES 256
#define TERMINAL_LINE_LEN  112
#define TERMINAL_INPUT_LEN 128

typedef struct
{
    char lines[TERMINAL_MAX_LINES][TERMINAL_LINE_LEN];
    int line_count;
    int scroll_offset; /* 0 = newest lines */
    char cwd[VFS_PATH_MAX];
    char input[TERMINAL_INPUT_LEN];
    int input_length;
} terminal_state_t;

typedef struct
{
    terminal_state_t* state;
    char line[TERMINAL_LINE_LEN];
    int len;
    int saw_output;
} terminal_capture_t;

static char term_tolower(char c)
{
    if (c >= 'A' && c <= 'Z')
        return (char)(c + ('a' - 'A'));
    return c;
}

static int term_ends_with_exe(const char* name)
{
    if (name == NULL) return 0;
    size_t len = strlen(name);
    if (len < 4U) return 0;
    return term_tolower(name[len - 4U]) == '.' &&
           term_tolower(name[len - 3U]) == 'e' &&
           term_tolower(name[len - 2U]) == 'x' &&
           term_tolower(name[len - 1U]) == 'e';
}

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

    if (state->scroll_offset > 0)
    {
        state->scroll_offset++;
        int max_scroll = state->line_count - 1;
        if (state->scroll_offset > max_scroll) state->scroll_offset = max_scroll;
    }
}

static void terminal_push_multiline(terminal_state_t* state, const char* text)
{
    if (text == NULL || text[0] == '\0') return;
    char line[TERMINAL_LINE_LEN];
    int len = 0;

    for (const char* p = text; ; p++)
    {
        char c = *p;
        if (c == '\r') continue;
        if (c == '\n' || c == '\0')
        {
            line[len] = '\0';
            if (len > 0 || c == '\n')
                terminal_push_line(state, line);
            len = 0;
            if (c == '\0') break;
        }
        else
        {
            if (len >= TERMINAL_LINE_LEN - 1)
            {
                line[len] = '\0';
                terminal_push_line(state, line);
                len = 0;
            }
            line[len++] = (c == '\t') ? ' ' : c;
        }
    }
}

static void terminal_stdout_hook(char ch, void* ctx)
{
    terminal_capture_t* cap = (terminal_capture_t*)ctx;
    if (cap == NULL || cap->state == NULL) return;
    if (ch == '\r') return;
    cap->saw_output = 1;

    if (ch == '\n')
    {
        cap->line[cap->len] = '\0';
        terminal_push_line(cap->state, cap->line);
        cap->len = 0;
        return;
    }

    if (cap->len >= TERMINAL_LINE_LEN - 1)
    {
        cap->line[cap->len] = '\0';
        terminal_push_line(cap->state, cap->line);
        cap->len = 0;
    }

    if (ch == '\t')
        cap->line[cap->len++] = ' ';
    else if (ch >= 32 && ch <= 126)
        cap->line[cap->len++] = ch;
}

static void terminal_resolve_path(const char* cwd, const char* input, char* out, size_t out_cap)
{
    if (out == NULL || out_cap < 2U) return;
    if (input == NULL || input[0] == '\0')
    {
        strncpy(out, (cwd != NULL && cwd[0] != '\0') ? cwd : "/", out_cap - 1);
        out[out_cap - 1] = '\0';
        return;
    }

    char combined[VFS_PATH_MAX];
    if (input[0] == '/')
    {
        strncpy(combined, input, sizeof(combined) - 1);
        combined[sizeof(combined) - 1] = '\0';
    }
    else
    {
        const char* base = (cwd != NULL && cwd[0] != '\0') ? cwd : "/";
        if (strcmp(base, "/") == 0)
            snprintf(combined, sizeof(combined), "/%s", input);
        else
            snprintf(combined, sizeof(combined), "%s/%s", base, input);
    }

    /* Normalize '.' and '..' segments and '\\' -> '/' */
    char segs[24][VFS_NAME_MAX];
    int seg_count = 0;
    const char* p = combined;
    while (*p != '\0')
    {
        while (*p == '/' || *p == '\\') p++;
        if (*p == '\0') break;
        char seg[VFS_NAME_MAX];
        size_t sl = 0;
        while (*p != '\0' && *p != '/' && *p != '\\')
        {
            if (sl + 1U < sizeof(seg)) seg[sl++] = *p;
            p++;
        }
        seg[sl] = '\0';

        if (strcmp(seg, ".") == 0)
            continue;
        if (strcmp(seg, "..") == 0)
        {
            if (seg_count > 0) seg_count--;
            continue;
        }
        if (seg_count < 24)
        {
            strncpy(segs[seg_count], seg, VFS_NAME_MAX - 1);
            segs[seg_count][VFS_NAME_MAX - 1] = '\0';
            seg_count++;
        }
    }

    if (seg_count == 0)
    {
        strncpy(out, "/", out_cap - 1);
        out[out_cap - 1] = '\0';
        return;
    }

    out[0] = '\0';
    for (int i = 0; i < seg_count; i++)
    {
        size_t cur = strlen(out);
        if (cur + 1U + strlen(segs[i]) >= out_cap) break;
        out[cur++] = '/';
        out[cur] = '\0';
        strcat(out, segs[i]);
    }
}

static void terminal_strip_quotes(const char* src, char* dst, size_t dst_cap)
{
    size_t j = 0;
    while (*src == ' ' || *src == '\t') src++;
    if (*src == '"')
    {
        src++;
        while (*src != '\0' && *src != '"' && j + 1U < dst_cap)
            dst[j++] = *src++;
    }
    else
    {
        while (*src != '\0' && j + 1U < dst_cap)
            dst[j++] = *src++;
        while (j > 0 && (dst[j - 1] == ' ' || dst[j - 1] == '\t'))
            j--;
    }
    dst[j] = '\0';
}

static const char* terminal_err_name(int rc)
{
    switch (rc)
    {
        case GOROS_ERR_INVALID:     return "INVALID";
        case GOROS_ERR_NOMEM:       return "NOMEM";
        case GOROS_ERR_NOT_FOUND:   return "NOT_FOUND";
        case GOROS_ERR_IO:          return "IO";
        case GOROS_ERR_BUSY:        return "BUSY";
        case GOROS_ERR_UNSUPPORTED: return "UNSUPPORTED";
        case GOROS_ERR_FULL:        return "FULL";
        case GOROS_ERR_EXISTS:      return "EXISTS";
        case GOROS_ERR_PERM:        return "PERM";
        case GOROS_ERR_TIMEOUT:     return "TIMEOUT";
        default:                    return "ERROR";
    }
}

static uint16_t term_rd16(const uint8_t* p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t term_rd32(const uint8_t* p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void terminal_diagnose_exe(terminal_state_t* state, const char* path, int rc)
{
    char line[TERMINAL_LINE_LEN];
    snprintf(line, sizeof(line), "Failed to run '%s': %s (%d).",
             path, terminal_err_name(rc), rc);
    terminal_push_line(state, line);

    vfs_node_t* node = vfs_lookup(path);
    if (node == NULL)
    {
        terminal_push_line(state, "  Cause: file not found in VFS.");
        return;
    }

    snprintf(line, sizeof(line), "  Size: %llu bytes", (unsigned long long)node->size);
    terminal_push_line(state, line);

    if (node->size < 64)
    {
        terminal_push_line(state, "  Cause: file is too small to be a valid EXE.");
        return;
    }

    uint8_t hdr[1024];
    size_t want = (node->size < sizeof(hdr)) ? (size_t)node->size : sizeof(hdr);
    int r = vfs_read(node, hdr, want, 0);
    if (r < 64)
    {
        snprintf(line, sizeof(line), "  Cause: failed to read header (read=%d).", r);
        terminal_push_line(state, line);
        return;
    }

    if (hdr[0] != 'M' || hdr[1] != 'Z')
    {
        snprintf(line, sizeof(line), "  Cause: missing MZ header (first bytes: 0x%02X 0x%02X).",
                 hdr[0], hdr[1]);
        terminal_push_line(state, line);
        return;
    }

    uint32_t pe_off = term_rd32(hdr + 0x3C);
    if (pe_off == 0 || pe_off + 24U > (uint32_t)r)
    {
        snprintf(line, sizeof(line), "  Cause: invalid PE offset (e_lfanew=0x%X).", pe_off);
        terminal_push_line(state, line);
        return;
    }

    if (hdr[pe_off] != 'P' || hdr[pe_off + 1] != 'E' ||
        hdr[pe_off + 2] != 0 || hdr[pe_off + 3] != 0)
    {
        snprintf(line, sizeof(line), "  Cause: missing PE signature at 0x%X.", pe_off);
        terminal_push_line(state, line);
        return;
    }

    uint16_t machine = term_rd16(hdr + pe_off + 4);
    uint16_t nsec = term_rd16(hdr + pe_off + 6);
    uint16_t opt_magic = (pe_off + 26U <= (uint32_t)r) ? term_rd16(hdr + pe_off + 24) : 0;

    if (machine == 0x014C)
    {
        snprintf(line, sizeof(line), "  Cause: 32-bit x86 EXE (0x014C); 64-bit x86_64 required.");
        terminal_push_line(state, line);
    }
    else if (machine != 0x8664 || opt_magic != 0x020B)
    {
        snprintf(line, sizeof(line), "  Cause: machine=0x%04X opt=0x%04X sec=%u (expected 0x8664/0x020B).",
                 machine, opt_magic, nsec);
        terminal_push_line(state, line);
    }
    else if (pe_off + 24U + 64U <= (uint32_t)r)
    {
        uint32_t ep_rva = term_rd32(hdr + pe_off + 24U + 16U);
        uint32_t img_sz = term_rd32(hdr + pe_off + 24U + 56U);
        uint32_t hdr_sz = term_rd32(hdr + pe_off + 24U + 60U);
        snprintf(line, sizeof(line), "  PE64: sec=%u ep=0x%X hdr=0x%X img=0x%X",
                 nsec, ep_rva, hdr_sz, img_sz);
        terminal_push_line(state, line);
    }
}

static int terminal_try_exec_exe(terminal_state_t* state, const char* command)
{
    char prog[VFS_PATH_MAX];
    const char* p = command;
    size_t pi = 0;

    if (*p == '"')
    {
        p++;
        while (*p != '\0' && *p != '"' && pi + 1U < sizeof(prog))
            prog[pi++] = *p++;
        if (*p == '"') p++;
    }
    else
    {
        while (*p != '\0' && *p != ' ' && *p != '\t' && pi + 1U < sizeof(prog))
            prog[pi++] = *p++;
    }
    prog[pi] = '\0';

    if (prog[0] == '\0')
        return 0;

    while (*p == ' ' || *p == '\t') p++;
    const char* args = p;

    char candidate[VFS_PATH_MAX];
    terminal_resolve_path(state->cwd, prog, candidate, sizeof(candidate));
    vfs_node_t* node = vfs_lookup(candidate);

    if (node == NULL && !term_ends_with_exe(prog))
    {
        char prog_exe[VFS_PATH_MAX];
        snprintf(prog_exe, sizeof(prog_exe), "%s.exe", prog);
        terminal_resolve_path(state->cwd, prog_exe, candidate, sizeof(candidate));
        node = vfs_lookup(candidate);
    }

    if (node == NULL || node->type != VFS_TYPE_FILE || !term_ends_with_exe(candidate))
        return 0;

    char cmdline[VFS_PATH_MAX + TERMINAL_INPUT_LEN + 8];
    if (args[0] != '\0')
        snprintf(cmdline, sizeof(cmdline), "\"%s\" %s", candidate, args);
    else
        snprintf(cmdline, sizeof(cmdline), "\"%s\"", candidate);

    terminal_capture_t cap;
    memset(&cap, 0, sizeof(cap));
    cap.state = state;

    win32_set_stdout_hook(terminal_stdout_hook, &cap);
    int exit_code = 0;
    int rc = pe64_exec_args(candidate, cmdline, &exit_code);
    win32_set_stdout_hook(NULL, NULL);

    if (cap.len > 0)
    {
        cap.line[cap.len] = '\0';
        terminal_push_line(state, cap.line);
        cap.len = 0;
    }

    char clr_out[1024];
    clr_out[0] = '\0';
    clr_get_last_output(clr_out, sizeof(clr_out));
    if (clr_out[0] != '\0')
    {
        terminal_push_multiline(state, clr_out);
        cap.saw_output = 1;
    }

    if (rc == GOROS_OK)
    {
        if (!cap.saw_output)
        {
            char info[TERMINAL_LINE_LEN];
            snprintf(info, sizeof(info), "[No stdout captured | cmd: %s]", cmdline);
            terminal_push_line(state, info);
        }
        char msg[TERMINAL_LINE_LEN];
        snprintf(msg, sizeof(msg), "[Exited with code %d]", exit_code);
        terminal_push_line(state, msg);
    }
    else
    {
        terminal_diagnose_exe(state, candidate, rc);
    }
    return 1;
}

static void terminal_execute(terminal_state_t* state, const char* command)
{
    while (*command == ' ' || *command == '\t')
        command++;

    if (*command == '\0')
        return;

    if (strcmp(command, "help") == 0)
    {
        terminal_push_line(state, "Commands: help, clear, pwd, cd <dir>, ls [dir], dir [dir], cat <file>,");
        terminal_push_line(state, "          echo <text>, ps, uptime, version, theme [dark|light],");
        terminal_push_line(state, "          whoami, users, reboot, shutdown, <program.exe> [args]");
    }
    else if (strcmp(command, "clear") == 0 || strcmp(command, "cls") == 0)
    {
        state->line_count = 0;
        state->scroll_offset = 0;
    }
    else if (strcmp(command, "pwd") == 0)
    {
        terminal_push_line(state, state->cwd);
    }
    else if (strcmp(command, "cd") == 0)
    {
        terminal_push_line(state, state->cwd);
    }
    else if (strncmp(command, "cd ", 3) == 0)
    {
        char arg[VFS_PATH_MAX];
        terminal_strip_quotes(command + 3, arg, sizeof(arg));
        if (arg[0] == '\0')
        {
            terminal_push_line(state, state->cwd);
            return;
        }
        char target[VFS_PATH_MAX];
        terminal_resolve_path(state->cwd, arg, target, sizeof(target));
        vfs_node_t* node = vfs_lookup(target);
        if (node == NULL)
        {
            char line[TERMINAL_LINE_LEN];
            snprintf(line, sizeof(line), "Path not found: %s", target);
            terminal_push_line(state, line);
        }
        else if (node->type != VFS_TYPE_DIRECTORY)
        {
            char line[TERMINAL_LINE_LEN];
            snprintf(line, sizeof(line), "Not a directory: %s", target);
            terminal_push_line(state, line);
        }
        else
        {
            strncpy(state->cwd, target, sizeof(state->cwd) - 1);
            state->cwd[sizeof(state->cwd) - 1] = '\0';
        }
    }
    else if (strcmp(command, "version") == 0 || strcmp(command, "uname") == 0)
    {
        terminal_push_line(state, "GOROS 2.4 x86_64");
    }
    else if (strcmp(command, "ls") == 0 || strcmp(command, "dir") == 0 ||
             strncmp(command, "ls ", 3) == 0 || strncmp(command, "dir ", 4) == 0)
    {
        char target[VFS_PATH_MAX];
        if (strncmp(command, "ls ", 3) == 0)
        {
            char arg[VFS_PATH_MAX];
            terminal_strip_quotes(command + 3, arg, sizeof(arg));
            terminal_resolve_path(state->cwd, arg, target, sizeof(target));
        }
        else if (strncmp(command, "dir ", 4) == 0)
        {
            char arg[VFS_PATH_MAX];
            terminal_strip_quotes(command + 4, arg, sizeof(arg));
            terminal_resolve_path(state->cwd, arg, target, sizeof(target));
        }
        else
        {
            strncpy(target, state->cwd, sizeof(target) - 1);
            target[sizeof(target) - 1] = '\0';
        }

        vfs_node_t* entries[64];
        int count = vfs_list(target, entries, 64);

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
    else if (strncmp(command, "cat ", 4) == 0 || strncmp(command, "type ", 5) == 0)
    {
        const char* raw_arg = (command[0] == 'c') ? (command + 4) : (command + 5);
        char arg[VFS_PATH_MAX];
        terminal_strip_quotes(raw_arg, arg, sizeof(arg));
        char path[VFS_PATH_MAX];
        terminal_resolve_path(state->cwd, arg, path, sizeof(path));

        vfs_node_t* node = vfs_lookup(path);

        if (node == NULL)
        {
            char line[TERMINAL_LINE_LEN];
            snprintf(line, sizeof(line), "File not found: %s", path);
            terminal_push_line(state, line);
        }
        else if (node->type == VFS_TYPE_DIRECTORY)
        {
            terminal_push_line(state, "Target is a directory.");
        }
        else
        {
            char buffer[512];
            int read = vfs_read(node, buffer, sizeof(buffer) - 1, 0);

            if (read <= 0)
            {
                terminal_push_line(state, "(empty file)");
            }
            else
            {
                buffer[read] = '\0';
                terminal_push_multiline(state, buffer);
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
        snprintf(line, sizeof(line), "Uptime: %llu s (%llu ms)",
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
    else if (terminal_try_exec_exe(state, command))
    {
        return;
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

    graphics_fill_rect(ox, oy, window->width, height, 0xFF012456U);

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
        graphics_draw_string(ox + 10, y, state->lines[i], 0xFFF2F2F2U, 0, 1);
        y += 14;
    }

    if (state->line_count > visible_lines)
    {
        char scroll_info[48];
        snprintf(scroll_info, sizeof(scroll_info), "%d/%d lines", first_line + 1, state->line_count);
        graphics_draw_string(ox + (int32_t)window->width - 100,
                             oy + (int32_t)height - 42, scroll_info, 0xFFB8CCE4U, 0, 1);
    }

    int32_t input_y = oy + (int32_t)height - 24;

    graphics_fill_rect(ox + 4, input_y - 4, window->width - 8, 22, 0xFF001B40U);
    graphics_draw_rect(ox + 4, input_y - 4, window->width - 8, 22, 0xFF3E6FA8U);

    char prompt[TERMINAL_INPUT_LEN + 64];
    snprintf(prompt, sizeof(prompt), "PS %s> %s_", state->cwd, state->input);
    graphics_draw_string(ox + 10, input_y, prompt, 0xFFFFFFFFU, 0, 1);
}

static void terminal_key(gui_window_t* window, char key)
{
    terminal_state_t* state = (terminal_state_t*)window->user_data;

    if (key == '\n' || key == '\r')
    {
        char echo[TERMINAL_LINE_LEN];
        snprintf(echo, sizeof(echo), "PS %s> %s", state->cwd, state->input);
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

gui_window_t* terminal_open_at(const char* initial_path)
{
    terminal_state_t* state = (terminal_state_t*)kcalloc(1, sizeof(terminal_state_t));
    if (state == NULL)
        return NULL;

    strncpy(state->cwd, "/", sizeof(state->cwd) - 1);
    if (initial_path != NULL && initial_path[0] == '/')
    {
        vfs_node_t* node = vfs_lookup(initial_path);
        if (node != NULL && node->type == VFS_TYPE_DIRECTORY)
        {
            strncpy(state->cwd, initial_path, sizeof(state->cwd) - 1);
            state->cwd[sizeof(state->cwd) - 1] = '\0';
        }
    }

    terminal_push_line(state, "GOROS PowerShell 2.4");
    terminal_push_line(state, "Type 'help' for commands. Run any .exe directly to see its output.");

    gui_window_t* window = window_create("PowerShell", 160, 80, 720, 460, terminal_draw);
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
    window->background = 0xFF012456U;
    return window;
}

gui_window_t* terminal_open(void)
{
    return terminal_open_at("/");
}
