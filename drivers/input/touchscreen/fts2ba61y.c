// SPDX-License-Identifier: GPL-2.0-only
/*
 * STMicroelectronics FTS2BA61Y touchscreen controller, SPI interface.
 *
 * Only the touch reporting is implemented: no firmware update, gestures,
 * low power mode or calibration.
 *
 * Copyright (c) 2026 Nitescu Ion Laurentiu <me@nyl.ro>
 */

#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/input/touchscreen.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>
#include <linux/spi/spi.h>

/* Commands, written after the 0xc0 prefix */
#define FTS2_CMD_SENSE_ON		0x10
#define FTS2_CMD_SENSE_OFF		0x11
#define FTS2_CMD_READ_DEVICE_ID		0x22
#define FTS2_CMD_READ_PANEL_INFO	0x23
#define FTS2_CMD_SET_TOUCHTYPE		0x30
#define FTS2_CMD_CLEAR_EVENTS		0x62

/* Commands sent as they are */
#define FTS2_RAW_SCAN_MODE		0xa0
#define FTS2_RAW_REG_WRITE		0xfa

#define FTS2_PREFIX_WRITE		0xc0
#define FTS2_PREFIX_READ		0xd1
#define FTS2_CMD_READ_EVENTS		0x87

#define FTS2_SCAN_MODE_MS_SS		0x01

#define FTS2_TOUCHTYPE_TOUCH		BIT(0)
#define FTS2_TOUCHTYPE_PALM		BIT(5)
#define FTS2_TOUCHTYPE_WET		BIT(6)

#define FTS2_EVENT_SIZE			16
#define FTS2_MAX_EVENTS			32
#define FTS2_MAX_FINGERS		10

#define FTS2_EVENT_ID			GENMASK(1, 0)
#define FTS2_EVENT_COORDINATE		0
#define FTS2_EVENT_STATUS		1

#define FTS2_COORD_TID			GENMASK(5, 2)
#define FTS2_COORD_ACTION		GENMASK(7, 6)
#define FTS2_COORD_ACTION_PRESS		1
#define FTS2_COORD_ACTION_MOVE		2
#define FTS2_COORD_ACTION_RELEASE	3
#define FTS2_COORD_Y_LOW		GENMASK(3, 0)
#define FTS2_COORD_X_LOW		GENMASK(7, 4)
#define FTS2_COORD_PRESSURE		GENMASK(5, 0)
#define FTS2_COORD_TYPE_HIGH		GENMASK(7, 6)
#define FTS2_COORD_TYPE_LOW		GENMASK(7, 6)
#define FTS2_COORD_REMAINING		GENMASK(4, 0)

#define FTS2_TYPE_NORMAL		0
#define FTS2_TYPE_GLOVE			3
#define FTS2_TYPE_PALM			5
#define FTS2_TYPE_WET			6

#define FTS2_STATUS_TYPE		GENMASK(5, 2)
#define FTS2_STATUS_TYPE_ERROR		1
#define FTS2_STATUS_TYPE_INFO		2
#define FTS2_STATUS_ID_READY		0x00
#define FTS2_STATUS_ID_QUEUE_FULL	0x01
#define FTS2_STATUS_ID_ESD		0x02
#define FTS2_STATUS_READY_AFTER_RESET	0x10

#define FTS2_READY_TIMEOUT_MS		1000
#define FTS2_RESET_DELAY_MS		30
#define FTS2_POWER_ON_DELAY_MS		50

struct fts2ba61y {
	struct spi_device *spi;
	struct input_dev *input;
	struct touchscreen_properties prop;
	struct regulator_bulk_data supplies[2];
	struct mutex lock; /* serializes the bus accesses and the state */
	bool sensing;
	/* DMA safe buffers of the transfers */
	u8 tx[2 + FTS2_EVENT_SIZE * FTS2_MAX_EVENTS] ____cacheline_aligned;
	u8 rx[2 + FTS2_EVENT_SIZE * FTS2_MAX_EVENTS] ____cacheline_aligned;
	u8 events[FTS2_EVENT_SIZE * FTS2_MAX_EVENTS];
};

static int fts2_write(struct fts2ba61y *ts, const u8 *data, size_t len)
{
	if (len > sizeof(ts->tx))
		return -EINVAL;

	memcpy(ts->tx, data, len);

	return spi_write(ts->spi, ts->tx, len);
}

/* Commands are prefixed, unlike the raw ones, which are sent as they are. */
static int fts2_write_cmd(struct fts2ba61y *ts, u8 cmd, const u8 *data,
			  size_t len)
{
	u8 buf[8];

	if (len > sizeof(buf) - 2)
		return -EINVAL;

	buf[0] = FTS2_PREFIX_WRITE;
	buf[1] = cmd;
	memcpy(&buf[2], data, len);

	return fts2_write(ts, buf, 2 + len);
}

/*
 * Reading is a write of the command followed by a read transaction, where the
 * data comes after the prefix, two address bytes and a dummy one.
 */
static int fts2_read_cmd(struct fts2ba61y *ts, u8 cmd, u8 *data, size_t len)
{
	struct spi_transfer xfer = { };
	int ret;

	if (len > sizeof(ts->tx) - 4)
		return -EINVAL;

	ret = fts2_write_cmd(ts, cmd, NULL, 0);
	if (ret)
		return ret;

	memset(ts->tx, 0, 4 + len);
	ts->tx[0] = FTS2_PREFIX_READ;

	xfer.tx_buf = ts->tx;
	xfer.rx_buf = ts->rx;
	xfer.len = 4 + len;

	ret = spi_sync_transfer(ts->spi, &xfer, 1);
	if (ret)
		return ret;

	memcpy(data, &ts->rx[4], len);

	return 0;
}

/* Events are read with a single transaction, with one dummy byte. */
static int fts2_read_events(struct fts2ba61y *ts, u8 *data, size_t len)
{
	struct spi_transfer xfer = { };
	int ret;

	memset(ts->tx, 0, 2 + len);
	ts->tx[0] = FTS2_CMD_READ_EVENTS;

	xfer.tx_buf = ts->tx;
	xfer.rx_buf = ts->rx;
	xfer.len = 2 + len;

	ret = spi_sync_transfer(ts->spi, &xfer, 1);
	if (ret)
		return ret;

	memcpy(data, &ts->rx[2], len);

	return 0;
}

static void fts2_release_all(struct fts2ba61y *ts)
{
	unsigned int i;

	for (i = 0; i < FTS2_MAX_FINGERS; i++) {
		input_mt_slot(ts->input, i);
		input_mt_report_slot_inactive(ts->input);
	}
	input_sync(ts->input);
}

static int fts2_wait_ready(struct fts2ba61y *ts)
{
	u8 event[FTS2_EVENT_SIZE];
	int timeout = FTS2_READY_TIMEOUT_MS / 20;
	int ret;

	while (timeout--) {
		ret = fts2_read_events(ts, event, sizeof(event));
		if (ret)
			return ret;

		if (FIELD_GET(FTS2_EVENT_ID, event[0]) == FTS2_EVENT_STATUS &&
		    FIELD_GET(FTS2_STATUS_TYPE, event[0]) == FTS2_STATUS_TYPE_INFO &&
		    event[1] == FTS2_STATUS_ID_READY)
			return 0;

		msleep(20);
	}

	return -ETIMEDOUT;
}

static int fts2_reset(struct fts2ba61y *ts)
{
	static const u8 reset[] = { FTS2_RAW_REG_WRITE, 0x20, 0x00, 0x00, 0x24, 0x81 };
	int ret;

	ret = fts2_write(ts, reset, sizeof(reset));
	if (ret)
		return ret;

	msleep(FTS2_RESET_DELAY_MS);

	return fts2_wait_ready(ts);
}

static int fts2_init(struct fts2ba61y *ts)
{
	static const u8 touchtype[] = {
		FTS2_TOUCHTYPE_TOUCH | FTS2_TOUCHTYPE_PALM | FTS2_TOUCHTYPE_WET,
		0x00,
	};
	static const u8 scan_mode[] = {
		FTS2_RAW_SCAN_MODE, 0x00, FTS2_SCAN_MODE_MS_SS,
	};
	int ret;

	ret = fts2_reset(ts);
	if (ret)
		return ret;

	ret = fts2_write_cmd(ts, FTS2_CMD_CLEAR_EVENTS, NULL, 0);
	if (ret)
		return ret;

	ret = fts2_write_cmd(ts, FTS2_CMD_SET_TOUCHTYPE, touchtype,
			     sizeof(touchtype));
	if (ret)
		return ret;

	return fts2_write(ts, scan_mode, sizeof(scan_mode));
}

static void fts2_report_coordinate(struct fts2ba61y *ts, const u8 *event)
{
	unsigned int slot = FIELD_GET(FTS2_COORD_TID, event[0]);
	unsigned int action = FIELD_GET(FTS2_COORD_ACTION, event[0]);
	unsigned int type = (FIELD_GET(FTS2_COORD_TYPE_HIGH, event[6]) << 2) |
			    FIELD_GET(FTS2_COORD_TYPE_LOW, event[7]);
	unsigned int x, y;
	bool palm = type == FTS2_TYPE_PALM;

	if (slot >= FTS2_MAX_FINGERS)
		return;

	input_mt_slot(ts->input, slot);

	if (action == FTS2_COORD_ACTION_RELEASE) {
		input_mt_report_slot_inactive(ts->input);
		return;
	}

	if (action != FTS2_COORD_ACTION_PRESS && action != FTS2_COORD_ACTION_MOVE)
		return;

	if (type != FTS2_TYPE_NORMAL && type != FTS2_TYPE_GLOVE && !palm &&
	    type != FTS2_TYPE_WET)
		return;

	x = (event[1] << 4) | FIELD_GET(FTS2_COORD_X_LOW, event[3]);
	y = (event[2] << 4) | FIELD_GET(FTS2_COORD_Y_LOW, event[3]);

	input_mt_report_slot_state(ts->input, palm ? MT_TOOL_PALM : MT_TOOL_FINGER,
				   true);
	touchscreen_report_pos(ts->input, &ts->prop, x, y, true);
	input_report_abs(ts->input, ABS_MT_TOUCH_MAJOR, event[4]);
	input_report_abs(ts->input, ABS_MT_TOUCH_MINOR, event[5]);
	input_report_abs(ts->input, ABS_MT_PRESSURE,
			 max_t(u8, FIELD_GET(FTS2_COORD_PRESSURE, event[6]), 1));
}

static void fts2_handle_status(struct fts2ba61y *ts, const u8 *event)
{
	struct device *dev = &ts->spi->dev;
	unsigned int type = FIELD_GET(FTS2_STATUS_TYPE, event[0]);

	if (type == FTS2_STATUS_TYPE_ERROR) {
		if (event[1] == FTS2_STATUS_ID_QUEUE_FULL) {
			dev_warn(dev, "Event queue full\n");
			fts2_release_all(ts);
		} else if (event[1] == FTS2_STATUS_ID_ESD) {
			dev_warn(dev, "ESD detected, reinitializing\n");
			fts2_release_all(ts);
			if (fts2_init(ts))
				dev_err(dev, "Failed to reinitialize\n");
			else
				fts2_write_cmd(ts, FTS2_CMD_SENSE_ON, NULL, 0);
		}
	} else if (type == FTS2_STATUS_TYPE_INFO &&
		   event[1] == FTS2_STATUS_ID_READY &&
		   event[2] == FTS2_STATUS_READY_AFTER_RESET) {
		dev_warn(dev, "Controller reset, reinitializing\n");
		fts2_release_all(ts);
		if (fts2_init(ts))
			dev_err(dev, "Failed to reinitialize\n");
		else
			fts2_write_cmd(ts, FTS2_CMD_SENSE_ON, NULL, 0);
	}
}

static irqreturn_t fts2_irq(int irq, void *data)
{
	struct fts2ba61y *ts = data;
	unsigned int remaining, i;
	int ret;

	guard(mutex)(&ts->lock);

	/* The events have to be read, or the line stays asserted. */
	ret = fts2_read_events(ts, ts->events, FTS2_EVENT_SIZE);
	if (ret) {
		dev_err_ratelimited(&ts->spi->dev, "Failed to read events: %d\n", ret);
		return IRQ_HANDLED;
	}

	/* The queue is empty */
	if (!ts->events[0])
		return IRQ_HANDLED;

	remaining = FIELD_GET(FTS2_COORD_REMAINING, ts->events[7]);
	if (remaining >= FTS2_MAX_EVENTS) {
		dev_warn_ratelimited(&ts->spi->dev, "Event queue overflow\n");
		fts2_write_cmd(ts, FTS2_CMD_CLEAR_EVENTS, NULL, 0);
		if (ts->sensing)
			fts2_release_all(ts);
		return IRQ_HANDLED;
	}

	if (remaining) {
		ret = fts2_read_events(ts, ts->events + FTS2_EVENT_SIZE,
				       remaining * FTS2_EVENT_SIZE);
		if (ret) {
			dev_err_ratelimited(&ts->spi->dev,
					    "Failed to read events: %d\n", ret);
			return IRQ_HANDLED;
		}
	}

	if (!ts->sensing)
		return IRQ_HANDLED;

	for (i = 0; i <= remaining; i++) {
		const u8 *event = ts->events + i * FTS2_EVENT_SIZE;
		unsigned int id = FIELD_GET(FTS2_EVENT_ID, event[0]);

		if (id == FTS2_EVENT_COORDINATE)
			fts2_report_coordinate(ts, event);
		else if (id == FTS2_EVENT_STATUS)
			fts2_handle_status(ts, event);
	}

	input_mt_sync_frame(ts->input);
	input_sync(ts->input);

	return IRQ_HANDLED;
}

static int fts2_input_open(struct input_dev *input)
{
	struct fts2ba61y *ts = input_get_drvdata(input);
	int ret;

	guard(mutex)(&ts->lock);

	ret = fts2_write_cmd(ts, FTS2_CMD_SENSE_ON, NULL, 0);
	if (ret)
		return ret;

	ts->sensing = true;

	return 0;
}

static void fts2_input_close(struct input_dev *input)
{
	struct fts2ba61y *ts = input_get_drvdata(input);

	guard(mutex)(&ts->lock);

	ts->sensing = false;
	fts2_write_cmd(ts, FTS2_CMD_SENSE_OFF, NULL, 0);
}

static void fts2_power_off(void *data)
{
	struct fts2ba61y *ts = data;

	regulator_bulk_disable(ARRAY_SIZE(ts->supplies), ts->supplies);
}

static int fts2_probe(struct spi_device *spi)
{
	struct device *dev = &spi->dev;
	struct fts2ba61y *ts;
	u8 id[8], panel[11];
	int ret;

	ts = devm_kzalloc(dev, sizeof(*ts), GFP_KERNEL);
	if (!ts)
		return -ENOMEM;

	ts->spi = spi;
	mutex_init(&ts->lock);
	spi_set_drvdata(spi, ts);

	if (spi->irq <= 0)
		return dev_err_probe(dev, -EINVAL, "No interrupt\n");

	ts->supplies[0].supply = "vdd";
	ts->supplies[1].supply = "avdd";
	ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(ts->supplies), ts->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to get the supplies\n");

	ret = regulator_bulk_enable(ARRAY_SIZE(ts->supplies), ts->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to enable the supplies\n");

	ret = devm_add_action_or_reset(dev, fts2_power_off, ts);
	if (ret)
		return ret;

	msleep(FTS2_POWER_ON_DELAY_MS);

	ret = fts2_read_cmd(ts, FTS2_CMD_READ_DEVICE_ID, id, sizeof(id));
	if (ret)
		return dev_err_probe(dev, ret, "Failed to read the ID\n");
	dev_dbg(dev, "Device ID %*phN\n", (int)sizeof(id), id);

	ret = fts2_init(ts);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to initialize\n");

	ret = fts2_read_cmd(ts, FTS2_CMD_READ_PANEL_INFO, panel, sizeof(panel));
	if (ret)
		return dev_err_probe(dev, ret, "Failed to read the panel info\n");

	ts->input = devm_input_allocate_device(dev);
	if (!ts->input)
		return -ENOMEM;

	ts->input->name = "STMicroelectronics FTS2BA61Y Touchscreen";
	ts->input->id.bustype = BUS_SPI;
	ts->input->open = fts2_input_open;
	ts->input->close = fts2_input_close;
	input_set_drvdata(ts->input, ts);

	/* The first two words of the panel info are the resolution. */
	input_set_abs_params(ts->input, ABS_MT_POSITION_X, 0,
			     (panel[0] << 8 | panel[1]), 0, 0);
	input_set_abs_params(ts->input, ABS_MT_POSITION_Y, 0,
			     (panel[2] << 8 | panel[3]), 0, 0);
	input_set_abs_params(ts->input, ABS_MT_TOUCH_MAJOR, 0, 255, 0, 0);
	input_set_abs_params(ts->input, ABS_MT_TOUCH_MINOR, 0, 255, 0, 0);
	input_set_abs_params(ts->input, ABS_MT_PRESSURE, 0, 63, 0, 0);
	touchscreen_parse_properties(ts->input, true, &ts->prop);

	ret = input_mt_init_slots(ts->input, FTS2_MAX_FINGERS, INPUT_MT_DIRECT);
	if (ret)
		return ret;

	/* Sensing is off until the input device is opened */
	ret = fts2_write_cmd(ts, FTS2_CMD_SENSE_OFF, NULL, 0);
	if (ret)
		return ret;

	ret = devm_request_threaded_irq(dev, spi->irq, NULL, fts2_irq,
					IRQF_ONESHOT, dev_name(dev), ts);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to request the interrupt\n");

	return input_register_device(ts->input);
}

static const struct of_device_id fts2_of_match[] = {
	{ .compatible = "st,fts2ba61y" },
	{ }
};
MODULE_DEVICE_TABLE(of, fts2_of_match);

static const struct spi_device_id fts2_spi_id[] = {
	{ "fts2ba61y" },
	{ }
};
MODULE_DEVICE_TABLE(spi, fts2_spi_id);

static struct spi_driver fts2_driver = {
	.driver = {
		.name = "fts2ba61y",
		.of_match_table = fts2_of_match,
	},
	.probe = fts2_probe,
	.id_table = fts2_spi_id,
};
module_spi_driver(fts2_driver);

MODULE_AUTHOR("Nitescu Ion Laurentiu <me@nyl.ro>");
MODULE_DESCRIPTION("STMicroelectronics FTS2BA61Y SPI touchscreen driver");
MODULE_LICENSE("GPL");
