/* Minimal Linux-kernel compatibility layer so that the cx231xx / cx25840
 * register-programming code can be compiled as plain user-space C.
 * Hardware access is routed to functions implemented in cxglue.c (libusb). */
#ifndef KSHIM_H
#define KSHIM_H

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef signed char s8;
typedef short s16;
typedef int s32;
typedef long long s64;
typedef u8 __u8; typedef u16 __u16; typedef u32 __u32; typedef u64 __u64;
typedef s8 __s8; typedef s16 __s16; typedef s32 __s32; typedef s64 __s64;
typedef u16 __le16; typedef u32 __le32; typedef u64 __le64;
typedef u16 __be16; typedef u32 __be32;
typedef unsigned long size_t;
typedef long ssize_t;
typedef long long loff_t;
typedef unsigned int gfp_t;
typedef int atomic_t;
typedef unsigned long uintptr_t;
typedef long intptr_t;
typedef _Bool bool;
#define true 1
#define false 0
#define NULL ((void *)0)
typedef unsigned int __poll_t;
typedef u32 dma_addr_t;
typedef long time64_t;
typedef int pid_t;
typedef unsigned long ulong;
typedef unsigned int uint;

/* stdarg for printk */
typedef __builtin_va_list va_list;
#define va_start(v, l) __builtin_va_start(v, l)
#define va_end(v) __builtin_va_end(v)

/* ---- glue provided by cxglue.c ---- */
void kshim_log(int level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void kshim_msleep(unsigned int ms);
void kshim_usleep(unsigned int us);
void *kshim_zalloc(size_t n);
void kshim_free(const void *p);
void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
char *strncpy(char *d, const char *s, size_t n);
int snprintf(char *s, size_t n, const char *fmt, ...);
int strcmp(const char *a, const char *b);

/* ---- basic macros ---- */
#define __iomem
#define __user
#define __init
#define __exit
#define __maybe_unused __attribute__((unused))
#define __always_unused __attribute__((unused))
#define __packed __attribute__((packed))
#define __force
#define __must_check
#define likely(x) (x)
#define unlikely(x) (x)
#define BIT(n) (1UL << (n))
#define GENMASK(h, l) (((~0UL) << (l)) & (~0UL >> (8 * sizeof(long) - 1 - (h))))
#define BIT_ULL(n) (1ULL << (n))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define min_t(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define max_t(t, a, b) ((t)(a) > (t)(b) ? (t)(a) : (t)(b))
#define clamp(v, lo, hi) min(max(v, lo), hi)
#define clamp_val(v, lo, hi) clamp(v, lo, hi)
#define abs(x) ((x) < 0 ? -(x) : (x))
#define DIV_ROUND_UP(n, d) (((n) + (d) - 1) / (d))
#define DIV_ROUND_CLOSEST(x, d) (((x) + ((d) / 2)) / (d))
#define offsetof(t, m) __builtin_offsetof(t, m)
#define container_of(ptr, type, member) ((type *)((char *)(ptr) - offsetof(type, member)))
#define le16_to_cpu(x) ((u16)(x))
#define le32_to_cpu(x) ((u32)(x))
#define cpu_to_le16(x) ((u16)(x))
#define cpu_to_le32(x) ((u32)(x))
#define le32_to_cpup(p) (*(const u32 *)(p))
#define swab16(x) ((u16)((((x) & 0xff) << 8) | (((x) >> 8) & 0xff)))
#define do_div(n, base) ({ u32 __rem = (u32)((n) % (base)); (n) = (n) / (base); __rem; })
static inline u64 div_u64(u64 a, u32 b) { return a / b; }
static inline s64 div_s64(s64 a, s32 b) { return a / b; }
static inline u64 div64_u64(u64 a, u64 b) { return a / b; }
static inline u64 mul_u64_u32_div(u64 a, u32 m, u32 d) { return (a * m) / d; }
#define EXPORT_SYMBOL(x)
#define EXPORT_SYMBOL_GPL(x)
#define module_param(a, b, c)
#define module_param_named(a, b, c, d)
#define module_param_array(a, b, c, d)
#define MODULE_PARM_DESC(a, b)
#define MODULE_DESCRIPTION(a)
#define MODULE_AUTHOR(a)
#define MODULE_FIRMWARE(a)
#define MODULE_LICENSE(a)
#define MODULE_DEVICE_TABLE(a, b)
#define MODULE_VERSION(a)
#define module_i2c_driver(x)
#define module_init(x)
#define module_exit(x)
#define fallthrough __attribute__((fallthrough))
#define HZ 1000
#define jiffies (0UL)
#define msecs_to_jiffies(x) (x)
#define msleep(x) kshim_msleep(x)
#define mdelay(x) kshim_msleep(x)
#define udelay(x) kshim_usleep(x)
#define usleep_range(a, b) kshim_usleep(a)
#define might_sleep()
#define WARN_ON(x) (x)
#define BUG_ON(x)
#define GFP_KERNEL 0
#define GFP_ATOMIC 0
#define kzalloc(n, f) kshim_zalloc(n)
#define kmalloc(n, f) kshim_zalloc(n)
#define kcalloc(n, s, f) kshim_zalloc((n) * (s))
#define kfree(p) kshim_free(p)
#define vfree(p) kshim_free(p)
#define vmalloc(n) kshim_zalloc(n)
#define kzalloc_obj(x) kshim_zalloc(sizeof(x))
#define kzalloc_objs(x, n) kshim_zalloc(sizeof(x) * (n))
#define devm_kzalloc(d, n, f) kshim_zalloc(n)
#define devm_kzalloc_obj(d, x) kshim_zalloc(sizeof(x))
#define devm_kmalloc_array(d, n, s, f) kshim_zalloc((n) * (s))
#define IS_ERR(x) (0)
#define PTR_ERR(x) (0)
#define IS_ENABLED(x) 0
#define KBUILD_MODNAME "cx231xx"

#define EPERM 1
#define ENOENT 2
#define EINTR 4
#define EIO 5
#define ENXIO 6
#define EAGAIN 11
#define ENOMEM 12
#define EBUSY 16
#define ENODEV 19
#define EINVAL 22
#define ENOSPC 28
#define ERANGE 34
#define ENOSYS 38
#define ENODATA 61
#define ETIME 62
#define EPROTO 71
#define EOVERFLOW 75
#define EREMOTEIO 121
#define EOPNOTSUPP 95
#define ETIMEDOUT 110
#define ESHUTDOWN 108
#define ECONNRESET 104
#define ENOIOCTLCMD 515
#define ERESTARTSYS 512

/* ---- printk & friends ---- */
#define KERN_ERR "<3>"
#define KERN_WARNING "<4>"
#define KERN_INFO "<6>"
#define KERN_DEBUG "<7>"
#define KERN_CONT ""
#define printk(fmt, ...) kshim_log(6, fmt, ##__VA_ARGS__)
#define pr_err(fmt, ...) kshim_log(3, fmt, ##__VA_ARGS__)
#define pr_warn(fmt, ...) kshim_log(4, fmt, ##__VA_ARGS__)
#define pr_info(fmt, ...) kshim_log(6, fmt, ##__VA_ARGS__)
#define pr_debug(fmt, ...) do { } while (0)
#define pr_cont(fmt, ...) do { } while (0)
struct device { void *platform_data; };
#define dev_err(d, fmt, ...) kshim_log(3, fmt, ##__VA_ARGS__)
#define dev_warn(d, fmt, ...) kshim_log(4, fmt, ##__VA_ARGS__)
#define dev_info(d, fmt, ...) kshim_log(6, fmt, ##__VA_ARGS__)
#define dev_dbg(d, fmt, ...) do { } while (0)
#define dev_err_ratelimited dev_err
#define v4l_err(c, fmt, ...) kshim_log(3, fmt, ##__VA_ARGS__)
#define v4l_info(c, fmt, ...) kshim_log(6, fmt, ##__VA_ARGS__)
#define v4l_dbg(l, d, c, fmt, ...) do { } while (0)
#define v4l2_info(sd, fmt, ...) kshim_log(6, fmt, ##__VA_ARGS__)
#define v4l2_err(sd, fmt, ...) kshim_log(3, fmt, ##__VA_ARGS__)
#define v4l2_warn(sd, fmt, ...) kshim_log(4, fmt, ##__VA_ARGS__)
#define v4l2_dbg(l, d, sd, fmt, ...) do { } while (0)

/* ---- locking (single threaded for register programming) ---- */
struct mutex { int dummy; };
typedef struct { int dummy; } spinlock_t;
struct rt_mutex { int dummy; };
#define mutex_init(m)
#define mutex_lock(m)
#define mutex_unlock(m)
#define mutex_lock_interruptible(m) 0
#define DEFINE_MUTEX(m) struct mutex m
#define spin_lock_init(l)
#define spin_lock_irqsave(l, f) ((void)(f))
#define spin_unlock_irqrestore(l, f) ((void)(f))
#define atomic_set(a, v) (*(a) = (v))
#define atomic_read(a) (*(a))
#define atomic_inc(a) ((*(a))++)
#define atomic_dec(a) ((*(a))--)
typedef struct { int dummy; } wait_queue_head_t;
#define init_waitqueue_head(w)
#define wake_up_interruptible(w)
struct work_struct { void (*func)(struct work_struct *); };
struct delayed_work { int dummy; };
#define INIT_WORK(w, f) ((w)->func = (f))
struct workqueue_struct { int dummy; };
#define DEFINE_WAIT(n) int n __attribute__((unused)) = 0
#define TASK_UNINTERRUPTIBLE 2
#define create_singlethread_workqueue(n) ((struct workqueue_struct *)1)
#define prepare_to_wait(a, b, c)
#define queue_work(q, w) ((w)->func(w), 1)
#define schedule()
#define finish_wait(a, b)
#define destroy_workqueue(q)
#define wake_up(w)
#define schedule_work(w)
struct list_head { struct list_head *next, *prev; };
#define LIST_HEAD(n) struct list_head n = { &(n), &(n) }
#define INIT_LIST_HEAD(l) do { (l)->next = (l); (l)->prev = (l); } while (0)
struct kref { int dummy; };
struct timer_list { int dummy; };
struct tasklet_struct { int dummy; };
struct completion { int dummy; };
struct file { void *private_data; };
struct module { int dummy; };
#define THIS_MODULE ((struct module *)0)

/* ---- USB ---- */
#define USB_DIR_OUT 0
#define USB_DIR_IN 0x80
#define USB_TYPE_VENDOR (0x02 << 5)
#define USB_RECIP_DEVICE 0x00
#define USB_RECIP_INTERFACE 0x01
#define USB_SPEED_HIGH 3
struct usb_device { int speed; void *handle; };
struct usb_interface { int dummy; };
struct usb_device_id { u16 idVendor, idProduct; unsigned long driver_info; };
struct urb { int dummy; };
struct usb_host_endpoint { int dummy; };
#define usb_rcvctrlpipe(d, e) 0x80
#define usb_sndctrlpipe(d, e) 0x00
int kshim_usb_control_msg(struct usb_device *d, unsigned int pipe, u8 request, u8 requesttype,
                          u16 value, u16 index, void *data, u16 size, int timeout);
int kshim_usb_set_interface(struct usb_device *d, int ifnum, int alt);
#define usb_control_msg kshim_usb_control_msg
#define usb_set_interface kshim_usb_set_interface

/* ---- I2C ---- */
#define I2C_M_RD 0x0001
#define I2C_M_NOSTART 0x4000
#define I2C_FUNC_I2C 0x1
#define I2C_FUNC_SMBUS_BYTE_DATA 0x2
#define I2C_FUNC_SMBUS_EMUL 0x4
#define I2C_NAME_SIZE 20
struct i2c_msg { u16 addr; u16 flags; u16 len; u8 *buf; };
struct i2c_adapter;
struct i2c_algorithm {
    int (*master_xfer)(struct i2c_adapter *adap, struct i2c_msg *msgs, int num);
    u32 (*functionality)(struct i2c_adapter *adap);
};
struct i2c_adapter {
    const struct i2c_algorithm *algo;
    void *algo_data;
    void *priv;
    char name[48];
    struct device dev;
    int nr;
    struct module *owner;
};
struct i2c_client {
    u16 addr;
    char name[I2C_NAME_SIZE];
    struct i2c_adapter *adapter;
    void *clientdata;
    struct device dev;
};
struct i2c_device_id { char name[I2C_NAME_SIZE]; unsigned long driver_data; };
struct i2c_board_info { char type[I2C_NAME_SIZE]; u16 addr; void *platform_data; };
struct i2c_mux_core { struct i2c_adapter *adapter[2]; void *priv; };
static inline void *i2c_get_adapdata(struct i2c_adapter *a) { return a->priv; }
static inline void i2c_set_adapdata(struct i2c_adapter *a, void *d) { a->priv = d; }
static inline void *i2c_get_clientdata(const struct i2c_client *c) { return c->clientdata; }
static inline void i2c_set_clientdata(struct i2c_client *c, void *d) { c->clientdata = d; }
static inline int i2c_transfer(struct i2c_adapter *a, struct i2c_msg *m, int n) { return a->algo->master_xfer(a, m, n); }
static inline int i2c_master_send(const struct i2c_client *c, const char *buf, int count)
{
    struct i2c_msg m = { c->addr, 0, (u16)count, (u8 *)buf };
    int r = i2c_transfer(c->adapter, &m, 1);
    return r == 1 ? count : (r < 0 ? r : -EIO);
}
static inline int i2c_master_recv(const struct i2c_client *c, char *buf, int count)
{
    struct i2c_msg m = { c->addr, I2C_M_RD, (u16)count, (u8 *)buf };
    int r = i2c_transfer(c->adapter, &m, 1);
    return r == 1 ? count : (r < 0 ? r : -EIO);
}
static inline int i2c_check_functionality(struct i2c_adapter *a, u32 f) { return 1; }

/* ---- V4L2 / media minimal ---- */
#include <linux/videodev2.h>
#include <linux/v4l2-mediabus.h>
typedef u64 v4l2_std_id_k;
struct v4l2_subdev;
struct v4l2_ctrl;
struct v4l2_ctrl_ops {
    int (*g_volatile_ctrl)(struct v4l2_ctrl *ctrl);
    int (*try_ctrl)(struct v4l2_ctrl *ctrl);
    int (*s_ctrl)(struct v4l2_ctrl *ctrl);
};
struct v4l2_ctrl_handler { int error; struct v4l2_ctrl *ctrls[16]; int n; void *lock; };
struct v4l2_ctrl {
    struct v4l2_ctrl_handler *handler;
    const struct v4l2_ctrl_ops *ops;
    u32 id;
    s32 val;
    s64 minimum, maximum, default_value;
    u64 step;
    union { s32 val; } cur;
    struct v4l2_ctrl **cluster;
    unsigned int ncontrols;
    int is_new;
    void *priv;
    int flags;
};
struct v4l2_ctrl *kshim_ctrl_new_std(struct v4l2_ctrl_handler *h, const struct v4l2_ctrl_ops *ops,
                                     u32 id, s64 min, s64 max, u64 step, s64 def);
struct v4l2_ctrl *kshim_ctrl_new_custom(struct v4l2_ctrl_handler *h, const void *cfg, void *priv);
int kshim_ctrl_handler_setup(struct v4l2_ctrl_handler *h);
#define v4l2_ctrl_handler_init(h, cnt) ((h)->error = 0, (h)->n = 0)
#define v4l2_ctrl_handler_free(h)
#define v4l2_ctrl_new_std kshim_ctrl_new_std
#define v4l2_ctrl_new_custom kshim_ctrl_new_custom
#define v4l2_ctrl_handler_setup kshim_ctrl_handler_setup
#define v4l2_ctrl_cluster(n, c)
#define v4l2_ctrl_auto_cluster(n, c, m, v)
#define v4l2_ctrl_s_ctrl(c, v) ((c)->val = (v))
#define v4l2_ctrl_g_ctrl(c) ((c)->val)
#define v4l2_ctrl_activate(c, a)
#define v4l2_ctrl_grab(c, g)
struct v4l2_ctrl_config { const struct v4l2_ctrl_ops *ops; u32 id; const char *name; int type; s64 min, max; u64 step; s64 def; u32 flags; };
#define V4L2_CTRL_FLAG_VOLATILE_K 0

struct v4l2_subdev_format { u32 which; u32 pad; struct v4l2_mbus_framefmt format; };
struct v4l2_subdev_state { int dummy; };
struct v4l2_subdev_core_ops;
struct v4l2_subdev_ops;
struct v4l2_subdev {
    const struct v4l2_subdev_ops *ops;
    struct v4l2_ctrl_handler *ctrl_handler;
    void *devdata;
    void *hostdata;
    char name[52];
    u32 grp_id;
    struct device *dev;
    struct { int function; } entity;
};
static inline void *v4l2_get_subdevdata(const struct v4l2_subdev *sd) { return sd->devdata; }
static inline void v4l2_set_subdevdata(struct v4l2_subdev *sd, void *p) { sd->devdata = p; }
static inline void *v4l2_get_subdev_hostdata(const struct v4l2_subdev *sd) { return sd->hostdata; }
#define v4l2_ctrl_handler_log_status(h, n) do { } while (0)
struct v4l2_device { int dummy; };
struct video_device { int dummy; };
struct v4l2_fh { int dummy; };
struct v4l2_sliced_vbi_format_k { int dummy; };
struct v4l2_decode_vbi_line { u32 is_second_field; u8 *p; u32 line; u32 type; };
struct v4l2_subdev_io_pin_config { u32 flags; u8 pin; u8 function; u8 value; u8 strength; };
struct v4l2_subdev_ir_parameters { int dummy; };
struct vb2_queue { int dummy; };
struct vb2_buffer { int dummy; };
struct vb2_v4l2_buffer { int dummy; };
struct media_pad { unsigned long flags; int sig_type; };
struct media_device { int dummy; };
struct media_entity { int dummy; };
struct v4l2_async_subdev { int dummy; };
struct rc_dev { int dummy; };
struct rc_map { int dummy; };
struct snd_card { int dummy; };
struct snd_pcm_substream { int dummy; };
struct cx2341x_handler { int dummy; };
struct IR_i2c_init_data { int dummy; };
struct i2c_driver { int dummy; };
struct tuner_setup { int dummy; };
struct dvb_frontend { int dummy; };
struct v4l2_frequency_k { int dummy; };

#define V4L2_SUBDEV_FORMAT_TRY 0
#define V4L2_SUBDEV_FORMAT_ACTIVE 1
#define MEDIA_BUS_FMT_FIXED_K 1
#define v4l2_i2c_subdev_init(sd, client, o) do { (sd)->ops = (const void *)(o); (sd)->devdata = (client); i2c_set_clientdata((client), (sd)); } while (0)
#define media_entity_pads_init(e, n, p) 0
#define media_entity_cleanup(e)
#define MEDIA_ENT_F_ATV_DECODER 0
#define MEDIA_PAD_FL_SINK 1
#define MEDIA_PAD_FL_SOURCE 2
#define PAD_SIGNAL_ANALOG 1
#define PAD_SIGNAL_DV 2
#define PAD_SIGNAL_AUDIO 3

#define TUNER_ABSENT 4
#define TUNER_XC2028 71
#define TUNER_NXP_TDA18271 74
#define TUNER_XC5000 76
#define TUNER_SI2157 81
#define TUNER_XC5000C 82
#endif

enum { V4L2_SUBDEV_IO_PIN_DISABLE = 0, V4L2_SUBDEV_IO_PIN_OUTPUT = 1, V4L2_SUBDEV_IO_PIN_INPUT = 2, V4L2_SUBDEV_IO_PIN_SET_VALUE = 3, V4L2_SUBDEV_IO_PIN_ACTIVE_LOW = 4 };
