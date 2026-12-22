/*
 * cxk.c - drives the ported Linux cx231xx / cx25840 code for the
 * Elgato Video Capture V2 (USB 0fd9:0037, Conexant CX23102).
 * Compiled with the kernel shim (-nostdinc -Ishim -include kshim.h).
 * The sequence mirrors cx231xx_usb_probe -> cx231xx_init_dev ->
 * cx231xx_card_setup -> v4l2 open -> start_streaming in Linux (GPL-2.0).
 */
#include "cx231xx.h"
#include "cx231xx-pcb-cfg.h"
#include "cxdrv.h"
#include "cxk.h"
#include <media/drv-intf/cx25840.h>

/* ---- board table: only the Elgato V2 entry is used ---- */
struct cx231xx_board cx231xx_boards[CX231XX_BOARD_ELGATO_VIDEO_CAPTURE_V2 + 1] = {
	[CX231XX_BOARD_ELGATO_VIDEO_CAPTURE_V2] = {
		.name = "Elgato Video Capture V2",
		.tuner_type = TUNER_ABSENT,
		.decoder = CX231XX_AVDECODER,
		.output_mode = OUT_MODE_VIP11,
		.demod_xfer_mode = 0,
		.ctl_pin_status_mask = 0xFFFFFFC4,
		.agc_analog_digital_select_gpio = 0x0c,
		.gpio_pin_status_mask = 0x4001000,
		.norm = V4L2_STD_NTSC,
		.no_alt_vanc = 1,
		.external_av = 1,
		.input = {{
			.type = CX231XX_VMUX_COMPOSITE1,
			.vmux = CX231XX_VIN_2_1,
			.amux = CX231XX_AMUX_LINE_IN,
			.gpio = NULL,
		}, {
			.type = CX231XX_VMUX_SVIDEO,
			.vmux = CX231XX_VIN_1_1 |
				(CX231XX_VIN_1_2 << 8) |
				CX25840_SVIDEO_ON,
			.amux = CX231XX_AMUX_LINE_IN,
			.gpio = NULL,
		} },
	},
};

/* ---- v4l2 control shim ---- */
struct v4l2_ctrl *kshim_ctrl_new_std(struct v4l2_ctrl_handler *h, const struct v4l2_ctrl_ops *ops,
				     u32 id, s64 min, s64 max, u64 step, s64 def)
{
	struct v4l2_ctrl *c;

	if (h->n >= (int)ARRAY_SIZE(h->ctrls))
		return NULL;
	c = kshim_zalloc(sizeof(*c));
	if (!c)
		return NULL;
	c->handler = h;
	c->ops = ops;
	c->id = id;
	c->minimum = min;
	c->maximum = max;
	c->step = step;
	c->default_value = def;
	c->val = (s32)def;
	c->cur.val = (s32)def;
	h->ctrls[h->n++] = c;
	return c;
}

struct v4l2_ctrl *kshim_ctrl_new_custom(struct v4l2_ctrl_handler *h, const void *cfg, void *priv)
{
	(void)h; (void)cfg; (void)priv;
	return NULL;
}

int kshim_ctrl_handler_setup(struct v4l2_ctrl_handler *h)
{
	int i;

	for (i = 0; i < h->n; i++) {
		struct v4l2_ctrl *c = h->ctrls[i];
		if (c && c->ops && c->ops->s_ctrl) {
			c->val = c->cur.val;
			c->ops->s_ctrl(c);
		}
	}
	return 0;
}

/* ---- device instance ---- */
struct cxk {
	struct cx231xx *dev;
	struct usb_device udev;
	struct i2c_client client;
};

static unsigned int *dup_sizes(const int *s, int n)
{
	unsigned int *a = kshim_zalloc(sizeof(unsigned int) * (n > 0 ? n : 1));
	int i;

	for (i = 0; a && i < n; i++)
		a[i] = (unsigned int)s[i];
	return a;
}

cxk_t *cxk_create(void *usb_handle, int num_interfaces)
{
	cxk_t *k = kshim_zalloc(sizeof(*k));
	struct cx231xx *dev;

	if (!k)
		return NULL;
	dev = kshim_zalloc(sizeof(*dev));
	if (!dev) {
		kshim_free(k);
		return NULL;
	}
	k->dev = dev;
	k->udev.speed = USB_SPEED_HIGH;
	k->udev.handle = usb_handle;

	/* cx231xx_usb_probe */
	snprintf(dev->name, 29, "cx231xx #0");
	dev->model = CX231XX_BOARD_ELGATO_VIDEO_CAPTURE_V2;
	dev->video_mode.alt = -1;
	dev->board = cx231xx_boards[dev->model];
	dev->interface_count = 2;
	dev->gpio_dir = 0;
	dev->gpio_val = 0;
	dev->xc_fw_load_done = 0;
	dev->has_alsa_audio = 1;
	dev->power_mode = -1;
	dev->vbi_or_sliced_cc_mode = 0;
	dev->max_iad_interface_count = (u8)num_interfaces;
	dev->mode_tv = 0;
	dev->USE_ISO = 1;

	/* cx231xx_init_dev (first part) */
	dev->udev = &k->udev;
	dev->cx231xx_read_ctrl_reg = cx231xx_read_ctrl_reg;
	dev->cx231xx_write_ctrl_reg = cx231xx_write_ctrl_reg;
	dev->cx231xx_send_usb_command = cx231xx_send_usb_command;
	dev->cx231xx_gpio_i2c_read = cx231xx_gpio_i2c_read;
	dev->cx231xx_gpio_i2c_write = cx231xx_gpio_i2c_write;

	if (initialize_cx231xx(dev) != 0) {
		kshim_log(3, "cx231xx: failed to read PCB config\n");
		kshim_free(dev);
		kshim_free(k);
		return NULL;
	}
	return k;
}

void cxk_interfaces(cxk_t *k, cxk_ifaces_t *out)
{
	struct cx231xx *dev = k->dev;

	out->video = dev->current_pcb_config.hs_config_info[0].interface_info.video_index + 1;
	out->audio = dev->current_pcb_config.hs_config_info[0].interface_info.audio_index + 1;
	out->vanc = dev->current_pcb_config.hs_config_info[0].interface_info.vanc_index + 1;
	out->hanc = dev->current_pcb_config.hs_config_info[0].interface_info.hanc_index + 1;
	out->ts1 = dev->current_pcb_config.ts1_source != 0xff ?
		dev->current_pcb_config.hs_config_info[0].interface_info.ts1_index + 1 : -1;
	out->config_info = dev->current_pcb_config.index;
}

void cxk_set_alt_sizes(cxk_t *k, int which, const int *sizes, int n, int ep)
{
	struct cx231xx *dev = k->dev;

	switch (which) {
	case CXK_VIDEO:
		dev->video_mode.alt_max_pkt_size = dup_sizes(sizes, n);
		dev->video_mode.num_alt = n;
		dev->video_mode.end_point_addr = (u16)ep;
		break;
	case CXK_AUDIO:
		dev->adev.alt_max_pkt_size = dup_sizes(sizes, n);
		dev->adev.num_alt = n;
		dev->adev.end_point_addr = (u16)ep;
		break;
	case CXK_VANC:
		dev->vbi_mode.alt_max_pkt_size = dup_sizes(sizes, n);
		dev->vbi_mode.num_alt = n;
		dev->vbi_mode.end_point_addr = (u16)ep;
		break;
	case CXK_HANC:
		dev->sliced_cc_mode.alt_max_pkt_size = dup_sizes(sizes, n);
		dev->sliced_cc_mode.num_alt = n;
		dev->sliced_cc_mode.end_point_addr = (u16)ep;
		break;
	}
}

static void cxk_afe_elgato_fix(struct cx231xx *dev);

/*
 * S-Video routing test modes (EMCAP_SVMODE, the app sets it from its "svmode"
 * default). On a sibling board (August VGB100, Linux commit d30bb4b4) S-Video
 * came out black-and-white because the chroma was taken from the wrong ADC
 * input and CX25840_SVIDEO_ON was set; the fix there was chroma VIN3_2 and no
 * SVIDEO_ON. Note: without SVIDEO_ON the cx25840 s_routing rejects the value
 * (-EINVAL, nothing written) and only the cx231xx AFE/YC setup applies.
 */
static const struct { u32 vmux; const char *desc; } cxk_svmodes[] = {
	{ CX231XX_VIN_1_1 | (CX231XX_VIN_1_2 << 8) | CX25840_SVIDEO_ON, "Y=VIN1_1 C=VIN1_2 +SVIDEO_ON (old)" },
	{ CX231XX_VIN_1_1 | (CX231XX_VIN_3_2 << 8),                     "Y=VIN1_1 C=VIN3_2" },
	{ CX231XX_VIN_1_1 | (CX231XX_VIN_3_2 << 8) | CX25840_SVIDEO_ON, "Y=VIN1_1 C=VIN3_2 +SVIDEO_ON" },
	{ CX231XX_VIN_1_1 | (CX231XX_VIN_1_2 << 8),                     "Y=VIN1_1 C=VIN1_2" },
	{ CX231XX_VIN_1_1 | (CX231XX_VIN_2_2 << 8),                     "Y=VIN1_1 C=VIN2_2" },
	{ CX231XX_VIN_2_1 | (CX231XX_VIN_1_2 << 8),                     "Y=VIN2_1 C=VIN1_2 (Y/C swapped)" },
};
#define CXK_SVMODE_DEFAULT 1

static int cxk_svmode(void)
{
	extern char *getenv(const char *);
	const char *e = getenv("EMCAP_SVMODE");
	int n = (int)(sizeof(cxk_svmodes) / sizeof(cxk_svmodes[0]));

	if (e && e[0] >= '0' && e[0] <= '9' && e[1] == 0 && e[0] - '0' < n)
		return e[0] - '0';
	return CXK_SVMODE_DEFAULT;
}

static u8 cxk_afe_rd(struct cx231xx *dev, u16 a)
{
	u32 v = 0;

	if (cx231xx_read_i2c_data(dev, AFE_DEVICE_ADDRESS, a, 2, &v, 1) < 0)
		return 0xff;
	return (u8)v;
}

static void cxk_log_afe(struct cx231xx *dev, const char *tag)
{
	u32 vc = 0, ac = 0;

	cx231xx_read_i2c_data(dev, VID_BLK_I2C_ADDRESS, 0x400, 2, &vc, 4);
	cx231xx_read_i2c_data(dev, VID_BLK_I2C_ADDRESS, 0x104, 2, &ac, 4);
	kshim_log(6, "%s: AFE 00/01/02=%02x/%02x/%02x in 28/48/68=%02x/%02x/%02x pwr 23/43/63=%02x/%02x/%02x; VID 400=%08x 104=%08x\n",
		  tag, cxk_afe_rd(dev, 0x00), cxk_afe_rd(dev, 0x01), cxk_afe_rd(dev, 0x02),
		  cxk_afe_rd(dev, 0x28), cxk_afe_rd(dev, 0x48), cxk_afe_rd(dev, 0x68),
		  cxk_afe_rd(dev, 0x23), cxk_afe_rd(dev, 0x43), cxk_afe_rd(dev, 0x63), vc, ac);
}

static void cxk_video_mux(struct cx231xx *dev, int index)
{
	int svmode = -1, rr = 0;

	if (INPUT(index)->type == CX231XX_VMUX_SVIDEO) {
		svmode = cxk_svmode();
		INPUT(index)->vmux = cxk_svmodes[svmode].vmux;
	}
	dev->video_input = index;
	dev->ctl_ainput = INPUT(index)->amux;
	cx231xx_set_video_input_mux(dev, index);
	if (dev->sd_cx25840)
		rr = cxd_s_video_routing(dev->sd_cx25840, INPUT(index)->vmux);
	cx231xx_set_audio_input(dev, dev->ctl_ainput);
	cx231xx_do_mode_ctrl_overrides(dev);
	cxk_afe_elgato_fix(dev);	/* the input mux re-runs the super-block setup */

	if (svmode >= 0) {
		/* S-Video needs ADC channel 2 (chroma) powered up and clamped like CH1 */
		u8 p2 = cxk_afe_rd(dev, 0x43);

		if (p2 != 0xff && (p2 & 0x70)) {
			cx231xx_write_i2c_data(dev, AFE_DEVICE_ADDRESS, 0x43, 2, p2 & ~0x70, 1);
			kshim_log(6, "svideo: AFE CH2 pwrdn/clamp 0x43 was %02x -> %02x\n", p2, p2 & ~0x70);
		}
		kshim_log(6, "svideo: mode %d vmux=0x%08x %s, cx25840 routing r=%d\n",
			  svmode, INPUT(index)->vmux, cxk_svmodes[svmode].desc, rr);
	} else {
		kshim_log(6, "composite: vmux=0x%08x, cx25840 routing r=%d\n", INPUT(index)->vmux, rr);
	}
	cxk_log_afe(dev, "after mux");
}

/* pal: 0 = NTSC, 1 = PAL (B/G/D/K/I), 2 = SECAM (old Hungarian / French recordings) */
static v4l2_std_id cxk_norm(int pal)
{
	return pal == 2 ? V4L2_STD_SECAM : pal ? V4L2_STD_PAL : V4L2_STD_NTSC;
}

static unsigned cxk_fmt_nibble(int pal)
{
	return pal == 2 ? 0xcu : pal ? 4u : 1u;
}

static void set_norm(struct cx231xx *dev, v4l2_std_id norm)
{
	dev->norm = norm;
	dev->width = 720;
	dev->height = (dev->norm & V4L2_STD_625_50) ? 576 : 480;
	if (dev->sd_cx25840) {
		cxd_s_std(dev->sd_cx25840, dev->norm);
		cxd_set_fmt(dev->sd_cx25840, dev->width, dev->height);
	}
	cx231xx_do_mode_ctrl_overrides(dev);
}

/*
 * Elgato Video Capture V2: the Linux super-block setup (ref_count 0x23c ->
 * AFE 0x00/0x01 = 0x42/0x3c) leaves the ADC clocking slightly off, which shows
 * up as white specks or, in the worst case, a completely torn/noisy picture.
 * Elgato's own driver leaves AFE 0x00..0x02 at be/10/2f; writing these values
 * gives a clean picture (measured on the VCR blue screen: 83 -> 0 speck pixels
 * per frame, and the noisy state -> clean).
 */
static void cxk_afe_elgato_fix(struct cx231xx *dev)
{
	extern char *getenv(const char *);
	if (getenv("EMCAP_NO_AFEFIX"))
		return;
	cx231xx_write_i2c_data(dev, AFE_DEVICE_ADDRESS, 0x00, 2, 0xbe, 1);
	cx231xx_write_i2c_data(dev, AFE_DEVICE_ADDRESS, 0x01, 2, 0x10, 1);
	cx231xx_write_i2c_data(dev, AFE_DEVICE_ADDRESS, 0x02, 2, 0x2f, 1);
}

int cxk_init(cxk_t *k, int input, int pal)
{
	struct cx231xx *dev = k->dev;
	int r;

	/* cx231xx_pre_card_setup */
	kshim_log(6, "Identified as %s (card=%d)\n", dev->board.name, dev->model);
	if (dev->board.tuner_sif_gpio >= 0)
		cx231xx_set_gpio_direction(dev, dev->board.tuner_sif_gpio, 1);
	cx231xx_set_mode(dev, CX231XX_ANALOG_MODE);

	dev->norm = dev->board.norm;

	/* cx231xx_dev_init: i2c buses, power mode, AFE, DIF bypass, I2S, pins */
	r = cx231xx_dev_init(dev);
	if (r) {
		kshim_log(3, "cx231xx_dev_init failed: %d\n", r);
		return r;
	}

	/* cx231xx_card_setup: the built-in cx25840 decoder at 0x88 on I2C_0 */
	memset(&k->client, 0, sizeof(k->client));
	k->client.addr = 0x88 >> 1;
	snprintf(k->client.name, sizeof(k->client.name), "cx25840");
	k->client.adapter = cx231xx_get_i2c_adap(dev, I2C_0);
	dev->sd_cx25840 = cxd_probe(&k->client);
	if (!dev->sd_cx25840) {
		kshim_log(3, "cx25840 decoder not found\n");
		return -ENODEV;
	}
	cxd_load_fw(dev->sd_cx25840);		/* reset + firmware upload (~seconds) */

	/* cx231xx_config_i2c */
	cxd_s_stream(dev->sd_cx25840, 1);

	dev->width = 720;
	dev->height = 480;
	dev->interlaced = 0;
	dev->video_input = 0;

	/* cx231xx_register_analog_devices: default input, then the wanted norm */
	cxk_video_mux(dev, 0);
	set_norm(dev, cxk_norm(pal));
	if (input)
		cxk_video_mux(dev, input);

	/* v4l2 open */
	cx231xx_set_power_mode(dev, POLARIS_AVMODE_ENXTERNAL_AV);
	cxd_s_stream(dev->sd_cx25840, 1);
	cxk_afe_elgato_fix(dev);
	cxk_log_afe(dev, "init done");
	return 0;
}

int cxk_set_input(cxk_t *k, int input)
{
	if (input < 0 || input > 1)
		return -EINVAL;
	cxk_video_mux(k->dev, input);
	return 0;
}

/* Switch the colour system at run time (PAL <-> SECAM). Re-routes the input so
 * the cx25840 input_change() steps for the new standard run too. */
int cxk_set_norm(cxk_t *k, int pal)
{
	struct cx231xx *dev = k->dev;
	if (!dev->sd_cx25840)
		return -ENODEV;
	kshim_log(6, "cxk: colour system -> %s\n", pal == 2 ? "SECAM" : pal ? "PAL" : "NTSC");
	set_norm(dev, cxk_norm(pal));
	cxk_video_mux(dev, dev->video_input);
	return 0;
}

int cxk_set_picture(cxk_t *k, int brightness, int contrast, int saturation, int hue)
{
	struct v4l2_subdev *sd = k->dev->sd_cx25840;

	if (!sd)
		return -ENODEV;
	cxd_s_ctrl(sd, V4L2_CID_BRIGHTNESS, brightness);
	cxd_s_ctrl(sd, V4L2_CID_CONTRAST, contrast);
	cxd_s_ctrl(sd, V4L2_CID_SATURATION, saturation);
	cxd_s_ctrl(sd, V4L2_CID_HUE, hue);
	return 0;
}

int cxk_signal(cxk_t *k, unsigned int *status)
{
	u32 st = 0;
	int r;

	if (!k || !k->dev || !k->dev->sd_cx25840)
		return -ENODEV;
	r = cxd_g_input_status(k->dev->sd_cx25840, &st);
	if (status)
		*status = st;
	if (r < 0)
		return r;
	return (st & V4L2_IN_ST_NO_SIGNAL) ? 0 : 1;
}

int cxk_width(cxk_t *k) { return k->dev->width; }
int cxk_height(cxk_t *k) { return k->dev->height; }

/* start_streaming: alt setting, then the bridge capture enable */
int cxk_video_start(cxk_t *k, int *pkt_size, int *ep)
{
	struct cx231xx *dev = k->dev;
	int r;

	dev->mode_tv = 0;
	r = cx231xx_set_video_alternate(dev);
	if (r < 0)
		return r;
	*pkt_size = dev->video_mode.max_pkt_size;
	/* cx231xx_init_isoc picks 0x84 in analog mode */
	*ep = 0x84;
	return 0;
}

int cxk_video_capture(cxk_t *k, int on)
{
	struct cx231xx *dev = k->dev;
	int r = cx231xx_capture_start(dev, on, Raw_Video);

	if (dev->sd_cx25840)
		cxd_s_stream(dev->sd_cx25840, on);
	return r;
}

int cxk_audio_start(cxk_t *k, int *pkt_size, int *ep)
{
	struct cx231xx *dev = k->dev;
	int r = cx231xx_set_alt_setting(dev, INDEX_AUDIO, 1);

	if (r < 0)
		return r;
	*pkt_size = dev->adev.max_pkt_size;
	*ep = dev->adev.end_point_addr;
	return cx231xx_capture_start(dev, 1, Audio);
}

int cxk_audio_stop(cxk_t *k)
{
	struct cx231xx *dev = k->dev;

	cx231xx_capture_start(dev, 0, Audio);
	return cx231xx_set_alt_setting(dev, INDEX_AUDIO, 0);
}

int cxk_video_stop(cxk_t *k)
{
	struct cx231xx *dev = k->dev;
	int r = cxk_video_capture(k, 0);
	int ifc = dev->current_pcb_config.hs_config_info[0].interface_info.video_index + 1;

	dev->video_mode.alt = 0;
	usb_set_interface(dev->udev, ifc, 0);
	return r;
}

void cxk_log_status(cxk_t *k)
{
	if (k->dev->sd_cx25840)
		cxd_log_status(k->dev->sd_cx25840);
}

void cxk_destroy(cxk_t *k)
{
	if (!k)
		return;
	kshim_free(k->dev);
	kshim_free(k);
}

/* The CX23102 has no IR block used here (the Elgato has no remote). */
int cx25840_ir_probe(struct v4l2_subdev *sd) { (void)sd; return 0; }
int cx25840_ir_log_status(struct v4l2_subdev *sd) { (void)sd; return 0; }

/* ---- diagnostics: attach without touching the hardware, and dump registers ---- */
static void setup_bus_structs(struct cx231xx *dev)
{
	int i;

	for (i = 0; i < 3; i++) {
		dev->i2c_bus[i].nr = i;
		dev->i2c_bus[i].dev = dev;
		dev->i2c_bus[i].i2c_period = I2C_SPEED_100K;
		dev->i2c_bus[i].i2c_nostop = 0;
		dev->i2c_bus[i].i2c_reserve = 0;
		cx231xx_i2c_register(&dev->i2c_bus[i]);
	}
}

/*
 * The chip keeps its configuration as long as it has USB power, and the
 * Linux init sequence is not idempotent: running it on an already
 * configured CX23102 leaves the decoder in a broken (noisy, torn) state.
 * After power-up the video block registers 0x100..0x120 read as zero; any
 * driver (ours or Elgato's) sets them.
 */
int cxk_is_configured(cxk_t *k, int pal)
{
	struct cx231xx *dev = k->dev;
	u32 v;
	int a, r;

	if (!dev->i2c_bus[0].dev)
		setup_bus_structs(dev);
	/* VID 0x400 bits 3:0 = video format (0 = auto after power-up, 1 = NTSC-M,
	 * 4 = PAL-BDGHI). Our init always sets it explicitly; a chip still on auto
	 * (or on the other norm) was never set up by us -> needs a full init.
	 * (Seen on a 2nd unit: VID 0x100-0x120 non-zero but 0x400 = e020 -> stripes.) */
	v = 0;
	r = cx231xx_read_i2c_data(dev, VID_BLK_I2C_ADDRESS, 0x400, 2, &v, 4);
	if (r < 0)
		return r;
	/* 50 Hz: PAL (4) and SECAM (0xc) are both ours; the wanted one is set after
	 * the warm attach (cxk_set_norm), never by a second full init. */
	if (!(pal ? ((v & 0xf) == 4u || (v & 0xf) == 0xcu) : (v & 0xf) == 1u)) {
		kshim_log(6, "cxk: VID 400=%08x (format %u) -> not configured for %s\n", v, v & 0xf, pal ? "PAL/SECAM" : "NTSC");
		return 0;
	}
	for (a = 0x100; a <= 0x120; a += 4) {
		v = 0;
		r = cx231xx_read_i2c_data(dev, VID_BLK_I2C_ADDRESS, a, 2, &v, 4);
		if (r < 0)
			return r;
		if (v)
			return 1;
	}
	return 0;
}

/* Attach to a chip that is already configured: no register writes except the
 * decoder probe's picture controls, so the existing (good) setup is kept. */
int cxk_attach_warm(cxk_t *k, int input, int pal)
{
	struct cx231xx *dev = k->dev;

	if (!dev->i2c_bus[0].dev)
		setup_bus_structs(dev);
	dev->norm = cxk_norm(pal);
	dev->width = 720;
	dev->height = pal ? 576 : 480;
	dev->interlaced = 0;
	dev->video_input = input;
	memset(&k->client, 0, sizeof(k->client));
	k->client.addr = 0x88 >> 1;
	snprintf(k->client.name, sizeof(k->client.name), "cx25840");
	k->client.adapter = cx231xx_get_i2c_adap(dev, I2C_0);
	dev->sd_cx25840 = cxd_probe(&k->client);
	if (!dev->sd_cx25840)
		return -ENODEV;
	cxd_mark_initialized(dev->sd_cx25840);
	cxk_afe_elgato_fix(dev);	/* also heals a chip set up by an older version */
	{
		u32 v = 0;
		if (cx231xx_read_i2c_data(dev, VID_BLK_I2C_ADDRESS, 0x400, 2, &v, 4) >= 0 &&
		    (v & 0xf) != cxk_fmt_nibble(pal)) {
			kshim_log(6, "cxk: warm chip on format %u, switching colour system\n", v & 0xf);
			set_norm(dev, cxk_norm(pal));
		}
	}
	return 0;
}

/* raw 32-bit access to the video block (cx25840 core) registers */
int cxk_vid_read(cxk_t *k, unsigned addr, unsigned *val)
{
	u32 v = 0;
	int r = cx231xx_read_i2c_data(k->dev, VID_BLK_I2C_ADDRESS, addr, 2, &v, 4);
	if (val) *val = v;
	return r < 0 ? r : 0;
}

int cxk_vid_write(cxk_t *k, unsigned addr, unsigned val)
{
	int r = cx231xx_write_i2c_data(k->dev, VID_BLK_I2C_ADDRESS, addr, 2, val, 4);
	return r < 0 ? r : 0;
}

int cxk_afe_write(cxk_t *k, unsigned addr, unsigned val)
{
	int r = cx231xx_write_i2c_data(k->dev, AFE_DEVICE_ADDRESS, addr, 2, val & 0xff, 1);
	return r < 0 ? r : 0;
}

int cxk_ctl_write(cxk_t *k, unsigned addr, unsigned val)
{
	u8 b[4] = { val & 0xff, (val >> 8) & 0xff, (val >> 16) & 0xff, (val >> 24) & 0xff };
	int r = cx231xx_write_ctrl_reg(k->dev, VRT_SET_REGISTER, addr, b, 4);
	return r < 0 ? r : 0;
}

int cxk_attach_noinit(cxk_t *k, int pal)
{
	struct cx231xx *dev = k->dev;

	setup_bus_structs(dev);
	dev->norm = cxk_norm(pal);
	dev->width = 720;
	dev->height = pal ? 576 : 480;
	return 0;
}

void cxk_dump(cxk_t *k, void (*out)(void *ctx, const char *line), void *ctx)
{
	struct cx231xx *dev = k->dev;
	char line[160];
	u32 v;
	u8 b[4];
	int a, r;

	if (!dev->i2c_bus[0].dev)
		setup_bus_structs(dev);
	for (a = 0; a < 0x400; a += 4) {
		memset(b, 0, 4);
		r = cx231xx_read_ctrl_reg(dev, VRT_GET_REGISTER, a, b, 4);
		snprintf(line, sizeof(line), "CTL %03x = %02x%02x%02x%02x%s", a, b[3], b[2], b[1], b[0], r < 0 ? " ERR" : "");
		out(ctx, line);
	}
	for (a = 0; a < 0xa00; a += 4) {
		v = 0;
		r = cx231xx_read_i2c_data(dev, VID_BLK_I2C_ADDRESS, a, 2, &v, 4);
		snprintf(line, sizeof(line), "VID %03x = %08x%s", a, v, r < 0 ? " ERR" : "");
		out(ctx, line);
	}
	for (a = 0; a < 0x100; a++) {
		v = 0;
		r = cx231xx_read_i2c_data(dev, AFE_DEVICE_ADDRESS, a, 2, &v, 1);
		snprintf(line, sizeof(line), "AFE %03x = %02x%s", a, v & 0xff, r < 0 ? " ERR" : "");
		out(ctx, line);
	}
	for (a = 0; a < 0x40; a++) {
		v = 0;
		r = cx231xx_read_i2c_data(dev, I2S_BLK_DEVICE_ADDRESS, a, 1, &v, 1);
		snprintf(line, sizeof(line), "I2S %03x = %02x%s", a, v & 0xff, r < 0 ? " ERR" : "");
		out(ctx, line);
	}
}
