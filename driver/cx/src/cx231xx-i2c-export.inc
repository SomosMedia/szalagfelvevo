/* ---- Szalagfelvevo glue: i2c bus registration without the kernel i2c core ---- */
int cx231xx_i2c_register(struct cx231xx_i2c *bus)
{
	struct cx231xx *dev = bus->dev;

	if (!dev->cx231xx_send_usb_command)
		return -EINVAL;
	memset(&bus->i2c_adap, 0, sizeof(bus->i2c_adap));
	bus->i2c_adap.algo = &cx231xx_algo;
	snprintf(bus->i2c_adap.name, sizeof(bus->i2c_adap.name), "cx231xx-%d", bus->nr);
	bus->i2c_adap.algo_data = bus;
	i2c_set_adapdata(&bus->i2c_adap, &dev->v4l2_dev);
	bus->i2c_rc = 0;
	return 0;
}

void cx231xx_do_i2c_scan(struct cx231xx *dev, int i2c_port) { (void)dev; (void)i2c_port; }

/* Master 1 is switched between port 1 and port 3 before each transfer. */
struct cxmux_adap { struct i2c_adapter adap; struct cx231xx *dev; int chan; };
static int cxmux_xfer(struct i2c_adapter *a, struct i2c_msg *msgs, int num)
{
	struct cxmux_adap *m = (struct cxmux_adap *)a;
	cx231xx_enable_i2c_port_3(m->dev, m->chan);
	return cx231xx_i2c_xfer(&m->dev->i2c_bus[1].i2c_adap, msgs, num);
}
static const struct i2c_algorithm cxmux_algo = { .master_xfer = cxmux_xfer, .functionality = functionality };

int cx231xx_i2c_mux_create(struct cx231xx *dev)
{
	int i;
	dev->muxc = kshim_zalloc(sizeof(*dev->muxc));
	if (!dev->muxc)
		return -ENOMEM;
	dev->muxc->priv = dev;
	for (i = 0; i < 2; i++) {
		struct cxmux_adap *m = kshim_zalloc(sizeof(*m));
		if (!m)
			return -ENOMEM;
		m->adap.algo = &cxmux_algo;
		m->adap.algo_data = &dev->i2c_bus[1];
		m->dev = dev;
		m->chan = i;
		dev->muxc->adapter[i] = &m->adap;
	}
	return 0;
}
int cx231xx_i2c_mux_register(struct cx231xx *dev, int mux_no) { (void)dev; (void)mux_no; return 0; }

struct i2c_adapter *cx231xx_get_i2c_adap(struct cx231xx *dev, int i2c_port)
{
	switch (i2c_port) {
	case I2C_0: return &dev->i2c_bus[0].i2c_adap;
	case I2C_1: return &dev->i2c_bus[1].i2c_adap;
	case I2C_2: return &dev->i2c_bus[2].i2c_adap;
	case I2C_1_MUX_1: return dev->muxc ? dev->muxc->adapter[0] : &dev->i2c_bus[1].i2c_adap;
	case I2C_1_MUX_3: return dev->muxc ? dev->muxc->adapter[1] : &dev->i2c_bus[1].i2c_adap;
	default: return &dev->i2c_bus[0].i2c_adap;
	}
}
