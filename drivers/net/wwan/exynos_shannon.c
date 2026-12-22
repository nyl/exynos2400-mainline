// SPDX-License-Identifier: GPL-2.0-only
/*
 * WWAN and SHMEM/SBD IPC driver for Samsung Exynos Shannon CP (s5153ap).
 *
 * Connects to exynos_cp_rproc via auxiliary_bus ("exynos_cp.wwan"), runs the
 * bootloader UDL handshake, initializes the SBD descriptor table in cp_rmem1,
 * and exposes control ports and packet data netdev through wwan_core.
 */

#include <linux/auxiliary_bus.h>
#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/if_arp.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/mailbox_client.h>
#include <linux/module.h>
#include <linux/netdevice.h>
#include <linux/skbuff.h>
#include <linux/slab.h>
#include <linux/soc/samsung/exynos-cp.h>
#include <linux/spinlock.h>
#include <linux/unaligned.h>
#include <linux/workqueue.h>
#include <linux/wwan.h>

/* IPC shared-memory offsets from S24 dtbo_2.dts */
#define SHM_MAGIC_OFF		0x00
#define SHM_MAGIC_BOOT		0x424f4f54U	/* "BOOT" */
#define SHM_MAGIC_IPC		0x0000bdbdU

#define SHM_CMSG_OFF		0xc0
#define SHM_AP2CP_MSG_OFF	(SHM_CMSG_OFF + 0x00)
#define SHM_CP2AP_MSG_OFF	(SHM_CMSG_OFF + 0x04)
#define SHM_AP2CP_STATUS_OFF	(SHM_CMSG_OFF + 0x08)
#define SHM_CP2AP_STATUS_OFF	(SHM_CMSG_OFF + 0x0c)

#define SHM_RAW_TX_HEAD_OFF	0x20
#define SHM_RAW_TX_TAIL_OFF	0x24
#define SHM_RAW_RX_HEAD_OFF	0x28
#define SHM_RAW_RX_TAIL_OFF	0x2c
#define SHM_RAW_TX_BUF_OFF	0x3000
#define SHM_RAW_TX_BUF_SIZE	0x1fd000
#define SHM_RAW_RX_BUF_OFF	0x200000
#define SHM_RAW_RX_BUF_SIZE	0x200000

#define SHM_SBD_DESC_OFF	0x800
#define SHM_SBD_DESC_SIZE	0xf000
#define SHM_SBD_BUF_OFF		0x10000
#define SHM_SBD_VERSION		1

#define SHM_IPC_LOG_OFF		0x7ff000

/* SHMEM control messages (ap2cp_msg / cp2ap_msg) */
#define SHM_INT_VALID		0x0080
#define SHM_INT_CMD_VALID	0x0040
#define SHM_INT_SEND_F		0x0001
#define SHM_INT_SEND_R		0x0002
#define SHM_INT_NON_CMD(x)	(SHM_INT_VALID | (x))
#define SHM_INT_CMD(x)		(SHM_INT_VALID | SHM_INT_CMD_VALID | (x))

#define SHM_CMD_INIT_START	SHM_INT_CMD(0x01)	/* 0xc1 */
#define SHM_CMD_INIT_END	SHM_INT_CMD(0x02)	/* 0xc2 */
#define SHM_CMD_PHONE_START	SHM_INT_CMD(0x08)	/* 0xc8 */
#define SHM_CMD_REQ_ACTIVE	0x83
#define SHM_CMD_RES_ACTIVE	0x84

/* ap2cp_united_status: AP_STATUS (bit 1) | PDA_ACTIVE (bit 5) */
#define SHM_AP_STATUS_READY	(BIT(1) | BIT(5))	/* 0x22 */

/* Bootloader UDL 8-byte frame commands (ch 0xd7) */
#define UDL_CH_BOOT		0xd7
#define UDL_CMD_START_REQ	0x900d
#define UDL_CMD_START_ACK	0xa00d
#define UDL_CMD_DONE_REQ	0x9f00
#define UDL_CMD_DONE_ACK	0xaf00

/* SIPC5 framing */
#define SIPC5_START_FLAG	0x7f
#define SIPC5_HDR_LEN		7
#define SIPC5_CH_IPC0		0xeb
#define SIPC5_CH_IPC1		0xec
#define SIPC5_CH_RFS0		0xf5
#define SIPC5_CH_DM0		0x1c
#define SIPC5_CH_RMNET0		0x0a
#define SIPC5_CH_MULTIPDP	0x00

struct shannon_sbd_ch_cfg {
	u8 ch;
	const char *name;
	u16 ul_num;
	u16 ul_sz;
	u16 dl_num;
	u16 dl_sz;
};

static const struct shannon_sbd_ch_cfg shannon_sbd_channels[] = {
	{ 0xeb, "umts_ipc0",      16, 4096,  32, 4096 },
	{ 0xec, "umts_ipc1",      16, 4096,  32, 4096 },
	{ 0xf5, "umts_rfs0",      16, 2048, 512, 2048 },
	{ 0x23, "umts_cass",      16, 2048,  16, 2048 },
	{ 0x01, "umts_csd",       32, 2048,  64, 2048 },
	{ 0x19, "umts_router",    16, 2048,  16, 2048 },
	{ 0x1c, "umts_dm0",       16, 2048, 128, 2048 },
	{ 0xf4, "ipc_loopback0",  16, 2048,  32, 2048 },
	{ 0x00, "multipdp",      512, 2048, 682, 3072 },
};

/* Global SBD descriptor at ipc_mem + 0x800 */
struct sbd_global_desc {
	__le32 version;
	__le32 num_channels;
	__le32 rpwp_array_off;
} __packed;

/* Per-channel SBD ring buffer descriptors (UL + DL) */
struct sbd_rb_desc {
	__le16 ch;
	__le16 num_buffers;
	__le16 buf_size;
	__le16 reserved;
	__le32 buf_pos_off;
	__le32 buf_len_off;
} __packed;

struct exynos_shannon_port {
	struct exynos_shannon *sh;
	struct wwan_port *wport;
	u8 ch;
	bool open;
};

struct exynos_shannon_net {
	struct exynos_shannon *sh;
	struct net_device *ndev;
	u32 link_id;
};

struct exynos_shannon {
	struct device *dev;
	struct exynos_cp_aux_dev *aux;
	void *ipc;
	size_t ipc_size;

	spinlock_t lock;
	struct completion rx_comp;
	struct work_struct rx_work;
	u32 last_cp2ap_msg;
	u32 rx_irqs;
	bool udl_done;
	bool sbd_ready;

	/* Computed SBD descriptor offsets relative to ipc_mem */
	u32 rpwp_off;
	u32 sbd_ul_buf_off[ARRAY_SIZE(shannon_sbd_channels)];
	u32 sbd_dl_buf_off[ARRAY_SIZE(shannon_sbd_channels)];

	struct exynos_shannon_port ports[3];
	struct net_device *ndev;
	bool wwan_ops_registered;
};

struct exynos_shannon_ndev_priv {
	struct exynos_shannon *sh;
	u32 link_id;
};

static void exynos_shannon_dump_state(struct exynos_shannon *sh, const char *tag)
{
	u32 magic = readl(sh->ipc + SHM_MAGIC_OFF);
	u32 ap2cp = readl(sh->ipc + SHM_AP2CP_MSG_OFF);
	u32 cp2ap = readl(sh->ipc + SHM_CP2AP_MSG_OFF);
	u32 ap_st = readl(sh->ipc + SHM_AP2CP_STATUS_OFF);
	u32 cp_st = readl(sh->ipc + SHM_CP2AP_STATUS_OFF);
	u32 txh = readl(sh->ipc + SHM_RAW_TX_HEAD_OFF);
	u32 txt = readl(sh->ipc + SHM_RAW_TX_TAIL_OFF);
	u32 rxh = readl(sh->ipc + SHM_RAW_RX_HEAD_OFF);
	u32 rxt = readl(sh->ipc + SHM_RAW_RX_TAIL_OFF);

	dev_info(sh->dev,
		 "[%s] magic=0x%08x cmsg=(ap=0x%x cp=0x%x ap_st=0x%x cp_st=0x%x) raw=(tx=%u/%u rx=%u/%u) irqs=%u\n",
		 tag, magic, ap2cp, cp2ap, ap_st, cp_st, txh, txt, rxh, rxt, sh->rx_irqs);

	if (sh->ipc_size >= SHM_IPC_LOG_OFF + 4096) {
		u32 cnt = readl(sh->ipc + SHM_IPC_LOG_OFF);

		if (cnt && cnt < 1024) {
			char buf[256];
			u32 n = min_t(u32, cnt, sizeof(buf) - 1);
			u32 j;

			for (j = 0; j < n; j++) {
				u8 c = readb(sh->ipc + SHM_IPC_LOG_OFF + 4 + j);

				buf[j] = (c >= 0x20 && c <= 0x7e) ? c : ' ';
			}
			buf[n] = '\0';
			dev_info(sh->dev, "[%s] CP log(%u): %s\n", tag, cnt, buf);
		} else {
			dev_info(sh->dev, "[%s] CP log count=%u\n", tag, cnt);
		}
	}
}

static void exynos_shannon_ring_cp(struct exynos_shannon *sh, u32 cmd)
{
	writel(cmd, sh->ipc + SHM_AP2CP_MSG_OFF);
	wmb();
	mbox_send_message(sh->aux->mbox_msg, NULL);
}

static void exynos_shannon_raw_write(struct exynos_shannon *sh,
				     const void *data, u32 len)
{
	u32 head = readl(sh->ipc + SHM_RAW_TX_HEAD_OFF);
	u32 off = head % SHM_RAW_TX_BUF_SIZE;
	u32 first = min_t(u32, len, SHM_RAW_TX_BUF_SIZE - off);

	memcpy(sh->ipc + SHM_RAW_TX_BUF_OFF + off, data, first);
	if (len > first)
		memcpy(sh->ipc + SHM_RAW_TX_BUF_OFF,
		       (const u8 *)data + first, len - first);
	wmb();
	writel((head + len) % SHM_RAW_TX_BUF_SIZE, sh->ipc + SHM_RAW_TX_HEAD_OFF);
	wmb();
}

static u32 exynos_shannon_raw_read(struct exynos_shannon *sh,
				   void *out, u32 max_len)
{
	u32 head = readl(sh->ipc + SHM_RAW_RX_HEAD_OFF);
	u32 tail = readl(sh->ipc + SHM_RAW_RX_TAIL_OFF);
	u32 avail, n, off, first;

	if (head == tail)
		return 0;

	if (head > tail)
		avail = head - tail;
	else
		avail = SHM_RAW_RX_BUF_SIZE - tail + head;

	n = min(avail, max_len);
	off = tail % SHM_RAW_RX_BUF_SIZE;
	first = min_t(u32, n, SHM_RAW_RX_BUF_SIZE - off);
	memcpy(out, sh->ipc + SHM_RAW_RX_BUF_OFF + off, first);
	if (n > first)
		memcpy((u8 *)out + first, sh->ipc + SHM_RAW_RX_BUF_OFF, n - first);

	rmb();
	writel((tail + n) % SHM_RAW_RX_BUF_SIZE, sh->ipc + SHM_RAW_RX_TAIL_OFF);
	return n;
}

static int exynos_shannon_udl_step(struct exynos_shannon *sh,
				   u32 req_cmd, u32 expect_ack,
				   const char *label)
{
	u32 frame[2] = { (UDL_CH_BOOT << 8) | 0x00, req_cmd };
	u32 rx[4] = { 0 };
	unsigned long rem;
	u32 n;

	reinit_completion(&sh->rx_comp);
	exynos_shannon_raw_write(sh, frame, sizeof(frame));
	exynos_shannon_ring_cp(sh, SHM_INT_NON_CMD(SHM_INT_SEND_R));

	rem = wait_for_completion_timeout(&sh->rx_comp, msecs_to_jiffies(1500));
	n = exynos_shannon_raw_read(sh, rx, sizeof(rx));
	dev_info(sh->dev,
		 "UDL %s: req=0x%x wait_rem=%lu rx_bytes=%u rx=%08x %08x cp2ap_msg=0x%x\n",
		 label, req_cmd, rem, n, rx[0], rx[1], sh->last_cp2ap_msg);

	if (n >= 8 && rx[1] == expect_ack)
		return 0;

	return rem ? -EPROTO : -ETIMEDOUT;
}

static void exynos_shannon_init_sbd(struct exynos_shannon *sh)
{
	const unsigned int nch = ARRAY_SIZE(shannon_sbd_channels);
	struct sbd_global_desc *gdesc = sh->ipc + SHM_SBD_DESC_OFF;
	struct sbd_rb_desc *rdesc;
	u32 cur_desc_off, cur_buf_off;
	unsigned int i;

	memset_io(sh->ipc + SHM_SBD_DESC_OFF, 0, SHM_SBD_DESC_SIZE);

	/*
	 * Layout at ipc_mem + 0x800:
	 *   global desc (12 bytes)
	 *   u16 rpwp[4][nch] (UL_RP, UL_WP, DL_RP, DL_WP)
	 *   sbd_rb_desc ul[nch], dl[nch]
	 *   per-channel buffer pool starting at ipc_mem + 0x10000
	 */
	sh->rpwp_off = SHM_SBD_DESC_OFF + sizeof(*gdesc);
	cur_desc_off = sh->rpwp_off + (4 * nch * sizeof(u16));
	cur_buf_off = SHM_SBD_BUF_OFF;

	gdesc->version = cpu_to_le32(SHM_SBD_VERSION);
	gdesc->num_channels = cpu_to_le32(nch);
	gdesc->rpwp_array_off = cpu_to_le32(sh->rpwp_off);

	rdesc = sh->ipc + cur_desc_off;
	for (i = 0; i < nch; i++) {
		const struct shannon_sbd_ch_cfg *cfg = &shannon_sbd_channels[i];
		u32 ul_bytes = cfg->ul_num * cfg->ul_sz;
		u32 dl_bytes = cfg->dl_num * cfg->dl_sz;

		sh->sbd_ul_buf_off[i] = cur_buf_off;
		rdesc[i].ch = cpu_to_le16(cfg->ch);
		rdesc[i].num_buffers = cpu_to_le16(cfg->ul_num);
		rdesc[i].buf_size = cpu_to_le16(cfg->ul_sz);
		rdesc[i].buf_pos_off = cpu_to_le32(cur_buf_off);
		cur_buf_off += ul_bytes;

		sh->sbd_dl_buf_off[i] = cur_buf_off;
		rdesc[nch + i].ch = cpu_to_le16(cfg->ch);
		rdesc[nch + i].num_buffers = cpu_to_le16(cfg->dl_num);
		rdesc[nch + i].buf_size = cpu_to_le16(cfg->dl_sz);
		rdesc[nch + i].buf_pos_off = cpu_to_le32(cur_buf_off);
		cur_buf_off += dl_bytes;
	}

	wmb();
	dev_info(sh->dev,
		 "SBD initialized: %u channels, rpwp=0x%x, pool=0x%x..0x%x\n",
		 nch, sh->rpwp_off, SHM_SBD_BUF_OFF, cur_buf_off);
}

static int exynos_shannon_sbd_ch_idx(u8 ch)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(shannon_sbd_channels); i++) {
		if (shannon_sbd_channels[i].ch == ch)
			return i;
	}
	return -ENOENT;
}

static int exynos_shannon_sbd_tx(struct exynos_shannon *sh, u8 ch,
				 const void *data, size_t len)
{
	const struct shannon_sbd_ch_cfg *cfg;
	u16 *rpwp = sh->ipc + sh->rpwp_off;
	const unsigned int nch = ARRAY_SIZE(shannon_sbd_channels);
	int idx = exynos_shannon_sbd_ch_idx(ch);
	u16 rp, wp, next;
	u8 *slot;

	if (idx < 0 || !sh->sbd_ready || !sh->rpwp_off || !sh->sbd_ul_buf_off[idx])
		return -ENODEV;

	cfg = &shannon_sbd_channels[idx];
	if (len + SIPC5_HDR_LEN > cfg->ul_sz)
		return -EMSGSIZE;

	rp = READ_ONCE(rpwp[idx]);
	wp = READ_ONCE(rpwp[nch + idx]);
	next = (wp + 1) % cfg->ul_num;
	if (next == rp)
		return -EBUSY;

	slot = sh->ipc + sh->sbd_ul_buf_off[idx] + (wp * cfg->ul_sz);
	/* Minimal SIPC5 header: start flag, channel, ctrl, total length */
	slot[0] = SIPC5_START_FLAG;
	slot[1] = ch;
	slot[2] = 0;
	put_unaligned_le16(len + SIPC5_HDR_LEN, &slot[3]);
	put_unaligned_le16(0, &slot[5]);
	memcpy(slot + SIPC5_HDR_LEN, data, len);

	wmb();
	WRITE_ONCE(rpwp[nch + idx], next);
	if (ch == SIPC5_CH_IPC0 || ch == SIPC5_CH_IPC1 || ch == 0xf4)
		exynos_shannon_ring_cp(sh, SHM_INT_NON_CMD(SHM_INT_SEND_F));
	else
		exynos_shannon_ring_cp(sh, SHM_INT_NON_CMD(SHM_INT_SEND_R));
	return 0;
}

static void exynos_shannon_rx_drain(struct exynos_shannon *sh)
{
	const unsigned int nch = ARRAY_SIZE(shannon_sbd_channels);
	u16 *rpwp = sh->ipc + sh->rpwp_off;
	unsigned int i, p;

	if (!sh->sbd_ready || !sh->rpwp_off)
		return;

	for (i = 0; i < nch; i++) {
		const struct shannon_sbd_ch_cfg *cfg = &shannon_sbd_channels[i];
		u16 rp, wp;

		if (!sh->sbd_dl_buf_off[i])
			continue;
		rp = READ_ONCE(rpwp[2 * nch + i]);
		wp = READ_ONCE(rpwp[3 * nch + i]);

		while (rp != wp && rp < cfg->dl_num) {
			u8 *slot = sh->ipc + sh->sbd_dl_buf_off[i] + (rp * cfg->dl_sz);
			u16 frame_len = get_unaligned_le16(&slot[3]);
			struct sk_buff *skb;

			if (slot[0] == SIPC5_START_FLAG &&
			    frame_len > SIPC5_HDR_LEN &&
			    frame_len <= cfg->dl_sz) {
				size_t pay_len = frame_len - SIPC5_HDR_LEN;

				for (p = 0; p < ARRAY_SIZE(sh->ports); p++) {
					if (sh->ports[p].ch == cfg->ch &&
					    sh->ports[p].open &&
					    sh->ports[p].wport) {
						skb = alloc_skb(pay_len, GFP_ATOMIC);
						if (skb) {
							skb_put_data(skb,
								     slot + SIPC5_HDR_LEN,
								     pay_len);
							wwan_port_rx(sh->ports[p].wport, skb);
						}
						break;
					}
				}
			}

			rp = (rp + 1) % cfg->dl_num;
			WRITE_ONCE(rpwp[2 * nch + i], rp);
		}
	}
}

static void exynos_shannon_rx_work(struct work_struct *work)
{
	struct exynos_shannon *sh =
		container_of(work, struct exynos_shannon, rx_work);
	u32 msg = sh->last_cp2ap_msg;
	u32 st = readl(sh->ipc + SHM_CP2AP_STATUS_OFF);

	dev_info_ratelimited(sh->dev, "CP2AP msg=0x%x status=0x%x irqs=%u\n",
			     msg, st, sh->rx_irqs);

	if (msg == SHM_CMD_INIT_START || msg == SHM_CMD_PHONE_START)
		exynos_shannon_ring_cp(sh, SHM_CMD_INIT_END);
	else if (msg == SHM_CMD_REQ_ACTIVE)
		exynos_shannon_ring_cp(sh, SHM_CMD_RES_ACTIVE);

	exynos_shannon_rx_drain(sh);
}

static void exynos_shannon_mbox_cb(void *priv, u32 msg)
{
	struct exynos_shannon *sh = priv;

	sh->rx_irqs++;
	sh->last_cp2ap_msg = msg;
	complete(&sh->rx_comp);
	if (sh->sbd_ready)
		schedule_work(&sh->rx_work);
}

static int exynos_shannon_port_start(struct wwan_port *wport)
{
	struct exynos_shannon_port *p = wwan_port_get_drvdata(wport);

	p->open = true;
	return 0;
}

static void exynos_shannon_port_stop(struct wwan_port *wport)
{
	struct exynos_shannon_port *p = wwan_port_get_drvdata(wport);

	p->open = false;
}

static int exynos_shannon_port_tx(struct wwan_port *wport, struct sk_buff *skb)
{
	struct exynos_shannon_port *p = wwan_port_get_drvdata(wport);
	int ret;

	ret = exynos_shannon_sbd_tx(p->sh, p->ch, skb->data, skb->len);
	dev_kfree_skb_any(skb);
	return ret;
}

static const struct wwan_port_ops exynos_shannon_port_ops = {
	.start = exynos_shannon_port_start,
	.stop = exynos_shannon_port_stop,
	.tx = exynos_shannon_port_tx,
};

static int exynos_shannon_net_open(struct net_device *ndev)
{
	netif_start_queue(ndev);
	return 0;
}

static int exynos_shannon_net_stop(struct net_device *ndev)
{
	netif_stop_queue(ndev);
	return 0;
}

static netdev_tx_t exynos_shannon_net_xmit(struct sk_buff *skb,
					   struct net_device *ndev)
{
	struct exynos_shannon_ndev_priv *priv = wwan_netdev_drvpriv(ndev);
	int ret;

	ret = exynos_shannon_sbd_tx(priv->sh, SIPC5_CH_MULTIPDP,
				    skb->data, skb->len);
	if (ret) {
		ndev->stats.tx_dropped++;
	} else {
		ndev->stats.tx_packets++;
		ndev->stats.tx_bytes += skb->len;
	}
	dev_kfree_skb_any(skb);
	return NETDEV_TX_OK;
}

static const struct net_device_ops exynos_shannon_netdev_ops = {
	.ndo_open = exynos_shannon_net_open,
	.ndo_stop = exynos_shannon_net_stop,
	.ndo_start_xmit = exynos_shannon_net_xmit,
};

static void exynos_shannon_wwan_setup(struct net_device *ndev)
{
	ndev->netdev_ops = &exynos_shannon_netdev_ops;
	ndev->type = ARPHRD_NONE;
	ndev->flags = IFF_POINTOPOINT | IFF_NOARP | IFF_MULTICAST;
	ndev->mtu = 1500;
	ndev->min_mtu = 68;
	ndev->max_mtu = 2048;
	ndev->tx_queue_len = 100;
}

static int exynos_shannon_wwan_newlink(void *ctxt, struct net_device *ndev,
				       u32 if_id, struct netlink_ext_ack *extack)
{
	struct exynos_shannon_ndev_priv *priv = wwan_netdev_drvpriv(ndev);
	struct exynos_shannon *sh = ctxt;
	int ret;

	priv->sh = sh;
	priv->link_id = if_id;
	ret = register_netdevice(ndev);
	if (!ret)
		sh->ndev = ndev;
	return ret;
}

static void exynos_shannon_wwan_dellink(void *ctxt, struct net_device *ndev,
					struct list_head *head)
{
	struct exynos_shannon *sh = ctxt;

	if (sh->ndev == ndev)
		sh->ndev = NULL;
	unregister_netdevice_queue(ndev, head);
}

static const struct wwan_ops exynos_shannon_wwan_ops = {
	.priv_size = sizeof(struct exynos_shannon_ndev_priv),
	.setup = exynos_shannon_wwan_setup,
	.newlink = exynos_shannon_wwan_newlink,
	.dellink = exynos_shannon_wwan_dellink,
};

static int exynos_shannon_probe(struct auxiliary_device *adev,
				const struct auxiliary_device_id *id)
{
	struct exynos_cp_aux_dev *aux = to_exynos_cp_aux_dev(adev);
	struct device *dev = &adev->dev;
	struct exynos_shannon *sh;
	static const struct {
		enum wwan_port_type type;
		u8 ch;
	} port_defs[3] = {
		/* Map Samsung IPC/RFS/DM channels to standard WWAN port types. */
		{ WWAN_PORT_AT,   SIPC5_CH_IPC0 },
		{ WWAN_PORT_MIPC, SIPC5_CH_RFS0 },
		{ WWAN_PORT_QCDM, SIPC5_CH_DM0 },
	};
	unsigned int i;
	int ret;

	sh = devm_kzalloc(dev, sizeof(*sh), GFP_KERNEL);
	if (!sh)
		return -ENOMEM;

	sh->dev = dev;
	sh->aux = aux;
	sh->ipc = aux->ipc_mem;
	sh->ipc_size = aux->ipc_size;
	spin_lock_init(&sh->lock);
	init_completion(&sh->rx_comp);
	INIT_WORK(&sh->rx_work, exynos_shannon_rx_work);
	auxiliary_set_drvdata(adev, sh);

	aux->rx_priv = sh;
	aux->rx_cb = exynos_shannon_mbox_cb;
	wmb();

	exynos_shannon_dump_state(sh, "probe");

	if (readl(sh->ipc + SHM_MAGIC_OFF) == SHM_MAGIC_IPC) {
		struct sbd_global_desc *gdesc = sh->ipc + SHM_SBD_DESC_OFF;

		sh->udl_done = true;
		sh->sbd_ready = true;
		sh->rpwp_off = le32_to_cpu(gdesc->rpwp_array_off);
		dev_info(dev,
			 "reattaching to running MAIN CP: sbd ver=%u nch=%u rpwp=0x%x\n",
			 le32_to_cpu(gdesc->version),
			 le32_to_cpu(gdesc->num_channels),
			 sh->rpwp_off);
		exynos_shannon_dump_state(sh, "reattach");
	} else {
		/* Ensure AP status and bootloader RAW rings are ready before UDL. */
		writel(SHM_MAGIC_BOOT, sh->ipc + SHM_MAGIC_OFF);
		writel(0, sh->ipc + SHM_RAW_TX_HEAD_OFF);
		writel(0, sh->ipc + SHM_RAW_TX_TAIL_OFF);
		writel(0, sh->ipc + SHM_RAW_RX_HEAD_OFF);
		writel(0, sh->ipc + SHM_RAW_RX_TAIL_OFF);
		writel(SHM_AP_STATUS_READY, sh->ipc + SHM_AP2CP_STATUS_OFF);
		wmb();

		/* Run bootloader UDL handshake (0x900d -> 0xa00d, 0x9f00 -> 0xaf00). */
		ret = exynos_shannon_udl_step(sh, UDL_CMD_START_REQ,
					      UDL_CMD_START_ACK, "START");
		if (!ret)
			ret = exynos_shannon_udl_step(sh, UDL_CMD_DONE_REQ,
						      UDL_CMD_DONE_ACK, "DONE");
		if (!ret) {
			sh->udl_done = true;
			dev_info(dev, "UDL handshake succeeded\n");
		} else {
			dev_warn(dev, "UDL handshake incomplete (%d); continuing with SBD + WWAN bring-up\n",
				 ret);
		}

		exynos_shannon_dump_state(sh, "post-udl");

		/* Initialize SBD descriptor table and switch IPC magic to 0xbdbd. */
		exynos_shannon_init_sbd(sh);
		writel(SHM_MAGIC_IPC, sh->ipc + SHM_MAGIC_OFF);
		sh->sbd_ready = true;
		exynos_shannon_ring_cp(sh, SHM_CMD_INIT_END);
		msleep(200);
		exynos_shannon_dump_state(sh, "post-sbd");
	}

	for (i = 0; i < ARRAY_SIZE(port_defs); i++) {
		sh->ports[i].sh = sh;
		sh->ports[i].ch = port_defs[i].ch;
		sh->ports[i].wport = wwan_create_port(dev, port_defs[i].type,
						      &exynos_shannon_port_ops,
						      NULL, &sh->ports[i]);
		if (IS_ERR(sh->ports[i].wport)) {
			dev_warn(dev, "wwan_create_port(ch=0x%x) failed: %ld\n",
				 port_defs[i].ch, PTR_ERR(sh->ports[i].wport));
			sh->ports[i].wport = NULL;
		}
	}

	ret = wwan_register_ops(dev, &exynos_shannon_wwan_ops, sh, SIPC5_CH_RMNET0);
	if (ret)
		dev_warn(dev, "wwan_register_ops failed: %d\n", ret);
	else
		sh->wwan_ops_registered = true;

	dev_info(dev, "Exynos Shannon WWAN driver registered (udl=%d irqs=%u)\n",
		 sh->udl_done, sh->rx_irqs);
	return 0;
}

static void exynos_shannon_remove(struct auxiliary_device *adev)
{
	struct exynos_shannon *sh = auxiliary_get_drvdata(adev);
	unsigned int i;

	sh->aux->rx_cb = NULL;
	sh->aux->rx_priv = NULL;
	sh->sbd_ready = false;
	cancel_work_sync(&sh->rx_work);

	if (sh->wwan_ops_registered)
		wwan_unregister_ops(&adev->dev);

	for (i = 0; i < ARRAY_SIZE(sh->ports); i++) {
		if (sh->ports[i].wport) {
			wwan_remove_port(sh->ports[i].wport);
			sh->ports[i].wport = NULL;
		}
	}
}

static const struct auxiliary_device_id exynos_shannon_id_table[] = {
	{ .name = "exynos_cp_rproc.wwan" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(auxiliary, exynos_shannon_id_table);

static struct auxiliary_driver exynos_shannon_driver = {
	.name = "exynos_shannon",
	.probe = exynos_shannon_probe,
	.remove = exynos_shannon_remove,
	.id_table = exynos_shannon_id_table,
};
module_auxiliary_driver(exynos_shannon_driver);

MODULE_DESCRIPTION("Samsung Exynos Shannon SHMEM WWAN driver");
MODULE_LICENSE("GPL");
