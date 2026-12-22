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
#include <linux/ktime.h>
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

/* IPC shared-memory offsets from S24 dtbo_2.dts and cpif.ko */
#define SHM_MAGIC_OFF		0x00
#define SHM_ACCESS_OFF		0x04
#define SHM_MAGIC_BOOT		0x424f4f54U	/* "BOOT" */
#define SHM_MAGIC_BOOT_DONE	0x0000bdbdU
#define SHM_MAGIC_IPC		0x000000aaU

#define SHM_OFF_CMSG_OFF	0x60
#define SHM_OFF_SRINFO_OFF	0x64
#define SHM_OFF_CLK_TABLE_OFF	0x68
#define SHM_OFF_BUFF_DESC_OFF	0x6c
#define SHM_OFF_CAP_OFF		0x70

#define SHM_SRINFO_OFF		0xf800
#define SHM_CLK_TABLE_OFF	0x200

#define SHM_CAP_OFF		0xa0
#define SHM_AP_CAP0_OFF		(SHM_CAP_OFF + 0x00)
#define SHM_CP_CAP0_OFF		(SHM_CAP_OFF + 0x04)
#define SHM_AP_CAP1_OFF		(SHM_CAP_OFF + 0x08)
#define SHM_CP_CAP1_OFF		(SHM_CAP_OFF + 0x0c)

#define SHM_CMSG_OFF		0xc0
#define SHM_AP2CP_MSG_OFF	(SHM_CMSG_OFF + 0x00)
#define SHM_CP2AP_MSG_OFF	(SHM_CMSG_OFF + 0x04)
#define SHM_AP2CP_STATUS_OFF	(SHM_CMSG_OFF + 0x08)
#define SHM_CP2AP_STATUS_OFF	(SHM_CMSG_OFF + 0x0c)
#define SHM_AP2CP_BTL_SIZE_OFF	(SHM_CMSG_OFF + 0x30)
#define SHM_AP2CP_KTIME_SEC_OFF	(SHM_CMSG_OFF + 0x38)
#define SHM_AP2CP_KTIME_USEC_OFF (SHM_CMSG_OFF + 0x3c)
#define SHM_BTL_SIZE		0x10000000U

#define SHM_RAW_TX_HEAD_OFF	0x20
#define SHM_RAW_TX_TAIL_OFF	0x24
#define SHM_RAW_RX_HEAD_OFF	0x28
#define SHM_RAW_RX_TAIL_OFF	0x2c
#define SHM_RAW_TX_BUF_OFF	0x3000
#define SHM_RAW_TX_BUF_SIZE	0x1fd000
#define SHM_RAW_RX_BUF_OFF	0x200000
#define SHM_RAW_RX_BUF_SIZE	0x200000

#define SHM_SBD_DESC_OFF	0x800
#define SHM_SBD_DESC_SIZE	0xf800
#define SHM_SBD_MAX_CH		32
#define SHM_SBD_RB_CH_OFF	(SHM_SBD_DESC_OFF + 0x00c)
#define SHM_SBD_RB_DESC_OFF	(SHM_SBD_DESC_OFF + 0x20c)
#define SHM_SBD_RPWP_OFF	(SHM_SBD_DESC_OFF + 0x70c)
#define SHM_SBD_BUF_OFF		0x10000
#define SHM_SBD_VERSION		1

#define SHM_IPC_LOG_OFF		0x7ff000
#define SHM_PKTPROC_OFF		0x800000
#define SHM_PKTPROC_UL_INFO_OFF	0x1000
#define SHM_PKTPROC_UL_DESC_OFF	0x200000
#define SHM_PKTPROC_UL_BUFF_OFF	0x300000
#define SHM_PKTPROC_UL_NUM_DESC	512
#define SHM_PKTPROC_UL_MAX_PKT	0x800
#define SHM_PKTPROC_UL_PAD_LEN	0x4c
#define SHM_PKTPROC_DL_DESC_OFF	0x2000
#define SHM_PKTPROC_DL_BUFF_OFF	0x700000
#define SHM_PKTPROC_DL_NUM_DESC	256
#define SHM_PKTPROC_DL_DESC_SZ	24
#define SHM_PKTPROC_DL_BUFF_SZ	0x100000
#define SHM_DDM_OFF		0xdb00000
#define SHM_DDM_CP_BASE		0x0a9db00000ULL
#define SHM_DDM_DESC_OFF	0x100
#define SHM_DDM_BUFF_OFF	0x8000
#define SHM_DDM_MAX_PKT		0x8000U
#define SHM_DDM_NUM_DESC	128
#define SHM_CP_STATE_OFF	0xdef8000
#define SHM_CP_STATE_SIZE	0x8000
#define SHM_BTL_OFF		0xdf00000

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
#define SHM_CMD_CRASH_EXIT	SHM_INT_CMD(0x09)	/* 0xc9 */
#define SHM_CMD_PIF_INIT_DONE	SHM_INT_CMD(0x0d)	/* 0xcd */
#define SHM_CMD_REQ_ACTIVE	0x83
#define SHM_CMD_RES_ACTIVE	0x84

/* ap_capability[0] bits matching S24 cpif.ko (dedicated PKTPROC BAAW + SYSMMU IOVA) */
#define SHM_AP_CAP0_PKTPROC_UL		BIT(0)	/* 0x1 */
#define SHM_AP_CAP0_PKTPROC_36BIT_ADDR	BIT(2)	/* 0x4 */
#define SHM_AP_CAP0_DEFAULT		(SHM_AP_CAP0_PKTPROC_UL | SHM_AP_CAP0_PKTPROC_36BIT_ADDR)

/* ap2cp_united_status: AP_STATUS (bit 1) | PDA_ACTIVE (bit 5) | DS_DET=1 (bit 14) */
#define SHM_AP_STATUS_READY	(BIT(1) | BIT(5) | BIT(14))	/* 0x4022 */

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
#define SHANNON_MAX_RMNET	8

struct shannon_sbd_ch_cfg {
	u8 ch;
	const char *name;
	u16 ul_num;
	u16 ul_sz;
	u16 dl_num;
	u16 dl_sz;
};

static const struct shannon_sbd_ch_cfg shannon_sbd_channels[] = {
	{ 0x23, "umts_cass",       16, 2048,  256, 2048 }, /* ID 0 */
	{ 0xeb, "umts_ipc0",       16, 4096,   32, 4096 }, /* ID 1 */
	{ 0xec, "umts_ipc1",       16, 4096,   32, 4096 }, /* ID 2 */
	{ 0xf5, "umts_rfs0",       16, 2048,  512, 2048 }, /* ID 3 */
	{ 0x01, "umts_csd",        32, 2048,   64, 2048 }, /* ID 4 */
	{ 0x19, "umts_router",     16, 2048,   16, 2048 }, /* ID 5 */
	{ 0x1c, "umts_dm0",        16, 2048,  128, 2048 }, /* ID 6 */
	{ 0xf4, "ipc_loopback0",   16, 2048,   32, 2048 }, /* ID 7 */
	{ 0x00, "multipdp_hiprio",  16, 2048,   16, 2048 }, /* ID 8 */
	{ 0x00, "multipdp",         16, 2048,   16, 2048 }, /* ID 9 */
};

/* Global SBD descriptor at ipc_mem + 0x800 (12 bytes) */
struct sbd_global_desc {
	__le32 version;
	__le32 num_channels;
	__le32 rpwp_array_off;
} __packed;

/* Per-channel direction entry at ipc_mem + 0x80c: [32][2] (8 bytes each) */
struct sbd_rb_ch {
	__le32 rb_desc_off;
	__le32 buff_pos_array_off;
} __packed;

/* Per-channel SBD ring buffer descriptor at ipc_mem + 0xa0c: [32][2] (20 bytes each) */
struct sbd_rb_desc {
	__le16 ch;
	__le16 reserved;
	__le16 dir;
	__le16 signaling;
	__le32 sig_mask;
	__le16 len;
	__le16 id;
	__le16 buff_size;
	__le16 payload_offset;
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
	u32 rx_frames;
	u32 tx_frames;
	u32 tx_data_frames;
	u32 rx_data_frames;
	bool udl_done;
	bool sbd_ready;
	bool ipc_active;
	bool init_end_sent;
	bool cp_online;

	/* Computed SBD descriptor offsets relative to ipc_mem */
	u32 rpwp_off;
	u32 sbd_ul_pos_off[ARRAY_SIZE(shannon_sbd_channels)];
	u32 sbd_ul_len_off[ARRAY_SIZE(shannon_sbd_channels)];
	u32 sbd_dl_pos_off[ARRAY_SIZE(shannon_sbd_channels)];
	u32 sbd_dl_len_off[ARRAY_SIZE(shannon_sbd_channels)];

	struct exynos_shannon_port ports[3];
	struct net_device *ndevs[SHANNON_MAX_RMNET];
	bool wwan_ops_registered;
};

struct exynos_shannon_ndev_priv {
	struct exynos_shannon *sh;
	u32 link_id;
};

static void exynos_shannon_dump_ascii_runs(struct exynos_shannon *sh,
					   const char *label, size_t off,
					   size_t len, unsigned int min_len,
					   unsigned int max_hits)
{
	unsigned int hits = 0;
	size_t i = 0;

	while (i < len && hits < max_hits) {
		char buf[128];
		size_t n = 0;

		while (i < len) {
			u8 c = readb(sh->ipc + off + i);

			if (c >= 0x20 && c <= 0x7e)
				break;
			i++;
		}
		while (i < len && n < sizeof(buf) - 1) {
			u8 c = readb(sh->ipc + off + i);

			if (c < 0x20 || c > 0x7e)
				break;
			buf[n++] = c;
			i++;
		}
		if (n >= min_len) {
			buf[n] = '\0';
			dev_info(sh->dev, "[%s]+0x%zx: %s\n", label, i - n, buf);
			hits++;
		}
	}
	if (!hits)
		dev_info(sh->dev, "[%s]: <no ASCII runs >= %u>\n", label, min_len);
}

static void exynos_shannon_dump_crash_info(struct exynos_shannon *sh,
					   const char *tag)
{
	const unsigned int nch = ARRAY_SIZE(shannon_sbd_channels);
	u16 *rpwp = sh->ipc + SHM_SBD_RPWP_OFF;
	char sr_buf[513];
	bool sr_nonzero = false;
	unsigned int i, j;

	dev_info(sh->dev, "[%s] IPC[0x00..0xfc]:\n", tag);
	for (i = 0; i < 0x100; i += 32) {
		dev_info(sh->dev,
			 "[%s]   0x%02x: %08x %08x %08x %08x %08x %08x %08x %08x\n",
			 tag, i,
			 readl(sh->ipc + i + 0x00), readl(sh->ipc + i + 0x04),
			 readl(sh->ipc + i + 0x08), readl(sh->ipc + i + 0x0c),
			 readl(sh->ipc + i + 0x10), readl(sh->ipc + i + 0x14),
			 readl(sh->ipc + i + 0x18), readl(sh->ipc + i + 0x1c));
	}

	if (sh->ipc_size >= SHM_PKTPROC_OFF + 0x1000) {
		dev_info(sh->dev,
			 "[%s] PKTPROC[0x00..0x1c]: %08x %08x %08x %08x %08x %08x %08x %08x\n",
			 tag,
			 readl(sh->ipc + SHM_PKTPROC_OFF + 0x00),
			 readl(sh->ipc + SHM_PKTPROC_OFF + 0x04),
			 readl(sh->ipc + SHM_PKTPROC_OFF + 0x08),
			 readl(sh->ipc + SHM_PKTPROC_OFF + 0x0c),
			 readl(sh->ipc + SHM_PKTPROC_OFF + 0x10),
			 readl(sh->ipc + SHM_PKTPROC_OFF + 0x14),
			 readl(sh->ipc + SHM_PKTPROC_OFF + 0x18),
			 readl(sh->ipc + SHM_PKTPROC_OFF + 0x1c));
	}

	dev_info(sh->dev, "[%s] RPWP @0x%x (UL_RP/UL_WP/DL_RP/DL_WP):\n",
		 tag, SHM_SBD_RPWP_OFF);
	for (i = 0; i < nch; i++) {
		u16 ur = READ_ONCE(rpwp[i]);
		u16 uw = READ_ONCE(rpwp[nch + i]);
		u16 dr = READ_ONCE(rpwp[2 * nch + i]);
		u16 dw = READ_ONCE(rpwp[3 * nch + i]);

		if (ur || uw || dr || dw)
			dev_info(sh->dev, "[%s]   ch=0x%02x (%s): ul=%u/%u dl=%u/%u\n",
				 tag, shannon_sbd_channels[i].ch,
				 shannon_sbd_channels[i].name, ur, uw, dr, dw);
	}

	for (j = 0; j < 512; j++) {
		u8 c = readb(sh->ipc + SHM_SRINFO_OFF + j);

		if (c)
			sr_nonzero = true;
		sr_buf[j] = (c >= 0x20 && c <= 0x7e) ? c : '.';
	}
	sr_buf[512] = '\0';
	if (sr_nonzero)
		dev_err(sh->dev, "[%s] srinfo: %s\n", tag, sr_buf);
	else
		dev_err(sh->dev, "[%s] srinfo: <all zero>\n", tag);

	if (sh->ipc_size >= SHM_CP_STATE_OFF + 0x1000) {
		u8 head[64];

		for (j = 0; j < sizeof(head); j++)
			head[j] = readb(sh->ipc + SHM_CP_STATE_OFF + j);
		dev_info(sh->dev, "[%s] CP_STATE[0..63]: %*ph\n",
			 tag, (int)sizeof(head), head);
		exynos_shannon_dump_ascii_runs(sh, "CP_STATE",
					       SHM_CP_STATE_OFF,
					       SHM_CP_STATE_SIZE, 8, 10);
	}

	if (sh->ipc_size >= SHM_BTL_OFF + 0x2000) {
		u8 head[64];

		for (j = 0; j < sizeof(head); j++)
			head[j] = readb(sh->ipc + SHM_BTL_OFF + j);
		dev_info(sh->dev, "[%s] BTL[0..63]: %*ph\n",
			 tag, (int)sizeof(head), head);
		exynos_shannon_dump_ascii_runs(sh, "BTL", SHM_BTL_OFF,
					       min_t(size_t, 0x10000,
						     sh->ipc_size - SHM_BTL_OFF),
					       12, 10);
	}

	if (sh->ipc_size >= SHM_IPC_LOG_OFF + 0x1000)
		exynos_shannon_dump_ascii_runs(sh, "MAIN-LOG", 0x7ff400,
					       0xc00, 3, 64);
}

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
	int ret;

	writel(cmd, sh->ipc + SHM_AP2CP_MSG_OFF);
	wmb();
	ret = mbox_send_message(sh->aux->mbox_msg, NULL);
	if (ret < 0)
		dev_warn_ratelimited(sh->dev,
				     "mbox_send_message(0x%x) failed: %d\n",
				     cmd, ret);
	else
		mbox_client_txdone(sh->aux->mbox_msg, 0);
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

static void exynos_shannon_init_direct_dm(struct exynos_shannon *sh)
{
	void *ddm;
	unsigned int i;

	if (sh->ipc_size <
	    SHM_DDM_OFF + SHM_DDM_BUFF_OFF + (SHM_DDM_NUM_DESC * SHM_DDM_MAX_PKT))
		return;

	ddm = sh->ipc + SHM_DDM_OFF;
	memset_io(ddm, 0, SHM_DDM_BUFF_OFF);
	/* Minimal direct_dm v2 info + descriptor ring matching direct_dm.ko. */
	writeq(((u64)SHM_DDM_MAX_PKT << 8) | 2ULL, ddm + 0x00);
	writeq((SHM_DDM_CP_BASE + SHM_DDM_DESC_OFF) & 0xffffffffffULL,
	       ddm + 0x08);
	writeq((SHM_DDM_CP_BASE + SHM_DDM_BUFF_OFF) & 0xffffffffffULL,
	       ddm + 0x10);

	for (i = 0; i < SHM_DDM_NUM_DESC; i++) {
		u8 *d = ddm + SHM_DDM_DESC_OFF + (i * 16);
		u64 addr = (SHM_DDM_CP_BASE + SHM_DDM_BUFF_OFF +
			    ((u64)i * SHM_DDM_MAX_PKT)) & 0xffffffffffULL;

		writeq(addr, d);
		writeb((i == SHM_DDM_NUM_DESC - 1) ? 0x18 : 0x10, d + 11);
	}
	wmb();
}

static inline u64 exynos_shannon_pktproc_cp_base(const struct exynos_shannon *sh)
{
	return 0x0a90800000ULL;
}

static void exynos_shannon_init_pktproc_dl(struct exynos_shannon *sh)
{
	u64 cp_base = exynos_shannon_pktproc_cp_base(sh);
	void *pp;

	if (sh->ipc_size < SHM_PKTPROC_OFF + 0x1000)
		return;

	pp = sh->ipc + SHM_PKTPROC_OFF;
	memset_io(pp, 0, 0x1000);
	memset_io(sh->ipc + SHM_PKTPROC_OFF + SHM_PKTPROC_DL_DESC_OFF, 0,
		  SHM_PKTPROC_DL_NUM_DESC * SHM_PKTPROC_DL_DESC_SZ);
	/* Minimal pktproc_info_v2 matching cpif.ko pktproc_create()/pktproc_init(). */
	writel((0x800U << 8) | 1U, pp + 0x00);
	writel((u32)((cp_base + SHM_PKTPROC_DL_DESC_OFF) >> 4),
	       pp + 0x04);
	writel(SHM_PKTPROC_DL_NUM_DESC, pp + 0x08);
	writel((u32)((cp_base + SHM_PKTPROC_DL_BUFF_OFF) >> 4),
	       pp + 0x0c);
	writel(0, pp + 0x10);
	writel(0, pp + 0x14);
	wmb();
}

static void exynos_shannon_init_pktproc_ul(struct exynos_shannon *sh)
{
	u64 cp_base = exynos_shannon_pktproc_cp_base(sh);
	void *pp;

	if (sh->ipc_size < SHM_PKTPROC_OFF + SHM_PKTPROC_UL_BUFF_OFF +
			   (SHM_PKTPROC_UL_NUM_DESC * SHM_PKTPROC_UL_MAX_PKT))
		return;

	pp = sh->ipc + SHM_PKTPROC_OFF + SHM_PKTPROC_UL_INFO_OFF;
	memset_io(pp, 0, 0x1000);
	memset_io(sh->ipc + SHM_PKTPROC_OFF + SHM_PKTPROC_UL_DESC_OFF, 0,
		  SHM_PKTPROC_UL_NUM_DESC * 32);

	/* Minimal pktproc_ul_info matching cpif.ko pktproc_create_ul()/pktproc_init_ul(). */
	writeq(1ULL, pp + 0x00); /* num_queues = 1 in bits [3:0] */
	writel((u32)((cp_base + SHM_PKTPROC_UL_DESC_OFF) >> 4),
	       pp + 0x08);
	writel(SHM_PKTPROC_UL_NUM_DESC, pp + 0x0c);
	writel((u32)((cp_base + SHM_PKTPROC_UL_BUFF_OFF) >> 4),
	       pp + 0x10);
	writel(0, pp + 0x14); /* fore_ptr */
	writel(0, pp + 0x18); /* rear_ptr */
	wmb();
}

static void exynos_shannon_write_clk_table(struct exynos_shannon *sh)
{
	void *tbl = sh->ipc + SHM_CLK_TABLE_OFF;

	/* Minimal CT1 header matching cpif.ko write_clk_table_to_shmem(). */
	writel(0x00315443, tbl + 0x00); /* "CT1\0" */
	writel(5,          tbl + 0x04); /* num_tables */
	writel(0x0046494d, tbl + 0x08); /* "MIF\0" */
	writel(0,          tbl + 0x0c);
	writel(0x435f5043, tbl + 0x10); /* "CP_C" */
	writel(0,          tbl + 0x14);
	writel(0x00005043, tbl + 0x18); /* "CP\0\0" */
	writel(0,          tbl + 0x1c);
	writel(0x455f5043, tbl + 0x20); /* "CP_E" */
	writel(0,          tbl + 0x24);
	writel(0x4d5f5043, tbl + 0x28); /* "CP_M" */
	writel(0,          tbl + 0x2c);
}

static void exynos_shannon_init_info(struct exynos_shannon *sh)
{
	struct timespec64 ts;

	ktime_get_real_ts64(&ts);
	writel(SHM_CMSG_OFF, sh->ipc + SHM_OFF_CMSG_OFF);
	writel(SHM_SRINFO_OFF, sh->ipc + SHM_OFF_SRINFO_OFF);
	writel(SHM_CLK_TABLE_OFF, sh->ipc + SHM_OFF_CLK_TABLE_OFF);
	writel(SHM_SBD_DESC_OFF, sh->ipc + SHM_OFF_BUFF_DESC_OFF);
	writel(SHM_CAP_OFF, sh->ipc + SHM_OFF_CAP_OFF);
	writel(SHM_BTL_SIZE, sh->ipc + SHM_AP2CP_BTL_SIZE_OFF);
	writel((u32)ts.tv_sec, sh->ipc + SHM_AP2CP_KTIME_SEC_OFF);
	writel((u32)(ts.tv_nsec / NSEC_PER_USEC), sh->ipc + SHM_AP2CP_KTIME_USEC_OFF);
	wmb();
}

static int exynos_shannon_init_sbd(struct exynos_shannon *sh)
{
	const unsigned int nch = ARRAY_SIZE(shannon_sbd_channels);
	struct sbd_global_desc *gdesc = sh->ipc + SHM_SBD_DESC_OFF;
	struct sbd_rb_ch *rb_ch = sh->ipc + SHM_SBD_RB_CH_OFF;
	struct sbd_rb_desc *rb_desc = sh->ipc + SHM_SBD_RB_DESC_OFF;
	u32 cur_meta_off, cur_buf_off;
	unsigned int i, dir, k;

	if (nch > SHM_SBD_MAX_CH)
		return -EINVAL;

	memset_io(sh->ipc + SHM_SBD_DESC_OFF, 0, SHM_SBD_DESC_SIZE);

	/*
	 * Exact cpif.ko layout at ipc_mem + 0x800:
	 *   +0x000: sbd_global_desc (12 bytes)
	 *   +0x00c: sbd_rb_ch[32][2] (512 bytes)
	 *   +0x20c: sbd_rb_desc[32][2] (1280 bytes, 20 bytes each)
	 *   +0x70c: u16 rpwp[4][nch] (UL_RP, UL_WP, DL_RP, DL_WP)
	 *   then per-channel buff_pos[num] and buff_len[num] u32 arrays
	 *   per-channel buffer pool starting at ipc_mem + 0x10000
	 */
	sh->rpwp_off = SHM_SBD_RPWP_OFF;
	cur_meta_off = sh->rpwp_off + (4 * nch * sizeof(u16));
	cur_buf_off = SHM_SBD_BUF_OFF;

	gdesc->version = cpu_to_le32(SHM_SBD_VERSION);
	gdesc->num_channels = cpu_to_le32(nch);
	gdesc->rpwp_array_off = cpu_to_le32(sh->rpwp_off);

	for (i = 0; i < nch; i++) {
		const struct shannon_sbd_ch_cfg *cfg = &shannon_sbd_channels[i];
		u16 desc_ch = cfg->ch;

		for (dir = 0; dir < 2; dir++) {
			u16 num = dir ? cfg->dl_num : cfg->ul_num;
			u16 sz = dir ? cfg->dl_sz : cfg->ul_sz;
			u32 pos_off = cur_meta_off;
			u32 len_off = pos_off + (num * sizeof(u32));
			u32 next_meta = len_off + (num * sizeof(u32));
			u32 next_buf = cur_buf_off + ((u32)num * sz);
			u32 rbd_idx = (i * 2) + dir;
			u32 rbd_off = SHM_SBD_RB_DESC_OFF + (rbd_idx * sizeof(*rb_desc));
			__le32 *pos_arr, *len_arr;

			if (next_meta > SHM_SBD_BUF_OFF) {
				dev_err(sh->dev,
					"SBD metadata overflow at ch=0x%x dir=%u (0x%x > 0x%x)\n",
					cfg->ch, dir, next_meta, SHM_SBD_BUF_OFF);
				return -ENOMEM;
			}
			if (next_buf > SHM_IPC_LOG_OFF) {
				dev_err(sh->dev,
					"SBD buffer pool overflow at ch=0x%x dir=%u (0x%x > 0x%x)\n",
					cfg->ch, dir, next_buf, SHM_IPC_LOG_OFF);
				return -ENOMEM;
			}

			rb_ch[rbd_idx].rb_desc_off = cpu_to_le32(rbd_off);
			rb_ch[rbd_idx].buff_pos_array_off = cpu_to_le32(pos_off);

			rb_desc[rbd_idx].ch = cpu_to_le16(desc_ch);
			rb_desc[rbd_idx].reserved = 0;
			rb_desc[rbd_idx].dir = cpu_to_le16(dir);
			rb_desc[rbd_idx].signaling = cpu_to_le16(1);
			rb_desc[rbd_idx].sig_mask = cpu_to_le32(SHM_INT_NON_CMD(SHM_INT_SEND_F));
			rb_desc[rbd_idx].len = cpu_to_le16(num);
			rb_desc[rbd_idx].id = cpu_to_le16(i);
			rb_desc[rbd_idx].buff_size = cpu_to_le16(sz);
			rb_desc[rbd_idx].payload_offset = 0;

			pos_arr = sh->ipc + pos_off;
			len_arr = sh->ipc + len_off;
			for (k = 0; k < num; k++) {
				pos_arr[k] = cpu_to_le32(cur_buf_off + (k * sz));
				len_arr[k] = 0;
			}

			if (dir == 0) {
				sh->sbd_ul_pos_off[i] = pos_off;
				sh->sbd_ul_len_off[i] = len_off;
			} else {
				sh->sbd_dl_pos_off[i] = pos_off;
				sh->sbd_dl_len_off[i] = len_off;
			}

			cur_meta_off = next_meta;
			cur_buf_off = next_buf;
		}
	}

	wmb();
	dev_info(sh->dev,
		 "SBD initialized: %u channels, rpwp=0x%x, meta=0x%x..0x%x, pool=0x%x..0x%x\n",
		 nch, sh->rpwp_off, sh->rpwp_off + (4 * nch * (u32)sizeof(u16)),
		 cur_meta_off, SHM_SBD_BUF_OFF, cur_buf_off);
	return 0;
}

static int exynos_shannon_sbd_ch_idx(u8 ch)
{
	int i;

	/* Prefer normal multipdp (ID 9) over multipdp_hiprio (ID 8) for ch=0x00. */
	for (i = ARRAY_SIZE(shannon_sbd_channels) - 1; i >= 0; i--) {
		if (shannon_sbd_channels[i].ch == ch)
			return i;
	}
	return -ENOENT;
}

static int exynos_shannon_sbd_tx(struct exynos_shannon *sh, u8 ch, u8 tag_ch,
				 const void *data, size_t len)
{
	const struct shannon_sbd_ch_cfg *cfg;
	u16 *rpwp = sh->ipc + sh->rpwp_off;
	const unsigned int nch = ARRAY_SIZE(shannon_sbd_channels);
	int idx = exynos_shannon_sbd_ch_idx(ch);
	u32 buf_off, desc_len;
	u16 rp, wp, next;

	if (idx < 0 || !sh->sbd_ready || !sh->rpwp_off ||
	    !sh->sbd_ul_pos_off[idx] || !sh->sbd_ul_len_off[idx])
		return -ENODEV;

	cfg = &shannon_sbd_channels[idx];
	if (len > cfg->ul_sz)
		return -EMSGSIZE;

	rp = READ_ONCE(rpwp[idx]);
	wp = READ_ONCE(rpwp[nch + idx]);
	if (rp >= cfg->ul_num || wp >= cfg->ul_num)
		return -EIO;

	next = (wp + 1) % cfg->ul_num;
	if (next == rp)
		return -EBUSY;

	buf_off = readl(sh->ipc + sh->sbd_ul_pos_off[idx] + (wp * sizeof(u32)));
	if (buf_off + len > sh->ipc_size)
		return -EFAULT;

	memcpy(sh->ipc + buf_off, data, len);
	if (sh->tx_frames < 8) {
		sh->tx_frames++;
		dev_dbg(sh->dev,
			"SBD TX #%u ch=0x%02x (%s) len=%zu data=%*ph\n",
			sh->tx_frames, cfg->ch, cfg->name, len,
			min_t(int, len, 16), data);
	}
	desc_len = (u32)len;
	if (ch == SIPC5_CH_MULTIPDP) {
		u8 rmnet_ch = tag_ch ? tag_ch : SIPC5_CH_RMNET0;

		desc_len |= ((u32)rmnet_ch << 16);
		if (sh->tx_data_frames <= 8)
			dev_dbg(sh->dev,
				"DATA TX desc_len=0x%08x rmnet_ch=0x%02x idx=%d wp=%u\n",
				desc_len, rmnet_ch, idx, wp);
	}
	writel(desc_len, sh->ipc + sh->sbd_ul_len_off[idx] + (wp * sizeof(u32)));

	wmb();
	WRITE_ONCE(rpwp[nch + idx], next);
	wmb();
	if (sh->cp_online)
		exynos_shannon_ring_cp(sh, SHM_INT_NON_CMD(SHM_INT_SEND_F));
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

		if (!sh->sbd_dl_pos_off[i] || !sh->sbd_dl_len_off[i])
			continue;
		rp = READ_ONCE(rpwp[2 * nch + i]);
		wp = READ_ONCE(rpwp[3 * nch + i]);

		while (rp != wp && rp < cfg->dl_num) {
			u32 raw_len = readl(sh->ipc + sh->sbd_dl_len_off[i] +
					    (rp * sizeof(u32)));
			u32 len = raw_len & 0xffff;
			u32 buf_off = readl(sh->ipc + sh->sbd_dl_pos_off[i] +
					    (rp * sizeof(u32)));
			struct sk_buff *skb;

			if (len > 0 && len <= cfg->dl_sz &&
			    buf_off + len <= sh->ipc_size) {
				const u8 *frame = sh->ipc + buf_off;
				u8 tag_ch = (raw_len >> 16) & 0xff;
				bool is_rmnet = (tag_ch >= SIPC5_CH_RMNET0 &&
						 tag_ch < SIPC5_CH_RMNET0 + SHANNON_MAX_RMNET);

				if (sh->rx_frames < 16) {
					sh->rx_frames++;
					dev_dbg(sh->dev,
						"SBD RX #%u ch=0x%02x (%s) len=%u raw_len=0x%08x data=%*ph\n",
						sh->rx_frames, cfg->ch, cfg->name,
						len, raw_len, min_t(int, len, 16), frame);
				}

				if (cfg->ch == SIPC5_CH_MULTIPDP || is_rmnet) {
					u8 ch = (len > 4 && (frame[0] & 0xf0) == 0xf0) ?
						frame[1] : ((raw_len >> 16) & 0xff);
					struct net_device *ndev = NULL;

					if (!ch)
						ch = SIPC5_CH_RMNET0;

					if (ch >= SIPC5_CH_RMNET0 &&
					    ch < SIPC5_CH_RMNET0 + SHANNON_MAX_RMNET)
						ndev = sh->ndevs[ch - SIPC5_CH_RMNET0];
					if (!ndev)
						ndev = sh->ndevs[0];

					if (sh->rx_data_frames < 8) {
						sh->rx_data_frames++;
						dev_dbg(sh->dev,
							"DATA RX #%u ch=0x%02x len=%u ndev=%s data=%*ph\n",
							sh->rx_data_frames, ch, len,
							ndev ? ndev->name : "(null)",
							min_t(int, len, 16), frame);
					}

					if (ndev && netif_running(ndev)) {
						const u8 *pkt = frame;
						u32 pkt_len = len;
						__be16 proto;

						if (len > 4 && (frame[0] & 0xf0) == 0xf0) {
							u8 ver = frame[4] >> 4;

							if (ver == 4 || ver == 6) {
								pkt = frame + 4;
								pkt_len = len - 4;
							}
						}
						proto = ((pkt[0] >> 4) == 6) ?
							htons(ETH_P_IPV6) :
							htons(ETH_P_IP);
						skb = netdev_alloc_skb(ndev, pkt_len);
						if (skb) {
							skb_put_data(skb, pkt, pkt_len);
							skb->protocol = proto;
							ndev->stats.rx_packets++;
							ndev->stats.rx_bytes += pkt_len;
							netif_rx(skb);
						}
					}
				} else {
					for (p = 0; p < ARRAY_SIZE(sh->ports); p++) {
						if (sh->ports[p].ch == cfg->ch &&
						    sh->ports[p].open &&
						    sh->ports[p].wport) {
							skb = alloc_skb(len, GFP_ATOMIC);
							if (skb) {
								skb_put_data(skb, frame, len);
								wwan_port_rx(sh->ports[p].wport, skb);
							}
							break;
						}
					}
				}
			}

			rp = (rp + 1) % cfg->dl_num;
			WRITE_ONCE(rpwp[2 * nch + i], rp);
			wmb();
		}
	}

	if (sh->ipc_size >= SHM_PKTPROC_OFF + SHM_PKTPROC_DL_DESC_OFF +
			    (SHM_PKTPROC_DL_NUM_DESC * SHM_PKTPROC_DL_DESC_SZ)) {
		void *pp = sh->ipc + SHM_PKTPROC_OFF;
		u32 fore = readl(pp + 0x10);
		u32 rear = readl(pp + 0x14);

		while (rear != fore && rear < SHM_PKTPROC_DL_NUM_DESC) {
			const u8 *d = sh->ipc + SHM_PKTPROC_OFF +
				      SHM_PKTPROC_DL_DESC_OFF +
				      (rear * SHM_PKTPROC_DL_DESC_SZ);
			u32 data_addr = readl(d + 0x00);
			u16 pkt_len = readw(d + 0x10);
			u8 ch_id = readb(d + 0x12);
			u32 buff_off = data_addr -
				       (u32)(exynos_shannon_pktproc_cp_base(sh) +
					     SHM_PKTPROC_DL_BUFF_OFF);

			if (sh->rx_data_frames < 8) {
				sh->rx_data_frames++;
				dev_dbg(sh->dev,
					"PKTPROC_DL RX #%u rear=%u fore=%u addr=0x%08x len=%u ch=0x%02x desc=%*ph\n",
					sh->rx_data_frames, rear, fore,
					data_addr, pkt_len, ch_id,
					SHM_PKTPROC_DL_DESC_SZ, d);
			}

			if (ch_id != 0xff && pkt_len > 0 && pkt_len <= 0x800 &&
			    buff_off + pkt_len <= SHM_PKTPROC_DL_BUFF_SZ) {
				const u8 *pkt = sh->ipc + SHM_PKTPROC_OFF +
						SHM_PKTPROC_DL_BUFF_OFF + buff_off;
				struct net_device *ndev = NULL;

				if (ch_id >= SIPC5_CH_RMNET0 &&
				    ch_id < SIPC5_CH_RMNET0 + SHANNON_MAX_RMNET)
					ndev = sh->ndevs[ch_id - SIPC5_CH_RMNET0];
				if (!ndev)
					ndev = sh->ndevs[0];

				if (ndev && netif_running(ndev)) {
					struct sk_buff *skb = netdev_alloc_skb(ndev, pkt_len);

					if (skb) {
						skb_put_data(skb, pkt, pkt_len);
						skb->protocol = ((pkt[0] >> 4) == 6) ?
								htons(ETH_P_IPV6) :
								htons(ETH_P_IP);
						ndev->stats.rx_packets++;
						ndev->stats.rx_bytes += pkt_len;
						netif_rx(skb);
					}
				}
			}

			rear = (rear + 1) % SHM_PKTPROC_DL_NUM_DESC;
			writel(rear, pp + 0x14);
			wmb();
		}
	}
}

static void exynos_shannon_rx_work(struct work_struct *work)
{
	struct exynos_shannon *sh =
		container_of(work, struct exynos_shannon, rx_work);
	u32 msg = sh->last_cp2ap_msg;
	u32 st = readl(sh->ipc + SHM_CP2AP_STATUS_OFF);

	dev_dbg(sh->dev, "CP2AP msg=0x%x status=0x%x irqs=%u\n",
		msg, st, sh->rx_irqs);

	if (msg == SHM_CMD_INIT_START) {
		exynos_shannon_init_info(sh);
		exynos_shannon_init_pktproc_dl(sh);
		exynos_shannon_init_pktproc_ul(sh);
		exynos_shannon_init_direct_dm(sh);
		writel(SHM_AP_CAP0_DEFAULT, sh->ipc + SHM_AP_CAP0_OFF);
		writel(0, sh->ipc + SHM_AP_CAP1_OFF);
		if (!exynos_shannon_init_sbd(sh)) {
			wmb();
			exynos_shannon_ring_cp(sh, SHM_CMD_PIF_INIT_DONE);
			dev_info(sh->dev,
				 "INIT_START (0xc1) -> PIF_INIT_DONE (0xcd) (ap_cap=0x%lx/0x0)\n",
				 SHM_AP_CAP0_DEFAULT);
		}
	} else if (msg == SHM_CMD_PHONE_START) {
		u32 cp_cap0 = readl(sh->ipc + SHM_CP_CAP0_OFF);
		u32 cp_cap1 = readl(sh->ipc + SHM_CP_CAP1_OFF);

		/* Match cpif.ko init_legacy_link(): clear indices, set magic=0xaa, access=1, clk_table. */
		if (!sh->ipc_active) {
			unsigned int p;

			if (sh->ipc_size >= SHM_PKTPROC_OFF + SHM_PKTPROC_UL_INFO_OFF + 0x20) {
				void *up = sh->ipc + SHM_PKTPROC_OFF + SHM_PKTPROC_UL_INFO_OFF;

				dev_info(sh->dev,
					 "PKTPROC_UL[0..6]: %08x %08x %08x %08x %08x %08x %08x\n",
					 readl(up + 0x00), readl(up + 0x04),
					 readl(up + 0x08), readl(up + 0x0c),
					 readl(up + 0x10), readl(up + 0x14),
					 readl(up + 0x18));
			}

			memset_io(sh->ipc + 0x10, 0, 0x30);
			writel(SHM_MAGIC_IPC, sh->ipc + SHM_MAGIC_OFF);
			writel(1, sh->ipc + SHM_ACCESS_OFF);
			exynos_shannon_write_clk_table(sh);
			wmb();
			sh->ipc_active = true;
			for (p = 0; p < ARRAY_SIZE(sh->ports); p++) {
				if (sh->ports[p].open && !sh->init_end_sent) {
					sh->init_end_sent = true;
					dev_info(sh->dev,
						 "PHONE_START <- CP with port ch=0x%02x already open -> INIT_END (0xc2)\n",
						 sh->ports[p].ch);
					exynos_shannon_ring_cp(sh, SHM_CMD_INIT_END);
					break;
				}
			}
			if (!sh->init_end_sent)
				dev_info(sh->dev,
					 "PHONE_START <- CP (cp_cap=0x%08x/0x%08x, magic=0x%x, access=1); holding INIT_END (0xc2) until port open\n",
					 cp_cap0, cp_cap1, SHM_MAGIC_IPC);
		} else if (sh->init_end_sent && !sh->cp_online) {
			exynos_shannon_ring_cp(sh, SHM_CMD_INIT_END);
		}
	} else if (msg == SHM_CMD_CRASH_EXIT) {
		exynos_shannon_dump_state(sh, "cp-crash");
		exynos_shannon_dump_crash_info(sh, "cp-crash");
	} else if (msg == SHM_CMD_REQ_ACTIVE) {
		exynos_shannon_ring_cp(sh, SHM_CMD_RES_ACTIVE);
	}

	if (!sh->cp_online && msg != SHM_CMD_INIT_START &&
	    msg != SHM_CMD_PHONE_START && msg != SHM_CMD_CRASH_EXIT &&
	    (st & BIT(5))) {
		sh->cp_online = true;
		dev_info(sh->dev, "CP online (msg=0x%x status=0x%x); flushing SBD TX\n",
			 msg, st);
		exynos_shannon_ring_cp(sh, SHM_INT_NON_CMD(SHM_INT_SEND_F));
	}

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
	if (p->sh->ipc_active && !p->sh->init_end_sent) {
		p->sh->init_end_sent = true;
		dev_info(p->sh->dev, "port ch=0x%02x opened -> INIT_END (0xc2)\n",
			 p->ch);
		exynos_shannon_ring_cp(p->sh, SHM_CMD_INIT_END);
	}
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

	ret = exynos_shannon_sbd_tx(p->sh, p->ch, 0, skb->data, skb->len);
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

static int exynos_shannon_pktproc_tx(struct exynos_shannon *sh, u8 rmnet_ch,
				     const void *data, size_t len)
{
	void *pp, *desc, *buf;
	u32 wp, rp, next;
	u64 plen, cp_addr;

	if (!sh->cp_online || !len ||
	    len + SHM_PKTPROC_UL_PAD_LEN > SHM_PKTPROC_UL_MAX_PKT)
		return -EINVAL;

	if (sh->ipc_size < SHM_PKTPROC_OFF + SHM_PKTPROC_UL_BUFF_OFF +
			   (SHM_PKTPROC_UL_NUM_DESC * SHM_PKTPROC_UL_MAX_PKT))
		return -ENODEV;

	pp = sh->ipc + SHM_PKTPROC_OFF + SHM_PKTPROC_UL_INFO_OFF;
	wp = readl(pp + 0x14);
	rp = readl(pp + 0x18);
	if (wp >= SHM_PKTPROC_UL_NUM_DESC)
		return -EIO;

	next = (wp + 1) % SHM_PKTPROC_UL_NUM_DESC;
	if (next == rp)
		return -EBUSY;

	buf = sh->ipc + SHM_PKTPROC_OFF + SHM_PKTPROC_UL_BUFF_OFF +
	      (wp * SHM_PKTPROC_UL_MAX_PKT);
	memcpy(buf, data, len);

	desc = sh->ipc + SHM_PKTPROC_OFF + SHM_PKTPROC_UL_DESC_OFF + (wp * 32);
	plen = (u64)(len + SHM_PKTPROC_UL_PAD_LEN) & 0xfffffULL;
	cp_addr = (exynos_shannon_pktproc_cp_base(sh) + SHM_PKTPROC_UL_BUFF_OFF +
		   ((u64)wp * SHM_PKTPROC_UL_MAX_PKT)) & 0xfffffffffULL;
	writeq(plen | (plen << 32), desc + 0x00);
	writeq(cp_addr, desc + 0x08);
	writeq(((u64)rmnet_ch << 40) | 1ULL, desc + 0x10);
	writeq(0, desc + 0x18);

	if (sh->tx_data_frames < 8) {
		sh->tx_data_frames++;
		dev_dbg(sh->dev,
			"PKTPROC_UL TX #%u ch=0x%02x len=%zu wp=%u rp=%u data=%*ph\n",
			sh->tx_data_frames, rmnet_ch, len, wp, rp,
			min_t(int, len, 16), data);
	}

	wmb();
	writel(next, pp + 0x14);
	wmb();
	exynos_shannon_ring_cp(sh, SHM_INT_NON_CMD(SHM_INT_SEND_F));
	return 0;
}

static netdev_tx_t exynos_shannon_net_xmit(struct sk_buff *skb,
					   struct net_device *ndev)
{
	struct exynos_shannon_ndev_priv *priv = wwan_netdev_drvpriv(ndev);
	u8 rmnet_ch = SIPC5_CH_RMNET0 + priv->link_id;
	int ret;

	if (skb_linearize(skb)) {
		ndev->stats.tx_dropped++;
		dev_kfree_skb_any(skb);
		return NETDEV_TX_OK;
	}

	ret = exynos_shannon_pktproc_tx(priv->sh, rmnet_ch,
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

	if (if_id >= SHANNON_MAX_RMNET)
		return -EINVAL;
	if (sh->ndevs[if_id])
		return -EEXIST;

	priv->sh = sh;
	priv->link_id = if_id;
	ret = register_netdevice(ndev);
	if (!ret)
		sh->ndevs[if_id] = ndev;
	return ret;
}

static void exynos_shannon_wwan_dellink(void *ctxt, struct net_device *ndev,
					struct list_head *head)
{
	struct exynos_shannon_ndev_priv *priv = wwan_netdev_drvpriv(ndev);
	struct exynos_shannon *sh = ctxt;

	if (priv->link_id < SHANNON_MAX_RMNET &&
	    sh->ndevs[priv->link_id] == ndev)
		sh->ndevs[priv->link_id] = NULL;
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

	{
		u32 magic = readl(sh->ipc + SHM_MAGIC_OFF);

		if (magic == SHM_MAGIC_BOOT_DONE || magic == SHM_MAGIC_IPC) {
			u32 cp_msg = readl(sh->ipc + SHM_CP2AP_MSG_OFF);

			exynos_shannon_dump_crash_info(sh, "reattach-pre");
			sh->udl_done = true;
			if (cp_msg == SHM_CMD_CRASH_EXIT) {
				sh->sbd_ready = false;
				dev_warn(dev,
					 "CP is in CRASH_EXIT (0xc9); preserving SBD/srinfo untouched\n");
			} else {
				exynos_shannon_init_info(sh);
				writel(SHM_AP_CAP0_DEFAULT,
				       sh->ipc + SHM_AP_CAP0_OFF);
				writel(0, sh->ipc + SHM_AP_CAP1_OFF);
				ret = exynos_shannon_init_sbd(sh);
				sh->sbd_ready = !ret;
				dev_info(dev,
					 "reattaching to running MAIN CP: sbd_ready=%d rpwp=0x%x\n",
					 sh->sbd_ready, sh->rpwp_off);
			}
			exynos_shannon_dump_state(sh, "reattach");
		} else {
			/* Ensure info region, AP status, and bootloader RAW rings are ready before UDL. */
			exynos_shannon_init_info(sh);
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

			/* Initialize PKTPROC_DL/UL headers, SBD descriptor table, and boot-exit magic. */
			exynos_shannon_init_pktproc_dl(sh);
			exynos_shannon_init_pktproc_ul(sh);
			ret = exynos_shannon_init_sbd(sh);
			writel(SHM_MAGIC_BOOT_DONE, sh->ipc + SHM_MAGIC_OFF);
			sh->sbd_ready = !ret;
			wmb();
			msleep(200);
			exynos_shannon_dump_state(sh, "post-sbd");
		}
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
