/* Plain-C interface to cxk.c (usable from libc/libusb code). */
#ifndef CXK_H
#define CXK_H
typedef struct cxk cxk_t;
typedef struct { int video, audio, vanc, hanc, ts1, config_info; } cxk_ifaces_t;
enum { CXK_VIDEO = 0, CXK_AUDIO = 1, CXK_VANC = 2, CXK_HANC = 3 };

cxk_t *cxk_create(void *usb_handle, int num_interfaces);
void cxk_interfaces(cxk_t *k, cxk_ifaces_t *out);
void cxk_set_alt_sizes(cxk_t *k, int which, const int *sizes, int n, int ep);
int cxk_init(cxk_t *k, int input, int pal);
int cxk_set_input(cxk_t *k, int input);
int cxk_set_norm(cxk_t *k, int pal);
int cxk_set_picture(cxk_t *k, int brightness, int contrast, int saturation, int hue);
int cxk_signal(cxk_t *k, unsigned int *status);
int cxk_width(cxk_t *k);
int cxk_height(cxk_t *k);
int cxk_video_start(cxk_t *k, int *pkt_size, int *ep);
int cxk_video_capture(cxk_t *k, int on);
int cxk_video_stop(cxk_t *k);
int cxk_audio_start(cxk_t *k, int *pkt_size, int *ep);
int cxk_audio_stop(cxk_t *k);
void cxk_log_status(cxk_t *k);
void cxk_destroy(cxk_t *k);

/* diagnostics */
int cxk_attach_noinit(cxk_t *k, int pal);
int cxk_is_configured(cxk_t *k, int pal);
int cxk_attach_warm(cxk_t *k, int input, int pal);
int cxk_vid_read(cxk_t *k, unsigned addr, unsigned *val);
int cxk_vid_write(cxk_t *k, unsigned addr, unsigned val);
int cxk_ctl_write(cxk_t *k, unsigned addr, unsigned val);
int cxk_afe_write(cxk_t *k, unsigned addr, unsigned val);
void cxk_dump(cxk_t *k, void (*out)(void *ctx, const char *line), void *ctx);
#endif
