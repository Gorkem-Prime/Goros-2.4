#include "kernel.h"

/* GOROS 2.4 Medya Oynatici (Gercek WAV PCM oynatma + MP3/MP4 ayristirici) */

#define MP_MAX_FILE_BYTES (12 * 1024 * 1024)
#define MP_CTRL_H         62

typedef enum
{
    MP_FMT_NONE = 0,
    MP_FMT_WAV,
    MP_FMT_MP3,
    MP_FMT_MP4
} mp_format_t;

typedef struct
{
    char path[VFS_PATH_MAX];
    char title[64];
    char artist[64];
    char format_info[96];
    char status[64];
    mp_format_t format;
    uint8_t* file_data;
    size_t file_size;
    uint32_t sample_rate;
    uint16_t channels;
    uint16_t bits;
    uint32_t bitrate_kbps;
    uint32_t duration_sec;
    uint32_t video_w;
    uint32_t video_h;
    int playing;
    uint64_t play_start_tick;
} mp_state_t;

static uint16_t mp_u16le(const uint8_t* p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static uint32_t mp_u32le(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint32_t mp_u32be(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3]; }

static void mp_parse_wav(mp_state_t* st)
{
    const uint8_t* d = st->file_data;
    size_t n = st->file_size;
    if (d == NULL || n < 44 || memcmp(d, "RIFF", 4) != 0 || memcmp(d + 8, "WAVE", 4) != 0)
    {
        strncpy(st->status, "Invalid WAV file", sizeof(st->status) - 1);
        return;
    }

    size_t pos = 12;
    uint32_t data_bytes = 0;
    while (pos + 8 <= n)
    {
        uint32_t csize = mp_u32le(d + pos + 4);
        size_t pay = pos + 8;
        if (csize > n - pay) break;
        if (memcmp(d + pos, "fmt ", 4) == 0 && csize >= 16)
        {
            st->channels = mp_u16le(d + pay + 2);
            st->sample_rate = mp_u32le(d + pay + 4);
            st->bits = mp_u16le(d + pay + 14);
        }
        else if (memcmp(d + pos, "data", 4) == 0)
        {
            data_bytes = csize;
        }
        pos = pay + csize + (csize & 1U);
    }

    uint32_t byte_rate = st->sample_rate * st->channels * (st->bits / 8U);
    if (byte_rate > 0)
    {
        st->bitrate_kbps = (byte_rate * 8U) / 1000U;
        st->duration_sec = data_bytes / byte_rate;
    }
    snprintf(st->format_info, sizeof(st->format_info),
             "WAV PCM  |  %u Hz  |  %u-bit  |  %s",
             st->sample_rate, st->bits, st->channels == 2 ? "Stereo" : "Mono");
    strncpy(st->status, "Ready (SB16 / AC'97 playback)", sizeof(st->status) - 1);
}

static void mp_parse_mp3(mp_state_t* st)
{
    static const uint16_t br_v1_l3[16]  = { 0,32,40,48,56,64,80,96,112,128,160,192,224,256,320,0 };
    static const uint16_t br_v2_l3[16]  = { 0,8,16,24,32,40,48,56,64,80,96,112,128,144,160,0 };
    static const uint32_t sr_v1[4]      = { 44100, 48000, 32000, 0 };
    static const uint32_t sr_v2[4]      = { 22050, 24000, 16000, 0 };
    static const uint32_t sr_v25[4]     = { 11025, 12000, 8000,  0 };

    const uint8_t* d = st->file_data;
    size_t n = st->file_size;
    size_t pos = 0;

    /* ID3v2 etiketi */
    if (n >= 10 && memcmp(d, "ID3", 3) == 0)
    {
        uint32_t tag_size = ((uint32_t)(d[6] & 0x7F) << 21) |
                            ((uint32_t)(d[7] & 0x7F) << 14) |
                            ((uint32_t)(d[8] & 0x7F) << 7) |
                            (uint32_t)(d[9] & 0x7F);
        size_t p = 10;
        size_t end = (10 + tag_size < n) ? (10 + tag_size) : n;
        while (p + 10 <= end)
        {
            uint32_t fsize = mp_u32be(d + p + 4);
            if (fsize == 0 || p + 10 + fsize > end) break;
            if ((memcmp(d + p, "TIT2", 4) == 0 || memcmp(d + p, "TPE1", 4) == 0) && fsize > 1)
            {
                char* dst = (memcmp(d + p, "TIT2", 4) == 0) ? st->title : st->artist;
                size_t cap = (memcmp(d + p, "TIT2", 4) == 0) ? sizeof(st->title) : sizeof(st->artist);
                uint8_t enc = d[p + 10];
                const uint8_t* src = d + p + 11;
                size_t slen = fsize - 1;
                size_t out = 0;
                if (enc == 1 || enc == 2) /* UTF-16 */
                {
                    size_t start = (slen >= 2 && ((src[0] == 0xFF && src[1] == 0xFE) || (src[0] == 0xFE && src[1] == 0xFF))) ? 2 : 0;
                    int le = (slen >= 2 && src[0] == 0xFF && src[1] == 0xFE);
                    for (size_t k = start; k + 1 < slen && out + 1 < cap; k += 2)
                    {
                        uint16_t ch = le ? ((uint16_t)src[k] | ((uint16_t)src[k + 1] << 8))
                                         : (((uint16_t)src[k] << 8) | (uint16_t)src[k + 1]);
                        if (ch == 0) break;
                        dst[out++] = (ch < 128) ? (char)ch : '?';
                    }
                    dst[out] = '\0';
                }
                else
                {
                    if (slen >= cap) slen = cap - 1;
                    memcpy(dst, src, slen);
                    dst[slen] = '\0';
                }
            }
            p += 10 + fsize;
        }
        pos = (10 + tag_size < n) ? (10 + tag_size) : 0;
    }

    /* MPEG-1/2/2.5 Layer III kare tarama + Xing/Info VBR sure hesaplama */
    uint32_t first_offset = 0;
    int mpeg_ver = 1;
    uint32_t frame_count = 0;
    uint32_t xing_frames = 0;
    uint64_t br_sum = 0;

    size_t i = pos;
    while (i + 4 <= n)
    {
        if (d[i] != 0xFF || (d[i + 1] & 0xE0) != 0xE0) { i++; continue; }
        uint8_t ver_bits = (uint8_t)((d[i + 1] >> 3) & 0x03);
        uint8_t layer_bits = (uint8_t)((d[i + 1] >> 1) & 0x03);
        uint8_t br_idx = (uint8_t)((d[i + 2] >> 4) & 0x0F);
        uint8_t sr_idx = (uint8_t)((d[i + 2] >> 2) & 0x03);
        uint8_t pad = (uint8_t)((d[i + 2] >> 1) & 0x01);
        uint8_t ch_mode = (uint8_t)((d[i + 3] >> 6) & 0x03);

        if (ver_bits == 1 || layer_bits != 1 || br_idx == 0 || br_idx == 15 || sr_idx == 3)
        {
            i++;
            continue;
        }

        uint32_t br = (ver_bits == 3) ? br_v1_l3[br_idx] : br_v2_l3[br_idx];
        uint32_t sr = (ver_bits == 3) ? sr_v1[sr_idx] : (ver_bits == 2 ? sr_v2[sr_idx] : sr_v25[sr_idx]);
        uint32_t frame_len = (ver_bits == 3) ? ((144U * br * 1000U) / sr + pad)
                                             : ((72U  * br * 1000U) / sr + pad);
        if (frame_len < 4 || i + frame_len > n) break;

        if (frame_count == 0)
        {
            first_offset = (uint32_t)i;
            mpeg_ver = (ver_bits == 3) ? 1 : 2;
            st->bitrate_kbps = br;
            st->sample_rate = sr;
            st->channels = (ch_mode == 3) ? 1 : 2;

            size_t side = (ver_bits == 3) ? ((ch_mode == 3) ? 21 : 36)
                                          : ((ch_mode == 3) ? 13 : 21);
            if (i + side + 12 <= n &&
                (memcmp(d + i + side, "Xing", 4) == 0 || memcmp(d + i + side, "Info", 4) == 0))
            {
                uint32_t flags = mp_u32be(d + i + side + 4);
                if (flags & 1U)
                    xing_frames = mp_u32be(d + i + side + 8);
            }
        }
        br_sum += br;
        frame_count++;
        i += frame_len;
    }

    uint32_t spf = (mpeg_ver == 1) ? 1152U : 576U;
    if (xing_frames > 0 && st->sample_rate > 0)
        st->duration_sec = (uint32_t)(((uint64_t)xing_frames * spf) / st->sample_rate);
    else if (frame_count > 0 && st->sample_rate > 0)
    {
        st->bitrate_kbps = (uint32_t)(br_sum / frame_count);
        st->duration_sec = (uint32_t)(((uint64_t)frame_count * spf) / st->sample_rate);
    }
    else if (st->bitrate_kbps > 0)
        st->duration_sec = (uint32_t)(((uint64_t)(n - first_offset) * 8ULL) / ((uint64_t)st->bitrate_kbps * 1000ULL));

    snprintf(st->format_info, sizeof(st->format_info),
             "MP3 MPEG-%d L3  |  %u kbps  |  %u Hz  |  %s  |  %u kare",
             mpeg_ver, st->bitrate_kbps, st->sample_rate,
             st->channels == 2 ? "Stereo" : "Mono",
             xing_frames ? xing_frames : frame_count);
    strncpy(st->status, "MP3 metadata & frames ready (full L3 decoder pending)", sizeof(st->status) - 1);
}

static void mp_parse_mp4_boxes(mp_state_t* st, const uint8_t* d, size_t size, int depth)
{
    if (depth > 4) return;
    size_t pos = 0;
    while (pos + 8 <= size)
    {
        uint32_t bsize = mp_u32be(d + pos);
        const uint8_t* type = d + pos + 4;
        if (bsize < 8 || pos + bsize > size) break;

        if (memcmp(type, "mvhd", 4) == 0 && bsize >= 32)
        {
            uint8_t ver = d[pos + 8];
            if (ver == 0)
            {
                uint32_t scale = mp_u32be(d + pos + 20);
                uint32_t dur = mp_u32be(d + pos + 24);
                if (scale > 0) st->duration_sec = dur / scale;
            }
        }
        else if (memcmp(type, "tkhd", 4) == 0 && bsize >= 92)
        {
            uint32_t w_fp = mp_u32be(d + pos + 84);
            uint32_t h_fp = mp_u32be(d + pos + 88);
            uint32_t vw = w_fp >> 16;
            uint32_t vh = h_fp >> 16;
            if (vw > 0 && vh > 0) { st->video_w = vw; st->video_h = vh; }
        }
        else if (memcmp(type, "moov", 4) == 0 || memcmp(type, "trak", 4) == 0 ||
                 memcmp(type, "mdia", 4) == 0 || memcmp(type, "minf", 4) == 0 ||
                 memcmp(type, "stbl", 4) == 0)
        {
            mp_parse_mp4_boxes(st, d + pos + 8, bsize - 8, depth + 1);
        }
        pos += bsize;
    }
}

static void mp_parse_mp4(mp_state_t* st)
{
    mp_parse_mp4_boxes(st, st->file_data, st->file_size, 0);
    if (st->video_w > 0 && st->video_h > 0)
        snprintf(st->format_info, sizeof(st->format_info),
                 "MP4 ISO BMFF  |  %ux%u  |  %u sn",
                 st->video_w, st->video_h, st->duration_sec);
    else
        snprintf(st->format_info, sizeof(st->format_info),
                 "MP4 ISO BMFF  |  %u sn", st->duration_sec);
    strncpy(st->status, "MP4 konteyner kutulari okundu", sizeof(st->status) - 1);
}

static void mp_draw(gui_window_t* window)
{
    audio_tick();
    mp_state_t* st = (mp_state_t*)window->user_data;
    if (st == NULL) return;

    int32_t ox = window->x;
    int32_t oy = window->y + GUI_TITLEBAR_HEIGHT;
    uint32_t w = window->width;
    uint32_t h = window->height - GUI_TITLEBAR_HEIGHT;

    /* Ana koyu sahne */
    uint32_t stage_h = (h > MP_CTRL_H) ? (h - MP_CTRL_H) : 120;
    graphics_fill_rect(ox, oy, w, stage_h, 0xFF141418U);

    /* Album / Video karti */
    int32_t cx = ox + (int32_t)(w / 2);
    int32_t cy = oy + (int32_t)(stage_h / 2) - 24;
    graphics_fill_rect(cx - 48, cy - 48, 96, 96, 0xFF232530U);
    graphics_draw_rect(cx - 48, cy - 48, 96, 96, 0xFF3E445AU);
    if (st->format == MP_FMT_MP4)
    {
        graphics_fill_rect(cx - 34, cy - 22, 68, 44, 0xFF11131AU);
        graphics_draw_line(cx - 8, cy - 10, cx + 10, cy, 0xFF60CDFFU);
        graphics_draw_line(cx + 10, cy, cx - 8, cy + 10, 0xFF60CDFFU);
        graphics_draw_line(cx - 8, cy + 10, cx - 8, cy - 10, 0xFF60CDFFU);
    }
    else
    {
        /* Nota simgesi */
        graphics_fill_rect(cx - 6, cy - 22, 4, 34, 0xFF60CDFFU);
        graphics_fill_rect(cx - 6, cy - 22, 22, 6, 0xFF60CDFFU);
        graphics_fill_rect(cx + 12, cy - 18, 4, 30, 0xFF60CDFFU);
        graphics_fill_rect(cx - 14, cy + 8, 12, 8, 0xFF60CDFFU);
        graphics_fill_rect(cx + 4, cy + 8, 12, 8, 0xFF60CDFFU);
    }

    graphics_draw_string(ox + 22, cy + 62, st->title, 0xFFFFFFFFU, 0, 2);
    if (st->artist[0] != '\0')
        graphics_draw_string(ox + 22, cy + 84, st->artist, 0xFFA0A8B8U, 0, 1);
    if (st->format_info[0] != '\0')
        graphics_draw_string(ox + 22, cy + 102, st->format_info, 0xFF60CDFFU, 0, 1);
    if (st->status[0] != '\0')
        graphics_draw_string(ox + 22, cy + 120, st->status, 0xFF9EA6B2U, 0, 1);

    /* Alt kontrol cubugu */
    int32_t by = oy + (int32_t)stage_h;
    graphics_fill_rect(ox, by, w, MP_CTRL_H, 0xFF1F1F24U);
    graphics_draw_line(ox, by, ox + (int32_t)w, by, 0xFF35353EU);

    /* Ilerleme cubugu */
    uint32_t bar_w = (w > 48) ? (w - 48) : 120;
    graphics_fill_rect(ox + 24, by + 10, bar_w, 5, 0xFF3E3E4AU);
    uint32_t pct = 0;
    if (st->playing && st->duration_sec > 0)
    {
        uint64_t elapsed = (scheduler_get_ticks() - st->play_start_tick) / 1000ULL;
        if (elapsed >= st->duration_sec) { elapsed = st->duration_sec; st->playing = 0; }
        pct = (uint32_t)((elapsed * 100ULL) / st->duration_sec);
    }
    graphics_fill_rect(ox + 24, by + 10, (bar_w * pct) / 100U, 5, 0xFF60CDFFU);

    /* Dugmeler */
    widgets_draw_button(ox + 24, by + 24, 96, 28, st->playing ? "Stop" : "Play", WIDGET_STATE_NORMAL);
    widgets_draw_button(ox + 130, by + 24, 62, 28, "Vol -", WIDGET_STATE_NORMAL);
    widgets_draw_button(ox + 200, by + 24, 62, 28, "Vol +", WIDGET_STATE_NORMAL);

    char volbuf[32];
    snprintf(volbuf, sizeof(volbuf), "Vol: %%%u", audio_get_volume());
    graphics_draw_string(ox + (int32_t)w - 92, by + 33, volbuf, 0xFFD0D0D8U, 0, 1);
}

static void mp_mouse(gui_window_t* window, int32_t x, int32_t y, uint8_t buttons)
{
    if ((buttons & MOUSE_BUTTON_LEFT) == 0) return;
    mp_state_t* st = (mp_state_t*)window->user_data;
    if (st == NULL) return;

    uint32_t h = window->height - GUI_TITLEBAR_HEIGHT;
    int32_t by = (h > MP_CTRL_H) ? (int32_t)(h - MP_CTRL_H) : 120;

    if (y >= by + 24 && y <= by + 52)
    {
        if (x >= 24 && x <= 120)
        {
            if (st->playing)
            {
                st->playing = 0;
                audio_stop();
                strncpy(st->status, "Stopped", sizeof(st->status) - 1);
            }
            else if (st->format == MP_FMT_WAV && st->file_data != NULL)
            {
                int rc = audio_play_wav_memory(st->file_data, st->file_size);
                if (rc == GOROS_OK)
                {
                    st->playing = 1;
                    st->play_start_tick = scheduler_get_ticks();
                    strncpy(st->status, "Playing (SB16 / AC'97)...", sizeof(st->status) - 1);
                }
                else
                {
                    strncpy(st->status, "Audio playback failed", sizeof(st->status) - 1);
                }
            }
            else if (st->format == MP_FMT_MP3)
            {
                st->playing = 1;
                st->play_start_tick = scheduler_get_ticks();
                strncpy(st->status, "MP3 stream parsed (full L3 codec in progress)", sizeof(st->status) - 1);
            }
            else if (st->format == MP_FMT_MP4)
            {
                st->playing = 1;
                st->play_start_tick = scheduler_get_ticks();
                strncpy(st->status, "MP4 kutulari okundu (H.264 kodek yapim asamasinda)", sizeof(st->status) - 1);
            }
        }
        else if (x >= 130 && x <= 192)
        {
            uint8_t v = audio_get_volume();
            uint8_t nv = v >= 10 ? (uint8_t)(v - 10) : 0;
            audio_set_volume(nv);
            if (nv > 0) audio_play_notification();
        }
        else if (x >= 200 && x <= 262)
        {
            uint8_t v = audio_get_volume();
            uint8_t nv = v <= 90 ? (uint8_t)(v + 10) : 100;
            audio_set_volume(nv);
            if (nv > 0) audio_play_notification();
        }
        compositor_invalidate();
    }
}

static void mp_close(gui_window_t* window)
{
    mp_state_t* st = (mp_state_t*)window->user_data;
    if (st != NULL)
    {
        if (st->playing) audio_stop();
        if (st->file_data != NULL) kfree(st->file_data);
        kfree(st);
    }
    window->user_data = NULL;
}

gui_window_t* mediaplayer_open(void)
{
    return mediaplayer_open_file(NULL);
}

gui_window_t* mediaplayer_open_file(const char* path)
{
    mp_state_t* st = (mp_state_t*)kcalloc(1, sizeof(*st));
    if (st == NULL) return NULL;
    strncpy(st->title, "Media Player", sizeof(st->title) - 1);
    strncpy(st->status, "Supported: WAV (real audio), MP3, MP4", sizeof(st->status) - 1);

    if (path != NULL && path[0] != '\0')
    {
        strncpy(st->path, path, sizeof(st->path) - 1);
        const char* base = strrchr(path, '/');
        strncpy(st->title, base ? base + 1 : path, sizeof(st->title) - 1);

        vfs_node_t* node = vfs_lookup(path);
        if (node != NULL && node->type == VFS_TYPE_FILE && node->size > 0 && node->size <= MP_MAX_FILE_BYTES)
        {
            st->file_data = (uint8_t*)kcalloc(1, (size_t)node->size);
            if (st->file_data != NULL)
            {
                int n = vfs_read(node, st->file_data, (size_t)node->size, 0);
                if (n > 0)
                {
                    st->file_size = (size_t)n;
                    size_t plen = strlen(path);
                    const char* ext = (plen >= 4) ? (path + plen - 4) : path;
                    if ((ext[0] == '.') &&
                        ((ext[1] == 'w' || ext[1] == 'W') && (ext[2] == 'a' || ext[2] == 'A') && (ext[3] == 'v' || ext[3] == 'V')))
                    {
                        st->format = MP_FMT_WAV;
                        mp_parse_wav(st);
                    }
                    else if ((ext[0] == '.') &&
                             ((ext[1] == 'm' || ext[1] == 'M') && (ext[2] == 'p' || ext[2] == 'P') && ext[3] == '3'))
                    {
                        st->format = MP_FMT_MP3;
                        mp_parse_mp3(st);
                    }
                    else if ((ext[0] == '.') &&
                             ((ext[1] == 'm' || ext[1] == 'M') && (ext[2] == 'p' || ext[2] == 'P') && ext[3] == '4'))
                    {
                        st->format = MP_FMT_MP4;
                        mp_parse_mp4(st);
                    }
                }
            }
        }
    }

    gui_window_t* window = window_create(st->title, 160, 96, 620, 380, mp_draw);
    if (window == NULL)
    {
        if (st->file_data) kfree(st->file_data);
        kfree(st);
        return NULL;
    }
    window->background = 0xFF141418U;
    window->user_data = st;
    window->on_mouse = mp_mouse;
    window->on_close = mp_close;
    return window;
}
