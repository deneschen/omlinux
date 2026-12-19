/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Minimal host-side mock of the kernel API used by sunxi_ce_cdev.c.
 *
 * The host regression tests include the driver source directly and replace
 * every kernel primitive the driver touches with an instrumented stub.  The
 * stubs record allocation ownership, lock depth and resource order so that
 * faulty cleanup paths fail loudly instead of crashing the host.
 */

#ifndef MOCK_KERNEL_H
#define MOCK_KERNEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <sys/types.h>
#include <errno.h>

/* ------------------------------------------------------------------ types */

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;
typedef unsigned long ulong;
typedef unsigned long long phys_addr_t;
typedef unsigned long long dma_addr_t;
typedef unsigned int gfp_t;
typedef int irqreturn_t;
/* dev_t and loff_t come from <sys/types.h> on the host. */

#ifndef __user
#define __user
#endif
#ifndef __iomem
#define __iomem
#endif
#ifndef __init
#define __init
#endif
#ifndef __exit
#define __exit
#endif

/* ---------------------------------------------------------------- config */

#define CONFIG_OF 1
#define CONFIG_AW_HWRNG_DRIVER 1
#define CONFIG_ARCH_SUN60IW2 1

#ifndef IS_ENABLED
#define IS_ENABLED(x) (x)
#endif

#define GFP_KERNEL 0u
#define THIS_MODULE ((void *)0)

#define DMA_BIT_MASK(n) ((n) == 64 ? ~0ULL : ((1ULL << (n)) - 1))

#define ERR_PTR(err) ((void *)(long)(err))
#define PTR_ERR(ptr) ((long)(ptr))
#define IS_ERR(ptr) ((unsigned long)(ptr) >= (unsigned long)-4095)
#define IS_ERR_OR_NULL(ptr) (!(ptr) || IS_ERR(ptr))

#define MODULE_AUTHOR(x)
#define MODULE_VERSION(x)
#define MODULE_DESCRIPTION(x)
#define MODULE_ALIAS(x)
#define MODULE_LICENSE(x)
#define module_init(fn)
#define module_exit(fn)

/* ----------------------------------------------------------------- types */

struct clk;
struct reset_control;
struct device_node;
struct class;
struct device;
struct cdev;
struct dma_pool;
struct platform_device;

struct mutex {
	int dummy;
};

typedef struct {
	int dummy;
} spinlock_t;

struct completion {
	int done;
};

struct inode {
	int dummy;
};

struct file {
	void *private_data;
};

struct vm_area_struct {
	int dummy;
};

struct file_operations {
	void *owner;
	int (*open)(struct inode *, struct file *);
	int (*release)(struct inode *, struct file *);
	ssize_t (*read)(struct file *, char __user *, size_t, loff_t *);
	ssize_t (*write)(struct file *, const char __user *, size_t, loff_t *);
	long (*unlocked_ioctl)(struct file *, unsigned int, unsigned long);
	int (*mmap)(struct file *, struct vm_area_struct *);
};

struct class {
	int dummy;
};

struct device {
	u64 *dma_mask;
	u64 coherent_dma_mask;
};

struct device_node {
	int dummy;
};

struct cdev {
	const struct file_operations *ops;
	void *owner;
};

struct dma_pool {
	int dummy;
};

struct clk {
	int idx;
};

struct reset_control {
	int dummy;
};

/* ------------------------------------------------- CE driver data model */

#define SUNXI_SS_DEV_NAME "ce"
#define SUNXI_CE_DEV_NODE_NAME "allwinner,sunxi-ce"

#define SS_SUPPORT_CE_V5 1
#define CE_DBL_ENT_SRC_EN 1

#define SS_FLOW_NUM 4
#define SS_FLOW_AVAILABLE 0
#define SS_FLOW_UNAVAILABLE 1
#define SS_RES_INDEX 0

struct ce_task_desc {
	u32 dummy;
};
typedef struct ce_task_desc ce_task_desc_t;

typedef struct {
	u32 dir;
	u32 type;
	u32 mode;
	u32 bitwidth;
	struct completion done;
} ss_aes_req_ctx_t;

typedef struct {
	ce_task_desc_t task;
	struct completion done;
	u32 available;
	u32 buf_pendding;
} ce_channel_t;

typedef struct {
	struct platform_device *pdev;
	struct cdev *pcdev;
	dev_t devid;
	struct class *pclass;
	struct device *pdevice;
	struct device_node *pnode;
	void __iomem *base_addr;
	/*
	 * Test-only guard bands around flows[]: an unchecked channel index in
	 * the ioctl path writes off the array and trips these canaries.
	 */
	u8 flows_guard_pre[sizeof(ce_channel_t) + 64];
	ce_channel_t flows[SS_FLOW_NUM];
	u8 flows_guard_post[sizeof(ce_channel_t) + 64];
	struct clk *ce_clk;
	struct clk *ce_sys_clk;
	struct clk *pclk;
	struct clk *bus_clk;
	struct clk *mbus_clk;
	struct reset_control *reset;
	s8 dev_name[8];
	spinlock_t lock;
	u32 gen_clkrate;
	u32 rsa_clkrate;
	u32 flag;
	u32 irq;
	s32 suspend;
	struct dma_pool *task_pool;
} sunxi_ce_cdev_t;

/* Request ABI, kept field-for-field identical to sunxi_ce_cdev.h. */
typedef struct {
	u32 bit_width;
	u32 method;
	u8 *src_buffer;
	u32 src_length;
	u8 *dst_buffer;
	u32 dst_length;
	u8 *key_buffer;
	u32 key_length;
	u8 *iv_buf;
	u32 iv_length;
	u32 aes_mode;
	u32 dir;
	u32 ion_flag;
	unsigned long src_phy;
	unsigned long dst_phy;
	unsigned long iv_phy;
	unsigned long key_phy;
	s32 channel_id;
} crypto_aes_req_ctx_t;

typedef struct {
	u8 *sign_buffer;
	u32 sign_length;
	u8 *pkey_buffer;
	u32 pkey_length;
	u8 *dst_buffer;
	u32 dst_length;
	u32 dir;
	u32 rsa_width;
	u32 flag;
	s32 channel_id;
} crypto_rsa_req_ctx_t;

typedef struct {
	u8 *text_buffer;
	u32 text_length;
	u8 *key_buffer;
	u32 key_length;
	u8 *dst_buffer;
	u32 dst_length;
	u8 *iv_buffer;
	u32 iv_length;
	u32 hash_mode;
	u32 ion_flag;
	unsigned long text_phy;
	unsigned long dst_phy;
	s32 channel_id;
} crypto_hash_req_ctx_t;

typedef struct {
	u8 *src_buffer;
	u32 src_length;
	u8 *dst_buffer;
	u32 dst_length;
	u8 *key_buffer;
	u32 key_length;
	u8 *iv_buffer;
	u32 iv_length;
	u32 trng;
	u32 reload_offset;
	unsigned long src_phy;
	unsigned long dst_phy;
	unsigned long iv_phy;
	unsigned long key_phy;
	s32 channel_id;
} crypto_rng_req_ctx_t;

typedef struct {
	u8 *src_buffer;
	u32 src_length;
	u8 *dst_buffer;
	u32 dst_length;
	u8 *key_buffer;
	u32 key_length;
	u8 *iv_buffer;
	u32 iv_length;
	u8 *sk_buffer;
	u32 sk_length;
	u8 *p_buffer;
	u32 p_length;
	u32 mode;
	u32 dir;
	u32 width;
	u32 flag;
	s32 channel_id;
} crypto_ecc_req_ctx_t;

/* ioctl commands, derived exactly like the driver header does. */
#define _IOC(dir, type, nr, size) \
	((unsigned int)(((unsigned int)(dir) << 30) | \
			((unsigned int)(type) << 8) | \
			((unsigned int)(nr) << 0) | \
			((unsigned int)(size) << 16)))
#define _IOR(type, nr, size) _IOC(2, (type), (nr), sizeof(size))
#define _IOW(type, nr, size) _IOC(1, (type), (nr), sizeof(size))

#define CE_IOC_MAGIC 'C'
#define CE_IOC_REQUEST _IOR(CE_IOC_MAGIC, 0, int)
#define CE_IOC_FREE _IOW(CE_IOC_MAGIC, 1, int)
#define CE_IOC_AES_CRYPTO _IOW(CE_IOC_MAGIC, 2, crypto_aes_req_ctx_t)
#define CE_IOC_RSA_CRYPTO _IOW(CE_IOC_MAGIC, 3, crypto_rsa_req_ctx_t)
#define CE_IOC_HASH_CRYPTO _IOW(CE_IOC_MAGIC, 4, crypto_hash_req_ctx_t)
#define CE_IOC_RNG_CRYPTO _IOW(CE_IOC_MAGIC, 5, crypto_rng_req_ctx_t)
#define CE_IOC_ECC_CRYPTO _IOW(CE_IOC_MAGIC, 6, crypto_ecc_req_ctx_t)

/*
 * The driver computes _IOC_SIZE(cmd) and compares it with the ABI struct
 * size.  Derive it from the encoded size field.
 */
#define _IOC_SIZE(cmd) (((cmd) >> 16) & 0x3fff)

/* --------------------------------------------------------------- logging */

#define SS_DBG(fmt, ...) do { } while (0)
#define SS_ENTER() do { } while (0)
#define SS_EXIT() do { } while (0)
#define SS_ERR(fmt, ...) mock_log("err: " fmt, ##__VA_ARGS__)
#define pr_err(fmt, ...) mock_log("err: " fmt, ##__VA_ARGS__)
#define pr_warn(fmt, ...) mock_log("warn: " fmt, ##__VA_ARGS__)
#define pr_info(fmt, ...) mock_log("info: " fmt, ##__VA_ARGS__)
#define pr_debug(fmt, ...) do { } while (0)

void mock_log(const char *fmt, ...);
void mock_fail(const char *fmt, ...);

/* ------------------------------------------------------- instrumented API */

extern int mock_failures;
extern int mock_verbose;
extern int mock_copy_from_calls;
extern int mock_copy_to_calls;

/* Fault injection knobs. Zero disables injection. */
extern int mock_alloc_fail_at;		/* kzalloc call ordinal */
extern int mock_copy_from_fail_at;	/* copy_from_user call ordinal */
extern int mock_copy_to_fail_at;	/* copy_to_user call ordinal */
extern int mock_put_user_fail;
extern int mock_get_user_fail;
extern int mock_iomap_fail_at;
extern int mock_irq_map_fail;
extern int mock_request_irq_fail;
extern int mock_clk_get_fail_mask;	/* bit per clock index, ERR_PTR */
extern int mock_clk_get_null_mask;	/* bit per clock index, NULL */
extern int mock_clk_enable_fail_mask;	/* bit per clock index */
extern int mock_reset_get_fail;
extern int mock_reset_get_null;
extern int mock_reset_deassert_fail;
extern int mock_class_create_fail;
extern int mock_device_create_fail;
extern int mock_cdev_alloc_fail;
extern int mock_cdev_add_fail;
extern int mock_chrdev_region_fail;
extern int mock_pool_create_fail;

/* Clock indexes used by mock_clk_get_fail_mask / mock_clk_enable_fail_mask. */
enum {
	MOCK_CLK_SRC,
	MOCK_CLK_CE,
	MOCK_CLK_BUS,
	MOCK_CLK_MBUS,
	MOCK_CLK_SYS,
};

/* Observed state. */
extern int mock_lock_depth;
extern int mock_spin_depth;
extern int mock_iomap_calls;
extern int mock_iomap_successes;
extern int mock_iounmap_calls;
extern int mock_unmap_while_irq;	/* iounmap calls with an IRQ registered */
extern int mock_irq_requested;
extern int mock_irq_freed;
extern int mock_node_gets;
extern int mock_node_puts;
extern int mock_reset_gets;
extern int mock_reset_puts;
extern int mock_reset_deasserts;
extern int mock_reset_asserts;
extern int mock_clk_gets;
extern int mock_clk_puts;
extern int mock_enabled_depth;
extern int mock_region_allocated;
extern int mock_cdev_added;
extern int mock_class_created;
extern int mock_device_created;
extern int mock_pool_created;

/* Harness control. */
void mock_reset(void);
void mock_check_clean(void);
int mock_live_allocs(void);

void *mock_kzalloc(size_t size, gfp_t flags);
void mock_kfree(void *ptr);

int mock_copy_from_user(void *to, const void *from, unsigned long n);
int mock_copy_to_user(void *to, const void *from, unsigned long n);
int mock_put_user_int(int value, int *ptr);
int mock_get_user_int(int *value, const int *ptr);

void mock_mutex_lock(struct mutex *lock);
void mock_mutex_unlock(struct mutex *lock);
void mock_spin_init(spinlock_t *lock);
void mock_spin_lock(spinlock_t *lock, unsigned long *flags);
void mock_spin_unlock(spinlock_t *lock, unsigned long flags);

struct class *mock_class_create(const void *owner, const char *name);
void mock_class_destroy(struct class *cls);
struct device *mock_device_create(struct class *cls, struct device *parent,
				  dev_t devt, void *drvdata, const char *fmt, ...);
void mock_device_destroy(struct class *cls, dev_t devt);

struct cdev *mock_cdev_alloc(void);
void mock_cdev_init(struct cdev *cdev, const struct file_operations *fops);
int mock_cdev_add(struct cdev *cdev, dev_t dev, unsigned int count);
void mock_cdev_del(struct cdev *cdev);

int mock_alloc_chrdev_region(dev_t *dev, unsigned int baseminor,
			     unsigned int count, const char *name);
void mock_unregister_chrdev_region(dev_t dev, unsigned int count);

struct dma_pool *mock_dma_pool_create(const char *name, struct device *dev,
				      size_t size, size_t align, size_t boundary);
void mock_dma_pool_destroy(struct dma_pool *pool);

struct device_node *mock_of_find_compatible_node(struct device_node *from,
						 const char *type, const char *compatible);
void mock_of_node_put(struct device_node *node);
void __iomem *mock_of_iomap(struct device_node *node, int index);
void mock_iounmap(void __iomem *addr);
unsigned int mock_irq_of_parse_and_map(struct device_node *node, int index);
int mock_request_irq(unsigned int irq, irqreturn_t (*handler)(int, void *),
		     unsigned long flags, const char *name, void *dev);
void mock_free_irq(unsigned int irq, void *dev);

struct clk *mock_of_clk_get_by_name(struct device_node *node, const char *name);
int mock_clk_prepare_enable(struct clk *clk);
void mock_clk_disable_unprepare(struct clk *clk);
unsigned long mock_clk_get_rate(struct clk *clk);
void mock_clk_put(struct clk *clk);
struct reset_control *mock_of_reset_control_get(struct device_node *node, const char *id);
int mock_reset_control_deassert(struct reset_control *rst);
int mock_reset_control_assert(struct reset_control *rst);
void mock_reset_control_put(struct reset_control *rst);
int mock_of_property_read_u32(struct device_node *node, const char *name, u32 *out);

/* Kernel macro replacements used by the driver. */
#define kzalloc(size, flags) mock_kzalloc((size), (flags))
#define kfree(ptr) mock_kfree((void *)(ptr))
#define copy_from_user(to, from, n) \
	mock_copy_from_user((void *)(to), (const void *)(from), (unsigned long)(n))
#define copy_to_user(to, from, n) \
	mock_copy_to_user((void *)(to), (const void *)(from), (unsigned long)(n))
#define put_user(value, ptr) mock_put_user_int((int)(value), (int *)(ptr))
#define get_user(value, ptr) mock_get_user_int(&(value), (const int *)(ptr))

#define DEFINE_MUTEX(name) struct mutex name = { 0 }
#define mutex_lock(lock) mock_mutex_lock(lock)
#define mutex_unlock(lock) mock_mutex_unlock(lock)
#define spin_lock_init(lock) mock_spin_init(lock)
#define spin_lock_irqsave(lock, flags) mock_spin_lock((lock), &(flags))
#define spin_unlock_irqrestore(lock, flags) mock_spin_unlock((lock), (flags))

#define class_create(owner, name) mock_class_create((owner), (name))
#define class_destroy(cls) mock_class_destroy(cls)
#define device_create(cls, parent, devt, drvdata, fmt, ...) \
	mock_device_create((cls), (parent), (devt), (drvdata), (fmt), ##__VA_ARGS__)
#define device_destroy(cls, devt) mock_device_destroy((cls), (devt))
#define cdev_alloc() mock_cdev_alloc()
#define cdev_init(cdev, fops) mock_cdev_init((cdev), (fops))
#define cdev_add(cdev, dev, count) mock_cdev_add((cdev), (dev), (count))
#define cdev_del(cdev) mock_cdev_del(cdev)
#define alloc_chrdev_region(dev, base, count, name) \
	mock_alloc_chrdev_region((dev), (base), (count), (name))
#define unregister_chrdev_region(dev, count) \
	mock_unregister_chrdev_region((dev), (count))
#define dma_pool_create(name, dev, size, align, boundary) \
	mock_dma_pool_create((name), (dev), (size), (align), (boundary))
#define dma_pool_destroy(pool) mock_dma_pool_destroy(pool)
#define of_find_compatible_node(from, type, compat) \
	mock_of_find_compatible_node((from), (type), (compat))
#define of_node_put(node) mock_of_node_put(node)
#define of_iomap(node, index) mock_of_iomap((node), (index))
#define iounmap(addr) mock_iounmap(addr)
#define irq_of_parse_and_map(node, index) \
	mock_irq_of_parse_and_map((node), (index))
#define request_irq(irq, handler, flags, name, dev) \
	mock_request_irq((irq), (handler), (flags), (name), (dev))
#define free_irq(irq, dev) mock_free_irq((irq), (dev))
#define of_clk_get_by_name(node, name) \
	mock_of_clk_get_by_name((node), (name))
#define clk_prepare_enable(clk) mock_clk_prepare_enable(clk)
#define clk_disable_unprepare(clk) mock_clk_disable_unprepare(clk)
#define clk_get_rate(clk) mock_clk_get_rate(clk)
#define clk_put(clk) mock_clk_put(clk)
#define of_reset_control_get(node, id) \
	mock_of_reset_control_get((node), (id))
#define reset_control_deassert(rst) mock_reset_control_deassert(rst)
#define reset_control_assert(rst) mock_reset_control_assert(rst)
#define reset_control_put(rst) mock_reset_control_put(rst)
#define of_property_read_u32(node, name, out) \
	mock_of_property_read_u32((node), (name), (out))

/* Driver-private symbols normally declared in sunxi_ce_cdev.h. */
extern sunxi_ce_cdev_t *ce_cdev;

void ce_dev_lock(void);
void ce_dev_unlock(void);
void ce_reset(void);
void __iomem *ss_membase(void);
int do_aes_crypto(crypto_aes_req_ctx_t *req);
int do_rsa_crypto(crypto_rsa_req_ctx_t *req);
int do_hash_crypto(crypto_hash_req_ctx_t *req);
int do_rng_crypto(crypto_rng_req_ctx_t *req);
int do_ecc_crypto(crypto_ecc_req_ctx_t *req);
irqreturn_t sunxi_ce_irq_handler(int irq, void *dev_id);
void ss_trng_dbl_ent_en(void);
#if IS_ENABLED(CONFIG_AW_HWRNG_DRIVER)
int sunxi_register_hwrng(sunxi_ce_cdev_t *ce_dev);
void sunxi_unregister_hwrng(sunxi_ce_cdev_t *ce_dev);
#endif

#endif /* MOCK_KERNEL_H */
