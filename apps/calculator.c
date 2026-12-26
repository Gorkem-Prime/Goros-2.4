#include "kernel.h"

/* GOROS 2.4 Hesap Makinesi (Windows 11 koyu tema)
 * - Ifade satiri: "2+2" yazildiginda ekranda gorunur, "=" tusuna basinca sonuc hesaplanir.
 * - Saf 64-bit tamsayi matematigi (cekirdek modunda SSE/float kullanmaz).
 */

#define CALC_HDR_H       36
#define CALC_EXPR_Y      42
#define CALC_MAIN_Y      68
#define CALC_MEM_Y       122
#define CALC_MEM_H       26
#define CALC_GRID_Y      152
#define CALC_MARGIN      8
#define CALC_GAP         4
#define CALC_ROWS        6
#define CALC_COLS        4
#define CALC_EXPR_MAX    64

typedef struct
{
    char expr[CALC_EXPR_MAX];
    char display[32];
    int64_t memory;
    int64_t last_result;
    int evaluated;
    int error;
} calculator_state_t;

static const char* calc_labels[CALC_ROWS][CALC_COLS] =
{
    { "%",   "CE", "C",  "<x" },
    { "1/x", "x2", "sq", "/"  },
    { "7",   "8",  "9",  "x"  },
    { "4",   "5",  "6",  "-"  },
    { "1",   "2",  "3",  "+"  },
    { "+/-", "0",  ",",  "="  }
};

static const char* calc_mem_labels[5] = { "MC", "MR", "M+", "M-", "MS" };

static int64_t calc_isqrt(int64_t n)
{
    if (n <= 0) return 0;
    int64_t x = n;
    int64_t y = (x + 1) / 2;
    while (y < x)
    {
        x = y;
        y = (x + n / x) / 2;
    }
    return x;
}

static int calc_is_op(char c)
{
    return c == '+' || c == '-' || c == '*' || c == '/' || c == '%';
}

/* Basit sol-sag + oncelikli ifade cozucu (ornek: "2+2*3" -> 8) */
static int calc_eval_expr(const char* expr, int64_t* out)
{
    if (expr == NULL || expr[0] == '\0')
    {
        *out = 0;
        return 1;
    }

    int64_t vals[16];
    char ops[16];
    int vcnt = 0;
    int ocnt = 0;

    const char* p = expr;
    while (*p != '\0' && vcnt < 16)
    {
        while (*p == ' ') p++;
        if (*p == '\0') break;

        int64_t sign = 1;
        if (*p == '-')
        {
            if (vcnt == 0 || ocnt == vcnt)
            {
                sign = -1;
                p++;
            }
        }
        else if (*p == '+' && (vcnt == 0 || ocnt == vcnt))
        {
            p++;
        }

        if (*p < '0' || *p > '9')
            return 0;

        int64_t num = 0;
        while (*p >= '0' && *p <= '9')
        {
            num = num * 10 + (int64_t)(*p - '0');
            p++;
        }
        /* Ondalik kisim varsa guvenli sekilde atla (tamsayi modu) */
        if (*p == '.' || *p == ',')
        {
            p++;
            while (*p >= '0' && *p <= '9') p++;
        }
        vals[vcnt++] = num * sign;

        while (*p == ' ') p++;
        if (*p == '\0' || *p == '=') break;
        if (calc_is_op(*p) && ocnt < 15)
            ops[ocnt++] = *p++;
        else
            return 0;
    }

    if (vcnt == 0) return 0;

    /* 1. gecis: *, /, % */
    for (int i = 0; i < ocnt; )
    {
        if (ops[i] == '*' || ops[i] == '/' || ops[i] == '%')
        {
            if ((ops[i] == '/' || ops[i] == '%') && vals[i + 1] == 0)
                return -1; /* sifira bolme */
            if (ops[i] == '*') vals[i] = vals[i] * vals[i + 1];
            else if (ops[i] == '/') vals[i] = vals[i] / vals[i + 1];
            else vals[i] = vals[i] % vals[i + 1];
            for (int j = i + 1; j < vcnt - 1; j++) vals[j] = vals[j + 1];
            for (int j = i; j < ocnt - 1; j++) ops[j] = ops[j + 1];
            vcnt--;
            ocnt--;
        }
        else
        {
            i++;
        }
    }

    /* 2. gecis: +, - */
    int64_t result = vals[0];
    for (int i = 0; i < ocnt && i + 1 < vcnt; i++)
    {
        if (ops[i] == '+') result += vals[i + 1];
        else if (ops[i] == '-') result -= vals[i + 1];
    }

    *out = result;
    return 1;
}

static void calc_reset(calculator_state_t* st)
{
    int64_t mem = st->memory;
    memset(st, 0, sizeof(*st));
    st->memory = mem;
    strcpy(st->display, "0");
}

static void calc_evaluate(calculator_state_t* st)
{
    if (st->expr[0] == '\0')
        return;

    /* Sondaki '=' karakterini kaldirip tekrar degerlendir */
    size_t len = strlen(st->expr);
    if (len > 0 && st->expr[len - 1] == '=')
        st->expr[len - 1] = '\0';

    int64_t res = 0;
    int rc = calc_eval_expr(st->expr, &res);
    if (rc < 0)
    {
        st->error = 1;
        strcpy(st->display, "Tanimsiz");
    }
    else if (rc == 0)
    {
        st->error = 1;
        strcpy(st->display, "Error");
    }
    else
    {
        st->error = 0;
        st->last_result = res;
        snprintf(st->display, sizeof(st->display), "%lld", (long long)res);
    }

    len = strlen(st->expr);
    if (len + 1 < sizeof(st->expr))
    {
        st->expr[len] = '=';
        st->expr[len + 1] = '\0';
    }
    st->evaluated = 1;
}

static void calc_append_char(calculator_state_t* st, char c)
{
    if (st->error)
        calc_reset(st);

    if (st->evaluated)
    {
        if (calc_is_op(c))
        {
            /* Sonuc uzerinden isleme devam et */
            snprintf(st->expr, sizeof(st->expr), "%lld%c", (long long)st->last_result, c);
            strcpy(st->display, st->expr);
            st->evaluated = 0;
            return;
        }
        st->expr[0] = '\0';
        st->evaluated = 0;
    }

    size_t len = strlen(st->expr);
    if (calc_is_op(c))
    {
        if (len == 0)
        {
            st->expr[0] = '0';
            st->expr[1] = c;
            st->expr[2] = '\0';
        }
        else if (calc_is_op(st->expr[len - 1]))
        {
            st->expr[len - 1] = c;
        }
        else if (len + 1 < sizeof(st->expr))
        {
            st->expr[len] = c;
            st->expr[len + 1] = '\0';
        }
    }
    else if ((c >= '0' && c <= '9') || c == '.' || c == ',')
    {
        if (c == ',') c = '.';
        if (len + 1 < sizeof(st->expr))
        {
            st->expr[len] = c;
            st->expr[len + 1] = '\0';
        }
    }

    if (st->expr[0] != '\0')
        strncpy(st->display, st->expr, sizeof(st->display) - 1);
    else
        strcpy(st->display, "0");
    st->display[sizeof(st->display) - 1] = '\0';
}

static void calc_unary_op(calculator_state_t* st, const char* op)
{
    int64_t val = st->last_result;
    if (st->expr[0] != '\0' && !st->evaluated)
        (void)calc_eval_expr(st->expr, &val);

    if (strcmp(op, "x2") == 0)
    {
        int64_t r = val * val;
        snprintf(st->expr, sizeof(st->expr), "sqr(%lld)", (long long)val);
        st->last_result = r;
        snprintf(st->display, sizeof(st->display), "%lld", (long long)r);
        st->evaluated = 1;
    }
    else if (strcmp(op, "sq") == 0)
    {
        if (val < 0) { st->error = 1; strcpy(st->display, "Error"); return; }
        int64_t r = calc_isqrt(val);
        snprintf(st->expr, sizeof(st->expr), "sqrt(%lld)", (long long)val);
        st->last_result = r;
        snprintf(st->display, sizeof(st->display), "%lld", (long long)r);
        st->evaluated = 1;
    }
    else if (strcmp(op, "1/x") == 0)
    {
        if (val == 0) { st->error = 1; strcpy(st->display, "Tanimsiz"); return; }
        int64_t r = 1 / val;
        snprintf(st->expr, sizeof(st->expr), "1/(%lld)", (long long)val);
        st->last_result = r;
        snprintf(st->display, sizeof(st->display), "%lld", (long long)r);
        st->evaluated = 1;
    }
    else if (strcmp(op, "+/-") == 0)
    {
        int64_t r = -val;
        snprintf(st->expr, sizeof(st->expr), "%lld", (long long)r);
        st->last_result = r;
        snprintf(st->display, sizeof(st->display), "%lld", (long long)r);
        st->evaluated = 0;
    }
}

static void calc_press_label(calculator_state_t* st, const char* lbl)
{
    if (strcmp(lbl, "C") == 0 || strcmp(lbl, "CE") == 0) { calc_reset(st); return; }
    if (strcmp(lbl, "<x") == 0)
    {
        if (st->evaluated) { st->expr[0] = '\0'; st->evaluated = 0; strcpy(st->display, "0"); return; }
        size_t len = strlen(st->expr);
        if (len > 0) st->expr[len - 1] = '\0';
        if (st->expr[0] == '\0') strcpy(st->display, "0");
        else strncpy(st->display, st->expr, sizeof(st->display) - 1);
        return;
    }
    if (strcmp(lbl, "=") == 0) { calc_evaluate(st); return; }
    if (strcmp(lbl, "x") == 0) { calc_append_char(st, '*'); return; }
    if (strcmp(lbl, "x2") == 0 || strcmp(lbl, "sq") == 0 ||
        strcmp(lbl, "1/x") == 0 || strcmp(lbl, "+/-") == 0)
    {
        calc_unary_op(st, lbl);
        return;
    }
    calc_append_char(st, lbl[0]);
}

static void calculator_draw(gui_window_t* window)
{
    calculator_state_t* st = (calculator_state_t*)window->user_data;
    int32_t ox = window->x;
    int32_t oy = window->y + GUI_TITLEBAR_HEIGHT;
    uint32_t w = window->width;
    uint32_t h = window->height - GUI_TITLEBAR_HEIGHT;

    /* Koyu Windows 11 arka plan */
    graphics_fill_rect(ox, oy, w, h, 0xFF201E1CU);

    /* Ust baslik satiri: hamburger menu + "Standart" + gecmis ikonu */
    graphics_fill_rect(ox + 12, oy + 12, 16, 2, 0xFFEAEAEA);
    graphics_fill_rect(ox + 12, oy + 17, 16, 2, 0xFFEAEAEA);
    graphics_fill_rect(ox + 12, oy + 22, 16, 2, 0xFFEAEAEA);
    graphics_draw_string(ox + 38, oy + 10, "Standart", 0xFFFFFFFF, 0, 2);
    graphics_draw_rect(ox + (int32_t)w - 28, oy + 10, 14, 14, 0xFFC5C0BC);
    graphics_fill_rect(ox + (int32_t)w - 22, oy + 13, 2, 5, 0xFFC5C0BC);
    graphics_fill_rect(ox + (int32_t)w - 22, oy + 17, 4, 2, 0xFFC5C0BC);

    /* Ust ifade satiri (ornegin "2+2" veya "2+2=") */
    int32_t elen = (int32_t)strlen(st->expr) * 6;
    int32_t ex = ox + (int32_t)w - 14 - elen;
    if (ex < ox + 8) ex = ox + 8;
    graphics_draw_string(ex, oy + CALC_EXPR_Y, st->expr, 0xFFA8A29E, 0, 1);

    /* Ana sonuc / yazilan ifade ekrani */
    uint32_t scale = (strlen(st->display) > 10) ? 2 : 3;
    int32_t dw = (int32_t)strlen(st->display) * (int32_t)(6 * scale);
    int32_t dx = ox + (int32_t)w - 14 - dw;
    if (dx < ox + 8) dx = ox + 8;
    graphics_draw_string(dx, oy + CALC_MAIN_Y + (scale == 2 ? 12 : 6),
                         st->display, st->error ? 0xFFFF8A80 : 0xFFFFFFFF, 0, scale);

    /* Bellek satiri (MC, MR, M+, M-, MS) */
    uint32_t mem_w = (w - 16) / 5;
    for (int i = 0; i < 5; i++)
    {
        uint32_t col = (i < 2 && st->memory == 0) ? 0xFF6E6A66 : 0xFFD9D5D0;
        graphics_draw_string(ox + 12 + i * (int32_t)mem_w + (int32_t)(mem_w / 2 - 10),
                             oy + CALC_MEM_Y + 6, calc_mem_labels[i], col, 0, 1);
    }

    /* 6x4 tus izgarasi */
    uint32_t inner_w = w - CALC_MARGIN * 2;
    uint32_t btn_w = (inner_w - CALC_GAP * (CALC_COLS - 1)) / CALC_COLS;
    uint32_t grid_h = (h > CALC_GRID_Y + CALC_MARGIN) ? (h - CALC_GRID_Y - CALC_MARGIN) : 200;
    uint32_t btn_h = (grid_h - CALC_GAP * (CALC_ROWS - 1)) / CALC_ROWS;

    for (int r = 0; r < CALC_ROWS; r++)
    {
        for (int c = 0; c < CALC_COLS; c++)
        {
            const char* lbl = calc_labels[r][c];
            int32_t bx = ox + CALC_MARGIN + c * (int32_t)(btn_w + CALC_GAP);
            int32_t by = oy + CALC_GRID_Y + r * (int32_t)(btn_h + CALC_GAP);

            uint32_t bg = 0xFF3B3734U; /* Rakam tusu */
            uint32_t fg = 0xFFFFFFFFU;
            if (r == 5 && c == 3)
            {
                bg = 0xFFE2B4E8U; /* Pastel mor '=' tusu (fotograftaki gibi) */
                fg = 0xFF1A161AU;
            }
            else if (r <= 1 || c == 3)
            {
                bg = 0xFF322F2CU; /* Fonksiyon / operator tusu */
            }

            graphics_fill_rect(bx, by, btn_w, btn_h, bg);
            graphics_draw_rect(bx, by, btn_w, btn_h, 0xFF2A2724U);

            const char* show = lbl;
            if (strcmp(lbl, "sq") == 0) show = "sqrt";
            if (strcmp(lbl, "x2") == 0) show = "x^2";
            uint32_t ts = (strlen(show) == 1 && (r >= 2 || c == 3)) ? 2 : 1;
            int32_t tw = (int32_t)(strlen(show) * 6 * ts);
            int32_t th = (int32_t)(8 * ts);
            graphics_draw_string(bx + ((int32_t)btn_w - tw) / 2,
                                 by + ((int32_t)btn_h - th) / 2,
                                 show, fg, 0, ts);
        }
    }
}

static void calculator_mouse(gui_window_t* window, int32_t x, int32_t y, uint8_t buttons)
{
    if ((buttons & MOUSE_BUTTON_LEFT) == 0) return;
    calculator_state_t* st = (calculator_state_t*)window->user_data;
    uint32_t w = window->width;
    uint32_t h = window->height - GUI_TITLEBAR_HEIGHT;

    /* Bellek satiri */
    if (y >= CALC_MEM_Y && y < CALC_MEM_Y + CALC_MEM_H)
    {
        uint32_t mem_w = (w - 16) / 5;
        int idx = (x - 8) / (int32_t)mem_w;
        int64_t val = st->last_result;
        if (st->expr[0] != '\0' && !st->evaluated) (void)calc_eval_expr(st->expr, &val);
        if (idx == 0) st->memory = 0;
        else if (idx == 1) { snprintf(st->expr, sizeof(st->expr), "%lld", (long long)st->memory); strncpy(st->display, st->expr, sizeof(st->display) - 1); }
        else if (idx == 2) st->memory += val;
        else if (idx == 3) st->memory -= val;
        else if (idx == 4) st->memory = val;
        compositor_invalidate();
        return;
    }

    if (y < CALC_GRID_Y || x < CALC_MARGIN) return;
    uint32_t inner_w = w - CALC_MARGIN * 2;
    uint32_t btn_w = (inner_w - CALC_GAP * (CALC_COLS - 1)) / CALC_COLS;
    uint32_t grid_h = (h > CALC_GRID_Y + CALC_MARGIN) ? (h - CALC_GRID_Y - CALC_MARGIN) : 200;
    uint32_t btn_h = (grid_h - CALC_GAP * (CALC_ROWS - 1)) / CALC_ROWS;

    int col = (x - CALC_MARGIN) / (int32_t)(btn_w + CALC_GAP);
    int row = (y - CALC_GRID_Y) / (int32_t)(btn_h + CALC_GAP);
    if (col < 0 || col >= CALC_COLS || row < 0 || row >= CALC_ROWS) return;

    calc_press_label(st, calc_labels[row][col]);
    compositor_invalidate();
}

static void calculator_key(gui_window_t* window, char key)
{
    calculator_state_t* st = (calculator_state_t*)window->user_data;
    if (key == 'c' || key == 'C' || key == 27) calc_reset(st);
    else if (key == '\b' || key == 127) calc_press_label(st, "<x");
    else if (key == '=' || key == '\n' || key == '\r') calc_evaluate(st);
    else if (key == 'x' || key == 'X') calc_append_char(st, '*');
    else if ((key >= '0' && key <= '9') || calc_is_op(key) || key == '.' || key == ',')
        calc_append_char(st, key);
    compositor_invalidate();
}

static void calculator_close(gui_window_t* window)
{
    kfree(window->user_data);
    window->user_data = NULL;
}

gui_window_t* calculator_open(void)
{
    calculator_state_t* state = (calculator_state_t*)kcalloc(1, sizeof(calculator_state_t));
    if (state == NULL) return NULL;
    calc_reset(state);

    gui_window_t* window = window_create("Calculator", 320, 72, 324, 468,
                                         calculator_draw);
    if (window == NULL)
    {
        kfree(state);
        return NULL;
    }

    window->user_data = state;
    window->on_mouse = calculator_mouse;
    window->on_key = calculator_key;
    window->on_close = calculator_close;
    window->background = 0xFF201E1CU;
    return window;
}
