/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Auxiliary bus interface between Exynos Shannon CP remoteproc and WWAN drivers.
 */

#ifndef __LINUX_SOC_SAMSUNG_EXYNOS_CP_H
#define __LINUX_SOC_SAMSUNG_EXYNOS_CP_H

#include <linux/auxiliary_bus.h>
#include <linux/types.h>

struct mbox_chan;

/**
 * struct exynos_cp_aux_dev - shared transport handle for the Shannon CP WWAN driver
 * @adev: auxiliary bus device ("exynos_cp.wwan")
 * @ipc_mem: kernel mapping of the IPC reserved-memory region (cp_rmem1)
 * @ipc_phys: physical base address of the IPC reserved-memory region
 * @ipc_size: size in bytes of the IPC reserved-memory region
 * @mbox_msg: AP2CP/CP2AP message mailbox channel
 * @rx_cb: optional callback invoked on CP2AP mailbox doorbell IRQ
 * @rx_priv: opaque private pointer passed to @rx_cb
 */
struct exynos_cp_aux_dev {
	struct auxiliary_device adev;
	void *ipc_mem;
	phys_addr_t ipc_phys;
	size_t ipc_size;
	struct mbox_chan *mbox_msg;
	void (*rx_cb)(void *priv, u32 msg);
	void *rx_priv;
};

static inline struct exynos_cp_aux_dev *
to_exynos_cp_aux_dev(struct auxiliary_device *adev)
{
	return container_of(adev, struct exynos_cp_aux_dev, adev);
}

#endif /* __LINUX_SOC_SAMSUNG_EXYNOS_CP_H */
