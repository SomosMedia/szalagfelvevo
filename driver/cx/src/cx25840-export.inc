/* ---- Szalagfelvevo glue: non-static entry points into the cx25840 driver ---- */
#include "cxdrv.h"
struct v4l2_subdev *cxd_probe(struct i2c_client *client)
{
	if (cx25840_probe(client) < 0)
		return NULL;
	return i2c_get_clientdata(client);
}
int cxd_load_fw(struct v4l2_subdev *sd) { return cx25840_load_fw(sd); }
int cxd_s_video_routing(struct v4l2_subdev *sd, u32 in) { return cx25840_s_video_routing(sd, in, 0, 0); }
int cxd_s_std(struct v4l2_subdev *sd, u64 std) { return cx25840_s_std(sd, std); }
int cxd_s_stream(struct v4l2_subdev *sd, int en) { return cx25840_s_stream(sd, en); }
int cxd_g_input_status(struct v4l2_subdev *sd, u32 *st) { return cx25840_g_input_status(sd, st); }
int cxd_querystd(struct v4l2_subdev *sd, u64 *std) { v4l2_std_id s = 0; int r = cx25840_querystd(sd, &s); *std = s; return r; }
int cxd_log_status(struct v4l2_subdev *sd) { return cx25840_log_status(sd); }
int cxd_set_fmt(struct v4l2_subdev *sd, int w, int h)
{
	struct v4l2_subdev_format f;
	memset(&f, 0, sizeof(f));
	f.which = V4L2_SUBDEV_FORMAT_ACTIVE;
	f.format.code = MEDIA_BUS_FMT_FIXED;
	f.format.width = w;
	f.format.height = h;
	return cx25840_set_fmt(sd, NULL, NULL, &f);
}
int cxd_s_ctrl(struct v4l2_subdev *sd, u32 id, s32 val)
{
	struct cx25840_state *state = to_state(sd);
	int i;
	for (i = 0; i < state->hdl.n; i++) {
		struct v4l2_ctrl *c = state->hdl.ctrls[i];
		if (c && c->id == id) {
			if (val < c->minimum) val = c->minimum;
			if (val > c->maximum) val = c->maximum;
			c->val = val; c->cur.val = val;
			return c->ops && c->ops->s_ctrl ? c->ops->s_ctrl(c) : -EINVAL;
		}
	}
	return -EINVAL;
}

void cxd_mark_initialized(struct v4l2_subdev *sd) { to_state(sd)->is_initialized = 1; }
