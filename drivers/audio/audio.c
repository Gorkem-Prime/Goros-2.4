#include "kernel.h"

/* QEMU Sound Blaster 16 PCM driver + optional ELF-embedded boot WAV. */

#define SB_BASE             0x220
#define SB_MIXER_ADDRESS    (SB_BASE + 0x04)
#define SB_MIXER_DATA       (SB_BASE + 0x05)
#define SB_DSP_RESET        (SB_BASE + 0x06)
#define SB_DSP_READ         (SB_BASE + 0x0A)
#define SB_DSP_WRITE        (SB_BASE + 0x0C)
#define SB_DSP_READ_STATUS  (SB_BASE + 0x0E)

#define DMA1_MASK           0x0A
#define DMA1_MODE           0x0B
#define DMA_CLEAR_FF        0x0C
#define DMA1_ADDRESS        0x02
#define DMA1_COUNT          0x03
#define DMA1_PAGE            0x83

#define AUDIO_OUTPUT_RATE   11025U
#define AUDIO_DMA_CAPACITY  65536U

static int audio_ready;
static int sb16_ready;
static uint8_t audio_volume = 100;
static uint8_t audio_saved_volume = 100;
static uint8_t audio_dma_buffer[AUDIO_DMA_CAPACITY] __attribute__((section(".bss.low_dma"), aligned(65536)));

extern const uint8_t _binary_assets_gorosboot_wav_start[] __attribute__((weak));
extern const uint8_t _binary_assets_gorosboot_wav_end[] __attribute__((weak));

static int sb16_wait_write(void)
{
    for (uint32_t i = 0; i < 100000; i++)
    {
        if ((inb(SB_DSP_WRITE) & 0x80U) == 0)
            return 1;
        cpu_relax();
    }
    return 0;
}

static int sb16_write(uint8_t value)
{
    if (!sb16_wait_write())
        return 0;
    outb(SB_DSP_WRITE, value);
    return 1;
}

static int sb16_reset(void)
{
    outb(SB_DSP_RESET, 1);
    for (volatile uint32_t i = 0; i < 10000; i++) cpu_relax();
    outb(SB_DSP_RESET, 0);

    for (uint32_t i = 0; i < 100000; i++)
    {
        if (inb(SB_DSP_READ_STATUS) & 0x80U)
            return inb(SB_DSP_READ) == 0xAA;
        cpu_relax();
    }
    return 0;
}

static void sb16_mixer_write(uint8_t reg, uint8_t value)
{
    outb(SB_MIXER_ADDRESS, reg);
    outb(SB_MIXER_DATA, value);
}

static void sb16_apply_volume(void)
{
    uint32_t v = audio_volume;
    if (v > 100U) v = 100U;
    uint8_t sbpro_ch = (uint8_t)((v * 15U) / 100U);       /* 0..15 */
    uint8_t sbpro_val = (uint8_t)((sbpro_ch << 4) | sbpro_ch);
    uint8_t s16_val = (uint8_t)(((v * 31U) / 100U) << 3); /* 0x00..0xF8 */
    uint8_t gain_val = (v >= 80U) ? 0xC0U : ((v >= 45U) ? 0x40U : 0x00U);
    sb16_mixer_write(0x22, sbpro_val); /* Master (SBPro) */
    sb16_mixer_write(0x04, sbpro_val); /* Voice/PCM (SBPro) */
    sb16_mixer_write(0x30, s16_val);   /* SB16 Master L */
    sb16_mixer_write(0x31, s16_val);   /* SB16 Master R */
    sb16_mixer_write(0x32, s16_val);   /* SB16 Voice L */
    sb16_mixer_write(0x33, s16_val);   /* SB16 Voice R */
    sb16_mixer_write(0x41, gain_val);  /* SB16 Output Gain L */
    sb16_mixer_write(0x42, gain_val);  /* SB16 Output Gain R */
    sb16_mixer_write(0x44, 0x80U);     /* Treble L (flat) */
    sb16_mixer_write(0x45, 0x80U);     /* Treble R (flat) */
    sb16_mixer_write(0x46, 0x80U);     /* Bass L (flat) */
    sb16_mixer_write(0x47, 0x80U);     /* Bass R (flat) */
}

extern int ac97_initialize(void);
extern int ac97_is_present(void);
extern void ac97_set_sample_rate(uint16_t rate);
extern void ac97_set_volume(uint8_t volume);
extern int ac97_play_pcm16(const int16_t* samples, uint32_t sample_count);
extern int hda_initialize(void);
extern int es1371_initialize(void);
extern int es1371_is_present(void);
extern void es1371_set_volume(uint8_t volume);
extern void es1371_stop(void);
extern void es1371_tick(void);
extern int es1371_play_u8_mono(const uint8_t* samples, uint32_t frames, uint32_t rate);

static int16_t ac97_pcm_buffer[65534] GOROS_ALIGNED(64);

static int ac97_play_u8_mono(const uint8_t* samples, uint32_t frames, uint16_t rate)
{
    if (!ac97_is_present() || samples == NULL || frames == 0)
        return GOROS_ERR_UNSUPPORTED;

    uint32_t max_frames = 65534U / 2U; /* stereo L+R */
    if (frames > max_frames)
        frames = max_frames;

    for (uint32_t i = 0; i < frames; i++)
    {
        int32_t centered = (int32_t)samples[i] - 128;
        /* Cift kisilmayi onlemek icin audio_volume yalnizca uretici tarafta uygulanir. */
        int32_t scaled = centered * 256;
        if (scaled < -32768) scaled = -32768;
        if (scaled > 32767) scaled = 32767;
        ac97_pcm_buffer[i * 2U] = (int16_t)scaled;
        ac97_pcm_buffer[i * 2U + 1U] = (int16_t)scaled;
    }

    ac97_set_sample_rate(rate);
    return ac97_play_pcm16(ac97_pcm_buffer, frames * 2U);
}

static int audio_has_pcm_device(void)
{
    return sb16_ready || es1371_is_present() || ac97_is_present();
}

static int sb16_play_pcm(const uint8_t* samples, uint32_t length);

static int audio_play_buffer(const uint8_t* samples, uint32_t frames, uint32_t rate)
{
    if (sb16_ready)
        return sb16_play_pcm(samples, frames);
    if (es1371_is_present())
        return es1371_play_u8_mono(samples, frames, rate);
    return ac97_play_u8_mono(samples, frames, (uint16_t)rate);
}

static const char* audio_backend_name(void)
{
    if (sb16_ready) return "SB16";
    if (es1371_is_present()) return "ES1371";
    if (ac97_is_present()) return "AC'97";
    return "PC Speaker";
}

int audio_initialize(void)
{
    audio_ready = 0;
    sb16_ready = 0;
    audio_volume = 100;
    audio_saved_volume = 100;
    audio_stop();

    /* PCI ses denetleyicilerini algila (Intel HDA / Ensoniq ES1371 / AC'97) */
    hda_initialize();
    es1371_initialize();
    ac97_initialize();

    if (sb16_reset())
    {
        sb16_ready = 1;
        (void)sb16_write(0xD1); /* SB16 hoparlor cikisini ac */
        sb16_apply_volume();
        audio_ready = 1;
        log_info("Sound Blaster 16 hazir (0x220, PCM 8-bit mono)");
        return GOROS_OK;
    }

    if (es1371_is_present())
    {
        audio_ready = 1;
        log_info("Ensoniq ES1371 ses cikisi etkin (VMware uyumlu)");
        return GOROS_OK;
    }

    if (ac97_is_present())
    {
        audio_ready = 1;
        log_info("AC'97 ses cikisi etkin (VirtualBox uyumlu)");
        return GOROS_OK;
    }

    /* PC speaker remains available for diagnostic beeps. */
    audio_ready = 1;
    log_warn("Sound Blaster 16 / ES1371 / AC'97 bulunamadi; yalnizca PC speaker etkin");
    return GOROS_OK;
}

int audio_is_initialized(void)
{
    return audio_ready;
}

const char* audio_get_backend_name(void)
{
    return audio_backend_name();
}

static void audio_apply_hw_volume(void)
{
    if (sb16_ready)
        sb16_apply_volume();
    if (es1371_is_present())
        es1371_set_volume(audio_volume);
    if (ac97_is_present())
        ac97_set_volume(audio_volume);
}

void audio_set_volume(uint8_t volume)
{
    if (volume > 100) volume = 100;
    audio_volume = volume;
    if (volume != 0) audio_saved_volume = volume;
    audio_apply_hw_volume();
}

uint8_t audio_get_volume(void)
{
    return audio_volume;
}

void audio_set_muted(int muted)
{
    if (muted)
    {
        if (audio_volume != 0) audio_saved_volume = audio_volume;
        audio_volume = 0;
    }
    else
    {
        audio_volume = audio_saved_volume ? audio_saved_volume : 100;
    }
    audio_apply_hw_volume();
}

int audio_is_muted(void)
{
    return audio_volume == 0;
}

static const uint8_t* wav_stream_data = NULL;
static uint32_t wav_stream_frames = 0;
static uint32_t wav_stream_out_total = 0;
static uint32_t wav_stream_out_pos = 0;
static uint32_t wav_stream_rate = 0;
static uint16_t wav_stream_ch = 0;
static uint16_t wav_stream_bits = 0;
static int wav_stream_active = 0;
static uint64_t wav_chunk_start_tick = 0;
static uint64_t wav_chunk_dur_ms = 0;

void audio_stop(void)
{
    wav_stream_active = 0;
    wav_stream_data = NULL;
    wav_stream_out_pos = 0;
    wav_stream_out_total = 0;
    if (sb16_ready)
    {
        outb(DMA1_MASK, 0x05);
        sb16_write(0xD0); /* Halt DMA 8-bit operation */
    }
    if (es1371_is_present())
        es1371_stop();
    uint8_t value = inb(0x61);
    outb(0x61, (uint8_t)(value & (uint8_t)~0x03U));
}

void audio_beep(uint32_t frequency, uint32_t duration_ms)
{
    if (!audio_ready || frequency == 0)
        return;
    if (frequency < 20) frequency = 20;
    if (frequency > 20000) frequency = 20000;

    uint32_t divisor = 1193182U / frequency;
    outb(0x43, 0xB6);
    outb(0x42, (uint8_t)(divisor & 0xFF));
    outb(0x42, (uint8_t)(divisor >> 8));
    uint8_t value = inb(0x61);
    outb(0x61, (uint8_t)(value | 0x03));

    uint64_t start = scheduler_get_ticks();
    while (scheduler_get_ticks() - start < duration_ms)
        thread_yield();
    audio_stop();
}

static uint16_t wav_u16(const uint8_t* p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t wav_u32(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int wav_find_pcm(const uint8_t* wav, size_t length,
                        uint16_t* channels, uint32_t* sample_rate,
                        uint16_t* bits, const uint8_t** data, uint32_t* data_size)
{
    if (wav == NULL || length < 12 || memcmp(wav, "RIFF", 4) != 0 ||
        memcmp(wav + 8, "WAVE", 4) != 0)
        return 0;

    uint16_t format = 0;
    *channels = 0;
    *sample_rate = 0;
    *bits = 0;
    *data = NULL;
    *data_size = 0;

    size_t cursor = 12;
    while (cursor + 8 <= length)
    {
        const uint8_t* chunk = wav + cursor;
        uint32_t chunk_size = wav_u32(chunk + 4);
        size_t payload = cursor + 8;
        if (chunk_size > length - payload)
            return 0;

        if (memcmp(chunk, "fmt ", 4) == 0 && chunk_size >= 16)
        {
            format = wav_u16(wav + payload);
            *channels = wav_u16(wav + payload + 2);
            *sample_rate = wav_u32(wav + payload + 4);
            *bits = wav_u16(wav + payload + 14);
        }
        else if (memcmp(chunk, "data", 4) == 0)
        {
            *data = wav + payload;
            *data_size = chunk_size;
        }

        cursor = payload + chunk_size + (chunk_size & 1U);
    }

    return format == 1 && (*channels == 1 || *channels == 2) &&
           (*bits == 8 || *bits == 16) && *sample_rate >= 4000 &&
           *sample_rate <= 192000 && *data != NULL && *data_size != 0;
}

static uint8_t wav_sample_to_u8(const uint8_t* data, uint16_t bits, uint16_t channels,
                                uint32_t frame, uint32_t channel)
{
    if (bits == 8)
        return data[(size_t)frame * channels + channel];

    size_t index = ((size_t)frame * channels + channel) * 2;
    int16_t sample = (int16_t)wav_u16(data + index);
    return (uint8_t)(((int32_t)sample + 32768) >> 8);
}

static int sb16_play_pcm(const uint8_t* samples, uint32_t length)
{
    uintptr_t physical = (uintptr_t)audio_dma_buffer;
    if (!sb16_ready || samples == NULL || length == 0 || length > AUDIO_DMA_CAPACITY ||
        physical > 0x00FFFFFFU || ((physical & 0xFFFFU) + length) > 0x10000U)
        return GOROS_ERR_UNSUPPORTED;

    if (samples != audio_dma_buffer)
        memcpy(audio_dma_buffer, samples, length);

    /* ISA DMA channel 1: memory-to-device, 8-bit, single-cycle. */
    outb(DMA1_MASK, 0x05);
    outb(DMA_CLEAR_FF, 0x00);
    outb(DMA1_MODE, 0x49);
    outb(DMA1_ADDRESS, (uint8_t)(physical & 0xFF));
    outb(DMA1_ADDRESS, (uint8_t)((physical >> 8) & 0xFF));
    outb(DMA1_PAGE, (uint8_t)((physical >> 16) & 0xFF));
    outb(DMA_CLEAR_FF, 0x00);
    uint16_t count = (uint16_t)(length - 1U);
    outb(DMA1_COUNT, (uint8_t)(count & 0xFF));
    outb(DMA1_COUNT, (uint8_t)(count >> 8));
    outb(DMA1_MASK, 0x01);

    /* SB16 set output sample rate and issue 8-bit PCM single-cycle DMA. */
    if (!sb16_write(0x41) ||
        !sb16_write((uint8_t)(AUDIO_OUTPUT_RATE >> 8)) ||
        !sb16_write((uint8_t)(AUDIO_OUTPUT_RATE & 0xFF)) ||
        !sb16_write(0xC0) || !sb16_write(0x00) ||
        !sb16_write((uint8_t)((length - 1U) & 0xFF)) ||
        !sb16_write((uint8_t)(((length - 1U) >> 8) & 0xFF)))
    {
        outb(DMA1_MASK, 0x05);
        return GOROS_ERR_IO;
    }
    return GOROS_OK;
}

int audio_play_boot_wav(void)
{
    const uint8_t* wav = _binary_assets_gorosboot_wav_start;
    const uint8_t* wav_end = _binary_assets_gorosboot_wav_end;
    if (wav == NULL || wav_end == NULL || wav_end <= wav)
    {
        log_warn("assets/gorosboot.wav ELF'e gomulmemis; acilis sesi atlandi");
        return GOROS_ERR_NOT_FOUND;
    }
    if (!audio_has_pcm_device())
    {
        log_warn("Acilis WAV'i icin ses denetleyicisi yok; ses atlandi");
        return GOROS_ERR_UNSUPPORTED;
    }

    size_t length = (size_t)(wav_end - wav);
    uint16_t channels, bits;
    uint32_t sample_rate, data_size;
    const uint8_t* data;
    if (!wav_find_pcm(wav, length, &channels, &sample_rate, &bits, &data, &data_size))
    {
        log_warn("gorosboot.wav desteklenmeyen WAV: PCM 8/16-bit mono/stereo gerekli");
        return GOROS_ERR_UNSUPPORTED;
    }

    uint32_t bytes_per_sample = bits / 8U;
    uint32_t frame_size = bytes_per_sample * channels;
    uint32_t frames = data_size / frame_size;
    uint64_t output_frames = ((uint64_t)frames * AUDIO_OUTPUT_RATE) / sample_rate;
    if (output_frames > AUDIO_DMA_CAPACITY)
        output_frames = AUDIO_DMA_CAPACITY;
    if (output_frames == 0)
        return GOROS_ERR_INVALID;

    /* Sessiz kayitlarda patlama yapmadan sesi guclendirmek icin peak olc (en fazla 4x). */
    int32_t boot_peak = 1;
    for (uint32_t out = 0; out < (uint32_t)output_frames; out++)
    {
        uint32_t in_frame = (uint32_t)(((uint64_t)out * sample_rate) / AUDIO_OUTPUT_RATE);
        if (in_frame >= frames) in_frame = frames - 1;
        uint32_t sample = wav_sample_to_u8(data, bits, channels, in_frame, 0);
        if (channels == 2)
            sample = (sample + wav_sample_to_u8(data, bits, channels, in_frame, 1)) / 2U;
        audio_dma_buffer[out] = (uint8_t)sample;
        int32_t c = (int32_t)sample - 128;
        if (c < 0) c = -c;
        if (c > boot_peak) boot_peak = c;
    }
    int32_t boot_gain_q8 = (120 * 256) / boot_peak;
    if (boot_gain_q8 > 1024) boot_gain_q8 = 1024; /* max 4x */
    if (boot_gain_q8 < 256) boot_gain_q8 = 256;   /* min 1x */
    for (uint32_t out = 0; out < (uint32_t)output_frames; out++)
    {
        int32_t c = (int32_t)audio_dma_buffer[out] - 128;
        int32_t scaled = 128 + (c * boot_gain_q8 * (int32_t)audio_volume) / (256 * 100);
        if (scaled < 0) scaled = 0;
        if (scaled > 255) scaled = 255;
        audio_dma_buffer[out] = (uint8_t)scaled;
    }

    int result = audio_play_buffer(audio_dma_buffer, (uint32_t)output_frames, AUDIO_OUTPUT_RATE);
    if (result == GOROS_OK)
        log_info("GOROS acilis sesi baslatildi (%s): %u Hz, %u ornek",
                 audio_backend_name(), AUDIO_OUTPUT_RATE, (uint32_t)output_frames);
    else
        log_warn("GOROS acilis sesi baslatilamadi (sonuc=%d)", result);
    return result;
}

static int audio_play_next_wav_chunk(void)
{
    if (!wav_stream_active || wav_stream_data == NULL || wav_stream_out_pos >= wav_stream_out_total)
    {
        wav_stream_active = 0;
        return GOROS_OK;
    }

    uint32_t remain = wav_stream_out_total - wav_stream_out_pos;
    uint32_t chunk = (remain > AUDIO_DMA_CAPACITY) ? AUDIO_DMA_CAPACITY : remain;
    int32_t vol = (int32_t)audio_volume;

    int32_t chunk_peak = 1;
    for (uint32_t i = 0; i < chunk; i++)
    {
        uint32_t out_idx = wav_stream_out_pos + i;
        uint32_t in_frame = (uint32_t)(((uint64_t)out_idx * wav_stream_rate) / AUDIO_OUTPUT_RATE);
        if (in_frame >= wav_stream_frames) in_frame = wav_stream_frames - 1;
        uint32_t sample = wav_sample_to_u8(wav_stream_data, wav_stream_bits, wav_stream_ch, in_frame, 0);
        if (wav_stream_ch == 2)
            sample = (sample + wav_sample_to_u8(wav_stream_data, wav_stream_bits, wav_stream_ch, in_frame, 1)) / 2U;
        audio_dma_buffer[i] = (uint8_t)sample;
        int32_t c = (int32_t)sample - 128;
        if (c < 0) c = -c;
        if (c > chunk_peak) chunk_peak = c;
    }
    /* Sessiz kayitlari patlama olmadan guclendir (en fazla 4x), sonra sistem sesini (0..100) uygula. */
    int32_t gain_q8 = (120 * 256) / chunk_peak;
    if (gain_q8 > 1024) gain_q8 = 1024;
    if (gain_q8 < 256) gain_q8 = 256;
    for (uint32_t i = 0; i < chunk; i++)
    {
        int32_t c = (int32_t)audio_dma_buffer[i] - 128;
        int32_t scaled = 128 + (c * gain_q8 * vol) / (256 * 100);
        if (scaled < 0) scaled = 0;
        if (scaled > 255) scaled = 255;
        audio_dma_buffer[i] = (uint8_t)scaled;
    }

    wav_stream_out_pos += chunk;
    wav_chunk_start_tick = scheduler_get_ticks();
    wav_chunk_dur_ms = ((uint64_t)chunk * 1000ULL) / AUDIO_OUTPUT_RATE;
    if (wav_chunk_dur_ms < 20ULL) wav_chunk_dur_ms = 20ULL;

    if (sb16_ready)
        sb16_apply_volume();
    return audio_play_buffer(audio_dma_buffer, chunk, AUDIO_OUTPUT_RATE);
}

void audio_tick(void)
{
    es1371_tick();
    if (!wav_stream_active) return;
    if (wav_stream_out_pos >= wav_stream_out_total)
    {
        wav_stream_active = 0;
        return;
    }
    uint64_t now = scheduler_get_ticks();
    if (now - wav_chunk_start_tick >= wav_chunk_dur_ms)
        (void)audio_play_next_wav_chunk();
}

int audio_play_wav_memory(const uint8_t* wav, size_t length)
{
    if (wav == NULL || length < 12)
        return GOROS_ERR_INVALID;
    if (!audio_has_pcm_device())
        return GOROS_ERR_UNSUPPORTED;

    uint16_t channels, bits;
    uint32_t sample_rate, data_size;
    const uint8_t* data;
    if (!wav_find_pcm(wav, length, &channels, &sample_rate, &bits, &data, &data_size))
        return GOROS_ERR_UNSUPPORTED;

    uint32_t bytes_per_sample = bits / 8U;
    uint32_t frame_size = bytes_per_sample * channels;
    uint32_t frames = data_size / frame_size;
    uint64_t output_frames = ((uint64_t)frames * AUDIO_OUTPUT_RATE) / sample_rate;
    if (output_frames == 0)
        return GOROS_ERR_INVALID;
    if (output_frames > 0xFFFFFFFFULL)
        output_frames = 0xFFFFFFFFULL;

    audio_stop();
    wav_stream_data = data;
    wav_stream_frames = frames;
    wav_stream_out_total = (uint32_t)output_frames;
    wav_stream_out_pos = 0;
    wav_stream_rate = sample_rate;
    wav_stream_ch = channels;
    wav_stream_bits = bits;
    wav_stream_active = 1;

    return audio_play_next_wav_chunk();
}

/* ==================== Synthesized Notification & Error Sounds ==================== */

static int32_t synth_triangle(uint32_t phase, uint32_t period)
{
    if (period == 0) return 0;
    uint32_t pos = phase % period;
    uint32_t half = period / 2U;
    if (half == 0) return 0;
    if (pos < half)
        return (int32_t)((pos * 254U) / half) - 127;
    return 127 - (int32_t)(((pos - half) * 254U) / half);
}

static int32_t synth_env_sample(int32_t sample, uint32_t i, uint32_t len, uint32_t attack, uint32_t decay_div)
{
    int32_t gain = 100;
    if (i < attack && attack > 0)
        gain = (int32_t)((i * 100U) / attack);
    else if (len > attack && decay_div > 0)
    {
        uint32_t rem = len - i;
        int32_t tail = (int32_t)((rem * 100U) / (len - attack));
        gain = (tail < 0) ? 0 : tail;
    }
    return (sample * gain) / 100;
}

static uint8_t synth_to_u8(int32_t s, uint8_t volume)
{
    int32_t scaled = (s * (int32_t)volume) / 100;
    int32_t out = 128 + scaled;
    if (out < 0) out = 0;
    if (out > 255) out = 255;
    return (uint8_t)out;
}

/* Soft two-tone ascending chime (E5 -> B5) inspired by modern desktop alerts. */
int audio_play_notification(void)
{
    if (!audio_ready || audio_volume == 0)
        return GOROS_OK;

    if (!audio_has_pcm_device())
    {
        audio_beep(659, 65);
        audio_beep(988, 110);
        return GOROS_OK;
    }

    const uint32_t note1_len = 1323U;   /* ~120 ms @ 11025 Hz */
    const uint32_t note2_len = 2646U;   /* ~240 ms @ 11025 Hz */
    const uint32_t gap_len   = 220U;    /* ~20 ms */
    const uint32_t total     = note1_len + gap_len + note2_len;

    const uint32_t p_e5  = AUDIO_OUTPUT_RATE / 659U;
    const uint32_t p_e6  = AUDIO_OUTPUT_RATE / 1319U;
    const uint32_t p_b5  = AUDIO_OUTPUT_RATE / 988U;
    const uint32_t p_b6  = AUDIO_OUTPUT_RATE / 1976U;

    for (uint32_t i = 0; i < total; i++)
    {
        int32_t s = 0;
        if (i < note1_len)
        {
            int32_t w = (synth_triangle(i, p_e5) * 3 + synth_triangle(i, p_e6)) / 4;
            s = synth_env_sample(w, i, note1_len, 110U, 1U);
        }
        else if (i >= note1_len + gap_len)
        {
            uint32_t j = i - (note1_len + gap_len);
            int32_t w = (synth_triangle(j, p_b5) * 3 + synth_triangle(j, p_b6)) / 4;
            s = synth_env_sample(w, j, note2_len, 110U, 1U);
        }
        audio_dma_buffer[i] = synth_to_u8(s, audio_volume);
    }

    return audio_play_buffer(audio_dma_buffer, total, AUDIO_OUTPUT_RATE);
}

/* Distinct low double-tone error alert (soft G3/A3 chord pulses). */
int audio_play_error(void)
{
    if (!audio_ready || audio_volume == 0)
        return GOROS_OK;

    if (!audio_has_pcm_device())
    {
        audio_beep(220, 90);
        audio_beep(165, 130);
        return GOROS_OK;
    }

    const uint32_t pulse1_len = 1323U;  /* ~120 ms */
    const uint32_t gap_len    = 660U;   /* ~60 ms */
    const uint32_t pulse2_len = 1984U;  /* ~180 ms */
    const uint32_t total      = pulse1_len + gap_len + pulse2_len;

    const uint32_t p_a3  = AUDIO_OUTPUT_RATE / 220U;
    const uint32_t p_ds3 = AUDIO_OUTPUT_RATE / 156U;
    const uint32_t p_e3  = AUDIO_OUTPUT_RATE / 165U;
    const uint32_t p_c3  = AUDIO_OUTPUT_RATE / 131U;

    for (uint32_t i = 0; i < total; i++)
    {
        int32_t s = 0;
        if (i < pulse1_len)
        {
            int32_t w = (synth_triangle(i, p_a3) + synth_triangle(i, p_ds3)) / 2;
            s = synth_env_sample(w, i, pulse1_len, 80U, 1U);
        }
        else if (i >= pulse1_len + gap_len)
        {
            uint32_t j = i - (pulse1_len + gap_len);
            int32_t w = (synth_triangle(j, p_e3) + synth_triangle(j, p_c3)) / 2;
            s = synth_env_sample(w, j, pulse2_len, 80U, 1U);
        }
        audio_dma_buffer[i] = synth_to_u8(s, audio_volume);
    }

    return audio_play_buffer(audio_dma_buffer, total, AUDIO_OUTPUT_RATE);
}

/* Windows-style ascending 3-note USB device connected chime (C5 -> E5 -> G5). */
int audio_play_usb_connect(void)
{
    if (!audio_ready || audio_volume == 0)
        return GOROS_OK;

    if (!audio_has_pcm_device())
    {
        audio_beep(523, 55);
        audio_beep(659, 55);
        audio_beep(784, 90);
        return GOROS_OK;
    }

    const uint32_t n1 = 770U;   /* ~70 ms */
    const uint32_t n2 = 770U;   /* ~70 ms */
    const uint32_t n3 = 1650U;  /* ~150 ms */
    const uint32_t gap = 160U;  /* ~15 ms */
    const uint32_t total = n1 + gap + n2 + gap + n3;

    const uint32_t p1 = AUDIO_OUTPUT_RATE / 523U;
    const uint32_t p2 = AUDIO_OUTPUT_RATE / 659U;
    const uint32_t p3 = AUDIO_OUTPUT_RATE / 784U;

    for (uint32_t i = 0; i < total; i++)
    {
        int32_t s = 0;
        if (i < n1)
            s = synth_env_sample(synth_triangle(i, p1), i, n1, 60U, 1U);
        else if (i >= n1 + gap && i < n1 + gap + n2)
        {
            uint32_t j = i - (n1 + gap);
            s = synth_env_sample(synth_triangle(j, p2), j, n2, 60U, 1U);
        }
        else if (i >= n1 + gap + n2 + gap)
        {
            uint32_t j = i - (n1 + gap + n2 + gap);
            s = synth_env_sample(synth_triangle(j, p3), j, n3, 60U, 1U);
        }
        audio_dma_buffer[i] = synth_to_u8(s, audio_volume);
    }

    return audio_play_buffer(audio_dma_buffer, total, AUDIO_OUTPUT_RATE);
}

/* Descending 2-note USB device disconnected chime (G5 -> C5). */
int audio_play_usb_disconnect(void)
{
    if (!audio_ready || audio_volume == 0)
        return GOROS_OK;

    if (!audio_has_pcm_device())
    {
        audio_beep(784, 65);
        audio_beep(523, 110);
        return GOROS_OK;
    }

    const uint32_t n1 = 880U;   /* ~80 ms */
    const uint32_t n2 = 1540U;  /* ~140 ms */
    const uint32_t gap = 180U;  /* ~16 ms */
    const uint32_t total = n1 + gap + n2;

    const uint32_t p1 = AUDIO_OUTPUT_RATE / 784U;
    const uint32_t p2 = AUDIO_OUTPUT_RATE / 523U;

    for (uint32_t i = 0; i < total; i++)
    {
        int32_t s = 0;
        if (i < n1)
            s = synth_env_sample(synth_triangle(i, p1), i, n1, 60U, 1U);
        else if (i >= n1 + gap)
        {
            uint32_t j = i - (n1 + gap);
            s = synth_env_sample(synth_triangle(j, p2), j, n2, 60U, 1U);
        }
        audio_dma_buffer[i] = synth_to_u8(s, audio_volume);
    }

    return audio_play_buffer(audio_dma_buffer, total, AUDIO_OUTPUT_RATE);
}
