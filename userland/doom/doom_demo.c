#include "../user_syscall.h"
#include <stdint.h>
#include <stddef.h>

/* GOROS 2.4 - Gelismis 3D Raycasting DOOM (doom_demo.elf)
 *
 * Yeni ozellikler:
 *   - Gercek zamanli basili tus (SYS_INPUT_STATE) ile akici ve coklu tus kontrolu:
 *       W/S veya Yukari/Asagi Ok: ileri / geri
 *       A/D: yan adim (strafe)
 *       Q/E veya Sol/Sag Ok: donme (+ fare yatay bakis)
 *       Shift: kosma (sprint)
 *       Space / F / Sol Tik: surekli ates
 *       1 / 2 / 3: silah degistirme (Tabanca / Pompali / Plazma)
 *       M / Tab: mini harita ac/kapat
 *       R: yeniden baslat | ESC / X: cikis
 *   - 3 farkli bolum (anahtar kart + kilitli cikis kapisi)
 *   - 2 dusman tipi (Imp + agir Cyber-Guard) ve ucabilen ates toplari
 *   - Zirh (Armor), Medkit, Cephane ve Kirmizi Anahtar esyalari
 *   - Parcacik efektleri, ekran sarsintisi, namlu alevi ve ses efektleri (SYS_AUDIO_BEEP)
 *   - 320x200 dahili cizim -> 640x400 keskin 2x olcekleme
 */

extern uint32_t* DG_ScreenBuffer;
extern void DG_Init(void);
extern void DG_DrawFrame(void);
extern void DG_SleepMs(uint32_t ms);
extern uint32_t DG_GetTicksMs(void);
extern int DG_GetKey(int* pressed, unsigned char* key);
extern int DG_PollInput(goros_input_state_t* out);
extern void DG_Beep(uint32_t freq_hz, uint32_t duration_ms);

#define OUT_W   640
#define OUT_H   400
#define REN_W   320
#define REN_H   160
#define FULL_H  200
#define HUD_Y   160

#define TEX_SIZE 32
#define MAP_W    16
#define MAP_H    16
#define NUM_LEVELS 3

#define FP_SHIFT 16
#define FP_ONE   (1 << FP_SHIFT)
#define ANG_MASK 1023
#define ANG_MAX  1024

static int32_t sin_lut[ANG_MAX];
static int32_t cos_lut[ANG_MAX];
static uint32_t wall_tex[6][TEX_SIZE * TEX_SIZE];
static uint32_t ren_buf[REN_W * FULL_H];
static int32_t  z_buf[REN_W];

/* 3 farkli bolum haritasi:
 *   1 = gri tas tugla, 2 = kirmizi tech panel, 3 = yosunlu duvar,
 *   4 = mavi enerji duvari, 5 = altin cikis kapisi (kirmizi anahtar gerekli!)
 */
static const uint8_t levels[NUM_LEVELS][MAP_H][MAP_W] =
{
    /* Bolum 1: UAC Giris */
    {
        {1,1,1,1,1,1,1,1,2,2,2,2,2,2,2,2},
        {1,0,0,0,0,0,1,0,0,0,0,0,0,0,0,2},
        {1,0,0,0,0,0,0,0,0,0,4,0,0,4,0,2},
        {1,0,3,3,0,0,1,0,0,0,0,0,0,0,0,2},
        {1,0,3,0,0,0,1,0,0,0,0,0,0,0,0,2},
        {1,0,0,0,0,0,1,2,0,2,2,2,0,2,2,2},
        {1,1,0,1,1,0,0,0,0,0,0,0,0,0,0,3},
        {3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3},
        {3,0,0,4,0,0,0,3,3,0,0,4,0,0,0,3},
        {3,0,0,0,0,0,0,3,0,0,0,0,0,0,0,3},
        {3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3},
        {1,1,0,1,1,0,0,0,0,2,2,0,2,2,0,1},
        {1,0,0,0,0,0,1,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,1,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5},
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,5,5}
    },
    /* Bolum 2: Enerji Laboratuvari */
    {
        {4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4},
        {4,0,0,0,0,0,0,0,4,0,0,0,0,0,0,4},
        {4,0,2,2,0,0,0,0,0,0,0,2,2,0,0,4},
        {4,0,2,0,0,4,4,0,4,0,0,2,0,0,0,4},
        {4,0,0,0,0,4,0,0,0,0,0,0,0,4,0,4},
        {4,0,0,4,0,0,0,0,0,0,4,0,0,4,0,4},
        {4,0,0,4,0,0,2,0,2,0,4,0,0,0,0,4},
        {4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4},
        {4,4,0,4,4,0,2,0,2,0,4,4,0,4,4,4},
        {4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4},
        {4,0,3,0,0,0,0,0,0,0,0,3,0,0,0,4},
        {4,0,3,3,0,4,4,0,4,4,0,3,3,0,0,4},
        {4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4},
        {4,0,0,2,0,0,0,4,0,0,0,2,0,0,0,4},
        {4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5},
        {4,4,4,4,4,4,4,4,4,4,4,4,4,4,5,5}
    },
    /* Bolum 3: Cehennem Cekirdegi */
    {
        {2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2},
        {2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2},
        {2,0,1,0,1,0,0,2,2,0,0,1,0,1,0,2},
        {2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2},
        {2,0,1,0,0,0,4,0,0,4,0,0,0,1,0,2},
        {2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2},
        {2,0,2,0,4,0,0,0,0,0,0,4,0,2,0,2},
        {2,0,2,0,0,0,0,2,2,0,0,0,0,2,0,2},
        {2,0,0,0,0,0,0,2,2,0,0,0,0,0,0,2},
        {2,0,2,0,4,0,0,0,0,0,0,4,0,2,0,2},
        {2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2},
        {2,0,1,0,0,0,4,0,0,4,0,0,0,1,0,2},
        {2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2},
        {2,0,1,0,1,0,0,2,2,0,0,1,0,1,0,2},
        {2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5},
        {2,2,2,2,2,2,2,2,2,2,2,2,2,2,5,5}
    }
};

#define STATE_TITLE      0
#define STATE_PLAYING    1
#define STATE_LEVELCLEAR 2
#define STATE_WIN        3
#define STATE_GAMEOVER   4

#define WEP_PISTOL  0
#define WEP_SHOTGUN 1
#define WEP_PLASMA  2

typedef struct
{
    int32_t x, y;
    int     hp;
    int     max_hp;
    int     type; /* 0 = Imp, 1 = Cyber-Guard */
    int     alive;
    int     hurt_flash;
    int     attack_cd;
    int     speed;
} enemy_t;

typedef struct
{
    int32_t x, y;
    int     type; /* 1=Medkit, 2=Ammo, 3=Armor, 4=Red Key */
    int     active;
} pickup_t;

typedef struct
{
    int32_t x, y;
    int32_t vx, vy;
    int     ttl;
    int     active;
} proj_t;

typedef struct
{
    int16_t x, y;
    int8_t  vx, vy;
    uint8_t life;
    uint32_t color;
} particle_t;

#define MAX_ENEMIES   12
#define MAX_PICKUPS   12
#define MAX_PROJS     16
#define MAX_PARTICLES 32

static enemy_t    enemies[MAX_ENEMIES];
static pickup_t   pickups[MAX_PICKUPS];
static proj_t     projs[MAX_PROJS];
static particle_t particles[MAX_PARTICLES];

static int      cur_level;
static int32_t  player_x, player_y;
static int      player_ang;
static int      player_hp;
static int      player_armor;
static int      player_ammo;
static int      player_score;
static int      player_kills;
static int      total_enemies;
static int      has_key;
static int      weapon;
static int      game_state;
static int      show_minimap;

static int      fire_timer;
static int      muzzle_flash;
static uint32_t muzzle_color;
static int      damage_flash;
static int      pickup_flash;
static int      screen_shake;
static int      bob_phase;
static int      bob_amount;
static uint32_t frame_counter;
static int      prev_m_key;
static int      prev_r_key;
static int      prev_space_key;

static inline int32_t fp_mul(int32_t a, int32_t b)
{
    return (int32_t)(((int64_t)a * (int64_t)b) >> FP_SHIFT);
}

static inline int32_t fp_abs(int32_t v)
{
    return (v < 0) ? -v : v;
}

static int32_t isqrt_u64(uint64_t x)
{
    uint64_t r = 0;
    uint64_t bit = 1ULL << 30;
    while (bit > x) bit >>= 2;
    while (bit != 0)
    {
        if (x >= r + bit)
        {
            x -= r + bit;
            r = (r >> 1) + bit;
        }
        else
            r >>= 1;
        bit >>= 2;
    }
    return (int32_t)r;
}

static int32_t approx_sin_fp(int idx)
{
    idx &= ANG_MASK;
    int sign = 1;
    if (idx >= 512) { idx -= 512; sign = -1; }
    int64_t num = (int64_t)idx * (512 - idx);
    int64_t s1  = (num * FP_ONE) / 65536;
    int64_t s2  = (s1 * s1) >> FP_SHIFT;
    int64_t out = s1 + (((s2 - s1) * 14746) >> FP_SHIFT);
    return sign * (int32_t)out;
}

static void init_trig_lut(void)
{
    for (int i = 0; i < ANG_MAX; i++)
    {
        sin_lut[i] = approx_sin_fp(i);
        cos_lut[i] = approx_sin_fp(i + 256);
    }
}

static inline uint32_t pack_rgb(int r, int g, int b)
{
    if (r < 0) r = 0; if (r > 255) r = 255;
    if (g < 0) g = 0; if (g > 255) g = 255;
    if (b < 0) b = 0; if (b > 255) b = 255;
    return 0xFF000000U | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static inline uint32_t shade_color(uint32_t c, int shade256)
{
    if (shade256 < 20) shade256 = 20;
    if (shade256 > 256) shade256 = 256;
    int r = (int)((c >> 16) & 0xFF) * shade256 >> 8;
    int g = (int)((c >> 8)  & 0xFF) * shade256 >> 8;
    int b = (int)(c         & 0xFF) * shade256 >> 8;
    return 0xFF000000U | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static inline uint32_t hash2(int x, int y)
{
    uint32_t h = (uint32_t)(x * 374761393 + y * 668265263);
    h = (h ^ (h >> 13)) * 1274126177U;
    return h ^ (h >> 16);
}

static void init_textures(void)
{
    for (int y = 0; y < TEX_SIZE; y++)
    {
        for (int x = 0; x < TEX_SIZE; x++)
        {
            int n = (int)(hash2(x, y) & 31) - 16;

            int row = y / 8;
            int bx = (x + (row & 1) * 8) % 16;
            int by = y % 8;
            if (bx == 0 || by == 0)
                wall_tex[1][y * TEX_SIZE + x] = pack_rgb(48 + n / 2, 50 + n / 2, 58 + n / 2);
            else
                wall_tex[1][y * TEX_SIZE + x] = pack_rgb(126 + n, 128 + n, 136 + n);

            if (x == 0 || y == 0 || x == 31 || y == 31)
                wall_tex[2][y * TEX_SIZE + x] = pack_rgb(56, 20, 20);
            else if (y == 14 || y == 15)
                wall_tex[2][y * TEX_SIZE + x] = pack_rgb(205, 145, 36);
            else if ((x == 4 || x == 27) && (y == 4 || y == 27))
                wall_tex[2][y * TEX_SIZE + x] = pack_rgb(188, 188, 196);
            else
                wall_tex[2][y * TEX_SIZE + x] = pack_rgb(142 + n, 50 + n / 2, 44 + n / 2);

            int moss = (y > 20 || (hash2(x / 2, y / 2) & 7) == 0) ? 1 : 0;
            if (x % 16 == 0 || y % 16 == 0)
                wall_tex[3][y * TEX_SIZE + x] = pack_rgb(34, 46, 32);
            else if (moss)
                wall_tex[3][y * TEX_SIZE + x] = pack_rgb(62 + n / 2, 112 + n, 52 + n / 2);
            else
                wall_tex[3][y * TEX_SIZE + x] = pack_rgb(94 + n, 98 + n, 88 + n);

            if (x == 0 || x == 31 || y == 0 || y == 31)
                wall_tex[4][y * TEX_SIZE + x] = pack_rgb(20, 30, 58);
            else if (y >= 12 && y <= 19 && x >= 6 && x <= 25)
                wall_tex[4][y * TEX_SIZE + x] = pack_rgb(56, 182 + (x & 3) * 12, 245);
            else
                wall_tex[4][y * TEX_SIZE + x] = pack_rgb(48 + n / 2, 72 + n / 2, 132 + n);

            int stripe = ((x + y) / 6) & 1;
            if (y < 6 || y > 25)
                wall_tex[5][y * TEX_SIZE + x] = stripe ? pack_rgb(230, 180, 24) : pack_rgb(32, 32, 34);
            else if (x < 3 || x > 28)
                wall_tex[5][y * TEX_SIZE + x] = pack_rgb(70, 74, 82);
            else
                wall_tex[5][y * TEX_SIZE + x] = pack_rgb(168 + n / 2, 62 + n / 2, 42 + n / 2);
        }
    }
}

static const uint8_t* glyph_5x7(char c)
{
    static const uint8_t g_space[7] = {0,0,0,0,0,0,0};
    static const uint8_t g_colon[7] = {0,4,0,0,4,0,0};
    static const uint8_t g_slash[7] = {1,1,2,4,8,16,16};
    static const uint8_t g_dash[7]  = {0,0,0,31,0,0,0};
    static const uint8_t g_excl[7]  = {4,4,4,4,4,0,4};
    static const uint8_t g_dot[7]   = {0,0,0,0,0,12,12};
    static const uint8_t g_nums[10][7] = {
        {14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},{30,1,1,14,1,1,30},
        {2,6,10,18,31,2,2},{31,16,16,30,1,1,30},{14,16,16,30,17,17,14},{31,1,2,4,8,8,8},
        {14,17,17,14,17,17,14},{14,17,17,15,1,1,14}
    };
    static const uint8_t g_alpha[26][7] = {
        {14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{14,17,16,16,16,17,14},{30,17,17,17,17,17,30},
        {31,16,16,30,16,16,31},{31,16,16,30,16,16,16},{14,17,16,23,17,17,15},{17,17,17,31,17,17,17},
        {14,4,4,4,4,4,14},{7,2,2,2,18,18,12},{17,18,20,24,20,18,17},{16,16,16,16,16,16,31},
        {17,27,21,21,17,17,17},{17,25,21,19,17,17,17},{14,17,17,17,17,17,14},{30,17,17,30,16,16,16},
        {14,17,17,17,21,18,13},{30,17,17,30,20,18,17},{15,16,16,14,1,1,30},{31,4,4,4,4,4,4},
        {17,17,17,17,17,17,14},{17,17,17,17,17,10,4},{17,17,17,21,21,27,17},{17,17,10,4,10,17,17},
        {17,17,10,4,4,4,4},{31,1,2,4,8,16,31}
    };
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if (c >= '0' && c <= '9') return g_nums[c - '0'];
    if (c >= 'A' && c <= 'Z') return g_alpha[c - 'A'];
    if (c == ':') return g_colon;
    if (c == '/') return g_slash;
    if (c == '-') return g_dash;
    if (c == '!') return g_excl;
    if (c == '.') return g_dot;
    return g_space;
}

static inline void put_px(int x, int y, uint32_t c)
{
    if ((unsigned)x < REN_W && (unsigned)y < FULL_H)
        ren_buf[y * REN_W + x] = c;
}

static void fill_rect(int x, int y, int w, int h, uint32_t c)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > REN_W) w = REN_W - x;
    if (y + h > FULL_H) h = FULL_H - y;
    for (int row = 0; row < h; row++)
    {
        uint32_t* line = &ren_buf[(y + row) * REN_W + x];
        for (int col = 0; col < w; col++)
            line[col] = c;
    }
}

static void draw_text(int x, int y, const char* s, uint32_t color, int scale)
{
    int cx = x;
    while (*s != '\0')
    {
        const uint8_t* g = glyph_5x7(*s++);
        for (int row = 0; row < 7; row++)
        {
            uint8_t bits = g[row];
            for (int col = 0; col < 5; col++)
            {
                if (bits & (1 << (4 - col)))
                {
                    if (scale <= 1) put_px(cx + col, y + row, color);
                    else fill_rect(cx + col * scale, y + row * scale, scale, scale, color);
                }
            }
        }
        cx += 6 * scale;
    }
}

static void draw_int(int x, int y, int val, uint32_t color, int scale)
{
    char buf[16];
    int i = 0;
    if (val < 0) val = 0;
    if (val == 0) buf[i++] = '0';
    else
    {
        char tmp[16];
        int t = 0;
        while (val > 0 && t < 15) { tmp[t++] = (char)('0' + (val % 10)); val /= 10; }
        while (t > 0) buf[i++] = tmp[--t];
    }
    buf[i] = '\0';
    draw_text(x, y, buf, color, scale);
}

static void spawn_particles(int cx, int cy, int count, uint32_t color)
{
    int spawned = 0;
    for (int i = 0; i < MAX_PARTICLES && spawned < count; i++)
    {
        if (particles[i].life == 0)
        {
            uint32_t h = hash2(cx + i * 17, (int)frame_counter + cy * 13);
            particles[i].x = (int16_t)cx;
            particles[i].y = (int16_t)cy;
            particles[i].vx = (int8_t)((int)(h & 7) - 3);
            particles[i].vy = (int8_t)((int)((h >> 3) & 7) - 4);
            particles[i].life = (uint8_t)(8 + (h & 7));
            particles[i].color = color;
            spawned++;
        }
    }
}

static void load_level(int lvl)
{
    if (lvl < 0) lvl = 0;
    if (lvl >= NUM_LEVELS) lvl = NUM_LEVELS - 1;
    cur_level = lvl;

    player_x = (1 << FP_SHIFT) + (FP_ONE / 2);
    player_y = (1 << FP_SHIFT) + (FP_ONE / 2);
    player_ang = 0;
    player_kills = 0;
    has_key = 0;
    fire_timer = 0;
    muzzle_flash = 0;
    damage_flash = 0;
    pickup_flash = 0;
    screen_shake = 0;
    bob_phase = 0;
    bob_amount = 0;

    for (int i = 0; i < MAX_PROJS; i++) projs[i].active = 0;
    for (int i = 0; i < MAX_PARTICLES; i++) particles[i].life = 0;

    static const int8_t esp[NUM_LEVELS][MAX_ENEMIES][3] = {
        /* x, y, type (0=Imp, 1=Cyber-Guard) */
        {{4,1,0},{8,2,0},{12,3,0},{5,6,0},{10,7,1},{13,9,0},{3,10,0},{8,12,0},{11,13,1},{13,14,1},{0,0,-1},{0,0,-1}},
        {{4,1,0},{11,1,0},{13,3,1},{7,4,0},{1,7,0},{12,7,1},{3,9,0},{13,9,0},{6,12,1},{10,12,0},{13,13,1},{11,14,1}},
        {{5,1,0},{10,1,0},{13,2,1},{3,5,1},{12,5,1},{6,6,0},{9,6,0},{3,10,1},{12,10,1},{6,12,0},{9,12,0},{13,13,1}}
    };

    total_enemies = 0;
    for (int i = 0; i < MAX_ENEMIES; i++)
    {
        if (esp[lvl][i][2] < 0) { enemies[i].alive = 0; continue; }
        int t = esp[lvl][i][2];
        enemies[i].x = ((int32_t)esp[lvl][i][0] << FP_SHIFT) + (FP_ONE / 2);
        enemies[i].y = ((int32_t)esp[lvl][i][1] << FP_SHIFT) + (FP_ONE / 2);
        enemies[i].type = t;
        enemies[i].hp = (t == 1) ? (6 + lvl * 2) : (3 + lvl);
        enemies[i].max_hp = enemies[i].hp;
        enemies[i].alive = 1;
        enemies[i].hurt_flash = 0;
        enemies[i].attack_cd = 28 + (i * 5) % 25;
        enemies[i].speed = (t == 1 ? 650 : 880) + lvl * 110;
        total_enemies++;
    }

    /* 1=Medkit, 2=Ammo, 3=Armor, 4=Red Keycard */
    static const int8_t psp[NUM_LEVELS][MAX_PICKUPS][3] = {
        {{4,4,2},{11,1,1},{14,3,3},{2,8,1},{9,9,2},{14,10,1},{4,13,2},{10,14,4},{2,14,2},{13,1,2},{0,0,0},{0,0,0}},
        {{2,1,2},{14,1,3},{7,2,1},{1,5,2},{7,7,4},{14,7,1},{1,10,2},{14,10,2},{4,13,3},{9,13,1},{12,14,2},{0,0,0}},
        {{14,1,3},{1,6,1},{14,6,1},{6,5,2},{9,5,2},{7,11,4},{1,13,3},{14,13,2},{4,14,1},{11,14,2},{7,1,2},{0,0,0}}
    };

    for (int i = 0; i < MAX_PICKUPS; i++)
    {
        if (psp[lvl][i][2] == 0) { pickups[i].active = 0; continue; }
        pickups[i].x = ((int32_t)psp[lvl][i][0] << FP_SHIFT) + (FP_ONE / 2);
        pickups[i].y = ((int32_t)psp[lvl][i][1] << FP_SHIFT) + (FP_ONE / 2);
        pickups[i].type = psp[lvl][i][2];
        pickups[i].active = 1;
    }
}

static void reset_game(void)
{
    player_hp = 100;
    player_armor = 25;
    player_ammo = 36;
    player_score = 0;
    weapon = WEP_SHOTGUN;
    show_minimap = 1;
    load_level(0);
}

static inline int is_solid(int mx, int my)
{
    if (mx < 0 || my < 0 || mx >= MAP_W || my >= MAP_H) return 1;
    uint8_t t = levels[cur_level][my][mx];
    if (t == 5 && has_key) return 0;
    return (t != 0);
}

static void apply_damage_to_player(int dmg)
{
    if (player_armor > 0)
    {
        int absorbed = dmg / 2;
        if (absorbed > player_armor) absorbed = player_armor;
        player_armor -= absorbed;
        dmg -= absorbed;
    }
    player_hp -= dmg;
    damage_flash = 7;
    screen_shake = 4;
    DG_Beep(120, 40);
    if (player_hp <= 0)
    {
        player_hp = 0;
        game_state = STATE_GAMEOVER;
        DG_Beep(90, 220);
    }
}

static void move_player(int32_t dx, int32_t dy)
{
    const int32_t rad = 14000;
    int32_t nx = player_x + dx;
    int32_t ny = player_y + dy;

    if (!is_solid((nx + rad) >> FP_SHIFT, player_y >> FP_SHIFT) &&
        !is_solid((nx - rad) >> FP_SHIFT, player_y >> FP_SHIFT))
        player_x = nx;

    if (!is_solid(player_x >> FP_SHIFT, (ny + rad) >> FP_SHIFT) &&
        !is_solid(player_x >> FP_SHIFT, (ny - rad) >> FP_SHIFT))
        player_y = ny;

    int px = player_x >> FP_SHIFT;
    int py = player_y >> FP_SHIFT;
    if (px >= 0 && py >= 0 && px < MAP_W && py < MAP_H &&
        levels[cur_level][py][px] == 5 && has_key)
    {
        player_score += 500 + (player_kills * 25);
        DG_Beep(660, 70);
        DG_Beep(880, 90);
        if (cur_level + 1 < NUM_LEVELS)
            game_state = STATE_LEVELCLEAR;
        else
            game_state = STATE_WIN;
    }
}

static void fire_weapon(void)
{
    if (fire_timer > 0) return;

    int cost, dmg, cd, hit_tol;
    uint32_t mcol;
    uint32_t beep_f;

    if (weapon == WEP_PISTOL)
    {
        cost = 0; dmg = 2; cd = 7; hit_tol = 17000;
        mcol = pack_rgb(255, 225, 90); beep_f = 520;
    }
    else if (weapon == WEP_SHOTGUN)
    {
        if (player_ammo < 2) { weapon = WEP_PISTOL; return; }
        cost = 2; dmg = 5; cd = 13; hit_tol = 29000;
        mcol = pack_rgb(255, 165, 32); beep_f = 190;
        screen_shake = 3;
    }
    else /* WEP_PLASMA */
    {
        if (player_ammo < 1) { weapon = WEP_PISTOL; return; }
        cost = 1; dmg = 3; cd = 4; hit_tol = 21000;
        mcol = pack_rgb(64, 215, 255); beep_f = 780;
    }

    player_ammo -= cost;
    if (player_ammo < 0) player_ammo = 0;
    fire_timer = cd;
    muzzle_flash = 3;
    muzzle_color = mcol;
    DG_Beep(beep_f, 22);

    int32_t dir_x = cos_lut[player_ang];
    int32_t dir_y = sin_lut[player_ang];

    int hits = 0;
    for (int i = 0; i < MAX_ENEMIES; i++)
    {
        if (!enemies[i].alive) continue;
        int32_t vx = enemies[i].x - player_x;
        int32_t vy = enemies[i].y - player_y;
        int32_t fwd = fp_mul(vx, dir_x) + fp_mul(vy, dir_y);
        if (fwd <= 8000 || fwd > (11 << FP_SHIFT)) continue;

        int32_t side = fp_abs(fp_mul(vx, -dir_y) + fp_mul(vy, dir_x));
        int32_t rad = hit_tol + (fwd >> 5);
        if (side > rad) continue;

        int blocked = 0;
        int steps = fwd >> 13;
        if (steps < 2) steps = 2;
        if (steps > 48) steps = 48;
        for (int s = 1; s < steps; s++)
        {
            int32_t tx = player_x + (int32_t)(((int64_t)vx * s) / steps);
            int32_t ty = player_y + (int32_t)(((int64_t)vy * s) / steps);
            if (is_solid(tx >> FP_SHIFT, ty >> FP_SHIFT)) { blocked = 1; break; }
        }
        if (blocked) continue;

        enemies[i].hp -= dmg;
        enemies[i].hurt_flash = 5;
        hits++;
        spawn_particles(REN_W / 2, REN_H / 2, 8, pack_rgb(255, 110, 40));

        if (enemies[i].hp <= 0)
        {
            enemies[i].alive = 0;
            player_kills++;
            player_score += (enemies[i].type == 1) ? 350 : 150;
            spawn_particles(REN_W / 2, REN_H / 2, 12, pack_rgb(235, 38, 28));
            DG_Beep(320, 30);
        }
        if (weapon != WEP_SHOTGUN)
            break; /* Pompali birden fazla yakin dusmana carpar */
    }
    if (hits > 0 && weapon == WEP_SHOTGUN)
        player_score += hits * 10;
}

static void spawn_enemy_proj(int32_t sx, int32_t sy, int32_t vx, int32_t vy)
{
    for (int i = 0; i < MAX_PROJS; i++)
    {
        if (!projs[i].active)
        {
            projs[i].x = sx;
            projs[i].y = sy;
            projs[i].vx = vx;
            projs[i].vy = vy;
            projs[i].ttl = 95;
            projs[i].active = 1;
            return;
        }
    }
}

static void update_world(void)
{
    if (fire_timer > 0) fire_timer--;
    if (muzzle_flash > 0) muzzle_flash--;
    if (damage_flash > 0) damage_flash--;
    if (pickup_flash > 0) pickup_flash--;
    if (screen_shake > 0) screen_shake--;
    if (bob_amount > 0) bob_amount--;

    for (int i = 0; i < MAX_PARTICLES; i++)
    {
        if (particles[i].life > 0)
        {
            particles[i].x = (int16_t)(particles[i].x + particles[i].vx);
            particles[i].y = (int16_t)(particles[i].y + particles[i].vy);
            particles[i].life--;
        }
    }

    for (int i = 0; i < MAX_PICKUPS; i++)
    {
        if (!pickups[i].active) continue;
        int32_t dx = fp_abs(pickups[i].x - player_x);
        int32_t dy = fp_abs(pickups[i].y - player_y);
        if (dx < 26000 && dy < 26000)
        {
            int took = 0;
            if (pickups[i].type == 1 && player_hp < 100)
            {
                player_hp += 30; if (player_hp > 100) player_hp = 100;
                took = 1; player_score += 25;
            }
            else if (pickups[i].type == 2)
            {
                player_ammo += 14; took = 1; player_score += 25;
            }
            else if (pickups[i].type == 3 && player_armor < 100)
            {
                player_armor += 35; if (player_armor > 100) player_armor = 100;
                took = 1; player_score += 50;
            }
            else if (pickups[i].type == 4)
            {
                has_key = 1; took = 1; player_score += 200;
                DG_Beep(740, 60);
            }
            if (took)
            {
                pickups[i].active = 0;
                pickup_flash = 5;
                DG_Beep(580, 25);
            }
        }
    }

    for (int i = 0; i < MAX_PROJS; i++)
    {
        if (!projs[i].active) continue;
        projs[i].x += projs[i].vx;
        projs[i].y += projs[i].vy;
        projs[i].ttl--;
        if (projs[i].ttl <= 0 || is_solid(projs[i].x >> FP_SHIFT, projs[i].y >> FP_SHIFT))
        {
            projs[i].active = 0;
            continue;
        }
        if (fp_abs(projs[i].x - player_x) < 22000 && fp_abs(projs[i].y - player_y) < 22000)
        {
            projs[i].active = 0;
            apply_damage_to_player(10);
        }
    }

    for (int i = 0; i < MAX_ENEMIES; i++)
    {
        if (!enemies[i].alive) continue;
        if (enemies[i].hurt_flash > 0) enemies[i].hurt_flash--;
        if (enemies[i].attack_cd > 0) enemies[i].attack_cd--;

        int32_t vx = player_x - enemies[i].x;
        int32_t vy = player_y - enemies[i].y;
        uint64_t dist_sq = (uint64_t)((int64_t)(vx >> 8) * (vx >> 8) + (int64_t)(vy >> 8) * (vy >> 8));
        int32_t dist = isqrt_u64(dist_sq) << 8;

        if (dist > 36000 && dist < (8 << FP_SHIFT))
        {
            int32_t sx = (int32_t)(((int64_t)vx * enemies[i].speed) / dist);
            int32_t sy = (int32_t)(((int64_t)vy * enemies[i].speed) / dist);
            int32_t nx = enemies[i].x + sx;
            int32_t ny = enemies[i].y + sy;
            if (!is_solid(nx >> FP_SHIFT, enemies[i].y >> FP_SHIFT)) enemies[i].x = nx;
            if (!is_solid(enemies[i].x >> FP_SHIFT, ny >> FP_SHIFT)) enemies[i].y = ny;

            /* Uzaktan ates topu firlatma */
            if (dist < (6 << FP_SHIFT) && enemies[i].attack_cd == 0)
            {
                int32_t ps = (enemies[i].type == 1) ? 4600 : 3800;
                int32_t pvx = (int32_t)(((int64_t)vx * ps) / dist);
                int32_t pvy = (int32_t)(((int64_t)vy * ps) / dist);
                spawn_enemy_proj(enemies[i].x, enemies[i].y, pvx, pvy);
                enemies[i].attack_cd = (enemies[i].type == 1) ? 55 : 78;
            }
        }
        else if (dist <= 40000 && enemies[i].attack_cd == 0)
        {
            apply_damage_to_player((enemies[i].type == 1) ? 14 : 9);
            enemies[i].attack_cd = 32;
        }
    }
}

static void render_scene(void)
{
    int32_t dir_x = cos_lut[player_ang];
    int32_t dir_y = sin_lut[player_ang];
    int32_t plane_x = fp_mul(-dir_y, 43254);
    int32_t plane_y = fp_mul(dir_x,  43254);

    int shake_y = (screen_shake > 0) ? (((int)(frame_counter & 1) ? 2 : -2)) : 0;

    for (int y = 0; y < REN_H; y++)
    {
        uint32_t c;
        if (y < REN_H / 2)
        {
            int d = (REN_H / 2) - y;
            if (cur_level == 1)      c = pack_rgb(12 + d/10, 18 + d/7, 32 + d/5);
            else if (cur_level == 2) c = pack_rgb(30 + d/5, 10 + d/10, 12 + d/10);
            else                     c = pack_rgb(18 + d/8, 12 + d/10, 24 + d/6);
        }
        else
        {
            int d = y - (REN_H / 2);
            c = pack_rgb(28 + d / 4, 24 + d / 5, 22 + d / 5);
        }
        uint32_t* line = &ren_buf[y * REN_W];
        for (int x = 0; x < REN_W; x++) line[x] = c;
    }

    for (int x = 0; x < REN_W; x++)
    {
        int32_t cam_x = (int32_t)(((int64_t)(2 * x - REN_W) * FP_ONE) / REN_W);
        int32_t ray_dx = dir_x + fp_mul(plane_x, cam_x);
        int32_t ray_dy = dir_y + fp_mul(plane_y, cam_x);

        int map_x = player_x >> FP_SHIFT;
        int map_y = player_y >> FP_SHIFT;

        int32_t delta_x = (ray_dx == 0) ? 0x3FFFFFFF : fp_abs((int32_t)(((int64_t)FP_ONE << FP_SHIFT) / ray_dx));
        int32_t delta_y = (ray_dy == 0) ? 0x3FFFFFFF : fp_abs((int32_t)(((int64_t)FP_ONE << FP_SHIFT) / ray_dy));

        int step_x, step_y;
        int32_t side_x, side_y;

        if (ray_dx < 0) { step_x = -1; side_x = fp_mul(player_x - (map_x << FP_SHIFT), delta_x); }
        else            { step_x = 1;  side_x = fp_mul(((map_x + 1) << FP_SHIFT) - player_x, delta_x); }

        if (ray_dy < 0) { step_y = -1; side_y = fp_mul(player_y - (map_y << FP_SHIFT), delta_y); }
        else            { step_y = 1;  side_y = fp_mul(((map_y + 1) << FP_SHIFT) - player_y, delta_y); }

        int hit = 0, side = 0, tex_id = 1;
        for (int iter = 0; iter < 48; iter++)
        {
            if (side_x < side_y) { side_x += delta_x; map_x += step_x; side = 0; }
            else                 { side_y += delta_y; map_y += step_y; side = 1; }

            if (map_x < 0 || map_y < 0 || map_x >= MAP_W || map_y >= MAP_H) { hit = 1; break; }
            if (levels[cur_level][map_y][map_x] != 0)
            {
                tex_id = levels[cur_level][map_y][map_x];
                if (tex_id > 5) tex_id = 1;
                hit = 1;
                break;
            }
        }
        if (!hit) { z_buf[x] = 0x3FFFFFFF; continue; }

        int32_t perp_dist = (side == 0) ? (side_x - delta_x) : (side_y - delta_y);
        if (perp_dist < 4096) perp_dist = 4096;
        z_buf[x] = perp_dist;

        int line_h = (int)(((int64_t)REN_H << FP_SHIFT) / perp_dist);
        int draw_start = (REN_H / 2) - (line_h / 2) + shake_y;
        int draw_end   = (REN_H / 2) + (line_h / 2) + shake_y;
        if (draw_start < 0) draw_start = 0;
        if (draw_end >= REN_H) draw_end = REN_H - 1;

        int32_t wall_x = (side == 0) ? (player_y + fp_mul(perp_dist, ray_dy))
                                     : (player_x + fp_mul(perp_dist, ray_dx));
        wall_x &= (FP_ONE - 1);
        int tx = (wall_x * TEX_SIZE) >> FP_SHIFT;
        if (tx < 0) tx = 0; if (tx >= TEX_SIZE) tx = TEX_SIZE - 1;

        int shade = 256 - (perp_dist >> 11);
        if (side == 1) shade = (shade * 185) >> 8;
        if (shade < 28) shade = 28; if (shade > 256) shade = 256;

        int32_t step = (line_h > 0) ? ((TEX_SIZE << FP_SHIFT) / line_h) : 0;
        int32_t tex_pos = (draw_start - shake_y - (REN_H / 2) + (line_h / 2)) * step;

        for (int y = draw_start; y <= draw_end; y++)
        {
            int ty = (tex_pos >> FP_SHIFT) & (TEX_SIZE - 1);
            tex_pos += step;
            uint32_t c = wall_tex[tex_id][ty * TEX_SIZE + tx];
            ren_buf[y * REN_W + x] = shade_color(c, shade);
        }
    }

    int32_t inv_det_num = fp_mul(plane_x, dir_y) - fp_mul(dir_x, plane_y);
    if (inv_det_num == 0) inv_det_num = 1;

    /* Dusmanlar */
    for (int i = 0; i < MAX_ENEMIES; i++)
    {
        if (!enemies[i].alive) continue;
        int32_t sx = enemies[i].x - player_x;
        int32_t sy = enemies[i].y - player_y;
        int32_t tx = (int32_t)(((int64_t)(fp_mul(dir_y, sx) - fp_mul(dir_x, sy)) << FP_SHIFT) / inv_det_num);
        int32_t ty = (int32_t)(((int64_t)(fp_mul(-plane_y, sx) + fp_mul(plane_x, sy)) << FP_SHIFT) / inv_det_num);
        if (ty <= 8000) continue;

        int scr_x = (REN_W / 2) + (int)(((int64_t)tx * (REN_W / 2)) / ty);
        int hscale = (enemies[i].type == 1) ? 8 : 7;
        int spr_h = (int)(((int64_t)(REN_H * hscale / 10) << FP_SHIFT) / ty);
        if (spr_h < 4) continue; if (spr_h > REN_H) spr_h = REN_H;
        int spr_w = (spr_h * 3) / 4;

        int sy0 = (REN_H / 2) - (spr_h / 2) + (spr_h / 8) + shake_y;
        int sy1 = sy0 + spr_h;
        int sx0 = scr_x - (spr_w / 2);
        int sx1 = scr_x + (spr_w / 2);
        int shade = 256 - (ty >> 11);
        if (shade < 36) shade = 36; if (shade > 256) shade = 256;

        uint32_t body = (enemies[i].type == 1) ? pack_rgb(66, 108, 152) : pack_rgb(142, 42, 34);
        uint32_t head = (enemies[i].type == 1) ? pack_rgb(92, 138, 188) : pack_rgb(188, 62, 46);
        uint32_t eye  = (enemies[i].type == 1) ? pack_rgb(255, 64, 64)  : pack_rgb(255, 225, 42);

        for (int cx = sx0; cx < sx1; cx++)
        {
            if (cx < 0 || cx >= REN_W || ty >= z_buf[cx]) continue;
            int u = ((cx - sx0) * 16) / (spr_w > 0 ? spr_w : 1);
            for (int cy = sy0; cy < sy1; cy++)
            {
                if (cy < 0 || cy >= REN_H) continue;
                int v = ((cy - sy0) * 16) / (spr_h > 0 ? spr_h : 1);
                int inside = 0; uint32_t col = body;
                if (v >= 2 && v <= 5 && u >= 5 && u <= 10) { inside = 1; col = head; }
                if ((v == 1 || v == 2) && (u == 4 || u == 11)) { inside = 1; col = pack_rgb(228, 208, 148); }
                if (v == 3 && (u == 6 || u == 9)) { inside = 1; col = eye; }
                if (v >= 6 && v <= 11 && u >= 4 && u <= 11) { inside = 1; col = body; }
                if (v >= 7 && v <= 10 && (u == 2 || u == 3 || u == 12 || u == 13)) { inside = 1; col = head; }
                if (v >= 12 && v <= 15 && ((u >= 4 && u <= 6) || (u >= 9 && u <= 11))) { inside = 1; col = shade_color(body, 175); }
                if (inside)
                    ren_buf[cy * REN_W + cx] = (enemies[i].hurt_flash > 0) ? 0xFFFFFFFFU : shade_color(col, shade);
            }
        }
    }

    /* Esyalar (Medkit, Ammo, Armor, Red Key) */
    int bob = (sin_lut[(frame_counter * 18) & ANG_MASK] * 4) >> FP_SHIFT;
    for (int i = 0; i < MAX_PICKUPS; i++)
    {
        if (!pickups[i].active) continue;
        int32_t sx = pickups[i].x - player_x;
        int32_t sy = pickups[i].y - player_y;
        int32_t tx = (int32_t)(((int64_t)(fp_mul(dir_y, sx) - fp_mul(dir_x, sy)) << FP_SHIFT) / inv_det_num);
        int32_t ty = (int32_t)(((int64_t)(fp_mul(-plane_y, sx) + fp_mul(plane_x, sy)) << FP_SHIFT) / inv_det_num);
        if (ty <= 8000) continue;

        int scr_x = (REN_W / 2) + (int)(((int64_t)tx * (REN_W / 2)) / ty);
        int spr_h = (int)(((int64_t)(REN_H / 4) << FP_SHIFT) / ty);
        if (spr_h < 3) continue; if (spr_h > 48) spr_h = 48;

        int sy0 = (REN_H / 2) + spr_h / 2 + bob + shake_y;
        int sx0 = scr_x - spr_h / 2;
        for (int cx = sx0; cx < sx0 + spr_h; cx++)
        {
            if (cx < 0 || cx >= REN_W || ty >= z_buf[cx]) continue;
            for (int cy = sy0; cy < sy0 + spr_h; cy++)
            {
                if (cy < 0 || cy >= REN_H) continue;
                int u = cx - sx0, v = cy - sy0;
                uint32_t col;
                if (pickups[i].type == 1)
                    col = ((u >= spr_h/3 && u <= 2*spr_h/3) || (v >= spr_h/3 && v <= 2*spr_h/3)) ? pack_rgb(230,38,38) : pack_rgb(240,242,248);
                else if (pickups[i].type == 2)
                    col = (v < spr_h/3) ? pack_rgb(238,198,46) : pack_rgb(138,112,42);
                else if (pickups[i].type == 3)
                    col = pack_rgb(56, 210, 120);
                else
                    col = (u > 2 && u < spr_h-2 && v > 2 && v < spr_h-2) ? pack_rgb(255, 64, 52) : pack_rgb(255, 225, 64);
                ren_buf[cy * REN_W + cx] = col;
            }
        }
    }

    /* Dusman ates toplari */
    for (int i = 0; i < MAX_PROJS; i++)
    {
        if (!projs[i].active) continue;
        int32_t sx = projs[i].x - player_x;
        int32_t sy = projs[i].y - player_y;
        int32_t tx = (int32_t)(((int64_t)(fp_mul(dir_y, sx) - fp_mul(dir_x, sy)) << FP_SHIFT) / inv_det_num);
        int32_t ty = (int32_t)(((int64_t)(fp_mul(-plane_y, sx) + fp_mul(plane_x, sy)) << FP_SHIFT) / inv_det_num);
        if (ty <= 8000) continue;

        int scr_x = (REN_W / 2) + (int)(((int64_t)tx * (REN_W / 2)) / ty);
        int r = (int)(((int64_t)(REN_H / 14) << FP_SHIFT) / ty);
        if (r < 2) r = 2; if (r > 18) r = 18;
        int sy0 = (REN_H / 2) + shake_y;
        for (int cx = scr_x - r; cx <= scr_x + r; cx++)
        {
            if (cx < 0 || cx >= REN_W || ty >= z_buf[cx]) continue;
            for (int cy = sy0 - r; cy <= sy0 + r; cy++)
            {
                if (cy < 0 || cy >= REN_H) continue;
                int dx = cx - scr_x, dy = cy - sy0;
                int d2 = dx * dx + dy * dy;
                if (d2 <= r * r)
                    ren_buf[cy * REN_W + cx] = (d2 < (r * r) / 3) ? pack_rgb(255, 250, 180) : pack_rgb(255, 110, 28);
            }
        }
    }

    /* Parcaciklar */
    for (int i = 0; i < MAX_PARTICLES; i++)
    {
        if (particles[i].life > 0)
            fill_rect(particles[i].x, particles[i].y, 2, 2, particles[i].color);
    }
}

static void draw_weapon_and_hud(void)
{
    if (game_state == STATE_PLAYING)
    {
        int cx = REN_W / 2, cy = REN_H / 2;
        uint32_t xcol = (weapon == WEP_PLASMA) ? pack_rgb(90, 230, 255) : pack_rgb(255, 230, 110);
        fill_rect(cx - 5, cy, 3, 1, xcol);
        fill_rect(cx + 3, cy, 3, 1, xcol);
        fill_rect(cx, cy - 5, 1, 3, xcol);
        fill_rect(cx, cy + 3, 1, 3, xcol);
    }

    int bx = (REN_W / 2) + ((sin_lut[bob_phase & ANG_MASK] * bob_amount) >> (FP_SHIFT + 1));
    int by = HUD_Y - 46 + (fire_timer > 5 ? 10 : fire_timer) +
             ((fp_abs(cos_lut[bob_phase & ANG_MASK]) * bob_amount) >> (FP_SHIFT + 2));

    if (muzzle_flash > 0)
    {
        fill_rect(bx - 18, by - 22, 36, 22, muzzle_color);
        fill_rect(bx - 10, by - 16, 20, 14, 0xFFFFFFFFU);
    }

    if (weapon == WEP_PISTOL)
    {
        fill_rect(bx - 5, by - 4, 10, 18, pack_rgb(108, 114, 124));
        fill_rect(bx - 7, by + 12, 14, 34, pack_rgb(56, 60, 68));
    }
    else if (weapon == WEP_SHOTGUN)
    {
        fill_rect(bx - 10, by - 4, 20, 18, pack_rgb(84, 88, 96));
        fill_rect(bx - 6,  by - 8, 12, 12, pack_rgb(122, 126, 134));
        fill_rect(bx - 14, by + 12, 28, 36, pack_rgb(56, 60, 68));
        fill_rect(bx - 4,  by + 16, 8,  28, pack_rgb(190, 96, 36));
    }
    else
    {
        fill_rect(bx - 11, by - 6, 22, 20, pack_rgb(48, 72, 122));
        fill_rect(bx - 7,  by - 2, 14, 12, pack_rgb(64, 215, 255));
        fill_rect(bx - 13, by + 12, 26, 36, pack_rgb(38, 48, 72));
    }

    /* Mini harita */
    if (show_minimap && game_state == STATE_PLAYING)
    {
        int mx0 = REN_W - (MAP_W * 3) - 6, my0 = 6;
        fill_rect(mx0 - 2, my0 - 2, MAP_W * 3 + 4, MAP_H * 3 + 4, pack_rgb(10, 14, 22));
        for (int y = 0; y < MAP_H; y++)
            for (int x = 0; x < MAP_W; x++)
            {
                uint8_t t = levels[cur_level][y][x];
                uint32_t c = (t == 0) ? pack_rgb(24,28,38) : (t == 5) ? pack_rgb(240,200,40) : pack_rgb(112,124,148);
                fill_rect(mx0 + x * 3, my0 + y * 3, 3, 3, c);
            }
        for (int i = 0; i < MAX_PICKUPS; i++)
        {
            if (!pickups[i].active) continue;
            uint32_t c = (pickups[i].type == 4) ? pack_rgb(255,64,64)
                       : (pickups[i].type == 3) ? pack_rgb(60,235,120)
                       : (pickups[i].type == 1) ? pack_rgb(240,240,240)
                                                : pack_rgb(245,220,60);
            put_px(mx0 + (pickups[i].x >> FP_SHIFT) * 3 + 1, my0 + (pickups[i].y >> FP_SHIFT) * 3 + 1, c);
        }
        for (int i = 0; i < MAX_ENEMIES; i++)
        {
            if (!enemies[i].alive) continue;
            fill_rect(mx0 + (enemies[i].x >> FP_SHIFT) * 3, my0 + (enemies[i].y >> FP_SHIFT) * 3, 2, 2,
                      enemies[i].type == 1 ? pack_rgb(80, 180, 255) : pack_rgb(255, 52, 52));
        }
        fill_rect(mx0 + (player_x >> FP_SHIFT) * 3, my0 + (player_y >> FP_SHIFT) * 3, 2, 2, pack_rgb(72, 255, 190));
    }

    /* Alt HUD paneli */
    fill_rect(0, HUD_Y, REN_W, FULL_H - HUD_Y, pack_rgb(36, 40, 48));
    fill_rect(0, HUD_Y, REN_W, 2, pack_rgb(122, 128, 138));
    fill_rect(0, FULL_H - 2, REN_W, 2, pack_rgb(18, 20, 24));

    fill_rect(64,  HUD_Y + 4, 2, 32, pack_rgb(20, 22, 26));
    fill_rect(128, HUD_Y + 4, 2, 32, pack_rgb(20, 22, 26));
    fill_rect(192, HUD_Y + 4, 2, 32, pack_rgb(20, 22, 26));
    fill_rect(256, HUD_Y + 4, 2, 32, pack_rgb(20, 22, 26));

    draw_text(8, HUD_Y + 6, "AMMO", pack_rgb(205,212,220), 1);
    draw_int(8,  HUD_Y + 17, player_ammo, pack_rgb(255,200,56), 2);

    draw_text(72, HUD_Y + 6, "HP", pack_rgb(205,212,220), 1);
    draw_int(72,  HUD_Y + 17, player_hp, player_hp > 30 ? pack_rgb(245,72,64) : pack_rgb(255,24,24), 2);

    draw_text(136, HUD_Y + 6, "ARM", pack_rgb(205,212,220), 1);
    draw_int(136,  HUD_Y + 17, player_armor, pack_rgb(76,228,128), 2);

    draw_text(200, HUD_Y + 6, "LVL", pack_rgb(205,212,220), 1);
    draw_int(200,  HUD_Y + 17, cur_level + 1, pack_rgb(140,210,255), 2);
    draw_text(220, HUD_Y + 6, "KEY", has_key ? pack_rgb(255,80,70) : pack_rgb(95,100,110), 1);
    fill_rect(222, HUD_Y + 18, 18, 12, has_key ? pack_rgb(255,64,52) : pack_rgb(48,52,60));

    draw_text(264, HUD_Y + 6, "SCORE", pack_rgb(205,212,220), 1);
    draw_int(264,  HUD_Y + 17, player_score, pack_rgb(130,215,255), 1);
    draw_text(264, HUD_Y + 28, weapon == 0 ? "1:TAB" : weapon == 1 ? "2:POMP" : "3:PLZ", pack_rgb(255,210,90), 1);

    if (damage_flash > 0)
    {
        for (int y = 0; y < REN_H; y++)
            for (int x = 0; x < REN_W; x++)
                if (x < 6 || x >= REN_W - 6 || y < 6 || y >= REN_H - 6)
                    ren_buf[y * REN_W + x] = pack_rgb(235, 32, 24);
    }
    else if (pickup_flash > 0)
    {
        for (int y = 0; y < REN_H; y++)
            for (int x = 0; x < REN_W; x++)
                if (x < 4 || x >= REN_W - 4 || y < 4 || y >= REN_H - 4)
                    ren_buf[y * REN_W + x] = pack_rgb(255, 215, 64);
    }

    if (game_state == STATE_TITLE)
    {
        fill_rect(44, 34, 232, 90, pack_rgb(14, 16, 26));
        fill_rect(44, 34, 232, 2, pack_rgb(232, 74, 40));
        fill_rect(44, 122, 232, 2, pack_rgb(232, 74, 40));
        draw_text(86, 48, "DOOM 2.4", pack_rgb(245, 88, 42), 3);
        draw_text(58, 78, "WASD/OK:HAREKET  SHIFT:KOS", pack_rgb(215, 225, 238), 1);
        draw_text(58, 90, "1-3:SILAH  SPACE/TIK:ATES", pack_rgb(190, 210, 235), 1);
        draw_text(98, 106, "BASLA: SPACE", pack_rgb(255, 225, 92), 1);
    }
    else if (game_state == STATE_LEVELCLEAR)
    {
        fill_rect(54, 46, 212, 66, pack_rgb(18, 36, 48));
        draw_text(74, 60, "BOLUM TAMAM!", pack_rgb(112, 232, 255), 2);
        draw_text(74, 88, "SONRAKI: SPACE", pack_rgb(255, 225, 92), 1);
    }
    else if (game_state == STATE_WIN)
    {
        fill_rect(58, 48, 204, 62, pack_rgb(18, 38, 24));
        draw_text(96, 62, "KAZANDIN!", pack_rgb(112, 245, 132), 2);
        draw_text(78, 88, "R:TEKRAR  ESC:CIKIS", pack_rgb(225, 238, 228), 1);
    }
    else if (game_state == STATE_GAMEOVER)
    {
        fill_rect(58, 48, 204, 62, pack_rgb(48, 16, 16));
        draw_text(92, 62, "OLDUN!", pack_rgb(255, 92, 84), 2);
        draw_text(78, 88, "R:TEKRAR  ESC:CIKIS", pack_rgb(240, 222, 222), 1);
    }
}

static void present_2x(void)
{
    uint32_t* dst = DG_ScreenBuffer;
    for (int y = 0; y < FULL_H; y++)
    {
        const uint32_t* src_line = &ren_buf[y * REN_W];
        uint32_t* dst0 = &dst[(y * 2) * OUT_W];
        uint32_t* dst1 = dst0 + OUT_W;
        for (int x = 0; x < REN_W; x++)
        {
            uint32_t c = src_line[x];
            dst0[x * 2] = c; dst0[x * 2 + 1] = c;
            dst1[x * 2] = c; dst1[x * 2 + 1] = c;
        }
    }
    DG_DrawFrame();
}

int main(int argc, char** argv)
{
    (void)argc;
    (void)argv;

    u_print("GOROS 2.4 DOOM baslatiliyor...\n");
    init_trig_lut();
    init_textures();
    DG_Init();
    reset_game();
    game_state = STATE_TITLE;

    int running = 1;
    goros_input_state_t in;

    while (running)
    {
        frame_counter++;
        int moved = 0;

        /* Gercek zamanli basili tus + fare durumu */
        int has_state = DG_PollInput(&in);
        if (has_state)
        {
            if (in.keys[SC_ESC] || in.keys[SC_X])
                break;

            int space_now = in.keys[SC_SPACE] || in.keys[SC_ENTER] || (in.mouse_buttons & MOUSE_BTN_LEFT);
            int m_now = in.keys[SC_M] || in.keys[SC_TAB];
            int r_now = in.keys[SC_R];

            if (game_state == STATE_TITLE)
            {
                if (space_now && !prev_space_key)
                {
                    reset_game();
                    game_state = STATE_PLAYING;
                }
            }
            else if (game_state == STATE_LEVELCLEAR)
            {
                if (space_now && !prev_space_key)
                {
                    load_level(cur_level + 1);
                    game_state = STATE_PLAYING;
                }
            }
            else if (game_state == STATE_WIN || game_state == STATE_GAMEOVER)
            {
                if ((r_now && !prev_r_key) || (space_now && !prev_space_key))
                {
                    reset_game();
                    game_state = STATE_PLAYING;
                }
            }
            else /* STATE_PLAYING */
            {
                if (in.keys[SC_1]) weapon = WEP_PISTOL;
                if (in.keys[SC_2]) weapon = WEP_SHOTGUN;
                if (in.keys[SC_3]) weapon = WEP_PLASMA;
                if (m_now && !prev_m_key) show_minimap = !show_minimap;
                if (r_now && !prev_r_key) reset_game();

                int32_t speed = (in.shift || in.keys[SC_SHIFT_L] || in.keys[SC_SHIFT_R]) ? 8200 : 5400;
                int32_t fwd_x = fp_mul(cos_lut[player_ang], speed);
                int32_t fwd_y = fp_mul(sin_lut[player_ang], speed);
                int32_t str_x = fp_mul(-sin_lut[player_ang], speed);
                int32_t str_y = fp_mul(cos_lut[player_ang], speed);

                /* Coklu basili tus: ileri + yan adim + donme + ates ayni anda! */
                if (in.keys[SC_W] || in.ext_keys[SC_EXT_UP])   { move_player(fwd_x, fwd_y); moved = 1; }
                if (in.keys[SC_S] || in.ext_keys[SC_EXT_DOWN]) { move_player(-fwd_x, -fwd_y); moved = 1; }
                if (in.keys[SC_A])                             { move_player(-str_x, -str_y); moved = 1; }
                if (in.keys[SC_D])                             { move_player(str_x, str_y); moved = 1; }

                if (in.keys[SC_Q] || in.ext_keys[SC_EXT_LEFT])  player_ang = (player_ang - 16) & ANG_MASK;
                if (in.keys[SC_E] || in.ext_keys[SC_EXT_RIGHT]) player_ang = (player_ang + 16) & ANG_MASK;

                /* Fare yatay bakis destegi */
                if (in.mouse_dx != 0)
                {
                    int turn = in.mouse_dx * 2;
                    if (turn > 48) turn = 48;
                    if (turn < -48) turn = -48;
                    player_ang = (player_ang + turn) & ANG_MASK;
                }

                /* Basili tutarak surekli ates */
                if (space_now || in.keys[SC_F])
                    fire_weapon();
            }

            prev_space_key = space_now;
            prev_m_key = m_now;
            prev_r_key = r_now;
        }
        else
        {
            /* Eski cekirdek yedegi: sys_read */
            int pressed = 0; unsigned char key = 0;
            while (DG_GetKey(&pressed, &key))
            {
                if (key == 27 || key == 'x' || key == 'X') { running = 0; break; }
                if (game_state == STATE_PLAYING && (key == ' ' || key == 'f')) fire_weapon();
            }
        }

        if (!running) break;

        if (game_state == STATE_TITLE)
        {
            player_ang = (player_ang + 2) & ANG_MASK;
        }
        else if (game_state == STATE_PLAYING)
        {
            if (moved) { bob_phase = (bob_phase + 64) & ANG_MASK; bob_amount = 8; }
            update_world();
        }

        render_scene();
        draw_weapon_and_hud();
        present_2x();
        DG_SleepMs(20);
    }

    u_print("GOROS 2.4 DOOM kapatildi.\n");
    return 0;
}
