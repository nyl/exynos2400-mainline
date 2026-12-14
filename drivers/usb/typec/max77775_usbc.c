// SPDX-License-Identifier: GPL-2.0
/*
 * Maxim MAX77775 / MAX77705 USBC Type-C & USB-PD controller driver
 *
 * Interfaces with the MAX77775 USBC subdevice (I2C 0x25) to handle Type-C
 * attach/detach, USB host/device role switching, OTG 5V VBUS boost, and
 * USB-PD / BC1.2 input current negotiation with max77705-charger.
 */

#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/interrupt.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/power_supply.h>
#include <linux/property.h>
#include <linux/regulator/consumer.h>
#include <linux/unaligned.h>
#include <linux/usb/pd.h>
#include <linux/usb/role.h>
#include <linux/usb/typec.h>
#include <linux/workqueue.h>

#define MAX77775_USBC_I2C_ADDR		0x25

#define REG_UIC_FW_REV			0x01
#define REG_UIC_INT			0x02
#define REG_CC_INT			0x03
#define REG_PD_INT			0x04
#define REG_VDM_INT			0x05
#define REG_SPR_INT			0x06

#define REG_USBC_STATUS1		0x08
#define REG_USBC_STATUS2		0x09
#define REG_BC_STATUS			0x0a
#define REG_FW_REV2			0x0b
#define REG_CC_STATUS1			0x0c
#define REG_CC_STATUS2			0x0d
#define REG_PD_STATUS1			0x0e
#define REG_PD_STATUS2			0x0f
#define REG_PRODUCT_ID			0x10

#define REG_UIC_INT_M			0x11
#define REG_CC_INT_M			0x12
#define REG_PD_INT_M			0x13

#define REG_OPCODE_WRITE		0x21
#define REG_OPCODE_WRITE_END		0x41
#define REG_OPCODE_READ			0x51
#define REG_OPCODE_READ_DATA		0x52

#define UIC_INT_APCMD			BIT(7)

#define CC_INT_CCPINSTAT		BIT(4)
#define CC_INT_CCISTAT			BIT(5)
#define CC_INT_CCSTAT			BIT(7)

#define PD_INT_PDMSG			BIT(4)
#define PD_INT_PSRDY			BIT(5)
#define PD_INT_DATAROLE			BIT(6)

#define CC_STAT_MASK			GENMASK(2, 0)
#define CC_STAT_NO_CONN			0
#define CC_STAT_SINK			1
#define CC_STAT_SOURCE			2
#define CC_STAT_AUDIO_ACC		3

#define CC_RP_MASK			GENMASK(5, 3)
#define BC_CHGTYP_MASK			GENMASK(1, 0)
#define BC_CHGTYP_NONE			0
#define BC_CHGTYP_SDP			1
#define BC_CHGTYP_CDP			2
#define BC_CHGTYP_DCP			3

#define PD_STATUS2_PSRDY		BIT(4)
#define PD_STATUS2_DATA_ROLE		BIT(7)

#define OPCODE_CHECK_PDO		0x30
#define OPCODE_SELECT_PDO		0x32
#define OPCODE_MAX_PAYLOAD		32
#define OPCODE_TIMEOUT_MS		500

#define MAX_PDO_VOLT_MV			9000

struct max77775_usbc {
	struct device *dev;
	struct i2c_client *i2c;
	int irq;

	struct typec_port *port;
	struct typec_partner *partner;
	struct usb_role_switch *role_sw;
	struct regulator *vbus;

	struct mutex op_lock;
	struct completion op_done;
	struct work_struct pd_work;

	int cc_state;
	int data_role;
	bool vbus_on;
	bool pd_checked;
	int selected_pdo;
};

static int max77775_usbc_read(struct max77775_usbc *usbc, u8 reg, u8 *val, size_t len)
{
	int ret;

	ret = i2c_smbus_read_i2c_block_data(usbc->i2c, reg, len, val);
	if (ret < 0)
		return ret;
	return ret == len ? 0 : -EIO;
}

static int max77775_usbc_write_reg(struct max77775_usbc *usbc, u8 reg, u8 val)
{
	return i2c_smbus_write_byte_data(usbc->i2c, reg, val);
}

static int max77775_usbc_opcode_xfer(struct max77775_usbc *usbc, u8 opcode,
				     const u8 *tx, size_t tx_len,
				     u8 *rx, size_t rx_len)
{
	u8 buf[OPCODE_MAX_PAYLOAD + 1];
	int ret;

	if (tx_len > OPCODE_MAX_PAYLOAD || rx_len > OPCODE_MAX_PAYLOAD)
		return -EINVAL;

	mutex_lock(&usbc->op_lock);
	reinit_completion(&usbc->op_done);

	buf[0] = opcode;
	if (tx_len)
		memcpy(&buf[1], tx, tx_len);

	ret = i2c_smbus_write_i2c_block_data(usbc->i2c, REG_OPCODE_WRITE,
					     tx_len + 1, buf);
	if (ret < 0)
		goto out;

	if (tx_len < OPCODE_MAX_PAYLOAD) {
		ret = max77775_usbc_write_reg(usbc, REG_OPCODE_WRITE_END, 0);
		if (ret < 0)
			goto out;
	}

	if (!wait_for_completion_timeout(&usbc->op_done,
					 msecs_to_jiffies(OPCODE_TIMEOUT_MS))) {
		ret = -ETIMEDOUT;
		goto out;
	}

	if (rx && rx_len) {
		u8 echo;

		ret = max77775_usbc_read(usbc, REG_OPCODE_READ, &echo, 1);
		if (ret)
			goto out;
		ret = max77775_usbc_read(usbc, REG_OPCODE_READ_DATA, rx, rx_len);
	}
out:
	mutex_unlock(&usbc->op_lock);
	return ret;
}

static void max77775_usbc_set_input_current(struct max77775_usbc *usbc, int ua)
{
	struct power_supply *psy;
	union power_supply_propval val = { .intval = ua };
	int ret;

	psy = power_supply_get_by_name("max77705-charger");
	if (!psy)
		return;

	ret = power_supply_set_property(psy, POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,
					&val);
	if (ret)
		dev_dbg(usbc->dev, "failed to set input current %d uA: %d\n", ua, ret);
	power_supply_put(psy);
}

static void max77775_usbc_set_vbus(struct max77775_usbc *usbc, bool enable)
{
	int ret;

	if (!usbc->vbus || usbc->vbus_on == enable)
		return;

	ret = enable ? regulator_enable(usbc->vbus) : regulator_disable(usbc->vbus);
	if (ret)
		dev_err(usbc->dev, "failed to %s OTG VBUS: %d\n",
			enable ? "enable" : "disable", ret);
	else
		usbc->vbus_on = enable;
}

static void max77775_usbc_set_role(struct max77775_usbc *usbc, enum usb_role role)
{
	if (usbc->role_sw)
		usb_role_switch_set_role(usbc->role_sw, role);

	if (role == USB_ROLE_HOST)
		typec_set_data_role(usbc->port, TYPEC_HOST);
	else if (role == USB_ROLE_DEVICE)
		typec_set_data_role(usbc->port, TYPEC_DEVICE);
}

static void max77775_usbc_pd_work(struct work_struct *work)
{
	struct max77775_usbc *usbc = container_of(work, struct max77775_usbc, pd_work);
	u8 rx[31];
	u8 avail_pdos, cur_pdo;
	int best_pdo = 0, best_power_mw = 0, best_curr_ma = 0, best_volt_mv = 0;
	int ret, i;

	ret = max77775_usbc_opcode_xfer(usbc, OPCODE_CHECK_PDO, NULL, 0,
					rx, sizeof(rx));
	if (ret) {
		dev_dbg(usbc->dev, "CHECK_PDO failed: %d\n", ret);
		return;
	}

	avail_pdos = rx[0] & 0x7;
	cur_pdo = (rx[0] >> 3) & 0x7;
	if (!avail_pdos || avail_pdos > 7)
		return;

	for (i = 1; i <= avail_pdos; i++) {
		u32 pdo = get_unaligned_le32(&rx[1 + (i - 1) * 4]);
		int type = (pdo >> 30) & 0x3;
		int volt_mv, curr_ma, power_mw;

		if (type != 0)
			continue;

		volt_mv = ((pdo >> 10) & 0x3ff) * 50;
		curr_ma = (pdo & 0x3ff) * 10;
		if (volt_mv > MAX_PDO_VOLT_MV || curr_ma <= 0)
			continue;

		power_mw = (volt_mv * curr_ma) / 1000;
		if (power_mw > best_power_mw) {
			best_power_mw = power_mw;
			best_pdo = i;
			best_curr_ma = curr_ma;
			best_volt_mv = volt_mv;
		}
	}

	if (!best_pdo)
		return;

	dev_info(usbc->dev, "PD PDOs=%u cur=%u best=%d (%dmV %dmA)\n",
		 avail_pdos, cur_pdo, best_pdo, best_volt_mv, best_curr_ma);

	if (best_pdo != cur_pdo && best_pdo != usbc->selected_pdo) {
		u8 sel = best_pdo;

		ret = max77775_usbc_opcode_xfer(usbc, OPCODE_SELECT_PDO,
						&sel, 1, NULL, 0);
		if (!ret)
			usbc->selected_pdo = best_pdo;
	}

	if (cur_pdo > 0) {
		usbc->pd_checked = true;
		typec_set_pwr_opmode(usbc->port, TYPEC_PWR_MODE_PD);
		max77775_usbc_set_input_current(usbc, best_curr_ma * 1000);
	}
}

static void max77775_usbc_update_sink_current(struct max77775_usbc *usbc,
					      u8 cc_stat1, u8 bc_stat)
{
	int ua = 500000;

	switch (bc_stat & BC_CHGTYP_MASK) {
	case BC_CHGTYP_CDP:
	case BC_CHGTYP_DCP:
		ua = 1500000;
		break;
	case BC_CHGTYP_SDP:
	default:
		switch ((cc_stat1 & CC_RP_MASK) >> 3) {
		case 2:
			ua = 1500000;
			break;
		case 3:
			ua = 3000000;
			break;
		default:
			ua = 900000;
			break;
		}
		break;
	}

	max77775_usbc_set_input_current(usbc, ua);
}

static void max77775_usbc_sync_state(struct max77775_usbc *usbc, u8 pd_int)
{
	u8 status[8];
	u8 cc_stat, bc_stat, cc_stat1, pd_stat2;
	int ret;

	ret = max77775_usbc_read(usbc, REG_USBC_STATUS1, status, sizeof(status));
	if (ret)
		return;

	bc_stat = status[REG_BC_STATUS - REG_USBC_STATUS1];
	cc_stat1 = status[REG_CC_STATUS1 - REG_USBC_STATUS1];
	pd_stat2 = status[REG_PD_STATUS2 - REG_USBC_STATUS1];
	cc_stat = cc_stat1 & CC_STAT_MASK;

	if (cc_stat == CC_STAT_NO_CONN) {
		if (usbc->cc_state != CC_STAT_NO_CONN) {
			dev_info(usbc->dev, "Type-C detached\n");
			if (!IS_ERR_OR_NULL(usbc->partner)) {
				typec_unregister_partner(usbc->partner);
				usbc->partner = NULL;
			}
			max77775_usbc_set_vbus(usbc, false);
			max77775_usbc_set_role(usbc, USB_ROLE_NONE);
			typec_set_pwr_opmode(usbc->port, TYPEC_PWR_MODE_USB);
			usbc->selected_pdo = 0;
			usbc->pd_checked = false;
			usbc->data_role = -1;
			usbc->cc_state = CC_STAT_NO_CONN;
		}
		return;
	}

	if (!usbc->partner) {
		struct typec_partner_desc desc = {
			.usb_pd = !!(pd_stat2 & PD_STATUS2_PSRDY),
		};

		usbc->partner = typec_register_partner(usbc->port, &desc);
		if (IS_ERR(usbc->partner))
			usbc->partner = NULL;
	}

	if (cc_stat == CC_STAT_SOURCE) {
		if (usbc->cc_state != CC_STAT_SOURCE)
			dev_info(usbc->dev, "Type-C SOURCE attached (OTG Host)\n");
		usbc->cc_state = CC_STAT_SOURCE;
		typec_set_pwr_role(usbc->port, TYPEC_SOURCE);
		max77775_usbc_set_vbus(usbc, true);
		max77775_usbc_set_role(usbc, USB_ROLE_HOST);
		return;
	}

	if (cc_stat == CC_STAT_SINK) {
		int dr = !!(pd_stat2 & PD_STATUS2_DATA_ROLE);

		if (usbc->cc_state != CC_STAT_SINK)
			dev_info(usbc->dev, "Type-C SINK attached (bc=0x%02x cc1=0x%02x pd2=0x%02x)\n",
				 bc_stat, cc_stat1, pd_stat2);
		usbc->cc_state = CC_STAT_SINK;
		max77775_usbc_set_vbus(usbc, false);
		typec_set_pwr_role(usbc->port, TYPEC_SINK);

		if (usbc->data_role != dr) {
			usbc->data_role = dr;
			max77775_usbc_set_role(usbc, dr ? USB_ROLE_HOST : USB_ROLE_DEVICE);
		}

		if (((pd_stat2 & PD_STATUS2_PSRDY) && !usbc->pd_checked) ||
		    (pd_int & (PD_INT_PDMSG | PD_INT_PSRDY)))
			schedule_work(&usbc->pd_work);
		else if (!(pd_stat2 & PD_STATUS2_PSRDY))
			max77775_usbc_update_sink_current(usbc, cc_stat1, bc_stat);
	}
}

static irqreturn_t max77775_usbc_irq_handler(int irq, void *data)
{
	struct max77775_usbc *usbc = data;
	u8 ints[5];
	int ret;

	ret = max77775_usbc_read(usbc, REG_UIC_INT, ints, sizeof(ints));
	if (ret)
		return IRQ_NONE;

	if (ints[0] & UIC_INT_APCMD)
		complete(&usbc->op_done);

	max77775_usbc_sync_state(usbc, ints[2]);

	return IRQ_HANDLED;
}

static const struct typec_operations max77775_typec_ops = {
};

static int max77775_usbc_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct i2c_client *parent_i2c = to_i2c_client(dev->parent);
	struct fwnode_handle *fwnode;
	struct max77775_usbc *usbc;
	struct typec_capability cap = { };
	u8 fw_rev = 0, fw_rev2 = 0, prod_id = 0;
	int ret;

	usbc = devm_kzalloc(dev, sizeof(*usbc), GFP_KERNEL);
	if (!usbc)
		return -ENOMEM;

	usbc->dev = dev;
	usbc->cc_state = -1;
	usbc->data_role = -1;
	mutex_init(&usbc->op_lock);
	init_completion(&usbc->op_done);
	INIT_WORK(&usbc->pd_work, max77775_usbc_pd_work);
	platform_set_drvdata(pdev, usbc);

	usbc->i2c = devm_i2c_new_dummy_device(dev, parent_i2c->adapter,
					      MAX77775_USBC_I2C_ADDR);
	if (IS_ERR(usbc->i2c))
		return dev_err_probe(dev, PTR_ERR(usbc->i2c),
				     "failed to register USBC I2C 0x%02x\n",
				     MAX77775_USBC_I2C_ADDR);

	ret = max77775_usbc_read(usbc, REG_UIC_FW_REV, &fw_rev, 1);
	if (ret)
		return dev_err_probe(dev, ret, "failed to read USBC FW rev\n");
	max77775_usbc_read(usbc, REG_FW_REV2, &fw_rev2, 1);
	max77775_usbc_read(usbc, REG_PRODUCT_ID, &prod_id, 1);
	dev_info(dev, "MAX77775 USBC prod=0x%02x fw=%02x.%02x\n",
		 prod_id, fw_rev, fw_rev2);

	usbc->vbus = devm_regulator_get_optional(dev, "vbus");
	if (IS_ERR(usbc->vbus)) {
		if (PTR_ERR(usbc->vbus) == -ENODEV)
			usbc->vbus = NULL;
		else
			return dev_err_probe(dev, PTR_ERR(usbc->vbus),
					     "failed to get vbus regulator\n");
	}

	fwnode = device_get_named_child_node(dev, "connector");
	if (fwnode) {
		usbc->role_sw = fwnode_usb_role_switch_get(fwnode);
		fwnode_handle_put(fwnode);
	}
	if (!usbc->role_sw)
		usbc->role_sw = usb_role_switch_get(dev);
	if (IS_ERR(usbc->role_sw))
		return dev_err_probe(dev, PTR_ERR(usbc->role_sw),
				     "failed to get usb_role_switch\n");

	cap.type = TYPEC_PORT_DRP;
	cap.data = TYPEC_PORT_DRD;
	cap.revision = 0x0120;
	cap.pd_revision = 0x0300;
	cap.prefer_role = TYPEC_NO_PREFERRED_ROLE;
	cap.ops = &max77775_typec_ops;
	cap.driver_data = usbc;

	usbc->port = typec_register_port(dev, &cap);
	if (IS_ERR(usbc->port)) {
		ret = PTR_ERR(usbc->port);
		goto err_role_sw;
	}

	usbc->irq = platform_get_irq(pdev, 0);
	if (usbc->irq < 0) {
		ret = usbc->irq;
		goto err_port;
	}

	/* Unmask UIC, CC, and PD interrupts */
	max77775_usbc_write_reg(usbc, REG_UIC_INT_M, 0x00);
	max77775_usbc_write_reg(usbc, REG_CC_INT_M, 0x00);
	max77775_usbc_write_reg(usbc, REG_PD_INT_M, 0x00);

	ret = devm_request_threaded_irq(dev, usbc->irq, NULL,
					max77775_usbc_irq_handler,
					IRQF_ONESHOT, "max77775-usbc", usbc);
	if (ret) {
		dev_err_probe(dev, ret, "failed to request usbc irq\n");
		goto err_port;
	}

	max77775_usbc_sync_state(usbc, 0);
	return 0;

err_port:
	typec_unregister_port(usbc->port);
err_role_sw:
	usb_role_switch_put(usbc->role_sw);
	return ret;
}

static void max77775_usbc_remove(struct platform_device *pdev)
{
	struct max77775_usbc *usbc = platform_get_drvdata(pdev);

	cancel_work_sync(&usbc->pd_work);
	max77775_usbc_set_vbus(usbc, false);
	if (usbc->partner)
		typec_unregister_partner(usbc->partner);
	typec_unregister_port(usbc->port);
	usb_role_switch_put(usbc->role_sw);
}

static const struct of_device_id max77775_usbc_of_match[] = {
	{ .compatible = "maxim,max77705-usbc" },
	{ .compatible = "maxim,max77775-usbc" },
	{ }
};
MODULE_DEVICE_TABLE(of, max77775_usbc_of_match);

static struct platform_driver max77775_usbc_driver = {
	.probe = max77775_usbc_probe,
	.remove = max77775_usbc_remove,
	.driver = {
		.name = "max77705-usbc",
		.of_match_table = max77775_usbc_of_match,
	},
};
module_platform_driver(max77775_usbc_driver);

MODULE_DESCRIPTION("Maxim MAX77775 / MAX77705 USBC Type-C & PD driver");
MODULE_LICENSE("GPL");
