/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright(c) 2020 - 2023 Allwinner Technology Co.,Ltd. All rights reserved. */
/*
 * The driver of SUNXI SecuritySystem controller.
 *
 * Copyright (C) 2013 Allwinner.
 *
 * Mintow <duanmintao@allwinnertech.com>
 *
 * This file is licensed under the terms of the GNU General Public
 * License version 2.  This program is licensed "as is" without any
 * warranty of any kind, whether express or implied.
 */

#include <linux/init.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/spinlock.h>
#include <linux/errno.h>
#include <linux/interrupt.h>
#include <linux/clk.h>
#include <linux/reset.h>
#include <linux/slab.h>
#include <linux/platform_device.h>
#include <linux/fs.h>
#include <linux/cdev.h>

#include <linux/dmaengine.h>
#include <linux/dma-mapping.h>
#include <linux/dmapool.h>

#include "sunxi_ce_cdev.h"
#include "v5/sunxi_ce_reg.h"

#include <linux/of.h>
#include <linux/of_irq.h>
#include <linux/of_address.h>


sunxi_ce_cdev_t	*ce_cdev;

static DEFINE_MUTEX(ce_lock);

void ce_dev_lock(void)
{
	mutex_lock(&ce_lock);
}

void ce_dev_unlock(void)
{
	mutex_unlock(&ce_lock);
}

void __iomem *ss_membase(void)
{
	return ce_cdev->base_addr;
}

void ce_reset(void)
{
	SS_ENTER();
	reset_control_assert(ce_cdev->reset);
	reset_control_deassert(ce_cdev->reset);
#ifdef CE_DBL_ENT_SRC_EN
	/* TRNG double entropy should be enabled when ce is enabled */
	ss_trng_dbl_ent_en();
#endif
}

#if IS_ENABLED(CONFIG_AW_HWRNG_DRIVER)
int ce_get_hardware_random(u8 *dst, u32 dlen, int flag)
{
	crypto_rng_req_ctx_t req;

	memset(&req, 0x0, sizeof(crypto_rng_req_ctx_t));

	req.channel_id = 0;
	req.trng = 1;
	req.dst_buffer = dst;
	req.dst_length = dlen;

	return do_rng_crypto(&req);
}
#endif

/* Requeset the resource: IRQ, mem */
static int sunxi_ce_res_request(sunxi_ce_cdev_t *p_cdev)
{
	int ret;
	struct device_node *pnode = p_cdev->pnode;

	p_cdev->irq = irq_of_parse_and_map(pnode, SS_RES_INDEX);
	if (p_cdev->irq == 0) {
		SS_ERR("Failed to get the CE IRQ.\n");
		return -EINVAL;
	}

	ret = request_irq(p_cdev->irq,
			sunxi_ce_irq_handler, 0, p_cdev->dev_name, p_cdev);
	if (ret != 0) {
		SS_ERR("Cannot request IRQ\n");
		p_cdev->irq = 0;
		return ret;
	}

	return 0;
}

/* Release the resource: IRQ, mem */
static int sunxi_ce_res_release(sunxi_ce_cdev_t *p_cdev)
{
	/*
	 * free_irq() first: it waits for the handler to finish, and the
	 * handler reads the registers that iounmap() removes.
	 */
	if (p_cdev->irq) {
		free_irq(p_cdev->irq, p_cdev);
		p_cdev->irq = 0;
	}
	if (p_cdev->base_addr) {
		iounmap(p_cdev->base_addr);
		p_cdev->base_addr = NULL;
	}
	if (p_cdev->pnode) {
		of_node_put(p_cdev->pnode);
		p_cdev->pnode = NULL;
	}
	return 0;
}

/*
 * A required resource is usable only when it is a valid pointer.  Providers
 * may return NULL from of_clk_get_by_name()/of_reset_control_get(), and
 * PTR_ERR(NULL) would hide that failure as success.
 */
static int sunxi_ce_res_err(const void *res)
{
	return IS_ERR(res) ? PTR_ERR(res) : -ENODEV;
}

static s32 sunxi_get_ce_device_node(struct device_node **pnode, void __iomem **base,
		s8 *compatible)
{
	*pnode = of_find_compatible_node(NULL, NULL, compatible);
	if (IS_ERR_OR_NULL(*pnode)) {
		SS_ERR("Failed to find \"%s\" in dts.\n", compatible);
		*pnode = NULL;
		return -EINVAL;
	}

	*base = of_iomap(*pnode, 0);  /* reg[0] must be accessible. */
	if (*base == NULL) {
		SS_ERR("Unable to remap IO\n");
		of_node_put(*pnode);
		*pnode = NULL;
		return -ENXIO;
	}
	SS_DBG("Base addr of \"%s\" is %p\n", compatible, *base);
	return 0;
}

static int sunxi_ce_hw_init(sunxi_ce_cdev_t *p_cdev)
{
	int ret = 0;
#ifndef SET_CE_CLKFRE_MODE2
	u32 gen_clkrate;
#endif

	ret = sunxi_get_ce_device_node(&p_cdev->pnode, &p_cdev->base_addr, SUNXI_CE_DEV_NODE_NAME);
	if (ret) {
		SS_ERR("sunxi_get_ce_device_node fail, return %x\n", ret);
		return ret;
	}

	/* get src clk reg, optional */
	p_cdev->pclk = of_clk_get_by_name(p_cdev->pnode, "clk_src");
	if (IS_ERR_OR_NULL(p_cdev->pclk)) {
		pr_warn("Unable to get src clock\n");
		p_cdev->pclk = NULL;
	}

	/* get ce clk reg */
	p_cdev->ce_clk = of_clk_get_by_name(p_cdev->pnode, "ce_clk");
	if (IS_ERR_OR_NULL(p_cdev->ce_clk)) {
		SS_ERR("Fail to get module clk\n");
		ret = sunxi_ce_res_err(p_cdev->ce_clk);
		p_cdev->ce_clk = NULL;
		goto err_put_clks;
	}

	/* get bus ce reg */
	p_cdev->bus_clk = of_clk_get_by_name(p_cdev->pnode, "bus_ce");
	if (IS_ERR_OR_NULL(p_cdev->bus_clk)) {
		SS_ERR("Fail to get bus clk\n");
		ret = sunxi_ce_res_err(p_cdev->bus_clk);
		p_cdev->bus_clk = NULL;
		goto err_put_clks;
	}

	/* get mbus ce reg, optional */
	p_cdev->mbus_clk = of_clk_get_by_name(p_cdev->pnode, "mbus_ce");
	if (IS_ERR_OR_NULL(p_cdev->mbus_clk)) {
		pr_warn("Fail to get mbus clk\n");
		p_cdev->mbus_clk = NULL;
	}

	/* get ce sys clk reg, optional */
	p_cdev->ce_sys_clk = of_clk_get_by_name(p_cdev->pnode, "ce_sys_clk");
	if (IS_ERR_OR_NULL(p_cdev->ce_sys_clk)) {
		SS_ERR("Fail to get module ce sys clk\n");
		p_cdev->ce_sys_clk = NULL;
	}

#ifndef SET_CE_CLKFRE_MODE2
	/* get ce need configure clk */
	if (of_property_read_u32(p_cdev->pnode, "clock-frequency", &gen_clkrate)) {

		SS_ERR("Unable to get clock-frequency.\n");
		/* return -EINVAL; */
	}
	SS_DBG("The clk freq: %d\n", gen_clkrate);
#endif
	p_cdev->reset = of_reset_control_get(p_cdev->pnode, NULL);
	if (IS_ERR_OR_NULL(p_cdev->reset)) {
		SS_ERR("Fail to get reset clk\n");
		ret = sunxi_ce_res_err(p_cdev->reset);
		p_cdev->reset = NULL;
		goto err_put_clks;
	}

	/* deassert ce reset */
	if (reset_control_deassert(p_cdev->reset)) {
		SS_ERR("Couldn't deassert reset\n");
		ret = -EBUSY;
		goto err_put_reset;
	}

	if (!IS_ERR_OR_NULL(p_cdev->pclk)) {
		SS_DBG("SS mclk %luMHz, p_cdev->pclk %luMHz\n", clk_get_rate(p_cdev->ce_clk)/1000000,
				clk_get_rate(p_cdev->pclk)/1000000);
	}

	/* enable ce gating */
	if (clk_prepare_enable(p_cdev->bus_clk)) {
		SS_ERR("Couldn't enable bus gating\n");
		ret = -EBUSY;
		goto err_assert_reset;
	}

	/* enable ce clk */
	if (clk_prepare_enable(p_cdev->ce_clk)) {
		SS_ERR("Couldn't enable ce clock\n");
		ret = -EBUSY;
		goto err_disable_bus;
	}

	/* enable ce mbus_clock */
	if (!IS_ERR_OR_NULL(p_cdev->mbus_clk)) {
		if (clk_prepare_enable(p_cdev->mbus_clk)) {
			SS_ERR("Couldn't enable ce mbus clock\n");
			ret = -EBUSY;
			goto err_disable_ce;
		}
	}

	/* enable ce sys clk */
	if (!IS_ERR_OR_NULL(p_cdev->ce_sys_clk)) {
		if (clk_prepare_enable(p_cdev->ce_sys_clk)) {
			SS_ERR("Couldn't enable ce sys clock\n");
			ret = -EBUSY;
			goto err_disable_mbus;
		}
	}

	ret = sunxi_ce_res_request(p_cdev);
	if (ret) {
		SS_ERR("sunxi_ce_res_request fail, return %d\n", ret);
		goto err_disable_sys;
	}

#ifdef CE_DBL_ENT_SRC_EN
	/* TRNG double entropy should be enabled when ce is enabled */
	ss_trng_dbl_ent_en();
#endif

	return 0;

err_disable_sys:
	if (!IS_ERR_OR_NULL(p_cdev->ce_sys_clk))
		clk_disable_unprepare(p_cdev->ce_sys_clk);
err_disable_mbus:
	if (!IS_ERR_OR_NULL(p_cdev->mbus_clk))
		clk_disable_unprepare(p_cdev->mbus_clk);
err_disable_ce:
	clk_disable_unprepare(p_cdev->ce_clk);
err_disable_bus:
	clk_disable_unprepare(p_cdev->bus_clk);
err_assert_reset:
	reset_control_assert(p_cdev->reset);
err_put_reset:
	reset_control_put(p_cdev->reset);
	p_cdev->reset = NULL;
err_put_clks:
	if (!IS_ERR_OR_NULL(p_cdev->ce_sys_clk)) {
		clk_put(p_cdev->ce_sys_clk);
		p_cdev->ce_sys_clk = NULL;
	}
	if (!IS_ERR_OR_NULL(p_cdev->mbus_clk)) {
		clk_put(p_cdev->mbus_clk);
		p_cdev->mbus_clk = NULL;
	}
	if (!IS_ERR_OR_NULL(p_cdev->bus_clk)) {
		clk_put(p_cdev->bus_clk);
		p_cdev->bus_clk = NULL;
	}
	if (!IS_ERR_OR_NULL(p_cdev->ce_clk)) {
		clk_put(p_cdev->ce_clk);
		p_cdev->ce_clk = NULL;
	}
	if (!IS_ERR_OR_NULL(p_cdev->pclk)) {
		clk_put(p_cdev->pclk);
		p_cdev->pclk = NULL;
	}
	sunxi_ce_res_release(p_cdev);
	return ret;
}

static int sunxi_ce_hw_exit(void)
{
	/*
	 * hw_init() requested the IRQ last, so undo it first: once free_irq()
	 * returns no handler can touch the registers while the clocks are
	 * gated or the mapping is removed.
	 */
	sunxi_ce_res_release(ce_cdev);

	if (!IS_ERR_OR_NULL(ce_cdev->ce_sys_clk)) {
		clk_disable_unprepare(ce_cdev->ce_sys_clk);
		clk_put(ce_cdev->ce_sys_clk);
		ce_cdev->ce_sys_clk = NULL;
	}
	if (!IS_ERR_OR_NULL(ce_cdev->mbus_clk)) {
		clk_disable_unprepare(ce_cdev->mbus_clk);
		clk_put(ce_cdev->mbus_clk);
		ce_cdev->mbus_clk = NULL;
	}
	if (!IS_ERR_OR_NULL(ce_cdev->ce_clk)) {
		clk_disable_unprepare(ce_cdev->ce_clk);
		clk_put(ce_cdev->ce_clk);
		ce_cdev->ce_clk = NULL;
	}
	if (!IS_ERR_OR_NULL(ce_cdev->bus_clk)) {
		clk_disable_unprepare(ce_cdev->bus_clk);
		clk_put(ce_cdev->bus_clk);
		ce_cdev->bus_clk = NULL;
	}
	if (!IS_ERR_OR_NULL(ce_cdev->pclk)) {
		clk_put(ce_cdev->pclk);
		ce_cdev->pclk = NULL;
	}

	if (!IS_ERR_OR_NULL(ce_cdev->reset)) {
		reset_control_assert(ce_cdev->reset);
		reset_control_put(ce_cdev->reset);
		ce_cdev->reset = NULL;
	}

	return 0;
}

static u64 sunxi_ss_dma_mask = DMA_BIT_MASK(64);


static int sunxi_ce_open(struct inode *inode, struct file *file)
{
	file->private_data = ce_cdev;
	return 0;
}

static int sunxi_ce_release(struct inode *inode, struct file *file)
{
	file->private_data = NULL;
	return 0;
}

static ssize_t sunxi_ce_write(struct file *file, const char __user *buf, size_t count, loff_t *ppos)
{
	return 0;
}

static ssize_t sunxi_ce_read(struct file *file, char __user *buf, size_t count, loff_t *ppos)
{
	return 0;
}

static int sunxi_ce_mmap(struct file *file, struct vm_area_struct *vma)
{
	return 0;
}

#define CE_MAX_OWNED_BUFS	4

/* Buffers copied from a user request; freed exactly once after the ioctl. */
struct ce_owned_bufs {
	u8 *buf[CE_MAX_OWNED_BUFS];
	unsigned int count;
};

/*
 * Copy a user buffer into driver-owned memory and record it in @owned.
 * The request field is updated only after a successful copy, so a failed
 * copy never hands a user pointer to the driver's cleanup path.
 */
static int sunxi_copy_from_user(const void __user *usr, u8 **field, u32 size,
				struct ce_owned_bufs *owned)
{
	u8 *tmp;
	int ret;

	if (owned->count >= CE_MAX_OWNED_BUFS) {
		SS_ERR("too many buffers\n");
		return -ENOMEM;
	}

	tmp = kzalloc(size, GFP_KERNEL);
	if (!tmp) {
		SS_ERR("kzalloc fail\n");
		return -ENOMEM;
	}

	ret = copy_from_user(tmp, usr, size);
	if (ret) {
		SS_ERR("copy_from_user fail\n");
		kfree(tmp);
		return -EFAULT;
	}

	*field = tmp;
	owned->buf[owned->count++] = tmp;
	return 0;
}

static void ce_free_owned_bufs(struct ce_owned_bufs *owned)
{
	unsigned int i;

	for (i = 0; i < owned->count; i++)
		kfree(owned->buf[i]);
	owned->count = 0;
}

static int sunxi_ce_channel_request(void)
{
	int i;
	unsigned long flags;

	spin_lock_irqsave(&ce_cdev->lock, flags);
	for (i = 0; i < SS_FLOW_NUM; i++) {
		if (ce_cdev->flows[i].available == SS_FLOW_AVAILABLE) {
			ce_cdev->flows[i].available = SS_FLOW_UNAVAILABLE;
			SS_DBG("The flow %d is available.\n", i);
			break;
		}
	}
	ce_cdev->flag = 1;
	spin_unlock_irqrestore(&ce_cdev->lock, flags);

	if (i == SS_FLOW_NUM) {
		SS_ERR("Failed to get an available flow.\n");
		i = -1;
	}
	return i;
}

static void sunxi_ce_channel_free(int id)
{
	unsigned long flags;

	spin_lock_irqsave(&ce_cdev->lock, flags);
	ce_cdev->flows[id].available = SS_FLOW_AVAILABLE;
	ce_cdev->flag = 0;
	SS_DBG("The flow %d is free.\n", id);
	spin_unlock_irqrestore(&ce_cdev->lock, flags);
}

/* The V5 helpers index ce_cdev->flows[] with the user supplied id. */
static bool sunxi_ce_channel_id_valid(int id)
{
	return id >= 0 && id < SS_FLOW_NUM;
}

static int ioctl_aes_crypto(unsigned int cmd, unsigned long arg)
{
	crypto_aes_req_ctx_t *aes_req_ctx;
	struct ce_owned_bufs owned = { 0 };
	const void __user *key_usr;
	const void __user *iv_usr;
	phys_addr_t usr_dst_addr;
	int ret;

	SS_DBG("arg_size = 0x%x\n", _IOC_SIZE(cmd));
	if (_IOC_SIZE(cmd) != sizeof(crypto_aes_req_ctx_t)) {
		SS_DBG("arg_size != sizeof(crypto_aes_req_ctx_t)\n");
		return -EINVAL;
	}

	ce_dev_lock();

	aes_req_ctx = kzalloc(sizeof(crypto_aes_req_ctx_t), GFP_KERNEL);
	if (!aes_req_ctx) {
		SS_ERR("kzalloc aes_req_ctx fail\n");
		ret = -ENOMEM;
		goto out_unlock;
	}

	ret = copy_from_user(aes_req_ctx, (const void __user *)arg,
			     sizeof(crypto_aes_req_ctx_t));
	if (ret) {
		SS_ERR("copy_from_user fail\n");
		ret = -EFAULT;
		goto out_free_ctx;
	}

	if (!sunxi_ce_channel_id_valid(aes_req_ctx->channel_id)) {
		SS_ERR("Invalid channel id %d\n", aes_req_ctx->channel_id);
		ret = -EINVAL;
		goto out_free_ctx;
	}

	usr_dst_addr = (phys_addr_t)(uintptr_t)aes_req_ctx->dst_buffer;
	key_usr = aes_req_ctx->key_buffer;
	iv_usr = aes_req_ctx->iv_buf;

	ret = sunxi_copy_from_user(key_usr, &aes_req_ctx->key_buffer,
				   aes_req_ctx->key_length, &owned);
	if (ret)
		goto out_free;

	ret = sunxi_copy_from_user(iv_usr, &aes_req_ctx->iv_buf,
				   aes_req_ctx->iv_length, &owned);
	if (ret)
		goto out_free;

	if (!aes_req_ctx->ion_flag) {
		const void __user *src_usr = aes_req_ctx->src_buffer;
		const void __user *dst_usr = aes_req_ctx->dst_buffer;

		ret = sunxi_copy_from_user(src_usr, &aes_req_ctx->src_buffer,
					   aes_req_ctx->src_length, &owned);
		if (ret)
			goto out_free;

		ret = sunxi_copy_from_user(dst_usr, &aes_req_ctx->dst_buffer,
					   aes_req_ctx->dst_length, &owned);
		if (ret)
			goto out_free;
	}

	SS_DBG("do_aes_crypto start\n");
	ret = do_aes_crypto(aes_req_ctx);
	if (ret) {
		SS_ERR("do_aes_crypto fail\n");
		goto out_free;
	}

	if (!aes_req_ctx->ion_flag) {
		ret = copy_to_user((void __user *)(uintptr_t)usr_dst_addr,
				   aes_req_ctx->dst_buffer,
				   aes_req_ctx->dst_length);
		if (ret) {
			SS_ERR("copy_to_user fail\n");
			ret = -EFAULT;
			goto out_free;
		}
	}

	ret = 0;

out_free:
	ce_free_owned_bufs(&owned);
out_free_ctx:
	kfree(aes_req_ctx);
out_unlock:
	ce_dev_unlock();
	return ret;
}

#ifdef SS_SUPPORT_CE_V5
static int ioctl_rsa_crypto(unsigned int cmd, unsigned long arg)
{
	crypto_rsa_req_ctx_t *rsa_req_ctx;
	struct ce_owned_bufs owned = { 0 };
	const void __user *dst_usr;
	const void __user *sign_usr;
	const void __user *pkey_usr;
	phys_addr_t usr_dst_addr;
	int ret;

	SS_DBG("arg_size = 0x%x\n", _IOC_SIZE(cmd));
	if (_IOC_SIZE(cmd) != sizeof(crypto_rsa_req_ctx_t)) {
		SS_DBG("arg_size != sizeof(crypto_rsa_req_ctx_t)\n");
		return -EINVAL;
	}

	ce_dev_lock();

	rsa_req_ctx = kzalloc(sizeof(crypto_rsa_req_ctx_t), GFP_KERNEL);
	if (!rsa_req_ctx) {
		SS_ERR("kzalloc rsa_req_ctx fail\n");
		ret = -ENOMEM;
		goto out_unlock;
	}

	ret = copy_from_user(rsa_req_ctx, (const void __user *)arg,
			     sizeof(crypto_rsa_req_ctx_t));
	if (ret) {
		SS_ERR("copy_from_user fail\n");
		ret = -EFAULT;
		goto out_free_ctx;
	}

	if (!sunxi_ce_channel_id_valid(rsa_req_ctx->channel_id)) {
		SS_ERR("Invalid channel id %d\n", rsa_req_ctx->channel_id);
		ret = -EINVAL;
		goto out_free_ctx;
	}

	usr_dst_addr = (phys_addr_t)(uintptr_t)rsa_req_ctx->dst_buffer;
	dst_usr = rsa_req_ctx->dst_buffer;
	sign_usr = rsa_req_ctx->sign_buffer;
	pkey_usr = rsa_req_ctx->pkey_buffer;

	ret = sunxi_copy_from_user(dst_usr, &rsa_req_ctx->dst_buffer,
				   rsa_req_ctx->dst_length, &owned);
	if (ret)
		goto out_free;

	ret = sunxi_copy_from_user(sign_usr, &rsa_req_ctx->sign_buffer,
				   rsa_req_ctx->sign_length, &owned);
	if (ret)
		goto out_free;

	ret = sunxi_copy_from_user(pkey_usr, &rsa_req_ctx->pkey_buffer,
				   rsa_req_ctx->pkey_length, &owned);
	if (ret)
		goto out_free;

	SS_DBG("do_rsa_crypto start\n");
	ret = do_rsa_crypto(rsa_req_ctx);
	if (ret) {
		SS_ERR("do_rsa_crypto fail\n");
		goto out_free;
	}

	ret = copy_to_user((void __user *)(uintptr_t)usr_dst_addr,
			   rsa_req_ctx->dst_buffer, rsa_req_ctx->dst_length);
	if (ret) {
		SS_ERR("copy_to_user fail\n");
		ret = -EFAULT;
		goto out_free;
	}

	ret = 0;

out_free:
	ce_free_owned_bufs(&owned);
out_free_ctx:
	kfree(rsa_req_ctx);
out_unlock:
	ce_dev_unlock();
	return ret;
}

static int ioctl_ecc_crypto(unsigned int cmd, unsigned long arg)
{
	crypto_ecc_req_ctx_t *ecc_req_ctx;
	struct ce_owned_bufs owned = { 0 };
	const void __user *dst_usr;
	const void __user *iv_usr;
	const void __user *key_usr;
	const void __user *src_usr;
	phys_addr_t usr_dst_addr;
	int ret;

	SS_DBG("arg_size = 0x%x\n", _IOC_SIZE(cmd));
	if (_IOC_SIZE(cmd) != sizeof(crypto_ecc_req_ctx_t)) {
		SS_DBG("arg_size != sizeof(crypto_ecc_req_ctx_t)\n");
		return -EINVAL;
	}

	ce_dev_lock();

	ecc_req_ctx = kzalloc(sizeof(crypto_ecc_req_ctx_t), GFP_KERNEL);
	if (!ecc_req_ctx) {
		SS_ERR("kzalloc ecc_req_ctx fail\n");
		ret = -ENOMEM;
		goto out_unlock;
	}

	ret = copy_from_user(ecc_req_ctx, (const void __user *)arg,
			     sizeof(crypto_ecc_req_ctx_t));
	if (ret) {
		SS_ERR("copy_from_user fail\n");
		ret = -EFAULT;
		goto out_free_ctx;
	}

	if (!sunxi_ce_channel_id_valid(ecc_req_ctx->channel_id)) {
		SS_ERR("Invalid channel id %d\n", ecc_req_ctx->channel_id);
		ret = -EINVAL;
		goto out_free_ctx;
	}

	usr_dst_addr = (phys_addr_t)ecc_req_ctx->dst_buffer;
	dst_usr = ecc_req_ctx->dst_buffer;
	iv_usr = ecc_req_ctx->iv_buffer;
	key_usr = ecc_req_ctx->key_buffer;
	src_usr = ecc_req_ctx->src_buffer;

	ret = sunxi_copy_from_user(dst_usr, &ecc_req_ctx->dst_buffer,
				   ecc_req_ctx->dst_length, &owned);
	if (ret)
		goto out_free;

	ret = sunxi_copy_from_user(iv_usr, &ecc_req_ctx->iv_buffer,
				   ecc_req_ctx->iv_length, &owned);
	if (ret)
		goto out_free;

	ret = sunxi_copy_from_user(key_usr, &ecc_req_ctx->key_buffer,
				   ecc_req_ctx->key_length, &owned);
	if (ret)
		goto out_free;

	ret = sunxi_copy_from_user(src_usr, &ecc_req_ctx->src_buffer,
				   ecc_req_ctx->src_length, &owned);
	if (ret)
		goto out_free;

	SS_DBG("do_ecc_crypto start\n");
	ret = do_ecc_crypto(ecc_req_ctx);
	if (ret) {
		SS_ERR("do_ecc_crypto fail\n");
		goto out_free;
	}

	ret = copy_to_user((void __user *)(uintptr_t)usr_dst_addr,
			   ecc_req_ctx->dst_buffer, ecc_req_ctx->dst_length);
	if (ret) {
		SS_ERR("copy_to_user fail\n");
		ret = -EFAULT;
		goto out_free;
	}

	ret = 0;

out_free:
	ce_free_owned_bufs(&owned);
out_free_ctx:
	kfree(ecc_req_ctx);
out_unlock:
	ce_dev_unlock();
	return ret;
}

static int ioctl_hash_crypto(unsigned int cmd, unsigned long arg)
{
	crypto_hash_req_ctx_t *hash_req_ctx;
	struct ce_owned_bufs owned = { 0 };
	phys_addr_t usr_dst_addr;
	int ret;

	SS_DBG("arg_size = 0x%x\n", _IOC_SIZE(cmd));
	if (_IOC_SIZE(cmd) != sizeof(crypto_hash_req_ctx_t)) {
		SS_DBG("arg_size != sizeof(crypto_hash_req_ctx_t)\n");
		return -EINVAL;
	}

	ce_dev_lock();

	hash_req_ctx = kzalloc(sizeof(crypto_hash_req_ctx_t), GFP_KERNEL);
	if (!hash_req_ctx) {
		SS_ERR("kzalloc hash_req_ctx fail\n");
		ret = -ENOMEM;
		goto out_unlock;
	}

	ret = copy_from_user(hash_req_ctx, (const void __user *)arg,
			     sizeof(crypto_hash_req_ctx_t));
	if (ret) {
		SS_ERR("copy_from_user fail\n");
		ret = -EFAULT;
		goto out_free_ctx;
	}

	if (!sunxi_ce_channel_id_valid(hash_req_ctx->channel_id)) {
		SS_ERR("Invalid channel id %d\n", hash_req_ctx->channel_id);
		ret = -EINVAL;
		goto out_free_ctx;
	}

	usr_dst_addr = (phys_addr_t)(uintptr_t)hash_req_ctx->dst_buffer;

	{
		const void __user *dst_usr = hash_req_ctx->dst_buffer;

		ret = sunxi_copy_from_user(dst_usr,
					   &hash_req_ctx->dst_buffer,
					   hash_req_ctx->dst_length, &owned);
	}
	if (ret)
		goto out_free;

	if (!hash_req_ctx->ion_flag) {
		const void __user *text_usr = hash_req_ctx->text_buffer;

		ret = sunxi_copy_from_user(text_usr,
					   &hash_req_ctx->text_buffer,
					   hash_req_ctx->text_length, &owned);
		if (ret)
			goto out_free;
	}

	if (hash_req_ctx->key_length) {
		const void __user *key_usr = hash_req_ctx->key_buffer;

		ret = sunxi_copy_from_user(key_usr,
					   &hash_req_ctx->key_buffer,
					   hash_req_ctx->key_length, &owned);
		if (ret)
			goto out_free;
	}

	if (hash_req_ctx->iv_length) {
		const void __user *iv_usr = hash_req_ctx->iv_buffer;

		ret = sunxi_copy_from_user(iv_usr,
					   &hash_req_ctx->iv_buffer,
					   hash_req_ctx->iv_length, &owned);
		if (ret)
			goto out_free;
	}

	SS_DBG("do_hash_crypto start\n");
	ret = do_hash_crypto(hash_req_ctx);
	if (ret) {
		SS_ERR("do_hash_crypto fail\n");
		goto out_free;
	}

	ret = copy_to_user((void __user *)(uintptr_t)usr_dst_addr,
			   hash_req_ctx->dst_buffer,
			   hash_req_ctx->dst_length);
	if (ret) {
		SS_ERR("copy_to_user fail\n");
		ret = -EFAULT;
		goto out_free;
	}

	ret = 0;

out_free:
	ce_free_owned_bufs(&owned);
out_free_ctx:
	kfree(hash_req_ctx);
out_unlock:
	ce_dev_unlock();
	return ret;
}

static int ioctl_rng_crypto(unsigned int cmd, unsigned long arg)
{
	crypto_rng_req_ctx_t *rng_req_ctx;
	struct ce_owned_bufs owned = { 0 };
	phys_addr_t usr_dst_addr;
	int ret;

	SS_DBG("arg_size = 0x%x\n", _IOC_SIZE(cmd));
	if (_IOC_SIZE(cmd) != sizeof(crypto_rng_req_ctx_t)) {
		SS_DBG("arg_size != sizeof(crypto_rng_req_ctx_t)\n");
		return -EINVAL;
	}

	ce_dev_lock();

	rng_req_ctx = kzalloc(sizeof(crypto_rng_req_ctx_t), GFP_KERNEL);
	if (!rng_req_ctx) {
		SS_ERR("kzalloc rng_req_ctx fail\n");
		ret = -ENOMEM;
		goto out_unlock;
	}

	ret = copy_from_user(rng_req_ctx, (const void __user *)arg,
			     sizeof(crypto_rng_req_ctx_t));
	if (ret) {
		SS_ERR("copy_from_user fail\n");
		ret = -EFAULT;
		goto out_free_ctx;
	}

	if (!sunxi_ce_channel_id_valid(rng_req_ctx->channel_id)) {
		SS_ERR("Invalid channel id %d\n", rng_req_ctx->channel_id);
		ret = -EINVAL;
		goto out_free_ctx;
	}

	usr_dst_addr = (phys_addr_t)(uintptr_t)rng_req_ctx->dst_buffer;

	{
		const void __user *key_usr = rng_req_ctx->key_buffer;

		ret = sunxi_copy_from_user(key_usr,
					   &rng_req_ctx->key_buffer,
					   rng_req_ctx->key_length, &owned);
	}
	if (ret)
		goto out_free;

	{
		const void __user *dst_usr = rng_req_ctx->dst_buffer;

		ret = sunxi_copy_from_user(dst_usr,
					   &rng_req_ctx->dst_buffer,
					   rng_req_ctx->dst_length, &owned);
	}
	if (ret)
		goto out_free;

	SS_DBG("do_rng_crypto start\n");
	ret = do_rng_crypto(rng_req_ctx);
	if (ret) {
		SS_ERR("do_rng_crypto fail\n");
		goto out_free;
	}

	ret = copy_to_user((void __user *)(uintptr_t)usr_dst_addr,
			   rng_req_ctx->dst_buffer,
			   rng_req_ctx->dst_length);
	if (ret) {
		SS_ERR("copy_to_user fail\n");
		ret = -EFAULT;
		goto out_free;
	}

	ret = 0;

out_free:
	ce_free_owned_bufs(&owned);
out_free_ctx:
	kfree(rng_req_ctx);
out_unlock:
	ce_dev_unlock();
	return ret;
}
#endif

static long sunxi_ce_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	int channel_id;
	int ret;

	SS_DBG("cmd = 0x%x\n", cmd);
	switch (cmd) {
	case CE_IOC_REQUEST:
	{
		channel_id = sunxi_ce_channel_request();
		if (channel_id < 0) {
			SS_ERR("Failed to sunxi_ce_channel_request\n");
			return -EAGAIN;
		}
		SS_DBG("channel_id = %d\n", channel_id);
		ret = put_user(channel_id, (int __user *)arg);
		if (ret < 0) {
			SS_ERR("Failed to put_user\n");
			sunxi_ce_channel_free(channel_id);
			return ret;
		}

		break;
	}
	case CE_IOC_FREE:
	{
		ret = get_user(channel_id, (int __user *)arg);
		if (ret < 0) {
			SS_ERR("Failed to get_user\n");
			return ret;
		}
		if (channel_id < 0 || channel_id >= SS_FLOW_NUM) {
			SS_ERR("Invalid channel id %d\n", channel_id);
			return -EINVAL;
		}
		sunxi_ce_channel_free(channel_id);

		break;
	}
	case CE_IOC_AES_CRYPTO:
	{
		ret = ioctl_aes_crypto(CE_IOC_AES_CRYPTO, arg);
		if (ret < 0) {
			SS_ERR("aes crypto failed\n");
			return ret;
		}
		break;
	}
#ifdef SS_SUPPORT_CE_V5
	case CE_IOC_RSA_CRYPTO:
	{
		ret = ioctl_rsa_crypto(CE_IOC_RSA_CRYPTO, arg);
		if (ret < 0) {
			SS_ERR("rsa crypto failed\n");
			return ret;
		}
		break;
	}
	case CE_IOC_ECC_CRYPTO:
	{
		ret = ioctl_ecc_crypto(CE_IOC_ECC_CRYPTO, arg);
		if (ret < 0) {
			SS_ERR("ecc crypto failed\n");
			return ret;
		}
		break;
	}
	case CE_IOC_HASH_CRYPTO:
	{
		ret = ioctl_hash_crypto(CE_IOC_HASH_CRYPTO, arg);
		if (ret < 0) {
			SS_ERR("hash crypto failed\n");
			return ret;
		}
		break;
	}
	case CE_IOC_RNG_CRYPTO:
	{
		ret = ioctl_rng_crypto(CE_IOC_RNG_CRYPTO, arg);
		if (ret < 0) {
			SS_ERR("rng crypto failed\n");
			return ret;
		}
		break;
	}
#endif
	default:
		ret = -EINVAL;
		break;
	}

	return ret;
}

static const struct file_operations ce_fops = {
	.owner          = THIS_MODULE,
	.open           = sunxi_ce_open,
	.release        = sunxi_ce_release,
	.write          = sunxi_ce_write,
	.read           = sunxi_ce_read,
	.unlocked_ioctl = sunxi_ce_ioctl,
	.mmap           = sunxi_ce_mmap,
};


static int sunxi_ce_setup_cdev(void)
{
	int ret = 0;

	ce_cdev = kzalloc(sizeof(sunxi_ce_cdev_t), GFP_KERNEL);
	if (!ce_cdev) {
		SS_ERR("kzalloc fail\n");
		return -ENOMEM;
	}

	/* the lock must be usable as soon as the device can be opened */
	spin_lock_init(&ce_cdev->lock);

	/* alloc devid */
	ret = alloc_chrdev_region(&ce_cdev->devid, 0, 1, SUNXI_SS_DEV_NAME);
	if (ret < 0) {
		SS_ERR("alloc_chrdev_region fail\n");
		goto err_free_cdev;
	}

	SS_DBG("ce_cdev->devid = %d\n", ce_cdev->devid & 0xfff00000);
	/* alloc pcdev */
	ce_cdev->pcdev = cdev_alloc();
	if (!ce_cdev->pcdev) {
		SS_ERR("cdev_alloc fail\n");
		ret = -ENOMEM;
		goto err_unregister;
	}

	/* bing ce_fops */
	cdev_init(ce_cdev->pcdev, &ce_fops);
	ce_cdev->pcdev->owner = THIS_MODULE;

	/* register cdev */
	ret = cdev_add(ce_cdev->pcdev, ce_cdev->devid, 1);
	if (ret) {
		SS_ERR("cdev_add fail\n");
		goto err_cdev_del;
	}

	/* create device note */
	ce_cdev->pclass = class_create(THIS_MODULE, SUNXI_SS_DEV_NAME);
	if (IS_ERR(ce_cdev->pclass)) {
		SS_ERR("class_create fail\n");
		ret = PTR_ERR(ce_cdev->pclass);
		ce_cdev->pclass = NULL;
		goto err_cdev_del;
	}
	ce_cdev->pdevice = device_create(ce_cdev->pclass, NULL, ce_cdev->devid, NULL,
						SUNXI_SS_DEV_NAME);
	if (IS_ERR(ce_cdev->pdevice)) {
		SS_ERR("device_create fail\n");
		ret = PTR_ERR(ce_cdev->pdevice);
		ce_cdev->pdevice = NULL;
		goto err_class_destroy;
	}

#if defined(SS_SUPPORT_CE_V5)
	/* init task_pool */
	ce_cdev->task_pool = dma_pool_create("task_pool", ce_cdev->pdevice,
			sizeof(struct ce_task_desc), 4, 0);
	if (ce_cdev->task_pool == NULL) {
		SS_ERR("dma_pool_create fail\n");
		ret = -ENOMEM;
		goto err_device_destroy;
	}
#endif
#ifdef CONFIG_OF
	ce_cdev->pdevice->dma_mask = &sunxi_ss_dma_mask;
	ce_cdev->pdevice->coherent_dma_mask = DMA_BIT_MASK(64);
#endif
	memcpy(ce_cdev->dev_name, SUNXI_SS_DEV_NAME, 3);

	return 0;

#if defined(SS_SUPPORT_CE_V5)
err_device_destroy:
	device_destroy(ce_cdev->pclass, ce_cdev->devid);
#endif
err_class_destroy:
	class_destroy(ce_cdev->pclass);
	ce_cdev->pclass = NULL;
err_cdev_del:
	cdev_del(ce_cdev->pcdev);
	ce_cdev->pcdev = NULL;
err_unregister:
	unregister_chrdev_region(ce_cdev->devid, 1);
err_free_cdev:
	kfree(ce_cdev);
	ce_cdev = NULL;
	return ret;
}

static int sunxi_ce_exit_cdev(void)
{
	if (!ce_cdev)
		return 0;

	if (ce_cdev->task_pool) {
		dma_pool_destroy(ce_cdev->task_pool);
		ce_cdev->task_pool = NULL;
	}

	if (ce_cdev->pdevice) {
		device_destroy(ce_cdev->pclass, ce_cdev->devid);
		ce_cdev->pdevice = NULL;
	}

	if (ce_cdev->pclass) {
		class_destroy(ce_cdev->pclass);
		ce_cdev->pclass = NULL;
	}

	if (ce_cdev->pcdev) {
		cdev_del(ce_cdev->pcdev);
		ce_cdev->pcdev = NULL;
	}

	unregister_chrdev_region(ce_cdev->devid, 1);

	kfree(ce_cdev);
	ce_cdev = NULL;

	return 0;
}

static int __init sunxi_ce_module_init(void)
{
	int ret = 0;

	SS_DBG("sunxi_ce_cdev_init\n");
	ret = sunxi_ce_setup_cdev();
	if (ret < 0) {
		SS_ERR("sunxi_ce_setup_cdev() failed, return %d\n", ret);
		return ret;
	}

	ret = sunxi_ce_hw_init(ce_cdev);
	if (ret < 0) {
		SS_ERR("sunxi_ce_hw_init failed, return %d\n", ret);
		goto err_cdev;
	}

#if IS_ENABLED(CONFIG_AW_HWRNG_DRIVER)
	ret = sunxi_register_hwrng(ce_cdev);
	if (ret < 0) {
		SS_ERR("sunxi_register_hwrng failed, return %d\n", ret);
		goto err_hw;
	}
#endif

	return 0;

#if IS_ENABLED(CONFIG_AW_HWRNG_DRIVER)
err_hw:
	sunxi_ce_hw_exit();
#endif
err_cdev:
	sunxi_ce_exit_cdev();

	return ret;
}

static void __exit sunxi_ce_module_exit(void)
{
	SS_DBG("sunxi_ce_module_exit\n");
#if IS_ENABLED(CONFIG_AW_HWRNG_DRIVER)
	/* a reader may still hold the engine; stop it before the teardown */
	sunxi_unregister_hwrng(ce_cdev);
#endif
	sunxi_ce_hw_exit();
	sunxi_ce_exit_cdev();
}

module_init(sunxi_ce_module_init);
module_exit(sunxi_ce_module_exit);

MODULE_AUTHOR("mintow");
MODULE_VERSION("1.1.6");
MODULE_DESCRIPTION("SUNXI CE Controller Driver");
MODULE_ALIAS("platform:"SUNXI_SS_DEV_NAME);
MODULE_LICENSE("GPL");
