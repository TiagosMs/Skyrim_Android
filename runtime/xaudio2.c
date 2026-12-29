/* XAudio2 2.7 shim (the June 2010 SDK runtime LEGO Marvel was built with):
 * IXAudio2 and its voices are host COM objects, mixed in software on an
 * engine thread that runs the guest's voice and engine callbacks, and queued
 * to SDL. Effects (XAPOFX reverb/EQ) and filters are accepted and ignored.
 *
 * Callbacks run with g_lock released: the game submits buffers from inside
 * them and calls into XAudio2 from its own threads while holding its locks.
 * A pass is: OnProcessingPassStart / OnVoiceProcessingPassStart (unlocked),
 * mix (locked, buffer events recorded), then the recorded events (unlocked). */
#include "hcom.h"
#include <SDL2/SDL.h>
#include <math.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#ifdef __ANDROID__
#include <aaudio/AAudio.h>
#include <dlfcn.h>
#endif
#ifdef HAVE_FFMPEG_WMA
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/log.h>
#include <libavutil/mem.h>
#endif

#define PASS_FRAMES_MS 10
#define MAX_VOICES 1024
#define MAX_QUEUE 64
#define MAX_CH 8
#define MAX_SENDS 8

enum { V_SOURCE, V_SUBMIX, V_MASTER };
enum { FMT_PCM16, FMT_PCM8, FMT_F32, FMT_PCM24, FMT_PCM32, FMT_ADPCM, FMT_WMA1, FMT_WMA2, FMT_WMAPRO, FMT_NONE };

typedef struct {
    uint32_t flags, bytes, data, play_begin, play_len, loop_begin, loop_len, loop_count, ctx;
    int16_t *decoded;   /* ADPCM, decoded at submit */
    float *decoded_f32; /* xWMA decoded directly as interleaved float32 PCM */
    uint32_t nframes;   /* frames in the whole buffer */
    uint32_t pos, end;  /* current frame, end of the play region */
    int loops_left;     /* 255 = forever */
    int started;
} XBuf;

typedef struct Voice Voice;
struct Voice {
    int kind, dead;
    uint32_t guest, callback, flags;
    int in_ch, rate, stage;
    /* source format */
    int fmt, bpf, block_align, spb, bits;
    uint32_t avg_bps;
    uint8_t adpcm_coef[64];
    int ncoef;
#ifdef HAVE_FFMPEG_WMA
    pthread_mutex_t wma_lock;
    AVCodecContext *wma_ctx;
    AVFrame *wma_frame;
    AVPacket *wma_pkt;
    uint8_t *wma_scratch;
    size_t wma_scratch_cap;
    uint8_t *wma_rem;
    uint32_t wma_rem_len;
    size_t wma_rem_cap;
#endif
    float ratio, max_ratio;
    int running, stopping, active;
    XBuf q[MAX_QUEUE];
    int qhead, qn;
    uint64_t played;
    double frac;
    float prev[MAX_CH], cur[MAX_CH], last_out[MAX_CH];
    int primed;
    /* mixing */
    float volume, chvol[MAX_CH];
    int nsends;
    Voice *send[MAX_SENDS];
    float matrix[MAX_SENDS][MAX_CH * MAX_CH];
    int matrix_set[MAX_SENDS];
    float prev_m[MAX_SENDS][MAX_CH * MAX_CH];
    uint8_t prev_m_valid[MAX_SENDS];
    float *acc;         /* input accumulation for submix/master: in_ch * frames */
    int acc_dirty;      /* non-zero when at least one voice routed audio into acc this pass */
};

static HComClass k_xa, k_src, k_sub, k_mst, k_fx;
static pthread_mutex_t g_lock;
static Voice *g_voices[MAX_VOICES];
static int g_max_voice;
static Voice *g_master;
static uint32_t g_engine_cb[16];
static int g_nengine_cb;
static int g_rate = 48000, g_running, g_thread_started;
static SDL_AudioDeviceID g_dev;

static const uint8_t CLSID_XAudio2[16] = {0x85, 0x86, 0x50, 0x5a, 0x54, 0xa2, 0xba, 0x4f, 0x9b, 0x82, 0x9a, 0x24, 0xb0, 0x03, 0x06, 0xaf};
/* XAudio2 2.6 (Skyrim): same interfaces as 2.7, different class ids */
static const uint8_t CLSID_XAudio2_26[16] = {0x49, 0x9b, 0xda, 0x3e, 0x85, 0x20, 0x8b, 0x49, 0x9b, 0xb2, 0x39, 0xa6, 0x77, 0x84, 0x93, 0xde};
static const uint8_t CLSID_XAudio2_26_Debug[16] = {0x94, 0x98, 0x19, 0x47, 0xc2, 0x7c, 0x4d, 0x44, 0x98, 0x73, 0xce, 0xd2, 0x56, 0x2c, 0xc6, 0x0e};
static const uint8_t CLSID_XAudio2_Debug[16] = {0x35, 0xea, 0x05, 0xdb, 0x29, 0x03, 0x4b, 0x4d, 0xa5, 0x3a, 0x6d, 0xea, 0xd0, 0x3d, 0x38, 0x52};

/* ---------------------------------------------------------------- format */
static int16_t adpcm_clamp(int v) { return (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v); }

static const int k_adpcm_adapt[16] = {230, 230, 230, 230, 307, 409, 512, 614, 768, 614, 512, 409, 307, 230, 230, 230};

/* MS ADPCM: one block -> spb frames of in_ch samples. */
static void adpcm_block(Voice *v, const uint8_t *b, int16_t *out) {
    int ch = v->in_ch, spb = v->spb;
    int pred[2], delta[2], s1[2], s2[2];
    const int16_t *coef = (const int16_t *)v->adpcm_coef;
    for (int c = 0; c < ch; c++) pred[c] = b[c] < v->ncoef ? b[c] : 0;
    b += ch;
    for (int c = 0; c < ch; c++, b += 2) delta[c] = (int16_t)(b[0] | b[1] << 8);
    for (int c = 0; c < ch; c++, b += 2) s1[c] = (int16_t)(b[0] | b[1] << 8);
    for (int c = 0; c < ch; c++, b += 2) s2[c] = (int16_t)(b[0] | b[1] << 8);
    for (int c = 0; c < ch; c++) { out[c] = (int16_t)s2[c]; out[ch + c] = (int16_t)s1[c]; }
    int n = 2 * ch, total = spb * ch, hi = 1;
    while (n < total) {
        int c = n % ch;
        int nib = hi ? (*b >> 4) : (*b & 15);
        if (!hi) b++;
        hi = !hi;
        int sn = nib & 8 ? nib - 16 : nib;
        int p = (s1[c] * coef[2 * pred[c]] + s2[c] * coef[2 * pred[c] + 1]) / 256 + sn * delta[c];
        int16_t s = adpcm_clamp(p);
        s2[c] = s1[c];
        s1[c] = s;
        out[n++] = s;
        delta[c] = k_adpcm_adapt[nib] * delta[c] / 256;
        if (delta[c] < 16) delta[c] = 16;
    }
}

static int16_t f32_to_s16(float x) {
    if (x >= 1.0f) return 32767;
    if (x <= -1.0f) return -32768;
    return (int16_t)(x * 32767.0f);
}

#ifdef HAVE_FFMPEG_WMA
static void wma_close(Voice *v) {
    if (v->wma_pkt) { av_packet_free(&v->wma_pkt); v->wma_pkt = NULL; }
    if (v->wma_frame) { av_frame_free(&v->wma_frame); v->wma_frame = NULL; }
    if (v->wma_ctx) { avcodec_free_context(&v->wma_ctx); v->wma_ctx = NULL; }
    if (v->wma_scratch) { free(v->wma_scratch); v->wma_scratch = NULL; v->wma_scratch_cap = 0; }
    if (v->wma_rem) { free(v->wma_rem); v->wma_rem = NULL; v->wma_rem_len = 0; v->wma_rem_cap = 0; }
}

static int wma_open(Voice *v, uint32_t extra_addr, uint16_t extra_size) {
    wma_close(v);
    enum AVCodecID cid = v->fmt == FMT_WMAPRO ? AV_CODEC_ID_WMAPRO
                       : v->fmt == FMT_WMA1   ? AV_CODEC_ID_WMAV1
                                              : AV_CODEC_ID_WMAV2;
    const AVCodec *codec = avcodec_find_decoder(cid);
    if (!codec) { LOG("xaudio2: FFmpeg decoder not found for codec id %d", cid); return 0; }
    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    if (!ctx) return 0;
    ctx->sample_rate = v->rate;
    av_channel_layout_default(&ctx->ch_layout, v->in_ch);
    ctx->block_align = v->block_align;
    ctx->bits_per_coded_sample = v->bits ? v->bits : 16;
    int64_t br = (int64_t)v->avg_bps * 8;
    /* Normalize fake xWMA bitrates just like FFmpeg's libavformat/xwma.c */
    if (cid == AV_CODEC_ID_WMAV2) {
        if (v->in_ch == 1) {
            if ((v->rate == 22050 || v->rate == 32000) && (br == 48000 || br == 192000)) br = 20000;
            else if (v->rate == 44100 && (br == 96000 || br == 192000)) br = 48000;
        } else if (v->in_ch == 2) {
            if (v->rate == 22050 && (br == 48000 || br == 192000)) br = 32000;
            else if (v->rate == 32000 && br == 192000) br = 48000;
        }
    }
    ctx->bit_rate = br;
    if (extra_size > 0 && extra_addr >= 0x10000) {
        ctx->extradata = av_mallocz((size_t)extra_size + AV_INPUT_BUFFER_PADDING_SIZE);
        if (ctx->extradata) {
            memcpy(ctx->extradata, MEM + extra_addr, extra_size);
            ctx->extradata_size = extra_size;
        }
    } else if (cid == AV_CODEC_ID_WMAPRO) {
        ctx->extradata = av_mallocz(18 + AV_INPUT_BUFFER_PADDING_SIZE);
        if (ctx->extradata) {
            ctx->extradata[0] = (uint8_t)ctx->bits_per_coded_sample;
            ctx->extradata[14] = 224;
            ctx->extradata_size = 18;
        }
    } else if (cid == AV_CODEC_ID_WMAV2) {
        ctx->extradata = av_mallocz(6 + AV_INPUT_BUFFER_PADDING_SIZE);
        if (ctx->extradata) {
            ctx->extradata[4] = 31;  /* standard xWMA WMAv2 flags2 = 0x001F */
            ctx->extradata_size = 6;
        }
    } else {
        ctx->extradata = av_mallocz(4 + AV_INPUT_BUFFER_PADDING_SIZE);
        if (ctx->extradata) {
            ctx->extradata[2] = 31;
            ctx->extradata_size = 4;
        }
    }
    int r = avcodec_open2(ctx, codec, NULL);
    if (r < 0) {
        LOG("xaudio2: avcodec_open2 failed (%d) for WMA fmt %d (%d ch, %d Hz, br %lld, ba %d)",
            r, v->fmt, v->in_ch, v->rate, (long long)br, v->block_align);
        avcodec_free_context(&ctx);
        return 0;
    }
    v->wma_ctx = ctx;
    v->wma_frame = av_frame_alloc();
    v->wma_pkt = av_packet_alloc();
    return v->wma_frame && v->wma_pkt;
}

/* Append decoded AVFrame into interleaved float32 PCM buffer, sanitizing non-finite values. */
static int wma_append_frames(Voice *v, float **ppcm, uint32_t *pcap, uint32_t *ptotal) {
    int ch = v->in_ch;
    while (avcodec_receive_frame(v->wma_ctx, v->wma_frame) == 0) {
        int nf = v->wma_frame->nb_samples;
        int fch = v->wma_frame->ch_layout.nb_channels;
        if (nf <= 0 || fch <= 0) continue;
        if (*ptotal + (uint32_t)nf > *pcap) {
            uint32_t cap = *pcap;
            while (*ptotal + (uint32_t)nf > cap) cap *= 2;
            float *np = realloc(*ppcm, sizeof(float) * (size_t)cap * (size_t)ch + 16);
            if (!np) return 0;
            *ppcm = np;
            *pcap = cap;
        }
        float *dst = *ppcm + (size_t)(*ptotal) * (size_t)ch;
        int fmt = v->wma_frame->format;
        if (fmt == AV_SAMPLE_FMT_FLTP) {
            if (ch == 1) {
                const float *s0 = (const float *)v->wma_frame->extended_data[0];
                int i = 0;
#if defined(__aarch64__)
                const uint32x4_t exp_mask = vdupq_n_u32(0x7F800000u);
                for (; i + 4 <= nf; i += 4) {
                    float32x4_t v0 = vld1q_f32(s0 + i);
                    uint32x4_t b0 = vceqq_u32(vandq_u32(vreinterpretq_u32_f32(v0), exp_mask), exp_mask);
                    vst1q_f32(dst + i, vreinterpretq_f32_u32(vbicq_u32(vreinterpretq_u32_f32(v0), b0)));
                }
#endif
                for (; i < nf; i++) dst[i] = isfinite(s0[i]) ? s0[i] : 0.0f;
            } else if (ch == 2 && fch >= 2) {
                const float *s0 = (const float *)v->wma_frame->extended_data[0];
                const float *s1 = (const float *)v->wma_frame->extended_data[1];
                int i = 0;
#if defined(__aarch64__)
                const uint32x4_t exp_mask = vdupq_n_u32(0x7F800000u);
                for (; i + 4 <= nf; i += 4) {
                    float32x4_t v0 = vld1q_f32(s0 + i);
                    float32x4_t v1 = vld1q_f32(s1 + i);
                    uint32x4_t b0 = vceqq_u32(vandq_u32(vreinterpretq_u32_f32(v0), exp_mask), exp_mask);
                    uint32x4_t b1 = vceqq_u32(vandq_u32(vreinterpretq_u32_f32(v1), exp_mask), exp_mask);
                    float32x4x2_t pair;
                    pair.val[0] = vreinterpretq_f32_u32(vbicq_u32(vreinterpretq_u32_f32(v0), b0));
                    pair.val[1] = vreinterpretq_f32_u32(vbicq_u32(vreinterpretq_u32_f32(v1), b1));
                    vst2q_f32(dst + 2 * i, pair);
                }
#endif
                for (; i < nf; i++) {
                    dst[2 * i] = isfinite(s0[i]) ? s0[i] : 0.0f;
                    dst[2 * i + 1] = isfinite(s1[i]) ? s1[i] : 0.0f;
                }
            } else {
                for (int i = 0; i < nf; i++)
                    for (int c = 0; c < ch; c++) {
                        int sc = c < fch ? c : fch - 1;
                        float s = ((const float *)v->wma_frame->extended_data[sc])[i];
                        dst[i * ch + c] = isfinite(s) ? s : 0.0f;
                    }
            }
        } else if (fmt == AV_SAMPLE_FMT_FLT) {
            const float *src = (const float *)v->wma_frame->data[0];
            for (int i = 0; i < nf; i++)
                for (int c = 0; c < ch; c++) {
                    float s = src[i * fch + (c < fch ? c : fch - 1)];
                    dst[i * ch + c] = isfinite(s) ? s : 0.0f;
                }
        } else if (fmt == AV_SAMPLE_FMT_S16P) {
            for (int i = 0; i < nf; i++)
                for (int c = 0; c < ch; c++) {
                    int sc = c < fch ? c : fch - 1;
                    dst[i * ch + c] = ((const int16_t *)v->wma_frame->extended_data[sc])[i] * (1.0f / 32768.0f);
                }
        } else if (fmt == AV_SAMPLE_FMT_S16) {
            const int16_t *src = (const int16_t *)v->wma_frame->data[0];
            for (int i = 0; i < nf; i++)
                for (int c = 0; c < ch; c++) {
                    int sc = c < fch ? c : fch - 1;
                    dst[i * ch + c] = src[i * fch + sc] * (1.0f / 32768.0f);
                }
        } else {
            memset(dst, 0, sizeof(float) * (size_t)nf * (size_t)ch);
        }
        *ptotal += (uint32_t)nf;
    }
    return 1;
}

/* Decodes xWMA directly to interleaved float32 PCM outside global g_lock
 * (guarded only by per-voice wma_lock) using a reusable padded packet buffer.
 * Preserves block_align packet framing across split streaming buffers. */
static void wma_decode_buffer(Voice *v, XBuf *x) {
    pthread_mutex_lock(&v->wma_lock);
    if (!v->wma_ctx || !v->wma_frame || !v->wma_pkt || (!x->bytes && !v->wma_rem_len)) {
        pthread_mutex_unlock(&v->wma_lock);
        x->nframes = 0;
        return;
    }
    uint32_t step = v->block_align ? (uint32_t)v->block_align : x->bytes;
    int ch = v->in_ch;
    uint32_t total_in = v->wma_rem_len + x->bytes;
    uint32_t nblk = (total_in + step - 1) / step;
    uint32_t cap = nblk * 2048u;
    if (cap < 4096u) cap = 4096u;
    uint32_t total = 0;
    float *pcm = malloc(sizeof(float) * (size_t)cap * (size_t)ch + 16);
    if (!pcm) { pthread_mutex_unlock(&v->wma_lock); x->nframes = 0; return; }

    size_t need_scratch = (size_t)step + AV_INPUT_BUFFER_PADDING_SIZE;
    if (v->wma_scratch_cap < need_scratch) {
        uint8_t *ns = realloc(v->wma_scratch, need_scratch);
        if (!ns) { free(pcm); pthread_mutex_unlock(&v->wma_lock); x->nframes = 0; return; }
        v->wma_scratch = ns;
        v->wma_scratch_cap = need_scratch;
    }

    const uint8_t *src = MEM + x->data;
    uint32_t src_off = 0;
    int eos = (x->flags & 0x40) != 0;

    /* Complete a previously carried partial packet if present */
    if (v->wma_rem_len > 0) {
        uint32_t need = step - v->wma_rem_len;
        uint32_t take = x->bytes < need ? x->bytes : need;
        memcpy(v->wma_scratch, v->wma_rem, v->wma_rem_len);
        if (take) memcpy(v->wma_scratch + v->wma_rem_len, src, take);
        uint32_t filled = v->wma_rem_len + take;
        src_off += take;
        if (filled == step || eos) {
            v->wma_rem_len = 0;
            memset(v->wma_scratch + filled, 0, (size_t)(step - filled) + AV_INPUT_BUFFER_PADDING_SIZE);
            v->wma_pkt->data = v->wma_scratch;
            v->wma_pkt->size = (int)filled;
            if (avcodec_send_packet(v->wma_ctx, v->wma_pkt) >= 0) {
                if (!wma_append_frames(v, &pcm, &cap, &total)) {
                    free(pcm); pthread_mutex_unlock(&v->wma_lock); x->nframes = 0; return;
                }
            }
        } else {
            if (v->wma_rem_cap < step) {
                uint8_t *nr = realloc(v->wma_rem, step);
                if (nr) { v->wma_rem = nr; v->wma_rem_cap = step; }
            }
            if (v->wma_rem && v->wma_rem_cap >= filled) {
                memcpy(v->wma_rem, v->wma_scratch, filled);
                v->wma_rem_len = filled;
            }
        }
    }

    while (src_off < x->bytes) {
        uint32_t left = x->bytes - src_off;
        if (left < step && !eos) {
            if (v->wma_rem_cap < step) {
                uint8_t *nr = realloc(v->wma_rem, step);
                if (nr) { v->wma_rem = nr; v->wma_rem_cap = step; }
            }
            if (v->wma_rem && v->wma_rem_cap >= left) {
                memcpy(v->wma_rem, src + src_off, left);
                v->wma_rem_len = left;
            }
            break;
        }
        uint32_t sz = left > step ? step : left;
        memcpy(v->wma_scratch, src + src_off, sz);
        memset(v->wma_scratch + sz, 0, AV_INPUT_BUFFER_PADDING_SIZE);
        src_off += sz;
        v->wma_pkt->data = v->wma_scratch;
        v->wma_pkt->size = (int)sz;
        if (avcodec_send_packet(v->wma_ctx, v->wma_pkt) < 0) continue;
        if (!wma_append_frames(v, &pcm, &cap, &total)) {
            free(pcm); pthread_mutex_unlock(&v->wma_lock); x->nframes = 0; return;
        }
    }
    v->wma_pkt->data = NULL;
    v->wma_pkt->size = 0;
    if (eos) {
        /* Drain any delayed tail samples before resetting decoder state for next stream */
        if (avcodec_send_packet(v->wma_ctx, NULL) >= 0) {
            wma_append_frames(v, &pcm, &cap, &total);
        }
        avcodec_flush_buffers(v->wma_ctx);
        v->wma_rem_len = 0;
    }
    pthread_mutex_unlock(&v->wma_lock);
    x->decoded_f32 = pcm;
    x->nframes = total;
}
#endif

static void set_format(Voice *v, uint32_t wf) {
    uint16_t raw_tag = M16(wf);
    uint16_t tag = raw_tag;
    int bits = M16(wf + 14);
    uint16_t cb_size = M16(wf + 16);
    v->bits = bits;
    v->in_ch = M16(wf + 2);
    if (v->in_ch < 1) v->in_ch = 1;
    if (v->in_ch > MAX_CH) v->in_ch = MAX_CH;
    v->rate = (int)M32(wf + 4);
    v->avg_bps = M32(wf + 8);
    v->block_align = M16(wf + 12);
    uint32_t extra_addr = wf + 18;
    uint16_t extra_size = cb_size;
    if (raw_tag == 0xFFFE) {  /* WAVE_FORMAT_EXTENSIBLE: subformat's first word is the tag */
        tag = M16(wf + 24);
        extra_addr = wf + 40;
        extra_size = cb_size > 22 ? (uint16_t)(cb_size - 22) : 0;
    }
    v->fmt = FMT_NONE;
    if (tag == 1) v->fmt = bits == 8 ? FMT_PCM8 : bits == 24 ? FMT_PCM24 : bits == 32 ? FMT_PCM32 : FMT_PCM16;
    else if (tag == 3) v->fmt = FMT_F32;
    else if (tag == 2) {
        v->fmt = FMT_ADPCM;
        v->spb = M16(wf + 18);
        v->ncoef = M16(wf + 20);
        if (v->ncoef > 16) v->ncoef = 16;
        memcpy(v->adpcm_coef, MEM + wf + 22, (size_t)v->ncoef * 4);
    }
#ifdef HAVE_FFMPEG_WMA
    else if (tag == 0x0160 || tag == 0x0161 || tag == 0x0162) {
        v->fmt = tag == 0x0162 ? FMT_WMAPRO : tag == 0x0160 ? FMT_WMA1 : FMT_WMA2;
        if (!wma_open(v, extra_addr, extra_size)) v->fmt = FMT_NONE;
        else {
            static unsigned s_wma_voices;
            if (++s_wma_voices <= 5 || s_wma_voices % 100 == 0)
                LOG("xaudio2: opened xWMA decoder tag %04x (%d ch, %d Hz, ba %d, bps %u) [%u]",
                    tag, v->in_ch, v->rate, v->block_align, v->avg_bps, s_wma_voices);
        }
    }
#endif
    if (v->fmt == FMT_NONE) {
        static unsigned s_silent;
        if (++s_silent % 100 == 1)
            LOG("xaudio2: unsupported source format tag %04x (%d ch, %d Hz) plays silent (%u so far)", tag, v->in_ch, v->rate, s_silent);
    }
    int is_decoded_s16 = (v->fmt == FMT_ADPCM || v->fmt == FMT_WMA1 || v->fmt == FMT_WMA2 || v->fmt == FMT_WMAPRO);
    v->bpf = is_decoded_s16 ? 2 * v->in_ch : v->block_align ? v->block_align : v->in_ch * bits / 8;
}

static inline void read_frame(Voice *v, XBuf *b, uint32_t f, float *out) {
    int ch = v->in_ch;
    if (b->decoded_f32) {
        const float *s = b->decoded_f32 + (size_t)f * (size_t)ch;
        for (int c = 0; c < ch; c++) out[c] = s[c];
        return;
    }
    if (b->decoded) {
        const int16_t *s = b->decoded + (size_t)f * (size_t)ch;
        for (int c = 0; c < ch; c++) out[c] = s[c] * (1.0f / 32768.0f);
        return;
    }
    uint32_t a = b->data + f * (uint32_t)v->bpf;
    switch (v->fmt) {
    case FMT_PCM16: for (int c = 0; c < ch; c++) out[c] = (int16_t)M16(a + 2 * c) * (1.0f / 32768.0f); break;
    case FMT_PCM8: for (int c = 0; c < ch; c++) out[c] = ((float)M8(a + c) - 128.0f) * (1.0f / 128.0f); break;
    case FMT_F32: for (int c = 0; c < ch; c++) out[c] = MF32(a + 4 * c); break;
    case FMT_PCM24:
        for (int c = 0; c < ch; c++) {
            int32_t s = (int32_t)(M8(a + 3 * c) | M8(a + 3 * c + 1) << 8 | M8(a + 3 * c + 2) << 16) << 8;
            out[c] = s * (1.0f / 2147483648.0f);
        }
        break;
    case FMT_PCM32: for (int c = 0; c < ch; c++) out[c] = (int32_t)M32(a + 4 * c) * (1.0f / 2147483648.0f); break;
    default: for (int c = 0; c < ch; c++) out[c] = 0; break;
    }
}

/* Deferred free list so buffer frees never run while holding g_lock. */
static void *g_free_ptrs[512];
static int g_nfree_ptrs;
static void defer_free(void *p) {
    if (!p) return;
    if (g_nfree_ptrs < 512) g_free_ptrs[g_nfree_ptrs++] = p;
    else free(p);
}

/* ---------------------------------------------------------------- events */
typedef struct { uint32_t cb; int method; uint32_t arg; Voice *v; } Event;
#define MAX_EVENTS 8192
static Event g_ev[MAX_EVENTS];
static int g_nev;

static void push_event(Voice *v, int method, uint32_t arg) {
    if (!v->callback || g_nev >= MAX_EVENTS) return;
    g_ev[g_nev++] = (Event){v->callback, method, arg, v};
}

/* Next source frame, advancing through the queue. Returns 0 when starved. */
static int next_frame(Voice *v, float *out) {
    while (v->qn) {
        XBuf *b = &v->q[v->qhead];
        if (!b->started) {
            b->started = 1;
            push_event(v, 3, b->ctx);  /* OnBufferStart */
        }
        if (b->pos < b->end) {
            read_frame(v, b, b->pos++, out);
            v->played++;
            if (b->pos >= b->end && b->loops_left && b->loop_len) {
                if (b->loops_left != 255) b->loops_left--;
                b->pos = b->loop_begin;
                b->end = b->loop_begin + b->loop_len;
                if (b->end > b->nframes) b->end = b->nframes;
                push_event(v, 5, b->ctx);  /* OnLoopEnd */
            }
            return 1;
        }
        /* buffer finished */
        push_event(v, 4, b->ctx);  /* OnBufferEnd */
        if (b->flags & 0x40) push_event(v, 2, 0);  /* XAUDIO2_END_OF_STREAM -> OnStreamEnd */
        defer_free(b->decoded); b->decoded = NULL;
        defer_free(b->decoded_f32); b->decoded_f32 = NULL;
        v->qhead = (v->qhead + 1) % MAX_QUEUE;
        v->qn--;
    }
    for (int c = 0; c < v->in_ch; c++) out[c] = 0;
    return 0;
}

/* ---------------------------------------------------------------- mixing */
static inline float soft_limit(float x) {
    if (!isfinite(x)) return 0.0f;
    /* Linear up to +-0.85; smooth C1 soft-knee asymptotically limiting at +-0.99 */
    if (x > 0.85f) return 0.85f + 0.14f * tanhf((x - 0.85f) * (1.0f / 0.14f));
    if (x < -0.85f) return -0.85f + 0.14f * tanhf((x + 0.85f) * (1.0f / 0.14f));
    return x;
}

static void default_matrix(int sc, int dc, float *m) {
    memset(m, 0, sizeof(float) * MAX_CH * MAX_CH);
    for (int d = 0; d < dc; d++)
        for (int s = 0; s < sc; s++) {
            float g = 0;
            if (sc == 1) {
                /* For 5.1/7.1 destinations, route mono equal-power to FL/FR (-3 dB)
                 * instead of 1.0 to all 6 channels (+7.7 dB clipping on stereo downmix). */
                if (dc >= 4) g = (d == 0 || d == 1) ? 0.70710678f : 0.0f;
                else g = 1.0f;
            }
            else if (sc == dc) g = s == d ? 1.0f : 0.0f;
            else if (dc == 2) g = s == 0 ? (d == 0) : s == 1 ? (d == 1) : (s == 2 || s == 3) ? 0.707f : (s % 2 == d) ? 0.707f : 0.0f;
            else if (dc == 1) g = 1.0f / (float)sc;
            else g = s % dc == d ? 1.0f : 0.0f;
            m[d * sc + s] = g;
        }
}

static void route(Voice *v, const float *in, int frames) {
    Voice *dests[MAX_SENDS];
    int n = v->nsends;
    for (int i = 0; i < n; i++) dests[i] = v->send[i];
    if (!n && g_master && v != g_master) { dests[0] = g_master; n = 1; }
    int sc = v->in_ch;
    for (int i = 0; i < n; i++) {
        Voice *d = dests[i];
        if (!d || d->dead || !d->acc) continue;
        int dc_n = d->in_ch;
        int nmat = sc * dc_n;
        float m[MAX_CH * MAX_CH];
        if (i < v->nsends && v->matrix_set[i]) memcpy(m, v->matrix[i], sizeof(float) * (size_t)nmat);
        else default_matrix(sc, dc_n, m);
        int any_gain = 0;
        for (int s = 0; s < sc; s++) {
            float g = v->volume * v->chvol[s];
            for (int dc = 0; dc < dc_n; dc++) {
                float mv = m[dc * sc + s] * g;
                if (!isfinite(mv)) mv = 0.0f;
                m[dc * sc + s] = mv;
                if (mv != 0.0f) any_gain = 1;
            }
        }
        int need_ramp = 0;
        int any_prev = 0;
        if (v->prev_m_valid[i]) {
            for (int k = 0; k < nmat; k++) {
                float p = v->prev_m[i][k];
                if (p != 0.0f) any_prev = 1;
                if (fabsf(m[k] - p) > 1e-4f) need_ramp = 1;
            }
        } else {
            memcpy(v->prev_m[i], m, sizeof(float) * (size_t)nmat);
            v->prev_m_valid[i] = 1;
        }
        if (!any_gain && !any_prev) continue;
        d->acc_dirty = 1;
        float *acc = d->acc;
        int f_start = 0;
        if (need_ramp) {
            /* 2.67 ms (128-sample) linear de-zipper ramp eliminates 3D panning & volume step clicks */
            int ramp = frames < 128 ? frames : 128;
            float inv_ramp = 1.0f / (float)ramp;
            const float *pm = v->prev_m[i];
            for (int f = 0; f < ramp; f++) {
                float t = (float)(f + 1) * inv_ramp;
                for (int dc = 0; dc < dc_n; dc++) {
                    float sum = 0.0f;
                    for (int s = 0; s < sc; s++) {
                        int k = dc * sc + s;
                        float g = pm[k] + (m[k] - pm[k]) * t;
                        sum += g * in[f * sc + s];
                    }
                    acc[f * dc_n + dc] += sum;
                }
            }
            f_start = ramp;
        }
        memcpy(v->prev_m[i], m, sizeof(float) * (size_t)nmat);
        if (!any_gain || f_start >= frames) continue;
#if defined(__aarch64__)
        if (sc == 1 && dc_n == 6) {
            float32x4_t g03 = vld1q_f32(m);
            float32x2_t g45 = vld1_f32(m + 4);
            for (int f = f_start; f < frames; f++) {
                float x = in[f];
                float *a = acc + (size_t)f * 6;
                vst1q_f32(a, vfmaq_n_f32(vld1q_f32(a), g03, x));
                vst1_f32(a + 4, vfma_n_f32(vld1_f32(a + 4), g45, x));
            }
        } else if (sc == 2 && dc_n == 6) {
            float g0_arr[6] = {m[0], m[2], m[4], m[6], m[8], m[10]};
            float g1_arr[6] = {m[1], m[3], m[5], m[7], m[9], m[11]};
            float32x4_t g0_03 = vld1q_f32(g0_arr), g1_03 = vld1q_f32(g1_arr);
            float32x2_t g0_45 = vld1_f32(g0_arr + 4), g1_45 = vld1_f32(g1_arr + 4);
            for (int f = f_start; f < frames; f++) {
                float x0 = in[2 * f], x1 = in[2 * f + 1];
                float *a = acc + (size_t)f * 6;
                float32x4_t v03 = vfmaq_n_f32(vld1q_f32(a), g0_03, x0);
                v03 = vfmaq_n_f32(v03, g1_03, x1);
                vst1q_f32(a, v03);
                float32x2_t v45 = vfma_n_f32(vld1_f32(a + 4), g0_45, x0);
                v45 = vfma_n_f32(v45, g1_45, x1);
                vst1_f32(a + 4, v45);
            }
        } else if (sc == 1 && dc_n == 2) {
            float g0 = m[0], g1 = m[1];
            int f = f_start;
            float32x4_t vg0 = vdupq_n_f32(g0), vg1 = vdupq_n_f32(g1);
            for (; f + 4 <= frames; f += 4) {
                float32x4_t x = vld1q_f32(in + f);
                float32x4x2_t dst = vld2q_f32(acc + 2 * f);
                dst.val[0] = vfmaq_f32(dst.val[0], x, vg0);
                dst.val[1] = vfmaq_f32(dst.val[1], x, vg1);
                vst2q_f32(acc + 2 * f, dst);
            }
            for (; f < frames; f++) {
                float x = in[f];
                acc[2 * f] += g0 * x;
                acc[2 * f + 1] += g1 * x;
            }
        } else if (sc == 2 && dc_n == 2) {
            float m00 = m[0], m01 = m[1], m10 = m[2], m11 = m[3];
            int f = f_start;
            for (; f + 4 <= frames; f += 4) {
                float32x4x2_t src = vld2q_f32(in + 2 * f);
                float32x4x2_t dst = vld2q_f32(acc + 2 * f);
                dst.val[0] = vfmaq_n_f32(dst.val[0], src.val[0], m00);
                dst.val[0] = vfmaq_n_f32(dst.val[0], src.val[1], m01);
                dst.val[1] = vfmaq_n_f32(dst.val[1], src.val[0], m10);
                dst.val[1] = vfmaq_n_f32(dst.val[1], src.val[1], m11);
                vst2q_f32(acc + 2 * f, dst);
            }
            for (; f < frames; f++) {
                float x0 = in[2 * f], x1 = in[2 * f + 1];
                acc[2 * f] += m00 * x0 + m01 * x1;
                acc[2 * f + 1] += m10 * x0 + m11 * x1;
            }
        } else if (sc == 6 && dc_n == 6) {
            int diag = 1;
            for (int r = 0; r < 6 && diag; r++)
                for (int c = 0; c < 6; c++)
                    if (r != c && m[r * 6 + c] != 0.0f) { diag = 0; break; }
            if (diag) {
                float d_arr[6] = {m[0], m[7], m[14], m[21], m[28], m[35]};
                float32x4_t d03 = vld1q_f32(d_arr);
                float32x2_t d45 = vld1_f32(d_arr + 4);
                for (int f = f_start; f < frames; f++) {
                    const float *s = in + (size_t)f * 6;
                    float *a = acc + (size_t)f * 6;
                    vst1q_f32(a, vfmaq_f32(vld1q_f32(a), vld1q_f32(s), d03));
                    vst1_f32(a + 4, vfma_f32(vld1_f32(a + 4), vld1_f32(s + 4), d45));
                }
            } else {
                for (int f = f_start; f < frames; f++)
                    for (int dc = 0; dc < dc_n; dc++) {
                        float sum = 0;
                        for (int s = 0; s < sc; s++) sum += m[dc * sc + s] * in[f * sc + s];
                        acc[f * dc_n + dc] += sum;
                    }
            }
        } else
#endif
        if (sc == 1 && dc_n == 2) {
            float g0 = m[0], g1 = m[1];
            for (int f = f_start; f < frames; f++) {
                float x = in[f];
                acc[2 * f] += g0 * x;
                acc[2 * f + 1] += g1 * x;
            }
        } else if (sc == 2 && dc_n == 2) {
            float m00 = m[0], m01 = m[1], m10 = m[2], m11 = m[3];
            for (int f = f_start; f < frames; f++) {
                float x0 = in[2 * f], x1 = in[2 * f + 1];
                acc[2 * f] += m00 * x0 + m01 * x1;
                acc[2 * f + 1] += m10 * x0 + m11 * x1;
            }
        } else {
            for (int f = f_start; f < frames; f++)
                for (int dc = 0; dc < dc_n; dc++) {
                    float sum = 0;
                    for (int s = 0; s < sc; s++) sum += m[dc * sc + s] * in[f * sc + s];
                    acc[f * dc_n + dc] += sum;
                }
        }
    }
}

/* Smooth 1.33 ms (64-sample) fade-out from v->last_out to 0 to prevent abrupt stop/underrun pops. */
static void fade_out_voice(Voice *v, int frames, float *tmp) {
    int ch = v->in_ch;
    int any = 0;
    for (int c = 0; c < ch; c++) if (fabsf(v->last_out[c]) > 1e-5f) { any = 1; break; }
    if (any) {
        int ramp = frames < 64 ? frames : 64;
        float inv = 1.0f / (float)ramp;
        for (int f = 0; f < ramp; f++) {
            float w = 1.0f - (float)(f + 1) * inv;
            for (int c = 0; c < ch; c++) tmp[f * ch + c] = v->last_out[c] * w;
        }
        if (ramp < frames)
            memset(tmp + (size_t)ramp * (size_t)ch, 0, sizeof(float) * (size_t)(frames - ramp) * (size_t)ch);
        route(v, tmp, frames);
    }
    memset(v->last_out, 0, sizeof v->last_out);
    v->active = 0;
    v->stopping = 0;
    v->primed = 0;
    v->frac = 0;
}

static void mix_source(Voice *v, int frames, float *tmp) {
    /* Fast skip for idle voices; fade cleanly if voice was audible on previous pass */
    if (!v->qn) {
        if (v->active) fade_out_voice(v, frames, tmp);
        return;
    }
    float step = v->ratio * (float)v->rate / (float)g_rate;
    int ch = v->in_ch;
    int out_f = 0;
    /* Unity-rate fast path: avoids per-sample linear interpolation & memcpy */
    if (fabsf(step - 1.0f) < 1e-4f && v->frac < 1e-4) {
        while (out_f < frames && v->qn) {
            XBuf *b = &v->q[v->qhead];
            if (!b->started) {
                b->started = 1;
                push_event(v, 3, b->ctx);
            }
            if (b->pos < b->end) {
                uint32_t avail = b->end - b->pos;
                uint32_t take = (uint32_t)(frames - out_f);
                if (take > avail) take = avail;
                if (b->decoded_f32) {
                    memcpy(tmp + (size_t)out_f * (size_t)ch,
                           b->decoded_f32 + (size_t)b->pos * (size_t)ch,
                           sizeof(float) * (size_t)take * (size_t)ch);
                } else {
                    for (uint32_t k = 0; k < take; k++)
                        read_frame(v, b, b->pos + k, tmp + (size_t)(out_f + (int)k) * (size_t)ch);
                }
                b->pos += take;
                v->played += take;
                out_f += (int)take;
                if (b->pos >= b->end && b->loops_left && b->loop_len) {
                    if (b->loops_left != 255) b->loops_left--;
                    b->pos = b->loop_begin;
                    b->end = b->loop_begin + b->loop_len;
                    if (b->end > b->nframes) b->end = b->nframes;
                    push_event(v, 5, b->ctx);
                }
                continue;
            }
            push_event(v, 4, b->ctx);
            if (b->flags & 0x40) push_event(v, 2, 0);
            defer_free(b->decoded); b->decoded = NULL;
            defer_free(b->decoded_f32); b->decoded_f32 = NULL;
            v->qhead = (v->qhead + 1) % MAX_QUEUE;
            v->qn--;
        }
        /* Keep resampler primed with last sample so Doppler transitions never click */
        if (out_f == frames) {
            for (int c = 0; c < ch; c++)
                v->prev[c] = v->cur[c] = tmp[(size_t)(out_f - 1) * (size_t)ch + (size_t)c];
            v->primed = 1;
            v->frac = 0;
        }
    } else {
        if (!v->primed) {
            if (!next_frame(v, v->cur)) {
                if (v->active) fade_out_voice(v, frames, tmp);
                return;
            }
            for (int c = 0; c < ch; c++) v->prev[c] = v->cur[c];
            v->primed = 1;
            v->frac = 0;
        }
        int starved = 0;
        for (int f = 0; f < frames; f++) {
            float fr = (float)v->frac;
            for (int c = 0; c < ch; c++) tmp[f * ch + c] = v->prev[c] + (v->cur[c] - v->prev[c]) * fr;
            out_f = f + 1;
            v->frac += step;
            while (v->frac >= 1.0) {
                for (int c = 0; c < ch; c++) v->prev[c] = v->cur[c];
                if (!next_frame(v, v->cur)) { starved = 1; break; }
                v->frac -= 1.0;
            }
            if (starved) break;
        }
    }

    if (out_f == 0) {
        if (v->active) fade_out_voice(v, frames, tmp);
        return;
    }

    /* 0.67 ms (32-sample) click-free attack when starting from silence */
    if (!v->active) {
        int atk = out_f < 32 ? out_f : 32;
        float inv_atk = 1.0f / (float)atk;
        for (int f = 0; f < atk; f++) {
            float w = (float)(f + 1) * inv_atk;
            for (int c = 0; c < ch; c++) tmp[f * ch + c] *= w;
        }
    }

    for (int c = 0; c < ch; c++) v->last_out[c] = tmp[(size_t)(out_f - 1) * (size_t)ch + (size_t)c];

    if (out_f < frames) {
        /* Smooth 1.33 ms (64-sample) fade-out on buffer end / starvation */
        int rem = frames - out_f;
        int ramp = rem < 64 ? rem : 64;
        float inv = 1.0f / (float)ramp;
        for (int f = 0; f < ramp; f++) {
            float w = 1.0f - (float)(f + 1) * inv;
            for (int c = 0; c < ch; c++) tmp[(out_f + f) * ch + c] = v->last_out[c] * w;
        }
        if (out_f + ramp < frames)
            memset(tmp + (size_t)(out_f + ramp) * (size_t)ch, 0,
                   sizeof(float) * (size_t)(frames - out_f - ramp) * (size_t)ch);
        memset(v->last_out, 0, sizeof v->last_out);
        v->active = 0;
        v->primed = 0;
        v->frac = 0;
    } else {
        v->active = 1;
    }

    route(v, tmp, frames);
}

static void engine_pass(CPU *c, int frames, float *out) {
    static float tmp[MAX_CH * 48000 / 10];
    uint32_t args[3];
    /* engine and voice pass-start callbacks, unlocked */
    for (int i = 0; i < g_nengine_cb; i++) {
        args[0] = g_engine_cb[i];
        rt_invoke(c, M32(M32(g_engine_cb[i])), 1, args);
    }
    uint32_t cbs[MAX_VOICES], req[MAX_VOICES];
    int ncb = 0;
    pthread_mutex_lock(&g_lock);
    int vmax = g_max_voice;
    for (int i = 0; i < vmax; i++) {
        Voice *v = g_voices[i];
        if (!v || v->dead || v->kind != V_SOURCE || !v->callback || !v->running) continue;
        /* bytes the voice needs beyond what is queued for this pass */
        uint64_t need = (uint64_t)(frames * v->ratio * (float)v->rate / (float)g_rate) + 2, have = 0;
        for (int k = 0; k < v->qn; k++) { XBuf *b = &v->q[(v->qhead + k) % MAX_QUEUE]; have += b->end - b->pos; }
        cbs[ncb] = v->callback;
        if (have >= need) req[ncb++] = 0;
        else if (v->fmt == FMT_WMA1 || v->fmt == FMT_WMA2 || v->fmt == FMT_WMAPRO)
            req[ncb++] = v->block_align ? (uint32_t)v->block_align : (uint32_t)v->bpf;
        else
            req[ncb++] = (uint32_t)((need - have) * (uint64_t)(v->fmt == FMT_ADPCM ? v->block_align / (v->spb ? v->spb : 1) + 1 : v->bpf));
    }
    pthread_mutex_unlock(&g_lock);
    for (int i = 0; i < ncb; i++) {
        args[0] = cbs[i];
        args[1] = req[i];
        rt_invoke(c, M32(M32(cbs[i])), 2, args);  /* OnVoiceProcessingPassStart */
    }

    Voice *submixes[MAX_VOICES];
    int nsub = 0;
    pthread_mutex_lock(&g_lock);
    g_nev = 0;
    g_nfree_ptrs = 0;
    vmax = g_max_voice;
    for (int i = 0; i < vmax; i++) {
        Voice *v = g_voices[i];
        if (!v || v->dead) continue;
        if (v->acc) {
            memset(v->acc, 0, sizeof(float) * (size_t)(v->in_ch * frames));
            v->acc_dirty = 0;
        }
        if (v->kind == V_SUBMIX) submixes[nsub++] = v;
    }
    for (int i = 0; i < vmax; i++) {
        Voice *v = g_voices[i];
        if (!v || v->dead || v->kind != V_SOURCE) continue;
        if (v->running) mix_source(v, frames, tmp);
        else if (v->stopping) fade_out_voice(v, frames, tmp);
    }
    /* Submixes in stage order: sort tiny active list instead of 64x1024 scan */
    for (int i = 1; i < nsub; i++) {
        Voice *key = submixes[i];
        int j = i - 1;
        while (j >= 0 && submixes[j]->stage > key->stage) { submixes[j + 1] = submixes[j]; j--; }
        submixes[j + 1] = key;
    }
    for (int i = 0; i < nsub; i++) {
        Voice *v = submixes[i];
        if (v->acc_dirty) route(v, v->acc, frames);
    }
    if (g_master && g_master->acc && g_master->acc_dirty) {
        Voice *m = g_master;
        if (m->in_ch == 6) {
            /* Fast branchless 5.1 -> stereo downmix (Skyrim's native 6-ch mastering voice) */
            const float g0 = m->volume * m->chvol[0];
            const float g1 = m->volume * m->chvol[1];
            const float g2 = m->volume * m->chvol[2] * 0.70710678f;
            const float g4 = m->volume * m->chvol[4] * 0.70710678f;
            const float g5 = m->volume * m->chvol[5] * 0.70710678f;
            const float *acc = m->acc;
            for (int f = 0; f < frames; f++) {
                const float *p = acc + (size_t)f * 6;
                float c_s = p[2] * g2;
                float l = p[0] * g0 + c_s + p[4] * g4;
                float r = p[1] * g1 + c_s + p[5] * g5;
                out[2 * f] = soft_limit(l);
                out[2 * f + 1] = soft_limit(r);
            }
        } else if (m->in_ch == 2) {
            const float g0 = m->volume * m->chvol[0];
            const float g1 = m->volume * m->chvol[1];
            const float *acc = m->acc;
            for (int f = 0; f < frames; f++) {
                out[2 * f] = soft_limit(acc[2 * f] * g0);
                out[2 * f + 1] = soft_limit(acc[2 * f + 1] * g1);
            }
        } else {
            for (int f = 0; f < frames; f++) {
                float l = 0, r = 0;
                for (int ch = 0; ch < m->in_ch; ch++) {
                    float s = m->acc[f * m->in_ch + ch] * m->volume * m->chvol[ch];
                    if (!isfinite(s)) continue;
                    if (m->in_ch == 1) l = r = s;
                    else if (ch == 0) l += s;
                    else if (ch == 1) r += s;
                    else if (ch == 2) { l += 0.70710678f * s; r += 0.70710678f * s; }
                    else if (ch >= 4) { if (ch % 2 == 0) l += 0.70710678f * s; else r += 0.70710678f * s; }
                }
                out[2 * f] = soft_limit(l);
                out[2 * f + 1] = soft_limit(r);
            }
        }
    } else memset(out, 0, sizeof(float) * 2 * (size_t)frames);
    int nev = g_nev;
    static Event ev[MAX_EVENTS];
    memcpy(ev, g_ev, sizeof(Event) * (size_t)nev);
    int nfp = g_nfree_ptrs;
    void *local_free[512];
    if (nfp) memcpy(local_free, g_free_ptrs, sizeof(void *) * (size_t)nfp);
    pthread_mutex_unlock(&g_lock);

    for (int i = 0; i < nfp; i++) free(local_free[i]);

    for (int i = 0; i < nev; i++) {
        if (ev[i].v->dead) continue;
        uint32_t fn = M32(M32(ev[i].cb) + 4 * (uint32_t)ev[i].method);
        args[0] = ev[i].cb;
        args[1] = ev[i].arg;
        rt_invoke(c, fn, ev[i].method == 2 ? 1 : 2, args);
    }
    for (int i = 0; i < g_nengine_cb; i++) {
        args[0] = g_engine_cb[i];
        rt_invoke(c, M32(M32(g_engine_cb[i]) + 4), 1, args);  /* OnProcessingPassEnd */
    }
    /* Detach dead voices under lock, then close/free FFmpeg contexts unlocked */
    Voice *dead_list[128];
    int ndead = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_max_voice && ndead < 128; i++) {
        Voice *v = g_voices[i];
        if (!v || !v->dead) continue;
        dead_list[ndead++] = v;
        g_voices[i] = NULL;
    }
    while (g_max_voice > 0 && !g_voices[g_max_voice - 1]) g_max_voice--;
    pthread_mutex_unlock(&g_lock);

    for (int i = 0; i < ndead; i++) {
        Voice *v = dead_list[i];
        for (int k = 0; k < v->qn; k++) {
            XBuf *b = &v->q[(v->qhead + k) % MAX_QUEUE];
            free(b->decoded);
            free(b->decoded_f32);
        }
#ifdef HAVE_FFMPEG_WMA
        wma_close(v);
        pthread_mutex_destroy(&v->wma_lock);
#endif
        free(v->acc);
        free(v);
    }
}

static uint64_t now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000 + (uint64_t)ts.tv_nsec / 1000;
}

/* ---------------- Direct Android AAudio real-time callback backend ----------------
 * Bypasses SDL2's audio thread, mixer_lock, and SDL_DataQueue completely on Android:
 * engine_main pushes mixed stereo float32 frames into a lock-free SPSC ring buffer,
 * and Android's AudioFlinger RT callback drains it with zero locks and zero copies. */
#ifdef __ANDROID__
#define AA_RING_FRAMES 8192u  /* ~170 ms capacity at 48 kHz; must be power of two */
#define AA_RING_MASK   (AA_RING_FRAMES - 1u)

typedef struct {
    void *lib;
    aaudio_result_t (*createStreamBuilder)(AAudioStreamBuilder **);
    void (*setDirection)(AAudioStreamBuilder *, aaudio_direction_t);
    void (*setSampleRate)(AAudioStreamBuilder *, int32_t);
    void (*setChannelCount)(AAudioStreamBuilder *, int32_t);
    void (*setFormat)(AAudioStreamBuilder *, aaudio_format_t);
    void (*setSharingMode)(AAudioStreamBuilder *, aaudio_sharing_mode_t);
    void (*setPerformanceMode)(AAudioStreamBuilder *, aaudio_performance_mode_t);
    void (*setDataCallback)(AAudioStreamBuilder *, AAudioStream_dataCallback, void *);
    void (*setErrorCallback)(AAudioStreamBuilder *, AAudioStream_errorCallback, void *);
    aaudio_result_t (*openStream)(AAudioStreamBuilder *, AAudioStream **);
    aaudio_result_t (*deleteBuilder)(AAudioStreamBuilder *);
    aaudio_result_t (*requestStart)(AAudioStream *);
    aaudio_result_t (*requestPause)(AAudioStream *);
    aaudio_result_t (*requestStop)(AAudioStream *);
    aaudio_result_t (*close)(AAudioStream *);
    int32_t (*getSampleRate)(AAudioStream *);
    int32_t (*getFramesPerBurst)(AAudioStream *);
    int32_t (*getBufferCapacityInFrames)(AAudioStream *);
    int32_t (*getBufferSizeInFrames)(AAudioStream *);
    aaudio_result_t (*setBufferSizeInFrames)(AAudioStream *, int32_t);
    int32_t (*getXRunCount)(AAudioStream *);
    AAudioStream *stream;
    int active;
    volatile int reopen;
    volatile int suspended;
    uint32_t rd __attribute__((aligned(64)));
    uint32_t wr __attribute__((aligned(64)));
    float ring[AA_RING_FRAMES * 2] __attribute__((aligned(64)));
    float last_l, last_r;
    int cb_primed;
    uint32_t cb_underruns;
} AAudioDirect;

static AAudioDirect g_aa;
static pthread_mutex_t g_aa_lock = PTHREAD_MUTEX_INITIALIZER;

static inline uint32_t aa_ring_avail(void) {
    uint32_t w = __atomic_load_n(&g_aa.wr, __ATOMIC_ACQUIRE);
    uint32_t r = __atomic_load_n(&g_aa.rd, __ATOMIC_RELAXED);
    return w - r;
}

static void aa_ring_push(const float *src, uint32_t frames) {
    uint32_t w = __atomic_load_n(&g_aa.wr, __ATOMIC_RELAXED);
    uint32_t r = __atomic_load_n(&g_aa.rd, __ATOMIC_ACQUIRE);
    uint32_t free_f = AA_RING_FRAMES - (w - r);
    if (frames > free_f) frames = free_f;
    uint32_t idx = w & AA_RING_MASK;
    uint32_t first = AA_RING_FRAMES - idx;
    if (first > frames) first = frames;
    memcpy(g_aa.ring + (size_t)idx * 2, src, sizeof(float) * 2 * (size_t)first);
    if (frames > first)
        memcpy(g_aa.ring, src + (size_t)first * 2, sizeof(float) * 2 * (size_t)(frames - first));
    __atomic_store_n(&g_aa.wr, w + frames, __ATOMIC_RELEASE);
}

static volatile int g_aa_muted = 0;

void xaudio2_set_muted(int muted) {
    __atomic_store_n(&g_aa_muted, muted ? 1 : 0, __ATOMIC_RELEASE);
}

static aaudio_data_callback_result_t aa_data_cb(AAudioStream *stream, void *ud, void *audioData, int32_t numFrames) {
    (void)stream; (void)ud;
    float *dst = (float *)audioData;
    uint32_t want = (uint32_t)numFrames;
    uint32_t r = __atomic_load_n(&g_aa.rd, __ATOMIC_RELAXED);
    uint32_t w = __atomic_load_n(&g_aa.wr, __ATOMIC_ACQUIRE);
    uint32_t avail = w - r;
    uint32_t take = avail < want ? avail : want;
    if (take > 0) {
        uint32_t idx = r & AA_RING_MASK;
        uint32_t first = AA_RING_FRAMES - idx;
        if (first > take) first = take;
        memcpy(dst, g_aa.ring + (size_t)idx * 2, sizeof(float) * 2 * (size_t)first);
        if (take > first)
            memcpy(dst + (size_t)first * 2, g_aa.ring, sizeof(float) * 2 * (size_t)(take - first));
        __atomic_store_n(&g_aa.rd, r + take, __ATOMIC_RELEASE);
        g_aa.last_l = dst[(size_t)(take - 1) * 2];
        g_aa.last_r = dst[(size_t)(take - 1) * 2 + 1];
        g_aa.cb_primed = 1;
    }
    if (take < want) {
        if (g_aa.cb_primed && g_running && !g_aa.suspended)
            __atomic_fetch_add(&g_aa.cb_underruns, 1u, __ATOMIC_RELAXED);
        uint32_t rem = want - take;
        uint32_t ramp = rem < 32u ? rem : 32u;
        float inv = 1.0f / (float)ramp;
        for (uint32_t i = 0; i < ramp; i++) {
            float k = 1.0f - (float)(i + 1u) * inv;
            dst[(size_t)(take + i) * 2] = g_aa.last_l * k;
            dst[(size_t)(take + i) * 2 + 1] = g_aa.last_r * k;
        }
        g_aa.last_l = g_aa.last_r = 0.0f;
        if (rem > ramp)
            memset(dst + (size_t)(take + ramp) * 2, 0, sizeof(float) * 2 * (size_t)(rem - ramp));
    }
    if (__atomic_load_n(&g_aa_muted, __ATOMIC_RELAXED))
        memset(dst, 0, sizeof(float) * 2 * (size_t)want);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

static void aa_error_cb(AAudioStream *stream, void *ud, aaudio_result_t err) {
    (void)stream; (void)ud;
    LOG("xaudio2: AAudio error callback (%d), scheduling reopen", (int)err);
    __atomic_store_n(&g_aa.reopen, 1, __ATOMIC_RELEASE);
}

static int aa_load_symbols(void) {
    if (g_aa.lib) return 1;
    void *h = dlopen("libaaudio.so", RTLD_NOW | RTLD_LOCAL);
    if (!h) return 0;
#define LOAD_AA(field, sym) do { g_aa.field = dlsym(h, sym); if (!g_aa.field) { dlclose(h); return 0; } } while (0)
    LOAD_AA(createStreamBuilder, "AAudio_createStreamBuilder");
    LOAD_AA(setDirection, "AAudioStreamBuilder_setDirection");
    LOAD_AA(setSampleRate, "AAudioStreamBuilder_setSampleRate");
    LOAD_AA(setChannelCount, "AAudioStreamBuilder_setChannelCount");
    LOAD_AA(setFormat, "AAudioStreamBuilder_setFormat");
    LOAD_AA(setSharingMode, "AAudioStreamBuilder_setSharingMode");
    LOAD_AA(setPerformanceMode, "AAudioStreamBuilder_setPerformanceMode");
    LOAD_AA(setDataCallback, "AAudioStreamBuilder_setDataCallback");
    LOAD_AA(setErrorCallback, "AAudioStreamBuilder_setErrorCallback");
    LOAD_AA(openStream, "AAudioStreamBuilder_openStream");
    LOAD_AA(deleteBuilder, "AAudioStreamBuilder_delete");
    LOAD_AA(requestStart, "AAudioStream_requestStart");
    LOAD_AA(requestPause, "AAudioStream_requestPause");
    LOAD_AA(requestStop, "AAudioStream_requestStop");
    LOAD_AA(close, "AAudioStream_close");
    LOAD_AA(getSampleRate, "AAudioStream_getSampleRate");
    LOAD_AA(getFramesPerBurst, "AAudioStream_getFramesPerBurst");
    LOAD_AA(getBufferCapacityInFrames, "AAudioStream_getBufferCapacityInFrames");
    LOAD_AA(getBufferSizeInFrames, "AAudioStream_getBufferSizeInFrames");
    LOAD_AA(setBufferSizeInFrames, "AAudioStream_setBufferSizeInFrames");
    LOAD_AA(getXRunCount, "AAudioStream_getXRunCount");
#undef LOAD_AA
    g_aa.lib = h;
    return 1;
}

static int aa_open_stream_locked(void) {
    if (!aa_load_symbols()) return 0;
    if (g_aa.stream) {
        g_aa.requestStop(g_aa.stream);
        g_aa.close(g_aa.stream);
        g_aa.stream = NULL;
    }
    AAudioStreamBuilder *b = NULL;
    if (g_aa.createStreamBuilder(&b) != AAUDIO_OK || !b) return 0;
    g_aa.setDirection(b, AAUDIO_DIRECTION_OUTPUT);
    g_aa.setSampleRate(b, g_rate);
    g_aa.setChannelCount(b, 2);
    g_aa.setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
    g_aa.setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
    g_aa.setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    g_aa.setDataCallback(b, aa_data_cb, NULL);
    g_aa.setErrorCallback(b, aa_error_cb, NULL);
    AAudioStream *s = NULL;
    aaudio_result_t r = g_aa.openStream(b, &s);
    g_aa.deleteBuilder(b);
    if (r != AAUDIO_OK || !s) return 0;
    int32_t actual_rate = g_aa.getSampleRate(s);
    if (actual_rate > 0) g_rate = actual_rate;
    int32_t burst = g_aa.getFramesPerBurst(s);
    int32_t cap = g_aa.getBufferCapacityInFrames(s);
    int32_t cur = g_aa.getBufferSizeInFrames(s);
    if (burst > 0 && cap > 0) {
        /* 3 bursts gives ~12 ms hardware jitter margin at 48 kHz with zero underruns */
        int32_t want_buf = burst * 3;
        if (want_buf > cap) want_buf = cap;
        if (cur <= 0 || want_buf > cur) g_aa.setBufferSizeInFrames(s, want_buf);
    }
    g_aa.stream = s;
    g_aa.active = 1;
    g_aa.cb_primed = 0;
    __atomic_store_n(&g_aa.reopen, 0, __ATOMIC_RELEASE);
    if (!__atomic_load_n(&g_aa.suspended, __ATOMIC_ACQUIRE)) {
        if (g_aa.requestStart(s) != AAUDIO_OK) {
            g_aa.close(s);
            g_aa.stream = NULL;
            g_aa.active = 0;
            return 0;
        }
    }
    LOG("xaudio2: direct AAudio callback opened %d Hz 2 ch f32 (burst=%d buf=%d cap=%d)",
        g_rate, burst, g_aa.getBufferSizeInFrames(s), cap);
    return 1;
}

void xaudio2_set_suspended(int suspended) {
    pthread_mutex_lock(&g_aa_lock);
    __atomic_store_n(&g_aa.suspended, suspended ? 1 : 0, __ATOMIC_RELEASE);
    if (g_aa.active && g_aa.stream) {
        if (suspended) {
            g_aa.requestPause(g_aa.stream);
        } else {
            if (g_aa.requestStart(g_aa.stream) != AAUDIO_OK)
                __atomic_store_n(&g_aa.reopen, 1, __ATOMIC_RELEASE);
        }
    }
    pthread_mutex_unlock(&g_aa_lock);
}
#else
void xaudio2_set_suspended(int suspended) { (void)suspended; }
void xaudio2_set_muted(int muted) { (void)muted; }
#endif

static void *engine_main(void *arg) {
    (void)arg;
    CPU *c = rt_new_cpu();
    rt_thread_init(c);
    { extern void rt_pin_audio_thread(void); rt_pin_audio_thread(); }
    int frames = g_rate * PASS_FRAMES_MS / 1000;
    float *out = malloc(sizeof(float) * 2 * (size_t)frames);
    uint64_t next = now_us();
    /* SDL fallback keeps ~80 ms; direct AAudio ring keeps ~50 ms (5 passes = 2400 frames). */
    const Uint32 hi_water = (Uint32)(8 * frames * 2 * sizeof(float));
    const uint32_t aa_hi_water = (uint32_t)(5 * frames);
    int primed_queue = 0;
    unsigned underruns = 0;
    for (;;) {
#ifdef __ANDROID__
        if (g_aa.active) {
            if (__atomic_load_n(&g_aa.reopen, __ATOMIC_ACQUIRE)) {
                pthread_mutex_lock(&g_aa_lock);
                if (g_aa.reopen) aa_open_stream_locked();
                pthread_mutex_unlock(&g_aa_lock);
            }
            if (__atomic_load_n(&g_aa.suspended, __ATOMIC_ACQUIRE) || !g_running) {
                usleep(PASS_FRAMES_MS * 1000);
                continue;
            }
            while (aa_ring_avail() > aa_hi_water) {
                if (__atomic_load_n(&g_aa.suspended, __ATOMIC_ACQUIRE) ||
                    __atomic_load_n(&g_aa.reopen, __ATOMIC_ACQUIRE)) break;
                usleep(2000);
            }
            if (__atomic_load_n(&g_aa.suspended, __ATOMIC_ACQUIRE)) continue;
            uint32_t cbu = __atomic_load_n(&g_aa.cb_underruns, __ATOMIC_RELAXED);
            if (cbu > underruns) {
                underruns = cbu;
                if (underruns <= 5 || underruns % 50 == 0)
                    LOG("xaudio2: AAudio callback underrun #%u (xruns=%d)",
                        underruns, g_aa.stream ? g_aa.getXRunCount(g_aa.stream) : -1);
            }
            engine_pass(c, frames, out);
            aa_ring_push(out, (uint32_t)frames);
            continue;
        }
#endif
        if (g_dev) {
            Uint32 qsz = SDL_GetQueuedAudioSize(g_dev);
            if (primed_queue && qsz == 0 && g_running) {
                if (++underruns <= 5 || underruns % 50 == 0)
                    LOG("xaudio2: queue underrun #%u", underruns);
            }
            while (qsz > hi_water) {
                primed_queue = 1;
                usleep(2000);
                qsz = SDL_GetQueuedAudioSize(g_dev);
            }
        } else {
            uint64_t t = now_us();
            if (t < next) usleep((useconds_t)(next - t));
            next += PASS_FRAMES_MS * 1000;
        }
        if (!g_running) { usleep(PASS_FRAMES_MS * 1000); continue; }
        engine_pass(c, frames, out);
        if (g_dev) SDL_QueueAudio(g_dev, out, (Uint32)(sizeof(float) * 2 * (size_t)frames));
    }
    return NULL;
}

static void engine_start_thread(void) {
    if (g_thread_started) return;
    g_thread_started = 1;
#ifdef __ANDROID__
    pthread_mutex_lock(&g_aa_lock);
    int aa_ok = aa_open_stream_locked();
    pthread_mutex_unlock(&g_aa_lock);
    if (!aa_ok)
#endif
    {
        if (!SDL_WasInit(SDL_INIT_AUDIO)) SDL_InitSubSystem(SDL_INIT_AUDIO);
        SDL_AudioSpec want = {0}, have;
        want.freq = g_rate;
        want.format = AUDIO_F32SYS;
        want.channels = 2;
        want.samples = 512;
        { extern void rt_pin_audio_thread(void); rt_pin_audio_thread(); }
        g_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
        rt_host_affinity_end();
        if (g_dev && have.freq > 0) g_rate = have.freq;
        if (!g_dev) LOG("xaudio2: SDL_OpenAudioDevice failed: %s (mixing silently)", SDL_GetError());
        else {
            const char *drv = SDL_GetCurrentAudioDriver();
            LOG("xaudio2: SDL audio opened driver=%s %d Hz %d ch fmt=%#x samples=%u",
                drv ? drv : "?", have.freq, have.channels, have.format, have.samples);
            SDL_PauseAudioDevice(g_dev, 0);
        }
    }
    pthread_t t;
    pthread_create(&t, NULL, engine_main, NULL);
    pthread_detach(t);
}

/* ---------------------------------------------------------------- voices */
static Voice *voice_alloc(int kind, int ch, int rate, uint32_t flags) {
    Voice *v = calloc(1, sizeof *v);
    v->kind = kind;
    v->in_ch = ch < 1 ? 2 : ch > MAX_CH ? MAX_CH : ch;
    v->rate = rate ? rate : g_rate;
    v->flags = flags;
    v->volume = 1.0f;
    v->ratio = 1.0f;
    for (int i = 0; i < MAX_CH; i++) v->chvol[i] = 1.0f;
#ifdef HAVE_FFMPEG_WMA
    pthread_mutex_init(&v->wma_lock, NULL);
#endif
    if (kind != V_SOURCE) v->acc = calloc((size_t)(v->in_ch * 48000 / 10 * 2), sizeof(float));
    return v;
}

static void voice_register(Voice *v) {
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < MAX_VOICES; i++)
        if (!g_voices[i]) {
            g_voices[i] = v;
            if (i + 1 > g_max_voice) g_max_voice = i + 1;
            break;
        }
    pthread_mutex_unlock(&g_lock);
}

static Voice *voice_new(int kind, int ch, int rate, uint32_t flags) {
    Voice *v = voice_alloc(kind, ch, rate, flags);
    voice_register(v);
    return v;
}

static void set_sends(Voice *v, uint32_t sl) {
    v->nsends = 0;
    memset(v->matrix_set, 0, sizeof v->matrix_set);
    memset(v->prev_m_valid, 0, sizeof v->prev_m_valid);
    if (!sl) return;
    uint32_t n = M32(sl), p = M32(sl + 4);
    for (uint32_t i = 0; i < n && i < MAX_SENDS; i++) {
        Voice *d = hcom_host(M32(p + 8 * i + 4));
        v->send[v->nsends++] = d;
    }
}

#define V ((Voice *)hcom_host(ARG(0)))
SHIM(xv_GetVoiceDetails) {
    Voice *v = V;
    M32(ARG(1)) = v->flags;
    M32(ARG(1) + 4) = (uint32_t)v->in_ch;
    M32(ARG(1) + 8) = (uint32_t)v->rate;
    RET(0, 2);
}
SHIM(xv_SetOutputVoices) {
    pthread_mutex_lock(&g_lock);
    set_sends(V, ARG(1));
    pthread_mutex_unlock(&g_lock);
    RET(0, 2);
}
SHIM(xv_SetEffectChain) { RET(0, 2); }
SHIM(xv_EnableEffect) { RET(0, 3); }
SHIM(xv_DisableEffect) { RET(0, 3); }
SHIM(xv_GetEffectState) { if (ARG(2)) M32(ARG(2)) = 1; RET(0, 3); }
SHIM(xv_SetEffectParameters) { RET(0, 5); }
SHIM(xv_GetEffectParameters) { if (ARG(2)) memset(MEM + ARG(2), 0, ARG(3)); RET(0, 4); }
SHIM(xv_SetFilterParameters) { RET(0, 3); }
SHIM(xv_GetFilterParameters) {
    /* LowPassFilter, frequency 1.0 (passes everything), 1/Q 1.0 */
    M32(ARG(1)) = 0;
    MF32(ARG(1) + 4) = 1.0f;
    MF32(ARG(1) + 8) = 1.0f;
    RET(0, 2);
}
SHIM(xv_SetOutputFilterParameters) { RET(0, 4); }
SHIM(xv_GetOutputFilterParameters) {
    M32(ARG(2)) = 0;
    MF32(ARG(2) + 4) = 1.0f;
    MF32(ARG(2) + 8) = 1.0f;
    RET(0, 3);
}
SHIM(xv_SetVolume) { V->volume = ARGF(1); RET(0, 3); }
SHIM(xv_GetVolume) { MF32(ARG(1)) = V->volume; RET(0, 2); }
SHIM(xv_SetChannelVolumes) {
    Voice *v = V;
    for (uint32_t i = 0; i < ARG(1) && i < MAX_CH; i++) v->chvol[i] = MF32(ARG(2) + 4 * i);
    RET(0, 4);
}
SHIM(xv_GetChannelVolumes) {
    Voice *v = V;
    for (uint32_t i = 0; i < ARG(1) && i < MAX_CH; i++) MF32(ARG(2) + 4 * i) = v->chvol[i];
    RET(0, 3);
}
SHIM(xv_SetOutputMatrix) {
    Voice *v = V, *d = hcom_host(ARG(1));
    uint32_t sc = ARG(2), dc = ARG(3), m = ARG(4);
    pthread_mutex_lock(&g_lock);
    int idx = -1;
    for (int i = 0; i < v->nsends; i++) if (v->send[i] == d) idx = i;
    if (idx < 0 && !v->nsends && v->kind != V_MASTER) {  /* default send to the master */
        v->send[0] = g_master;
        v->nsends = 1;
        idx = d == g_master || !d ? 0 : -1;
    }
    if (idx >= 0 && sc <= MAX_CH && dc <= MAX_CH) {
        memset(v->matrix[idx], 0, sizeof v->matrix[idx]);
        for (uint32_t k = 0; k < sc * dc; k++) v->matrix[idx][k] = MF32(m + 4 * k);
        v->matrix_set[idx] = 1;
    }
    pthread_mutex_unlock(&g_lock);
    RET(0, 6);
}
SHIM(xv_GetOutputMatrix) {
    Voice *v = V, *d = hcom_host(ARG(1));
    uint32_t sc = ARG(2), dc = ARG(3), m = ARG(4);
    float def[MAX_CH * MAX_CH];
    const float *src = def;
    int idx = -1;
    for (int i = 0; i < v->nsends; i++) if (v->send[i] == d) idx = i;
    if (idx >= 0 && v->matrix_set[idx]) src = v->matrix[idx];
    else default_matrix((int)sc, (int)dc, def);
    for (uint32_t k = 0; k < sc * dc && k < MAX_CH * MAX_CH; k++) MF32(m + 4 * k) = src[k];
    RET(0, 5);
}
SHIM(xv_DestroyVoice) {
    Voice *v = V;
    uint32_t g = ARG(0);
    pthread_mutex_lock(&g_lock);
    v->dead = 1;
    if (v == g_master) g_master = NULL;
    for (int i = 0; i < g_max_voice; i++) {
        Voice *o = g_voices[i];
        if (o) for (int k = 0; k < o->nsends; k++) if (o->send[k] == v) o->send[k] = NULL;
    }
    int free_now = !g_running;
    if (free_now) {
        for (int i = 0; i < g_max_voice; i++)
            if (g_voices[i] == v) { g_voices[i] = NULL; break; }
        while (g_max_voice > 0 && !g_voices[g_max_voice - 1]) g_max_voice--;
    }
    pthread_mutex_unlock(&g_lock);
    g_hcom_slots[M32(g + 8)] = NULL;
    M32(g) = 0xDEAD0002u;
    gfree(g);
    if (free_now) {
        for (int k = 0; k < v->qn; k++) {
            XBuf *b = &v->q[(v->qhead + k) % MAX_QUEUE];
            free(b->decoded);
            free(b->decoded_f32);
        }
#ifdef HAVE_FFMPEG_WMA
        wma_close(v);
        pthread_mutex_destroy(&v->wma_lock);
#endif
        free(v->acc);
        free(v);
    }
    RET(0, 1);
}
SHIM(xs_Start) {
    Voice *v = V;
    pthread_mutex_lock(&g_lock);
    v->running = 1;
    v->stopping = 0;
    pthread_mutex_unlock(&g_lock);
    RET(0, 3);
}
SHIM(xs_Stop) {
    Voice *v = V;
    pthread_mutex_lock(&g_lock);
    v->running = 0;
    if (v->active) v->stopping = 1;
    pthread_mutex_unlock(&g_lock);
    RET(0, 3);
}
SHIM(xs_SubmitSourceBuffer) {
    Voice *v = V;
    uint32_t b = ARG(1);
    XBuf tmp;
    memset(&tmp, 0, sizeof tmp);
    tmp.flags = M32(b);
    tmp.bytes = M32(b + 4);
    tmp.data = M32(b + 8);
    tmp.play_begin = M32(b + 12);
    tmp.play_len = M32(b + 16);
    tmp.loop_begin = M32(b + 20);
    tmp.loop_len = M32(b + 24);
    tmp.loop_count = M32(b + 28);
    tmp.ctx = M32(b + 32);

    /* Decode ADPCM/xWMA completely OUTSIDE global g_lock so mixer & main thread never stall. */
    if (v->fmt == FMT_ADPCM && v->block_align && v->spb) {
        uint32_t nb = tmp.bytes / (uint32_t)v->block_align;
        tmp.nframes = nb * (uint32_t)v->spb;
        tmp.decoded = malloc(sizeof(int16_t) * (size_t)tmp.nframes * (size_t)v->in_ch + 2);
        if (tmp.decoded) {
            for (uint32_t i = 0; i < nb; i++)
                adpcm_block(v, MEM + tmp.data + i * (uint32_t)v->block_align,
                            tmp.decoded + (size_t)i * (size_t)v->spb * (size_t)v->in_ch);
        } else tmp.nframes = 0;
#ifdef HAVE_FFMPEG_WMA
    } else if (v->fmt == FMT_WMA1 || v->fmt == FMT_WMA2 || v->fmt == FMT_WMAPRO) {
        wma_decode_buffer(v, &tmp);
#endif
    } else if (v->fmt == FMT_NONE) {
        tmp.nframes = 0;
    } else {
        tmp.nframes = v->bpf ? tmp.bytes / (uint32_t)v->bpf : 0;
    }
    tmp.pos = tmp.play_begin < tmp.nframes ? tmp.play_begin : tmp.nframes;
    tmp.end = tmp.play_len ? tmp.play_begin + tmp.play_len : tmp.nframes;
    if (tmp.end > tmp.nframes) tmp.end = tmp.nframes;
    if (!tmp.loop_len && tmp.loop_count) tmp.loop_len = tmp.end - tmp.loop_begin;
    tmp.loops_left = tmp.loop_count == 255 ? 255 : (int)tmp.loop_count;

    pthread_mutex_lock(&g_lock);
    if (v->qn >= MAX_QUEUE || v->dead) {
        pthread_mutex_unlock(&g_lock);
        free(tmp.decoded);
        free(tmp.decoded_f32);
        RET(0x88960001u, 3);
    }
    v->q[(v->qhead + v->qn) % MAX_QUEUE] = tmp;
    v->qn++;
    pthread_mutex_unlock(&g_lock);
    RET(0, 3);
}
SHIM(xs_FlushSourceBuffers) {
    Voice *v = V;
    void *to_free[MAX_QUEUE * 2];
    int nf = 0;
    pthread_mutex_lock(&g_lock);
    for (int k = v->running ? 1 : 0; k < v->qn; k++) {
        XBuf *b = &v->q[(v->qhead + k) % MAX_QUEUE];
        b->pos = b->end;
        b->loops_left = 0;
        b->flags &= ~0x40u;
    }
    if (!v->running) {
        v->primed = 0;
        v->frac = 0;
        if (v->qn && !g_running) {
            for (int k = 0; k < v->qn; k++) {
                XBuf *b = &v->q[(v->qhead + k) % MAX_QUEUE];
                if (b->decoded) { to_free[nf++] = b->decoded; b->decoded = NULL; }
                if (b->decoded_f32) { to_free[nf++] = b->decoded_f32; b->decoded_f32 = NULL; }
            }
            v->qn = 0;
        }
    }
    pthread_mutex_unlock(&g_lock);
    for (int i = 0; i < nf; i++) free(to_free[i]);
#ifdef HAVE_FFMPEG_WMA
    pthread_mutex_lock(&v->wma_lock);
    if (v->wma_ctx) avcodec_flush_buffers(v->wma_ctx);
    v->wma_rem_len = 0;
    pthread_mutex_unlock(&v->wma_lock);
#endif
    RET(0, 1);
}
SHIM(xs_Discontinuity) {
#ifdef HAVE_FFMPEG_WMA
    Voice *v = V;
    pthread_mutex_lock(&v->wma_lock);
    if (v->wma_ctx) avcodec_flush_buffers(v->wma_ctx);
    v->wma_rem_len = 0;
    pthread_mutex_unlock(&v->wma_lock);
#endif
    RET(0, 1);
}
SHIM(xs_ExitLoop) {
    Voice *v = V;
    pthread_mutex_lock(&g_lock);
    if (v->qn) v->q[v->qhead].loops_left = 0;
    pthread_mutex_unlock(&g_lock);
    RET(0, 2);
}
SHIM(xs_GetState) {
    Voice *v = V;
    uint32_t s = ARG(1);
    pthread_mutex_lock(&g_lock);
    M32(s) = v->qn ? v->q[v->qhead].ctx : 0;
    M32(s + 4) = (uint32_t)v->qn;
    M32(s + 8) = (uint32_t)v->played;
    M32(s + 12) = (uint32_t)(v->played >> 32);
    pthread_mutex_unlock(&g_lock);
    RET(0, 2);
}
SHIM(xs_SetFrequencyRatio) {
    float r = ARGF(1);
    Voice *v = V;
    if (r < 1.0f / 1024) r = 1.0f / 1024;
    if (v->max_ratio > 0 && r > v->max_ratio) r = v->max_ratio;
    v->ratio = r;
    RET(0, 3);
}
SHIM(xs_GetFrequencyRatio) { MF32(ARG(1)) = V->ratio; RET(0, 2); }
SHIM(xs_SetSourceSampleRate) { V->rate = (int)ARG(1); RET(0, 2); }
#undef V

#define VOICE_FNS \
    shim_xv_GetVoiceDetails, shim_xv_SetOutputVoices, shim_xv_SetEffectChain, shim_xv_EnableEffect, \
    shim_xv_DisableEffect, shim_xv_GetEffectState, shim_xv_SetEffectParameters, shim_xv_GetEffectParameters, \
    shim_xv_SetFilterParameters, shim_xv_GetFilterParameters, shim_xv_SetOutputFilterParameters, \
    shim_xv_GetOutputFilterParameters, shim_xv_SetVolume, shim_xv_GetVolume, \
    shim_xv_SetChannelVolumes, shim_xv_GetChannelVolumes, shim_xv_SetOutputMatrix, shim_xv_GetOutputMatrix, \
    shim_xv_DestroyVoice
static const ShimFn k_src_fns[] = {
    VOICE_FNS, shim_xs_Start, shim_xs_Stop, shim_xs_SubmitSourceBuffer, shim_xs_FlushSourceBuffers,
    shim_xs_Discontinuity, shim_xs_ExitLoop, shim_xs_GetState, shim_xs_SetFrequencyRatio,
    shim_xs_GetFrequencyRatio, shim_xs_SetSourceSampleRate,
};
static const ShimFn k_sub_fns[] = {VOICE_FNS};

/* ---------------------------------------------------------------- IXAudio2 */
SHIM(xa_QueryInterface) {
    hcom_addref(ARG(0));
    M32(ARG(2)) = ARG(0);
    RET(0, 3);
}
SHIM(xa_AddRef) { RET(hcom_addref(ARG(0)), 1); }
SHIM(xa_Release) {
    uint32_t left;
    if (hcom_release(ARG(0), &left)) g_running = 0;
    RET(left, 1);
}
SHIM(xa_GetDeviceCount) { M32(ARG(1)) = 1; RET(0, 2); }
SHIM(xa_GetDeviceDetails) {
    uint32_t d = ARG(2);
    memset(MEM + d, 0, 1068);
    const char *id = "SDL", *name = "Speakers";
    for (int i = 0; id[i]; i++) M16(d + 2 * i) = (uint8_t)id[i];
    for (int i = 0; name[i]; i++) M16(d + 512 + 2 * i) = (uint8_t)name[i];
    M32(d + 1024) = 0xF;  /* GlobalDefaultDevice */
    uint32_t f = d + 1028;
    M16(f) = 0xFFFE;
    M16(f + 2) = 2;
    M32(f + 4) = (uint32_t)g_rate;
    M32(f + 8) = (uint32_t)g_rate * 8;
    M16(f + 12) = 8;
    M16(f + 14) = 32;
    M16(f + 16) = 22;
    M16(f + 18) = 32;
    M32(f + 20) = 3;  /* SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT */
    static const uint8_t k_float_guid[16] = {3, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71};
    memcpy(MEM + f + 24, k_float_guid, 16);
    RET(0, 3);
}
SHIM(xa_Initialize) { RET(0, 3); }
SHIM(xa_RegisterForCallbacks) {
    if (g_nengine_cb < 16) g_engine_cb[g_nengine_cb++] = ARG(1);
    RET(0, 2);
}
SHIM(xa_UnregisterForCallbacks) {
    for (int i = 0; i < g_nengine_cb; i++)
        if (g_engine_cb[i] == ARG(1)) { g_engine_cb[i] = g_engine_cb[--g_nengine_cb]; break; }
    RET(0, 2);
}
/* CreateSourceVoice(this, ppVoice, pFormat, Flags, MaxFrequencyRatio, pCallback, pSendList, pEffectChain) */
SHIM(xa_CreateSourceVoice) {
    uint32_t wf = ARG(2);
    /* Initialize FFmpeg decoder BEFORE registering voice / locking g_lock */
    Voice *v = voice_alloc(V_SOURCE, M16(wf + 2), (int)M32(wf + 4), ARG(3));
    set_format(v, wf);
    v->max_ratio = ARGF(4);
    v->callback = ARG(5);
    pthread_mutex_lock(&g_lock);
    set_sends(v, ARG(6));
    pthread_mutex_unlock(&g_lock);
    voice_register(v);
    v->guest = hcom_new(&k_src, v);
    M32(ARG(1)) = v->guest;
    TRACE("xaudio2: source voice %d ch %d Hz fmt %d cb %08x", v->in_ch, v->rate, v->fmt, v->callback);
    RET(0, 8);
}
/* CreateSubmixVoice(this, ppVoice, InputChannels, InputSampleRate, Flags, ProcessingStage, pSendList, pEffectChain) */
SHIM(xa_CreateSubmixVoice) {
    Voice *v = voice_new(V_SUBMIX, (int)ARG(2), (int)ARG(3), ARG(4));
    pthread_mutex_lock(&g_lock);
    v->stage = (int)(ARG(5) < 64 ? ARG(5) : 63);
    set_sends(v, ARG(6));
    pthread_mutex_unlock(&g_lock);
    v->guest = hcom_new(&k_sub, v);
    M32(ARG(1)) = v->guest;
    RET(0, 8);
}
/* CreateMasteringVoice(this, ppVoice, InputChannels, InputSampleRate, Flags, DeviceIndex, pEffectChain) */
SHIM(xa_CreateMasteringVoice) {
    int ch = ARG(2) ? (int)ARG(2) : 2;
    if (ARG(3)) g_rate = (int)ARG(3);
    Voice *v = voice_new(V_MASTER, ch, g_rate, ARG(4));
    g_master = v;
    v->guest = hcom_new(&k_mst, v);
    M32(ARG(1)) = v->guest;
    LOG("xaudio2: mastering voice %d ch at %d Hz", v->in_ch, g_rate);
    engine_start_thread();  /* real XAudio2 processes from creation; StartEngine is optional */
    RET(0, 7);
}
SHIM(xa_StartEngine) { g_running = 1; engine_start_thread(); RET(0, 1); }
SHIM(xa_StopEngine) { g_running = 0; RET(0, 1); }
SHIM(xa_CommitChanges) { RET(0, 2); }
SHIM(xa_GetPerformanceData) { memset(MEM + ARG(1), 0, 64); RET(0, 2); }
SHIM(xa_SetDebugConfiguration) { RET(0, 3); }

static const ShimFn k_xa_fns[] = {
    shim_xa_QueryInterface, shim_xa_AddRef, shim_xa_Release, shim_xa_GetDeviceCount, shim_xa_GetDeviceDetails,
    shim_xa_Initialize, shim_xa_RegisterForCallbacks, shim_xa_UnregisterForCallbacks, shim_xa_CreateSourceVoice,
    shim_xa_CreateSubmixVoice, shim_xa_CreateMasteringVoice, shim_xa_StartEngine, shim_xa_StopEngine,
    shim_xa_CommitChanges, shim_xa_GetPerformanceData, shim_xa_SetDebugConfiguration,
};

/* XAPOFX effects: plain IUnknown objects that the voices never run. */
SHIM(fx_QueryInterface) { hcom_addref(ARG(0)); M32(ARG(2)) = ARG(0); RET(0, 3); }
SHIM(fx_AddRef) { RET(hcom_addref(ARG(0)), 1); }
SHIM(fx_Release) { uint32_t left; hcom_release(ARG(0), &left); RET(left, 1); }
SHIM(fx_Stub) { RET(0, 1); }
static const ShimFn k_fx_fns[] = {shim_fx_QueryInterface, shim_fx_AddRef, shim_fx_Release,
                                  shim_fx_Stub, shim_fx_Stub, shim_fx_Stub, shim_fx_Stub, shim_fx_Stub};

static void classes_init(void) {
    static int done;
    if (done) return;
    done = 1;
    hcom_class_init(&k_xa, "IXAudio2", k_xa_fns, sizeof k_xa_fns / sizeof k_xa_fns[0]);
    hcom_class_init(&k_src, "IXAudio2SourceVoice", k_src_fns, sizeof k_src_fns / sizeof k_src_fns[0]);
    hcom_class_init(&k_sub, "IXAudio2SubmixVoice", k_sub_fns, sizeof k_sub_fns / sizeof k_sub_fns[0]);
    hcom_class_init(&k_mst, "IXAudio2MasteringVoice", k_sub_fns, sizeof k_sub_fns / sizeof k_sub_fns[0]);
    hcom_class_init(&k_fx, "XAPOFX", k_fx_fns, sizeof k_fx_fns / sizeof k_fx_fns[0]);
}

/* Called by CoCreateInstance: 1 and *out set when clsid is XAudio2's. */
int xaudio2_create(uint32_t clsid, uint32_t *out) {
    if (!guid_eq(clsid, CLSID_XAudio2) && !guid_eq(clsid, CLSID_XAudio2_Debug) &&
        !guid_eq(clsid, CLSID_XAudio2_26) && !guid_eq(clsid, CLSID_XAudio2_26_Debug)) return 0;
    classes_init();
    *out = hcom_new(&k_xa, NULL);
    g_running = 1;
    LOG("xaudio2: created IXAudio2 %08x", *out);
    return 1;
}

/* XAPOFX1_5!CreateFX(REFCLSID, IUnknown **, const void *init, UINT32 size), cdecl */
SHIM(CreateFX) {
    classes_init();
    M32(ARG(1)) = hcom_new(&k_fx, NULL);
    RETC(0);
}

static const ShimDef defs[] = {
    {"XAPOFX1_5.dll", "CreateFX", shim_CreateFX},
    {NULL, NULL, NULL}
};

void xaudio2_init(void) {
#ifdef HAVE_FFMPEG_WMA
    av_log_set_level(AV_LOG_ERROR);
#endif
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&g_lock, &a);
    rt_register_shims(defs);
}
