/* Internal API between cxglue.c and the ported Linux driver objects. */
#pragma once
struct v4l2_subdev; struct i2c_client;
struct v4l2_subdev *cxd_probe(struct i2c_client *client);
int cxd_load_fw(struct v4l2_subdev *sd);
int cxd_s_video_routing(struct v4l2_subdev *sd, unsigned int in);
int cxd_s_std(struct v4l2_subdev *sd, unsigned long long std);
int cxd_s_stream(struct v4l2_subdev *sd, int en);
int cxd_g_input_status(struct v4l2_subdev *sd, unsigned int *st);
int cxd_querystd(struct v4l2_subdev *sd, unsigned long long *std);
int cxd_log_status(struct v4l2_subdev *sd);
int cxd_set_fmt(struct v4l2_subdev *sd, int w, int h);
int cxd_s_ctrl(struct v4l2_subdev *sd, unsigned int id, int val);
void cxd_mark_initialized(struct v4l2_subdev *sd);
