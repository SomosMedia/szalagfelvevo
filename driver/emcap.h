/*
 * emcap - user-space driver for the Elgato Video Capture (USB 0fd9:0033)
 * Empia EM2860 bridge + Philips SAA7113 video decoder + EMP202 AC97 audio.
 *
 * Register sequences are ported from the Linux kernel em28xx / saa7115
 * drivers (GPL-2.0). This file is part of an internal tool.
 */
#ifndef EMCAP_H
#define EMCAP_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EMCAP_WIDTH   720
#define EMCAP_HEIGHT  576
#define EMCAP_STRIDE  (EMCAP_WIDTH * 2)          /* YUYV 4:2:2, 8 bit */
#define EMCAP_FRAME_BYTES (EMCAP_STRIDE * EMCAP_HEIGHT)
#define EMCAP_AUDIO_RATE 48000                    /* s16le stereo */

typedef struct emcap emcap_t;

typedef void (*emcap_log_cb)(void *ctx, const char *msg);
/* Called on the USB thread with a complete interlaced frame (top field on even lines). */
typedef void (*emcap_frame_cb)(void *ctx, const uint8_t *yuyv, uint64_t frame_no);
/* Called on the USB thread with interleaved s16le stereo samples. */
typedef void (*emcap_audio_cb)(void *ctx, const int16_t *pcm, int frames);

typedef struct {
    uint64_t frames;          /* complete frames assembled */
    uint64_t fields;          /* field headers seen */
    uint64_t short_fields;    /* fields that ended with fewer bytes than expected */
    uint64_t iso_errors;      /* isochronous packet errors */
    uint64_t audio_frames;    /* stereo sample frames received */
    uint64_t rec_video_frames;/* frames written to the recording pipe */
    uint64_t rec_dup_frames;  /* frames duplicated for A/V sync */
    uint64_t rec_drop_frames; /* frames dropped for A/V sync or overflow */
    uint64_t rec_audio_frames;/* audio frames written to the recording pipe */
    int      rec_queue_peak;  /* max video frames waiting in the queue */
    int      video_alt;       /* USB alt setting used */
    int      video_pkt;       /* bytes per isoc microframe on 0x82 */
    int      audio_pkt;       /* bytes per isoc microframe on 0x83, 0 = none */
    int      active_xfers;    /* isochronous transfers in flight (0 while streaming = stream died) */
    int      dead;            /* 1 = device gone / control pipe dead: close and reopen */
} emcap_stats_t;

/* Open the first Elgato Video Capture found. Returns NULL with err filled on failure. */
emcap_t *emcap_open(emcap_log_cb log, void *log_ctx, char *err, size_t errlen);

/* Print USB descriptors through the log callback. */
void emcap_dump_descriptors(emcap_t *c);

/* Full chip init. input: 0 = composite (RCA), 1 = S-Video. pal: 1 = PAL, 2 = SECAM (both 50 Hz), 0 = NTSC */
int emcap_init(emcap_t *c, int input, int pal);

/* Switch input while running or idle. */
int emcap_set_input(emcap_t *c, int input);

/* Switch colour system while running or idle: 1 = PAL, 2 = SECAM. */
int emcap_set_norm(emcap_t *c, int pal);

/* Picture controls on the SAA7113 (defaults: 128, 71, 64, 0). */
int emcap_set_picture(emcap_t *c, int brightness, int contrast, int saturation, int hue);

/* Decoder status. Returns 1 when horizontal + colour lock is present, 0 if not, <0 on error.
 * raw1f receives SAA7113 status register 0x1F if not NULL. */
int emcap_signal_locked(emcap_t *c, int *raw1f);

/* Start streaming. Callbacks may be NULL. */
int emcap_start(emcap_t *c, emcap_frame_cb on_frame, emcap_audio_cb on_audio, void *ctx);
void emcap_stop(emcap_t *c);

/* Recording: frames and audio are queued and written by background threads to the given
 * file descriptors (e.g. FIFOs read by ffmpeg). Video is kept in step with the audio clock
 * by duplicating / dropping whole frames. Pass audio_fd = -1 to record video only. */
int emcap_record_start(emcap_t *c, int video_fd, int audio_fd);
/* Pass audio_fd = -2 to queue audio now and attach its fd later (e.g. a FIFO whose
 * reader opens it only after reading some video). */
int emcap_record_attach_audio(emcap_t *c, int audio_fd);
/* 1 if the current alt setting carries the vendor audio endpoint. */
int emcap_has_audio(emcap_t *c);
/* Stops writing, flushes queues and closes both fds. */
void emcap_record_stop(emcap_t *c);

/* Writes a combing-free preview copy of a frame (YUYV) into dst with the given row stride. */
void emcap_preview_blend(const uint8_t *src, uint8_t *dst, size_t dst_stride);

void emcap_get_stats(emcap_t *c, emcap_stats_t *out);
/* 0 if the device is gone or the stream has no transfers left in flight: close + reopen. */
int emcap_alive(emcap_t *c);

/* Diagnostics (V2 only): write all bridge/decoder/AFE registers to a text file;
 * attach to an already-initialised device without running the init sequence. */
int emcap_dump_regs(emcap_t *c, const char *path);
int emcap_attach_noinit(emcap_t *c, int pal);
void emcap_close(emcap_t *c);

#ifdef __cplusplus
}
#endif
#endif
