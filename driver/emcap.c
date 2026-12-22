/*
 * emcap - user-space driver for the Elgato Video Capture, via libusb.
 *  V1 (USB 0fd9:0033): EM2860 bridge + SAA7113 decoder + EMP202 AC97 codec.
 *  V2 (USB 0fd9:0037): Conexant CX23102 bridge with built-in cx25840 decoder,
 *      driven by the ported Linux cx231xx/cx25840 code in cx/ (see cx/src/cxk.c).
 *
 * Sequences ported from Linux drivers/media/usb/em28xx, cx231xx and
 * drivers/media/i2c/saa7115.c, cx25840 (GPL-2.0).
 */
#include "emcap.h"
#include "cx/src/cxk.h"

#include <libusb.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <time.h>

#define VID 0x0fd9
#define PID 0x0033
#define PID_V2 0x0037

#define EP_VIDEO 0x82
#define EP_AUDIO 0x83

#define NUM_VIDEO_XFERS 8
#define NUM_AUDIO_XFERS 4
#define ISO_PACKETS     64

#define FIELD_LINES (EMCAP_HEIGHT / 2)
#define FIELD_BYTES (FIELD_LINES * EMCAP_STRIDE)

#define REC_VQ 100            /* video frames buffered for the writer (~83 MB) */
#define REC_AQ (EMCAP_AUDIO_RATE * 4 * 8)  /* 8 s of audio */

/* ---- em28xx registers ---- */
#define R00_CHIPCFG   0x00
#define R05_I2C_STAT  0x05
#define R06_I2C_CLK   0x06
#define R0A_CHIPID    0x0a
#define R0C_USBSUSP   0x0c
#define R0E_AUDIOSRC  0x0e
#define R0F_XCLK      0x0f
#define R10_VINMODE   0x10
#define R11_VINCTRL   0x11
#define R12_VINENABLE 0x12
#define R14_GAMMA     0x14
#define R1B_OFLOW     0x1b
#define R1C_HSTART    0x1c
#define R1D_VSTART    0x1d
#define R1E_CWIDTH    0x1e
#define R1F_CHEIGHT   0x1f
#define R20_YGAIN     0x20
#define R26_COMPR     0x26
#define R27_OUTFMT    0x27
#define R28_XMIN      0x28
#define R30_HSCALELOW 0x30
#define R32_VSCALELOW 0x32
#define R40_AC97LSB   0x40
#define R42_AC97ADDR  0x42
#define R43_AC97BUSY  0x43

/* AC97 */
#define AC97_RESET        0x00
#define AC97_MASTER       0x02
#define AC97_HEADPHONE    0x04
#define AC97_MASTER_MONO  0x06
#define AC97_PHONE        0x0c
#define AC97_MIC          0x0e
#define AC97_LINE         0x10
#define AC97_CD           0x12
#define AC97_VIDEO        0x14
#define AC97_AUX          0x16
#define AC97_PCM          0x18
#define AC97_REC_SEL      0x1a
#define AC97_REC_GAIN     0x1c
#define AC97_POWERDOWN    0x26
#define AC97_EXT_STATUS   0x2a
#define AC97_PCM_ADC_RATE 0x32
#define AC97_CENTER_LFE   0x36
#define AC97_SURROUND     0x38
#define AC97_VENDOR_ID1   0x7c
#define AC97_VENDOR_ID2   0x7e

/* SAA7113 tables, generated from saa7115.c filtered with saa711x_has_reg(SAA7113) */
static const uint8_t saa7113_init[] = {
  0x01,0x08, 0x02,0xc2, 0x03,0x30, 0x04,0x00, 0x05,0x00, 0x06,0x89,
  0x07,0x0d, 0x08,0x88, 0x09,0x01, 0x0a,0x80, 0x0b,0x47, 0x0c,0x40,
  0x0d,0x00, 0x0e,0x01, 0x0f,0x2a, 0x10,0x08, 0x11,0x0c, 0x12,0x07,
  0x13,0x00, 0x15,0x00, 0x16,0x00, 0x17,0x00,
  0x00,0x00
};
static const uint8_t saa7113_misc[] = {
  0x40,0x20, 0x41,0xff, 0x42,0xff, 0x43,0xff, 0x44,0xff, 0x45,0xff,
  0x46,0xff, 0x47,0xff, 0x48,0xff, 0x49,0xff, 0x4a,0xff, 0x4b,0xff,
  0x4c,0xff, 0x4d,0xff, 0x4e,0xff, 0x4f,0xff, 0x50,0xff, 0x51,0xff,
  0x52,0xff, 0x53,0xff, 0x54,0xff, 0x55,0xff, 0x56,0xff, 0x57,0xff,
  0x58,0x40, 0x59,0x47, 0x5b,0x83, 0x5e,0x35, 0x02,0xc4,
  0x00,0x00
};
static const uint8_t saa7113_60hz[] = {
  0x15,0x03, 0x16,0x11, 0x17,0x9c, 0x08,0x68, 0x0e,0x07, 0x5a,0x06,
  0x00,0x00
};
static const uint8_t saa7113_50hz[] = {
  0x15,0x37, 0x16,0x16, 0x17,0x99, 0x08,0x28, 0x0e,0x07, 0x5a,0x03,
  0x00,0x00
};

struct emcap {
    libusb_context *ctx;
    libusb_device_handle *h;
    emcap_log_cb log;
    void *log_ctx;

    int chip_id;
    int chipcfg;
    int ac97;           /* 1 if an AC97 codec answered */
    uint8_t saa;        /* 8-bit i2c address of the decoder */
    int saa_is_gm;      /* GM7113C clone */
    int input;
    int pal;
    int claimed;

    /* endpoints per alt setting */
    int num_alt;
    int vpkt_alt[32];
    int apkt_alt[32];
    int alt, vpkt, apkt;

    /* streaming */
    pthread_t ev_thread;
    volatile int running;
    volatile int ev_run;
    struct libusb_transfer *vx[NUM_VIDEO_XFERS];
    struct libusb_transfer *ax[NUM_AUDIO_XFERS];
    volatile int active_xfers;
    volatile int dead;          /* device gone or control pipe unresponsive: fail fast */
    volatile int ctl_timeouts;  /* consecutive control-transfer timeouts */

    emcap_frame_cb on_frame;
    emcap_audio_cb on_audio;
    void *cb_ctx;

    /* frame assembly */
    uint8_t *frame;
    int in_field;       /* 1 while copying a field */
    int top;            /* current field parity */
    int last_field_id;
    int pos;            /* bytes copied into current field */
    int got_top, got_bottom;
    uint64_t frame_no;

    /* recording */
    pthread_mutex_t rmu;
    pthread_cond_t rcv;
    volatile int recording;
    int vfd, afd;
    int want_audio;     /* audio is queued even before the audio fd is attached */
    int aw_started;
    uint8_t *vq;        /* REC_VQ * frame */
    int vq_head, vq_count;
    uint8_t *aq;        /* audio byte ring */
    size_t aq_head, aq_count;
    uint64_t rec_audio_in;  /* audio frames queued since record start */
    uint64_t rec_video_in;  /* video frames queued since record start */
    pthread_t vw_thread, aw_thread;
    int writers_quit;

    pthread_mutex_t smu;
    emcap_stats_t st;

    /* V2 (CX23102) */
    int v2;
    cxk_t *cx;
    cxk_ifaces_t ifs;
    int nif;
    unsigned claimed_mask;
    int v2_vep, v2_aep;
    int v2_aalt[32], v2_naalt;
    /* BT.656 SAV/EAV parser */
    uint8_t v2_carry[4];
    int v2_ncarry;
    int v2_field;        /* field of the current active line: 1 = top, 2 = bottom, 0 = none */
    int v2_inline;       /* copying an active line */
    int v2_col;          /* bytes copied in the current line */
    int v2_lines[3];     /* lines completed per field */
    int v2_emitted;
};
/* V2 backend (defined further below) */
static int v2_open(emcap_t *c, char *err, size_t errlen);
static int v2_init(emcap_t *c, int input, int pal);
static int v2_set_picture(emcap_t *c, int b, int ct, int s, int h);
static int v2_signal(emcap_t *c, unsigned *st);
static int v2_start(emcap_t *c);
static void v2_stop(emcap_t *c);
static void v2_set_log_target(emcap_t *c);


/* ------------------------------------------------------------------ */
static void logf_(emcap_t *c, const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (c && c->log) c->log(c->log_ctx, buf);
    else fprintf(stderr, "%s\n", buf);
}

static void msleep_(int ms) { usleep((useconds_t)ms * 1000); }

/* All control transfers go through here. Once the device is gone (unplugged, or
 * the USB stream died across a system sleep) every call fails at once instead of
 * waiting 1 s per transfer, so the app's control queue cannot pile up. */
static int ctl_xfer(emcap_t *c, libusb_device_handle *h, uint8_t rt, uint8_t req, uint16_t val,
                    uint16_t idx, unsigned char *data, uint16_t len, unsigned timeout)
{
    if (c && c->dead) return LIBUSB_ERROR_NO_DEVICE;
    int r = libusb_control_transfer(h, rt, req, val, idx, data, len, timeout);
    if (c) {
        if (r == LIBUSB_ERROR_NO_DEVICE) {
            if (!c->dead) logf_(c, "USB: device gone (control transfer)");
            c->dead = 1;
        } else if (r == LIBUSB_ERROR_TIMEOUT) {
            if (++c->ctl_timeouts >= 4) {
                if (!c->dead) logf_(c, "USB: control pipe not responding (%d timeouts) - marking device dead", c->ctl_timeouts);
                c->dead = 1;
            }
        } else if (r >= 0) c->ctl_timeouts = 0;
    }
    return r;
}

/* ---- em28xx register access ---- */
static int rd_req(emcap_t *c, uint8_t req, uint16_t reg, uint8_t *buf, int len)
{
    int r = ctl_xfer(c, c->h, 0xC0, req, 0, reg, buf, (uint16_t)len, 1000);
    return r;
}
static int wr_req(emcap_t *c, uint8_t req, uint16_t reg, const uint8_t *buf, int len)
{
    uint8_t tmp[64];
    if (len < 1 || len > 64) return -1;
    memcpy(tmp, buf, len);
    int r = ctl_xfer(c, c->h, 0x40, req, 0, reg, tmp, (uint16_t)len, 1000);
    if (c->dead) return r;
    msleep_(5); /* em2860 needs wait_after_write = 5 ms */
    return r;
}
static int rd(emcap_t *c, uint16_t reg)
{
    uint8_t v;
    int r = rd_req(c, 0, reg, &v, 1);
    return r < 0 ? r : v;
}
static int wr(emcap_t *c, uint16_t reg, uint8_t v) { return wr_req(c, 0, reg, &v, 1); }
static int wrn(emcap_t *c, uint16_t reg, const uint8_t *b, int n) { return wr_req(c, 0, reg, b, n); }
static int wr_bits(emcap_t *c, uint16_t reg, uint8_t v, uint8_t mask)
{
    int old = rd(c, reg);
    if (old < 0) return old;
    return wr(c, reg, (uint8_t)((old & ~mask) | (v & mask)));
}

/* ---- i2c through the bridge ---- */
static int i2c_wait(emcap_t *c)
{
    for (int i = 0; i < 40; i++) {
        int r = rd(c, R05_I2C_STAT);
        if (r == 0) return 0;
        if (r == 0x10) return -2;   /* NACK */
        if (r < 0) return r;
        msleep_(5);
    }
    return -3;
}
static int i2c_write(emcap_t *c, uint8_t addr, const uint8_t *buf, int len, int stop)
{
    int r = wr_req(c, stop ? 2 : 3, addr, buf, len);
    if (r != len) return r < 0 ? r : -1;
    return i2c_wait(c);
}
static int i2c_read(emcap_t *c, uint8_t addr, uint8_t *buf, int len)
{
    int r = rd_req(c, 2, addr, buf, len);
    if (r < 0) return r;
    int s = rd(c, R05_I2C_STAT);
    if (s != 0) return s == 0x10 ? -2 : -3;
    return r;
}
static int saa_w(emcap_t *c, uint8_t reg, uint8_t val)
{
    uint8_t b[2] = { reg, val };
    return i2c_write(c, c->saa, b, 2, 1);
}
static int saa_r(emcap_t *c, uint8_t reg)
{
    uint8_t v = 0;
    int r = i2c_write(c, c->saa, &reg, 1, 0);
    if (r < 0) return r;
    r = i2c_read(c, c->saa, &v, 1);
    if (r < 0) return r;
    return v;
}
static int saa_table(emcap_t *c, const uint8_t *t)
{
    int errs = 0;
    while (t[0]) {
        if (saa_w(c, t[0], t[1]) < 0) errs++;
        t += 2;
    }
    return errs ? -errs : 0;
}

/* ---- AC97 ---- */
static int ac97_ready(emcap_t *c)
{
    for (int i = 0; i < 10; i++) {
        int r = rd(c, R43_AC97BUSY);
        if (r < 0) return r;
        if (!(r & 1)) return 0;
        msleep_(5);
    }
    return -1;
}
static int ac97_w(emcap_t *c, uint8_t reg, uint16_t val)
{
    if (ac97_ready(c) < 0) return -1;
    uint8_t v[2] = { (uint8_t)(val & 0xff), (uint8_t)(val >> 8) };
    if (wrn(c, R40_AC97LSB, v, 2) < 0) return -1;
    uint8_t a = reg & 0x7f;
    return wrn(c, R42_AC97ADDR, &a, 1);
}
static int ac97_r(emcap_t *c, uint8_t reg)
{
    if (ac97_ready(c) < 0) return -1;
    uint8_t a = (reg & 0x7f) | 0x80;
    if (wrn(c, R42_AC97ADDR, &a, 1) < 0) return -1;
    uint8_t v[2];
    int r = rd_req(c, 0, R40_AC97LSB, v, 2);
    if (r != 2) return -1;
    return v[0] | (v[1] << 8);
}

/* ------------------------------------------------------------------ */
static int pkt_size(const struct libusb_endpoint_descriptor *e)
{
    int s = e->wMaxPacketSize & 0x7ff;
    int mult = 1 + ((e->wMaxPacketSize >> 11) & 3);
    return s * mult;
}

static void scan_endpoints(emcap_t *c)
{
    struct libusb_config_descriptor *cfg = NULL;
    libusb_device *d = libusb_get_device(c->h);
    if (libusb_get_active_config_descriptor(d, &cfg) != 0 || !cfg) return;
    if (cfg->bNumInterfaces < 1) { libusb_free_config_descriptor(cfg); return; }
    const struct libusb_interface *itf = &cfg->interface[0];
    c->num_alt = itf->num_altsetting > 32 ? 32 : itf->num_altsetting;
    for (int a = 0; a < c->num_alt; a++) {
        const struct libusb_interface_descriptor *id = &itf->altsetting[a];
        c->vpkt_alt[a] = c->apkt_alt[a] = 0;
        for (int e = 0; e < id->bNumEndpoints; e++) {
            const struct libusb_endpoint_descriptor *ep = &id->endpoint[e];
            if ((ep->bmAttributes & 3) != LIBUSB_TRANSFER_TYPE_ISOCHRONOUS) continue;
            if (ep->bEndpointAddress == EP_VIDEO) c->vpkt_alt[a] = pkt_size(ep);
            if (ep->bEndpointAddress == EP_AUDIO) c->apkt_alt[a] = pkt_size(ep);
        }
    }
    libusb_free_config_descriptor(cfg);
}

void emcap_dump_descriptors(emcap_t *c)
{
    libusb_device *d = libusb_get_device(c->h);
    struct libusb_device_descriptor dd;
    libusb_get_device_descriptor(d, &dd);
    int speed = libusb_get_device_speed(d);
    logf_(c, "USB %04x:%04x speed=%d (3=high/480M) configs=%d", dd.idVendor, dd.idProduct, speed, dd.bNumConfigurations);
    struct libusb_config_descriptor *cfg = NULL;
    if (libusb_get_active_config_descriptor(d, &cfg) != 0 || !cfg) { logf_(c, "no config descriptor"); return; }
    for (int i = 0; i < cfg->bNumInterfaces; i++) {
        const struct libusb_interface *itf = &cfg->interface[i];
        for (int a = 0; a < itf->num_altsetting; a++) {
            const struct libusb_interface_descriptor *id = &itf->altsetting[a];
            char line[400]; int n = 0;
            n += snprintf(line + n, sizeof line - n, "  if%d alt%d class=%d sub=%d eps:", id->bInterfaceNumber, id->bAlternateSetting, id->bInterfaceClass, id->bInterfaceSubClass);
            for (int e = 0; e < id->bNumEndpoints && n < (int)sizeof line - 40; e++) {
                const struct libusb_endpoint_descriptor *ep = &id->endpoint[e];
                static const char *tt[] = { "ctl", "iso", "bulk", "int" };
                n += snprintf(line + n, sizeof line - n, " %02x/%s/%d/i%d", ep->bEndpointAddress, tt[ep->bmAttributes & 3], pkt_size(ep), ep->bInterval);
            }
            logf_(c, "%s", line);
        }
    }
    libusb_free_config_descriptor(cfg);
}

emcap_t *emcap_open(emcap_log_cb log, void *log_ctx, char *err, size_t errlen)
{
    emcap_t *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->log = log; c->log_ctx = log_ctx;
    c->vfd = c->afd = -1;
    pthread_mutex_init(&c->rmu, NULL);
    pthread_cond_init(&c->rcv, NULL);
    pthread_mutex_init(&c->smu, NULL);

    int r = libusb_init(&c->ctx);
    if (r) { snprintf(err, errlen, "libusb_init: %s", libusb_strerror(r)); free(c); return NULL; }
    c->h = libusb_open_device_with_vid_pid(c->ctx, VID, PID);
    if (!c->h) {
        c->h = libusb_open_device_with_vid_pid(c->ctx, VID, PID_V2);
        if (c->h) {
            if (v2_open(c, err, errlen) == 0) return c;
            libusb_close(c->h); libusb_exit(c->ctx); free(c); return NULL;
        }
    }
    if (!c->h) {
        /* distinguish "not plugged in" from "no permission / busy" */
        libusb_device **list; ssize_t n = libusb_get_device_list(c->ctx, &list); int found = 0;
        for (ssize_t i = 0; i < n; i++) { struct libusb_device_descriptor dd; libusb_get_device_descriptor(list[i], &dd); if (dd.idVendor == VID && (dd.idProduct == PID || dd.idProduct == PID_V2)) found = 1; }
        if (n >= 0) libusb_free_device_list(list, 1);
        snprintf(err, errlen, found ? "Az Elgato eszköz megvan, de nem nyitható meg (fut az Elgato program?)" : "Nem található Elgato Video Capture eszköz az USB-n");
        libusb_exit(c->ctx); free(c); return NULL;
    }
    libusb_set_auto_detach_kernel_driver(c->h, 1);
    r = libusb_claim_interface(c->h, 0);
    if (r) {
        snprintf(err, errlen, "Az eszközt más program használja (%s). Zárd be az Elgato Video Capture programot.", libusb_strerror(r));
        libusb_close(c->h); libusb_exit(c->ctx); free(c); return NULL;
    }
    c->claimed = 1;
    scan_endpoints(c);
    c->frame = calloc(1, EMCAP_FRAME_BYTES);
    return c;
}

static int detect_saa(emcap_t *c)
{
    static const uint8_t addrs[] = { 0x4a, 0x48 };
    for (int k = 0; k < 2; k++) {
        c->saa = addrs[k];
        char name[17]; uint8_t ver[16]; int ok = 1;
        for (int i = 0; i < 16; i++) {
            if (saa_w(c, 0, (uint8_t)i) < 0) { ok = 0; break; }
            int v = saa_r(c, 0);
            if (v < 0) { ok = 0; break; }
            ver[i] = (uint8_t)v;
            name[i] = "0123456789abcdef"[v & 0x0f];
        }
        if (!ok) continue;
        name[16] = 0;
        logf_(c, "decoder @0x%02x id=%s", c->saa, name);
        if (!memcmp(name + 1, "f711", 4)) { logf_(c, "Philips saa711%c", name[5]); return 0; }
        if (!memcmp(name, "0000", 4)) { c->saa_is_gm = 1; logf_(c, "GM7113C clone"); return 0; }
        if (!memcmp(name, "1111111111111111", 16)) { logf_(c, "CJC7113 clone"); return 0; }
        (void)ver;
        logf_(c, "unknown decoder, trying it as SAA7113");
        return 0;
    }
    return -1;
}

static int audio_setup(emcap_t *c)
{
    c->ac97 = 0;
    if (c->chipcfg < 0 || (c->chipcfg & 0x30) == 0x00) { logf_(c, "no vendor audio (chipcfg=0x%02x)", c->chipcfg); return 0; }
    if ((c->chipcfg & 0x30) != 0x10) { logf_(c, "I2S audio (chipcfg=0x%02x)", c->chipcfg); }
    else {
        int v1 = ac97_r(c, AC97_VENDOR_ID1), v2 = ac97_r(c, AC97_VENDOR_ID2), f = ac97_r(c, AC97_RESET);
        logf_(c, "AC97 vendor=%04x%04x features=%04x", v1 & 0xffff, v2 & 0xffff, f & 0xffff);
        if (v1 >= 0) c->ac97 = 1;
    }
    if (c->ac97) {
        static const uint8_t outs[] = { AC97_MASTER, AC97_HEADPHONE, AC97_MASTER_MONO, AC97_CENTER_LFE, AC97_SURROUND };
        for (unsigned i = 0; i < sizeof outs; i++) ac97_w(c, outs[i], 0x8000);
    }
    /* XCLK: keep frequency bits, unmute audio */
    int x = rd(c, R0F_XCLK);
    wr(c, R0F_XCLK, (uint8_t)(((x < 0 ? 0x27 : x) & 0x7f) | 0x80));
    msleep_(10);
    /* audio source = line in */
    wr_bits(c, R0E_AUDIOSRC, 0x80, 0xc0);
    msleep_(10);
    if (c->ac97) {
        static const uint8_t ins[] = { AC97_VIDEO, AC97_LINE, AC97_PHONE, AC97_MIC, AC97_CD, AC97_AUX, AC97_PCM };
        for (unsigned i = 0; i < sizeof ins; i++) ac97_w(c, ins[i], ins[i] == AC97_LINE ? 0x0808 : 0x8000);
        ac97_w(c, AC97_POWERDOWN, 0x4200);
        ac97_w(c, AC97_EXT_STATUS, 0x0031);
        ac97_w(c, AC97_PCM_ADC_RATE, 0xbb80);   /* 48 kHz */
        ac97_w(c, AC97_MASTER, 0x0000);         /* full volume, unmuted */
        ac97_w(c, AC97_REC_SEL, 0x0404);        /* record source: line in, both channels */
        ac97_w(c, AC97_REC_GAIN, 0x0000);       /* 0 dB, unmuted */
    }
    return 0;
}

static int decoder_std(emcap_t *c, int pal)
{
    if (c->saa_is_gm) {
        int r = saa_r(c, 0x08);
        if (r < 0) return r;
        r &= ~(0x40 | 0x80);
        if (!pal) r |= 0x40;
        saa_w(c, 0x08, (uint8_t)r);
    } else {
        saa_table(c, pal ? saa7113_50hz : saa7113_60hz);
    }
    int r = saa_r(c, 0x0e);
    /* CSTD bits 6:4: 000 = PAL BGDHI / NTSC M, 101 = SECAM */
    if (r >= 0) saa_w(c, 0x0e, (uint8_t)((r & 0x8f) | (pal == 2 ? 0x50 : 0x00)));
    return 0;
}

int emcap_set_input(emcap_t *c, int input)
{
    if (c->v2) { c->input = input; return cxk_set_input(c->cx, input); }
    int vmux = input ? 9 /* SAA7115_SVIDEO3 */ : 0 /* SAA7115_COMPOSITE0 */;
    int r = saa_r(c, 0x02);
    if (r < 0) return r;
    saa_w(c, 0x02, (uint8_t)((r & 0xf0) | vmux));
    r = saa_r(c, 0x09);
    if (r >= 0) saa_w(c, 0x09, (uint8_t)((r & 0x7f) | (input ? 0x80 : 0x00)));
    c->input = input;
    return 0;
}

int emcap_set_norm(emcap_t *c, int pal)
{
    if (!c) return -1;
    c->pal = pal;
    if (c->v2) return c->cx ? cxk_set_norm(c->cx, pal) : -1;
    int r = saa_r(c, 0x0e);
    if (r < 0) return r;
    return saa_w(c, 0x0e, (uint8_t)((r & 0x8f) | (pal == 2 ? 0x50 : 0x00)));
}

int emcap_set_picture(emcap_t *c, int brightness, int contrast, int saturation, int hue)
{
    if (c->v2) return v2_set_picture(c, brightness, contrast, saturation, hue);
    saa_w(c, 0x0a, (uint8_t)brightness);
    saa_w(c, 0x0b, (uint8_t)contrast);
    saa_w(c, 0x0c, (uint8_t)saturation);
    saa_w(c, 0x0d, (uint8_t)(int8_t)hue);
    return 0;
}

int emcap_signal_locked(emcap_t *c, int *raw1f)
{
    if (!c) return -1;
    if (c->v2) { unsigned st = 0; int r = v2_signal(c, &st); if (raw1f) *raw1f = (int)st; return r; }
    int r = saa_r(c, 0x1f);
    if (raw1f) *raw1f = r;
    if (r < 0) return r;
    /* bit6 HLVLN: 1 = horizontal/vertical loop not locked. bit0 RDCAP: ready for capture. */
    return (!(r & 0x40) && (r & 0x01)) ? 1 : 0;
}

int emcap_init(emcap_t *c, int input, int pal)
{
    if (c->v2) return v2_init(c, input, pal);
    c->pal = pal;
    c->chip_id = rd(c, R0A_CHIPID);
    logf_(c, "bridge chip id %d (34 = em2860)", c->chip_id);
    if (c->chip_id < 0) return -1;

    /* pre_card_setup: default XCLK and i2c speed */
    wr(c, R0F_XCLK, 0x20 | 0x07);        /* RC5 mode | 12 MHz */
    wr(c, R06_I2C_CLK, 0x40 | 0x00);     /* wait enable | 100 kHz */
    msleep_(50);

    if (detect_saa(c) < 0) { logf_(c, "decoder not found on i2c"); return -2; }

    /* saa7113 probe: init table, misc, then NTSC (as the kernel does), then our std */
    saa_table(c, saa7113_init);
    if (!c->saa_is_gm) saa_table(c, saa7113_misc);
    decoder_std(c, 0);

    c->chipcfg = rd(c, R00_CHIPCFG);
    logf_(c, "chipcfg 0x%02x", c->chipcfg);
    audio_setup(c);

    /* set standard, routing */
    decoder_std(c, pal);
    emcap_set_input(c, input);

    /* em28xx output format: YUYV 4:2:2, CCIR656, interlaced, no VBI */
    wr(c, R27_OUTFMT, 0x14 | 0x20);
    wr(c, R10_VINMODE, 0x10);
    wr(c, R11_VINCTRL, 0x11);
    int h = pal ? 576 : 480;
    uint8_t acc[4] = { 1, (uint8_t)((720 - 4) >> 2), 1, (uint8_t)((h - 4) >> 2) };
    for (int i = 0; i < 4; i++) wr(c, (uint16_t)(R28_XMIN + i), acc[i]);
    wr(c, R1C_HSTART, 0); wr(c, R1D_VSTART, 0);
    wr(c, R1E_CWIDTH, 720 >> 2); wr(c, R1F_CHEIGHT, (uint8_t)(h >> 2));
    wr(c, R1B_OFLOW, (uint8_t)(((h >> 9) & 0x02) | ((720 >> 10) & 0x01)));
    uint8_t z[2] = { 0, 0 };
    wrn(c, R30_HSCALELOW, z, 2); wrn(c, R32_VSCALELOW, z, 2);
    wr(c, R26_COMPR, 0x00);

    /* bridge colour levels to neutral defaults */
    static const uint8_t lv[] = { 0x10, 0x00, 0x10, 0x00, 0x00, 0x00 };
    for (int i = 0; i < 6; i++) wr(c, (uint16_t)(R20_YGAIN + i), lv[i]);
    static const uint8_t g[] = { 0x20, 0x20, 0x20, 0x20, 0x00, 0x00, 0x00 };
    for (int i = 0; i < 7; i++) wr(c, (uint16_t)(R14_GAMMA + i), g[i]);

    msleep_(200);
    int raw;
    int lock = emcap_signal_locked(c, &raw);
    logf_(c, "decoder status 0x1f=0x%02x -> %s", raw & 0xff, lock == 1 ? "jel OK" : "nincs stabil jel");
    return 0;
}

/* ------------------------------------------------------------------ */
/* recording queue                                                     */
static void rec_push_video(emcap_t *c, const uint8_t *f)
{
    pthread_mutex_lock(&c->rmu);
    if (!c->recording) { pthread_mutex_unlock(&c->rmu); return; }
    int copies = 1;
    if (c->want_audio) {
        /* audio-master sync: 1920 audio frames per video frame at 25 fps */
        uint64_t target = c->rec_audio_in / 1920;
        if (c->rec_video_in + 2 < target) copies = 2;
        else if (c->rec_video_in > target + 2) copies = 0;
    }
    if (copies == 0) {
        pthread_mutex_lock(&c->smu); c->st.rec_drop_frames++; pthread_mutex_unlock(&c->smu);
    }
    for (int k = 0; k < copies; k++) {
        if (c->vq_count >= REC_VQ) {
            pthread_mutex_lock(&c->smu); c->st.rec_drop_frames++; pthread_mutex_unlock(&c->smu);
            break;
        }
        int slot = (c->vq_head + c->vq_count) % REC_VQ;
        memcpy(c->vq + (size_t)slot * EMCAP_FRAME_BYTES, f, EMCAP_FRAME_BYTES);
        c->vq_count++;
        c->rec_video_in++;
        if (k) { pthread_mutex_lock(&c->smu); c->st.rec_dup_frames++; pthread_mutex_unlock(&c->smu); }
    }
    pthread_mutex_lock(&c->smu);
    if (c->vq_count > c->st.rec_queue_peak) c->st.rec_queue_peak = c->vq_count;
    pthread_mutex_unlock(&c->smu);
    pthread_cond_broadcast(&c->rcv);
    pthread_mutex_unlock(&c->rmu);
}

static void rec_push_audio(emcap_t *c, const uint8_t *p, size_t n)
{
    pthread_mutex_lock(&c->rmu);
    if (!c->recording || !c->want_audio) { pthread_mutex_unlock(&c->rmu); return; }
    /* do not start audio before the first video frame, so both start together */
    if (c->rec_video_in == 0) { pthread_mutex_unlock(&c->rmu); return; }
    size_t space = REC_AQ - c->aq_count;
    if (n > space) n = space;
    for (size_t i = 0; i < n; i++) c->aq[(c->aq_head + c->aq_count + i) % REC_AQ] = p[i];
    c->aq_count += n;
    c->rec_audio_in += n / 4;
    pthread_cond_broadcast(&c->rcv);
    pthread_mutex_unlock(&c->rmu);
}

static int write_all(int fd, const uint8_t *p, size_t n)
{
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w < 0) { if (errno == EINTR) continue; return -1; }
        p += w; n -= (size_t)w;
    }
    return 0;
}

static void *video_writer(void *arg)
{
    emcap_t *c = arg;
    uint8_t *tmp = malloc(EMCAP_FRAME_BYTES);
    for (;;) {
        pthread_mutex_lock(&c->rmu);
        while (c->vq_count == 0 && !c->writers_quit) pthread_cond_wait(&c->rcv, &c->rmu);
        if (c->vq_count == 0 && c->writers_quit) { pthread_mutex_unlock(&c->rmu); break; }
        memcpy(tmp, c->vq + (size_t)c->vq_head * EMCAP_FRAME_BYTES, EMCAP_FRAME_BYTES);
        c->vq_head = (c->vq_head + 1) % REC_VQ;
        c->vq_count--;
        pthread_mutex_unlock(&c->rmu);
        if (write_all(c->vfd, tmp, EMCAP_FRAME_BYTES) < 0) { logf_(c, "video pipe closed"); break; }
        pthread_mutex_lock(&c->smu); c->st.rec_video_frames++; pthread_mutex_unlock(&c->smu);
    }
    free(tmp);
    return NULL;
}

static void *audio_writer(void *arg)
{
    emcap_t *c = arg;
    uint8_t buf[16384];
    for (;;) {
        pthread_mutex_lock(&c->rmu);
        while (c->aq_count == 0 && !c->writers_quit) pthread_cond_wait(&c->rcv, &c->rmu);
        if (c->aq_count == 0 && c->writers_quit) { pthread_mutex_unlock(&c->rmu); break; }
        size_t n = c->aq_count < sizeof buf ? c->aq_count : sizeof buf;
        n &= ~(size_t)3;
        if (n == 0) n = c->aq_count;
        for (size_t i = 0; i < n; i++) buf[i] = c->aq[(c->aq_head + i) % REC_AQ];
        c->aq_head = (c->aq_head + n) % REC_AQ;
        c->aq_count -= n;
        pthread_mutex_unlock(&c->rmu);
        if (write_all(c->afd, buf, n) < 0) { logf_(c, "audio pipe closed"); break; }
        pthread_mutex_lock(&c->smu); c->st.rec_audio_frames += n / 4; pthread_mutex_unlock(&c->smu);
    }
    return NULL;
}

int emcap_record_attach_audio(emcap_t *c, int audio_fd)
{
    pthread_mutex_lock(&c->rmu);
    if (!c->recording || !c->want_audio || c->aw_started) { pthread_mutex_unlock(&c->rmu); if (audio_fd >= 0) close(audio_fd); return -1; }
    c->afd = audio_fd;
    c->aw_started = 1;
    pthread_mutex_unlock(&c->rmu);
    pthread_create(&c->aw_thread, NULL, audio_writer, c);
    return 0;
}

int emcap_has_audio(emcap_t *c)
{
    if (c->v2) return c->apkt > 0 || (c->v2_naalt > 1 && c->v2_aalt[1] > 0);
    return c->apkt > 0 || c->apkt_alt[c->alt] > 0;
}

int emcap_record_start(emcap_t *c, int video_fd, int audio_fd)
{
    if (c->recording) return -1;
    signal(SIGPIPE, SIG_IGN);
    if (!c->vq) c->vq = malloc((size_t)REC_VQ * EMCAP_FRAME_BYTES);
    if (!c->aq) c->aq = malloc(REC_AQ);
    if (!c->vq || !c->aq) return -1;
    pthread_mutex_lock(&c->rmu);
    c->vfd = video_fd;
    c->want_audio = (c->apkt > 0) && audio_fd != -1;
    c->afd = -1;
    c->aw_started = 0;
    if (audio_fd >= 0 && !c->want_audio) { close(audio_fd); audio_fd = -1; }
    c->vq_head = c->vq_count = 0;
    c->aq_head = c->aq_count = 0;
    c->rec_audio_in = c->rec_video_in = 0;
    c->writers_quit = 0;
    pthread_mutex_lock(&c->smu);
    c->st.rec_video_frames = c->st.rec_dup_frames = c->st.rec_drop_frames = c->st.rec_audio_frames = 0;
    c->st.rec_queue_peak = 0;
    pthread_mutex_unlock(&c->smu);
    c->recording = 1;
    pthread_mutex_unlock(&c->rmu);
    pthread_create(&c->vw_thread, NULL, video_writer, c);
    if (audio_fd >= 0) emcap_record_attach_audio(c, audio_fd);
    return 0;
}

void emcap_record_stop(emcap_t *c)
{
    pthread_mutex_lock(&c->rmu);
    if (!c->recording) { pthread_mutex_unlock(&c->rmu); return; }
    c->recording = 0;
    c->writers_quit = 1;
    pthread_cond_broadcast(&c->rcv);
    pthread_mutex_unlock(&c->rmu);
    pthread_join(c->vw_thread, NULL);
    if (c->aw_started) pthread_join(c->aw_thread, NULL);
    if (c->vfd >= 0) close(c->vfd);
    if (c->afd >= 0) close(c->afd);
    c->vfd = c->afd = -1;
    c->aw_started = 0;
    c->want_audio = 0;
}

/* ------------------------------------------------------------------ */
/* frame assembly                                                      */
static void emit_frame(emcap_t *c)
{
    c->frame_no++;
    /* The first lines carry VBI data (half-line / WSS), seen as a dashed
     * stripe at the top of the picture: blank them (2 lines per field). */
    for (int i = 0; i < 4 * EMCAP_STRIDE; i += 2) { c->frame[i] = 0x10; c->frame[i + 1] = 0x80; }
    pthread_mutex_lock(&c->smu); c->st.frames++; pthread_mutex_unlock(&c->smu);
    if (c->on_frame) c->on_frame(c->cb_ctx, c->frame, c->frame_no);
    rec_push_video(c, c->frame);
}

static void field_start(emcap_t *c, int field_id)
{
    int top = !(field_id & 1);
    if (field_id == c->last_field_id) top = !c->top;
    c->last_field_id = field_id;

    if (c->in_field) {
        if (c->pos < FIELD_BYTES) { pthread_mutex_lock(&c->smu); c->st.short_fields++; pthread_mutex_unlock(&c->smu); }
        if (c->top) c->got_top = 1; else c->got_bottom = 1;
    }
    if (top) {
        if (c->got_top && c->got_bottom) emit_frame(c);
        c->got_top = c->got_bottom = 0;
    }
    c->top = top;
    c->pos = 0;
    c->in_field = 1;
    pthread_mutex_lock(&c->smu); c->st.fields++; pthread_mutex_unlock(&c->smu);
}

static void copy_video(emcap_t *c, const uint8_t *p, int len)
{
    while (len > 0 && c->pos < FIELD_BYTES) {
        int line = c->pos / EMCAP_STRIDE;
        int col = c->pos % EMCAP_STRIDE;
        int n = EMCAP_STRIDE - col;
        if (n > len) n = len;
        uint8_t *dst = c->frame + (size_t)(line * 2 + (c->top ? 0 : 1)) * EMCAP_STRIDE + col;
        memcpy(dst, p, n);
        p += n; len -= n; c->pos += n;
    }
}

static void process_video_packet(emcap_t *c, const uint8_t *p, int len)
{
    if (len >= 4) {
        if (p[0] == 0x88 && p[1] == 0x88 && p[2] == 0x88 && p[3] == 0x88) {
            p += 4; len -= 4;
        } else if (p[0] == 0x22 && p[1] == 0x5a) {
            field_start(c, p[2] & 1);
            p += 4; len -= 4;
        } else if (p[0] == 0x33 && p[1] == 0x95) {
            /* VBI start header: should not occur (VBI disabled). Treat as field start. */
            field_start(c, p[2] & 1);
            p += 4; len -= 4;
        }
    }
    if (c->in_field && len > 0) copy_video(c, p, len);
}

static void LIBUSB_CALL video_cb(struct libusb_transfer *t)
{
    emcap_t *c = t->user_data;
    if (t->status == LIBUSB_TRANSFER_COMPLETED) {
        for (int i = 0; i < t->num_iso_packets; i++) {
            struct libusb_iso_packet_descriptor *d = &t->iso_packet_desc[i];
            if (d->status != LIBUSB_TRANSFER_COMPLETED) {
                pthread_mutex_lock(&c->smu); c->st.iso_errors++; pthread_mutex_unlock(&c->smu);
                continue;
            }
            if (d->actual_length == 0) continue;
            process_video_packet(c, libusb_get_iso_packet_buffer_simple(t, (unsigned)i), (int)d->actual_length);
        }
    }
    if (t->status == LIBUSB_TRANSFER_NO_DEVICE) c->dead = 1;
    if (c->running && t->status != LIBUSB_TRANSFER_NO_DEVICE && t->status != LIBUSB_TRANSFER_CANCELLED) {
        int sr = libusb_submit_transfer(t);
        if (sr == 0) return;
        if (sr == LIBUSB_ERROR_NO_DEVICE) c->dead = 1;
    }
    __sync_fetch_and_sub(&c->active_xfers, 1);
}

static void LIBUSB_CALL audio_cb(struct libusb_transfer *t)
{
    emcap_t *c = t->user_data;
    if (t->status == LIBUSB_TRANSFER_COMPLETED) {
        for (int i = 0; i < t->num_iso_packets; i++) {
            struct libusb_iso_packet_descriptor *d = &t->iso_packet_desc[i];
            if (d->status != LIBUSB_TRANSFER_COMPLETED || d->actual_length == 0) continue;
            const uint8_t *p = libusb_get_iso_packet_buffer_simple(t, (unsigned)i);
            int n = (int)d->actual_length & ~3;
            pthread_mutex_lock(&c->smu); c->st.audio_frames += (uint64_t)(n / 4); pthread_mutex_unlock(&c->smu);
            if (c->on_audio) c->on_audio(c->cb_ctx, (const int16_t *)p, n / 4);
            rec_push_audio(c, p, (size_t)n);
        }
    }
    if (t->status == LIBUSB_TRANSFER_NO_DEVICE) c->dead = 1;
    if (c->running && t->status != LIBUSB_TRANSFER_NO_DEVICE && t->status != LIBUSB_TRANSFER_CANCELLED) {
        int sr = libusb_submit_transfer(t);
        if (sr == 0) return;
        if (sr == LIBUSB_ERROR_NO_DEVICE) c->dead = 1;
    }
    __sync_fetch_and_sub(&c->active_xfers, 1);
}

/* ================================================================== */
/* V2: Conexant CX23102 (Elgato Video Capture V2, 0fd9:0037)           */
/* ================================================================== */
#include "cx/fw/cx231xx_fw.h"

/* --- services used by the ported kernel code (see cx/shim/kshim.h) --- */
struct usb_device { int speed; void *handle; };
struct firmware { size_t size; const uint8_t *data; };

static emcap_t *g_cxlog;
static int g_cxverbose = -1;
static void v2_set_log_target(emcap_t *c) { g_cxlog = c; }

void kshim_log(int level, const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    char *m = buf;
    if (m[0] == '<' && m[1] >= '0' && m[1] <= '7' && m[2] == '>') { level = m[1] - '0'; m += 3; }
    if (g_cxverbose < 0) g_cxverbose = getenv("EMCAP_DEBUG") ? 1 : 0;
    if (level >= 7 && !g_cxverbose) return;
    size_t n = strlen(m);
    while (n && (m[n - 1] == '\n' || m[n - 1] == '\r')) m[--n] = 0;
    if (!n) return;
    logf_(g_cxlog, "cx: %s", m);
}
void kshim_msleep(unsigned int ms) { usleep((useconds_t)ms * 1000); }
void kshim_usleep(unsigned int us) { usleep(us < 10 ? 10 : us); }
void *kshim_zalloc(size_t n) { return calloc(1, n ? n : 1); }
void kshim_free(const void *p) { free((void *)p); }

int kshim_usb_control_msg(struct usb_device *d, unsigned int pipe, uint8_t request, uint8_t requesttype,
                          uint16_t value, uint16_t index, void *data, uint16_t size, int timeout)
{
    (void)pipe;
    int r = ctl_xfer(g_cxlog, (libusb_device_handle *)d->handle, requesttype, request, value, index,
                     data, size, (unsigned)(timeout > 0 ? timeout : 1000));
    if (r < 0) {
        if (r == LIBUSB_ERROR_PIPE) return -32;      /* -EPIPE */
        if (r == LIBUSB_ERROR_TIMEOUT) return -110;  /* -ETIMEDOUT */
        if (r == LIBUSB_ERROR_NO_DEVICE) return -19; /* -ENODEV */
        return -5;                                   /* -EIO */
    }
    return r;
}

int kshim_usb_set_interface(struct usb_device *d, int ifnum, int alt)
{
    int r = libusb_set_interface_alt_setting((libusb_device_handle *)d->handle, ifnum, alt);
    if (r) logf_(g_cxlog, "set interface %d alt %d: %s", ifnum, alt, libusb_strerror(r));
    return r ? -5 : 0;
}

int kshim_request_firmware(const struct firmware **fw, const char *name)
{
    static struct firmware f = { sizeof cx231xx_avcore_fw, cx231xx_avcore_fw };
    if (strcmp(name, "v4l-cx231xx-avcore-01.fw") != 0) { logf_(g_cxlog, "unknown firmware %s", name); return -2; }
    *fw = &f;
    return 0;
}
void kshim_release_firmware(const struct firmware *fw) { (void)fw; }

/* --- descriptors --- */
static void v2_scan_iface(emcap_t *c, int ifn, int which, int *alt_sizes, int *nalt_out, int *ep_out)
{
    struct libusb_config_descriptor *cfg = NULL;
    libusb_device *d = libusb_get_device(c->h);
    int sizes[32] = { 0 }, n = 0, ep = 0;
    if (libusb_get_active_config_descriptor(d, &cfg) == 0 && cfg) {
        if (ifn >= 0 && ifn < cfg->bNumInterfaces) {
            const struct libusb_interface *itf = &cfg->interface[ifn];
            n = itf->num_altsetting > 32 ? 32 : itf->num_altsetting;
            for (int a = 0; a < n; a++) {
                const struct libusb_interface_descriptor *id = &itf->altsetting[a];
                /* the kernel driver uses endpoint[0] of each alt setting (isoc_pipe = 0) */
                if (id->bNumEndpoints > 0) {
                    sizes[a] = pkt_size(&id->endpoint[0]);
                    if (!ep) ep = id->endpoint[0].bEndpointAddress;
                }
            }
        }
        libusb_free_config_descriptor(cfg);
    }
    if (c->cx) cxk_set_alt_sizes(c->cx, which, sizes, n, ep);
    if (alt_sizes) memcpy(alt_sizes, sizes, sizeof sizes);
    if (nalt_out) *nalt_out = n;
    if (ep_out) *ep_out = ep;
    char line[256]; int k = snprintf(line, sizeof line, "if%d ep %02x alts:", ifn, ep);
    for (int a = 0; a < n && k < (int)sizeof line - 8; a++) k += snprintf(line + k, sizeof line - k, " %d", sizes[a]);
    logf_(c, "%s", line);
}

static int v2_open(emcap_t *c, char *err, size_t errlen)
{
    c->v2 = 1;
    v2_set_log_target(c);
    libusb_set_auto_detach_kernel_driver(c->h, 1);
    struct libusb_config_descriptor *cfg = NULL;
    c->nif = 0;
    if (libusb_get_active_config_descriptor(libusb_get_device(c->h), &cfg) == 0 && cfg) {
        c->nif = cfg->bNumInterfaces;
        libusb_free_config_descriptor(cfg);
    }
    logf_(c, "Elgato Video Capture V2 (CX23102), %d interfaces", c->nif);
    int busy = 0, busy_err = 0;
    for (int i = 1; i < c->nif && i < 32; i++) {   /* interface 0 is the IR receiver */
        int r = libusb_claim_interface(c->h, i);
        if (r == 0) c->claimed_mask |= 1u << i;
        else { busy++; busy_err = r; logf_(c, "claim interface %d: %s", i, libusb_strerror(r)); }
    }
    if (!(c->claimed_mask & 2u)) {
        snprintf(err, errlen, "Az eszközt más program használja (%s). Zárd be az Elgato Video Capture programot.", libusb_strerror(busy_err));
        for (int i = 0; i < 32; i++) if (c->claimed_mask & (1u << i)) libusb_release_interface(c->h, i);
        return -1;
    }
    (void)busy;
    c->cx = cxk_create(c->h, c->nif);
    if (!c->cx) {
        snprintf(err, errlen, "Az Elgato V2 nem válaszol (PCB konfiguráció olvasása sikertelen)");
        for (int i = 0; i < 32; i++) if (c->claimed_mask & (1u << i)) libusb_release_interface(c->h, i);
        return -1;
    }
    cxk_interfaces(c->cx, &c->ifs);
    logf_(c, "pcb config %d: video if%d audio if%d vanc if%d hanc if%d", c->ifs.config_info, c->ifs.video, c->ifs.audio, c->ifs.vanc, c->ifs.hanc);
    v2_scan_iface(c, c->ifs.video, CXK_VIDEO, c->vpkt_alt, &c->num_alt, &c->v2_vep);
    v2_scan_iface(c, c->ifs.audio, CXK_AUDIO, c->v2_aalt, &c->v2_naalt, &c->v2_aep);
    v2_scan_iface(c, c->ifs.vanc, CXK_VANC, NULL, NULL, NULL);
    v2_scan_iface(c, c->ifs.hanc, CXK_HANC, NULL, NULL, NULL);
    c->frame = calloc(1, EMCAP_FRAME_BYTES);
    return 0;
}

static int v2_init(emcap_t *c, int input, int pal)
{
    v2_set_log_target(c);
    c->pal = pal; c->input = input;
    logf_(c, "EMCAP_SVMODE=%s (S-Video mux test mode; unset = default)", getenv("EMCAP_SVMODE") ? getenv("EMCAP_SVMODE") : "unset");
    int cfg = cxk_is_configured(c->cx, pal);
    int r;
    if (cfg == 1 && !getenv("EMCAP_FORCE_INIT")) {
        logf_(c, "CX23102 already configured (since plug-in) - keeping its setup");
        r = cxk_attach_warm(c->cx, input, pal);
        if (r) { logf_(c, "CX23102 attach failed: %d", r); return -1; }
        /* always: the chip may still be on the other input. For S-Video go through
         * composite first, like a cold init, so a previous S-Video mux test does not
         * leave decoder routing behind (EMCAP_SVMODE comparisons stay reproducible). */
        if (input) cxk_set_input(c->cx, 0);
        cxk_set_input(c->cx, input);
    } else {
        logf_(c, "CX23102 init (firmware upload takes a few seconds)%s", cfg < 0 ? " [config check failed]" : "");
        r = cxk_init(c->cx, input, pal);
        if (r) { logf_(c, "CX23102 init failed: %d", r); return -1; }
    }
    {   /* diagnostics: EMCAP_VIDPOKE="400=0001f824,404=0018253a" */
        const char *ap = getenv("EMCAP_AFEPOKE");
        while (ap && *ap) {
            unsigned ad = 0, vl = 0;
            if (sscanf(ap, "%x=%x", &ad, &vl) == 2)
                logf_(c, "poke AFE %03x = %02x (r=%d)", ad, vl, cxk_afe_write(c->cx, ad, vl));
            ap = strchr(ap, ','); if (ap) ap++;
        }
        const char *cp = getenv("EMCAP_CTLPOKE");
        while (cp && *cp) {
            unsigned ad = 0, vl = 0;
            if (sscanf(cp, "%x=%x", &ad, &vl) == 2)
                logf_(c, "poke CTL %03x = %08x (r=%d)", ad, vl, cxk_ctl_write(c->cx, ad, vl));
            cp = strchr(cp, ','); if (cp) cp++;
        }
        const char *pk = getenv("EMCAP_VIDPOKE");
        while (pk && *pk) {
            unsigned ad = 0, vl = 0;
            if (sscanf(pk, "%x=%x", &ad, &vl) == 2) {
                int wr = cxk_vid_write(c->cx, ad, vl); unsigned rb = 0; cxk_vid_read(c->cx, ad, &rb);
                logf_(c, "poke VID %03x = %08x (r=%d, readback %08x)", ad, vl, wr, rb);
            }
            pk = strchr(pk, ','); if (pk) pk++;
        }
    }
    msleep_(300);
    unsigned st = 0;
    int lock = v2_signal(c, &st);
    logf_(c, "decoder status 0x%x -> %s", st, lock == 1 ? "jel OK" : "nincs stabil jel");
    return 0;
}

static int v2_set_picture(emcap_t *c, int b, int ct, int s, int h)
{
    /* cx25840 ranges: brightness 0..255 (128), contrast 0..127 (64), saturation 0..127 (64), hue -128..127 (0) */
    return cxk_set_picture(c->cx, b, ct, s, h);
}

static int v2_signal(emcap_t *c, unsigned *st) { return cxk_signal(c->cx, st); }

/* --- BT.656 stream parser (port of cx231xx_isoc_copy & friends) --- */
static void v2_end_line(emcap_t *c)
{
    if (c->v2_inline && c->v2_col > 0 && c->v2_field) {
        c->v2_lines[c->v2_field]++;
        if (c->v2_field == 2 && !c->v2_emitted && c->v2_lines[2] >= FIELD_LINES && c->v2_lines[1] >= FIELD_LINES) {
            c->v2_emitted = 1;
            emit_frame(c);
        }
    }
    c->v2_inline = 0;
    c->v2_col = 0;
}

static void v2_field_change(emcap_t *c, int field)
{
    if (field == 1) {
        /* new frame: the previous bottom field ended */
        if (!c->v2_emitted && c->v2_lines[1] > FIELD_LINES / 2 && c->v2_lines[2] > FIELD_LINES / 2) {
            pthread_mutex_lock(&c->smu); c->st.short_fields++; pthread_mutex_unlock(&c->smu);
            emit_frame(c);
        }
        c->v2_lines[1] = c->v2_lines[2] = 0;
        c->v2_emitted = 0;
    } else {
        if (c->v2_lines[1] < FIELD_LINES) { pthread_mutex_lock(&c->smu); c->st.short_fields++; pthread_mutex_unlock(&c->smu); }
        c->v2_lines[2] = 0;
    }
    c->v2_field = field;
    pthread_mutex_lock(&c->smu); c->st.fields++; pthread_mutex_unlock(&c->smu);
}

static void v2_code(emcap_t *c, uint8_t code)
{
    code &= 0xF0;
    v2_end_line(c);
    if (code == 0x80 || code == 0xC0) {           /* SAV, active video, field 1 / 2 */
        int field = code == 0x80 ? 1 : 2;
        if (field != c->v2_field) v2_field_change(c, field);
        c->v2_inline = 1;
        c->v2_col = 0;
    }
}

static void v2_copy(emcap_t *c, const uint8_t *p, int n)
{
    if (!c->v2_inline || !c->v2_field || n <= 0) return;
    int line = c->v2_lines[c->v2_field];
    if (line >= FIELD_LINES) return;
    int room = EMCAP_STRIDE - c->v2_col;
    if (n > room) n = room;
    n &= ~1;
    if (n <= 0) return;
    uint8_t *dst = c->frame + (size_t)(line * 2 + (c->v2_field == 1 ? 0 : 1)) * EMCAP_STRIDE + c->v2_col;
    /* the bridge sends UYVY; swap bytes of each 16-bit word -> YUYV (cx231xx_swab) */
    for (int i = 0; i < n; i += 2) { dst[i] = p[i + 1]; dst[i + 1] = p[i]; }
    c->v2_col += n;
}

static void v2_parse(emcap_t *c, const uint8_t *pkt, int len)
{
    /* stitch the carried tail (possible split FF 00 00 xx) in front of the packet */
    uint8_t tmp[4 + 65536];
    if (len > 65536) len = 65536;
    int n = c->v2_ncarry;
    memcpy(tmp, c->v2_carry, (size_t)n);
    memcpy(tmp + n, pkt, (size_t)len);
    n += len;
    c->v2_ncarry = 0;

    int i = 0, start = 0;
    while (i + 3 < n) {
        if (tmp[i] == 0xFF && tmp[i + 1] == 0x00 && tmp[i + 2] == 0x00) {
            v2_copy(c, tmp + start, i - start);
            v2_code(c, tmp[i + 3]);
            i += 4;
            start = i;
        } else {
            i++;
        }
    }
    /* keep up to 3 trailing bytes if they could begin a timing code */
    int keep = 0;
    for (int k = 1; k <= 3 && k <= n - start; k++) {
        const uint8_t *t = tmp + n - k;
        if (t[0] == 0xFF && (k < 2 || t[1] == 0x00) && (k < 3 || t[2] == 0x00)) keep = k;
    }
    v2_copy(c, tmp + start, n - keep - start);
    if (keep) { memcpy(c->v2_carry, tmp + n - keep, (size_t)keep); c->v2_ncarry = keep; }
}

static void LIBUSB_CALL v2_video_cb(struct libusb_transfer *t)
{
    emcap_t *c = t->user_data;
    if (t->status == LIBUSB_TRANSFER_COMPLETED) {
        for (int i = 0; i < t->num_iso_packets; i++) {
            struct libusb_iso_packet_descriptor *d = &t->iso_packet_desc[i];
            if (d->status != LIBUSB_TRANSFER_COMPLETED) {
                pthread_mutex_lock(&c->smu); c->st.iso_errors++; pthread_mutex_unlock(&c->smu);
                continue;
            }
            if (d->actual_length == 0) continue;
            v2_parse(c, libusb_get_iso_packet_buffer_simple(t, (unsigned)i), (int)d->actual_length);
        }
    }
    if (t->status == LIBUSB_TRANSFER_NO_DEVICE) c->dead = 1;
    if (c->running && t->status != LIBUSB_TRANSFER_NO_DEVICE && t->status != LIBUSB_TRANSFER_CANCELLED) {
        int sr = libusb_submit_transfer(t);
        if (sr == 0) return;
        if (sr == LIBUSB_ERROR_NO_DEVICE) c->dead = 1;
    }
    __sync_fetch_and_sub(&c->active_xfers, 1);
}

static void *event_thread(void *arg);

static int v2_start(emcap_t *c)
{
    v2_set_log_target(c);
    int vpkt = 0, vep = 0, apkt = 0, aep = 0;
    int r = cxk_video_start(c->cx, &vpkt, &vep);
    if (r < 0 || vpkt <= 0) { logf_(c, "video alt setting failed (%d, pkt %d)", r, vpkt); return -1; }
    c->vpkt = vpkt;
    c->alt = 3;
    if (c->v2_naalt > 1 && c->v2_aalt[1] > 0) {
        r = cxk_audio_start(c->cx, &apkt, &aep);
        if (r < 0) { logf_(c, "audio start failed: %d", r); apkt = 0; }
    }
    c->apkt = apkt;
    logf_(c, "video ep %02x %d B/uframe, audio ep %02x %d B/uframe", vep, vpkt, aep, apkt);
    pthread_mutex_lock(&c->smu);
    c->st.video_alt = c->alt; c->st.video_pkt = c->vpkt; c->st.audio_pkt = c->apkt;
    pthread_mutex_unlock(&c->smu);

    c->v2_ncarry = 0; c->v2_field = 0; c->v2_inline = 0; c->v2_col = 0;
    c->v2_lines[0] = c->v2_lines[1] = c->v2_lines[2] = 0; c->v2_emitted = 1;

    c->running = 1;
    c->ev_run = 1;
    c->active_xfers = 0;
    for (int i = 0; i < NUM_VIDEO_XFERS; i++) {
        struct libusb_transfer *t = libusb_alloc_transfer(ISO_PACKETS);
        unsigned char *buf = malloc((size_t)c->vpkt * ISO_PACKETS);
        libusb_fill_iso_transfer(t, c->h, (unsigned char)vep, buf, c->vpkt * ISO_PACKETS, ISO_PACKETS, v2_video_cb, c, 2000);
        libusb_set_iso_packet_lengths(t, (unsigned)c->vpkt);
        t->flags = LIBUSB_TRANSFER_FREE_BUFFER;
        c->vx[i] = t;
        r = libusb_submit_transfer(t);
        if (r) logf_(c, "submit video xfer %d: %s", i, libusb_strerror(r));
        else __sync_fetch_and_add(&c->active_xfers, 1);
    }
    if (c->apkt > 0) {
        for (int i = 0; i < NUM_AUDIO_XFERS; i++) {
            struct libusb_transfer *t = libusb_alloc_transfer(ISO_PACKETS);
            unsigned char *buf = malloc((size_t)c->apkt * ISO_PACKETS);
            libusb_fill_iso_transfer(t, c->h, (unsigned char)aep, buf, c->apkt * ISO_PACKETS, ISO_PACKETS, audio_cb, c, 2000);
            libusb_set_iso_packet_lengths(t, (unsigned)c->apkt);
            t->flags = LIBUSB_TRANSFER_FREE_BUFFER;
            c->ax[i] = t;
            r = libusb_submit_transfer(t);
            if (r) logf_(c, "submit audio xfer %d: %s", i, libusb_strerror(r));
            else __sync_fetch_and_add(&c->active_xfers, 1);
        }
    }
    pthread_create(&c->ev_thread, NULL, event_thread, c);
    /* cx231xx_init_isoc -> cx231xx_capture_start(Raw_Video), then s_stream(1) */
    cxk_video_capture(c->cx, 1);
    return 0;
}

static void v2_stop(emcap_t *c)
{
    c->running = 0;
    for (int i = 0; i < NUM_VIDEO_XFERS; i++) if (c->vx[i]) libusb_cancel_transfer(c->vx[i]);
    for (int i = 0; i < NUM_AUDIO_XFERS; i++) if (c->ax[i]) libusb_cancel_transfer(c->ax[i]);
    for (int i = 0; i < 300 && c->active_xfers > 0; i++) msleep_(10);
    c->ev_run = 0;
    pthread_join(c->ev_thread, NULL);
    for (int i = 0; i < NUM_VIDEO_XFERS; i++) if (c->vx[i]) { libusb_free_transfer(c->vx[i]); c->vx[i] = NULL; }
    for (int i = 0; i < NUM_AUDIO_XFERS; i++) if (c->ax[i]) { libusb_free_transfer(c->ax[i]); c->ax[i] = NULL; }
    cxk_video_stop(c->cx);
    if (c->apkt > 0) cxk_audio_stop(c->cx);
}

static void *event_thread(void *arg)
{
    emcap_t *c = arg;
    struct timeval tv = { 0, 100000 };
    while (c->ev_run) libusb_handle_events_timeout_completed(c->ctx, &tv, NULL);
    return NULL;
}

int emcap_start(emcap_t *c, emcap_frame_cb on_frame, emcap_audio_cb on_audio, void *ctx)
{
    if (c->running) return 0;
    c->on_frame = on_frame; c->on_audio = on_audio; c->cb_ctx = ctx;
    if (c->v2) return v2_start(c);

    /* choose alt: smallest with >= 2 * (720*2+4) bytes per microframe, else the largest */
    int need = (EMCAP_WIDTH * 2 + 4) * 2;
    c->alt = 0;
    for (int a = 0; a < c->num_alt; a++) {
        if (c->vpkt_alt[a] >= need) { c->alt = a; break; }
        if (c->vpkt_alt[a] > c->vpkt_alt[c->alt]) c->alt = a;
    }
    c->vpkt = c->vpkt_alt[c->alt];
    c->apkt = c->apkt_alt[c->alt];
    logf_(c, "alt %d: video %d B/uframe, audio %d B/uframe", c->alt, c->vpkt, c->apkt);
    if (c->vpkt <= 0) { logf_(c, "no isochronous video endpoint"); return -1; }
    int r = libusb_set_interface_alt_setting(c->h, 0, c->alt);
    if (r) { logf_(c, "set alt %d failed: %s", c->alt, libusb_strerror(r)); return -1; }
    pthread_mutex_lock(&c->smu);
    c->st.video_alt = c->alt; c->st.video_pkt = c->vpkt; c->st.audio_pkt = c->apkt;
    pthread_mutex_unlock(&c->smu);

    /* reset assembly */
    c->in_field = 0; c->pos = 0; c->last_field_id = -1; c->top = 0;
    c->got_top = c->got_bottom = 0;

    /* capture start: em28xx_capture_start(dev, 1) in analog mode */
    wr_bits(c, R0C_USBSUSP, 0x10, 0x10);
    wr(c, 0x48, 0x00);
    wr(c, R12_VINENABLE, 0x67);
    msleep_(10);

    c->running = 1;
    c->ev_run = 1;
    c->active_xfers = 0;
    for (int i = 0; i < NUM_VIDEO_XFERS; i++) {
        struct libusb_transfer *t = libusb_alloc_transfer(ISO_PACKETS);
        unsigned char *buf = malloc((size_t)c->vpkt * ISO_PACKETS);
        libusb_fill_iso_transfer(t, c->h, EP_VIDEO, buf, c->vpkt * ISO_PACKETS, ISO_PACKETS, video_cb, c, 2000);
        libusb_set_iso_packet_lengths(t, (unsigned)c->vpkt);
        t->flags = LIBUSB_TRANSFER_FREE_BUFFER;
        c->vx[i] = t;
        r = libusb_submit_transfer(t);
        if (r) logf_(c, "submit video xfer %d: %s", i, libusb_strerror(r));
        else __sync_fetch_and_add(&c->active_xfers, 1);
    }
    if (c->apkt > 0) {
        for (int i = 0; i < NUM_AUDIO_XFERS; i++) {
            struct libusb_transfer *t = libusb_alloc_transfer(ISO_PACKETS);
            unsigned char *buf = malloc((size_t)c->apkt * ISO_PACKETS);
            libusb_fill_iso_transfer(t, c->h, EP_AUDIO, buf, c->apkt * ISO_PACKETS, ISO_PACKETS, audio_cb, c, 2000);
            libusb_set_iso_packet_lengths(t, (unsigned)c->apkt);
            t->flags = LIBUSB_TRANSFER_FREE_BUFFER;
            c->ax[i] = t;
            r = libusb_submit_transfer(t);
            if (r) logf_(c, "submit audio xfer %d: %s", i, libusb_strerror(r));
            else __sync_fetch_and_add(&c->active_xfers, 1);
        }
    }
    pthread_create(&c->ev_thread, NULL, event_thread, c);
    return 0;
}

void emcap_stop(emcap_t *c)
{
    if (!c->running) return;
    if (c->v2) { v2_stop(c); return; }
    c->running = 0;
    for (int i = 0; i < NUM_VIDEO_XFERS; i++) if (c->vx[i]) libusb_cancel_transfer(c->vx[i]);
    for (int i = 0; i < NUM_AUDIO_XFERS; i++) if (c->ax[i]) libusb_cancel_transfer(c->ax[i]);
    for (int i = 0; i < 300 && c->active_xfers > 0; i++) msleep_(10);
    c->ev_run = 0;
    pthread_join(c->ev_thread, NULL);
    for (int i = 0; i < NUM_VIDEO_XFERS; i++) if (c->vx[i]) { libusb_free_transfer(c->vx[i]); c->vx[i] = NULL; }
    for (int i = 0; i < NUM_AUDIO_XFERS; i++) if (c->ax[i]) { libusb_free_transfer(c->ax[i]); c->ax[i] = NULL; }
    wr(c, R12_VINENABLE, 0x27);
    wr_bits(c, R0C_USBSUSP, 0x00, 0x10);
    libusb_set_interface_alt_setting(c->h, 0, 0);
}

static void dump_line(void *ctx, const char *line) { fprintf((FILE *)ctx, "%s\n", line); }
int emcap_dump_regs(emcap_t *c, const char *path)
{
    if (!c->v2) return -1;
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    v2_set_log_target(c);
    cxk_dump(c->cx, dump_line, f);
    fclose(f);
    return 0;
}
int emcap_attach_noinit(emcap_t *c, int pal)
{
    if (!c->v2) return -1;
    c->pal = pal;
    return cxk_attach_noinit(c->cx, pal);
}

int emcap_alive(emcap_t *c)
{
    if (!c || c->dead) return 0;
    if (c->running && c->active_xfers <= 0) return 0;
    return 1;
}

void emcap_get_stats(emcap_t *c, emcap_stats_t *out)
{
    pthread_mutex_lock(&c->smu);
    *out = c->st;
    pthread_mutex_unlock(&c->smu);
    out->active_xfers = c->active_xfers;
    out->dead = c->dead;
}

void emcap_close(emcap_t *c)
{
    if (!c) return;
    emcap_record_stop(c);
    emcap_stop(c);
    if (c->v2) {
        for (int i = 0; i < 32; i++) if (c->claimed_mask & (1u << i)) libusb_release_interface(c->h, i);
        cxk_destroy(c->cx);
        v2_set_log_target(NULL);
    }
    if (c->claimed) libusb_release_interface(c->h, 0);
    libusb_close(c->h);
    libusb_exit(c->ctx);
    free(c->frame); free(c->vq); free(c->aq);
    free(c);
}

/* Preview helper: vertical 2-tap blend so the woven interlaced frame shows no combing. */
void emcap_preview_blend(const uint8_t *src, uint8_t *dst, size_t dst_stride)
{
    for (int y = 0; y < EMCAP_HEIGHT; y++) {
        const uint8_t *a = src + (size_t)y * EMCAP_STRIDE;
        const uint8_t *b = (y + 1 < EMCAP_HEIGHT) ? a + EMCAP_STRIDE : a;
        uint8_t *d = dst + (size_t)y * dst_stride;
        for (int x = 0; x < EMCAP_STRIDE; x++) d[x] = (uint8_t)((a[x] + b[x] + 1) >> 1);
    }
}
