/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Host-side kernel API stubs for the sunxi_ce_cdev.c regression tests.
 *
 * Design rules:
 *  - Every kernel allocation is tracked.  kfree() of a pointer the mock did
 *    not hand out (a user pointer, for example) is a hard test failure.
 *  - Freed kernel blocks stay quarantined until the case ends, so a use
 *    after free is observed instead of corrupting the host allocator.
 *  - Locks track acquisition depth; enabling clocks pushes onto a stack and
 *    disabling must pop the same clock, which enforces LIFO resource order.
 */

#include "mock_kernel.h"

int mock_failures;
int mock_verbose;
int mock_copy_from_calls;
int mock_copy_to_calls;

int mock_alloc_fail_at;
int mock_copy_from_fail_at;
int mock_copy_to_fail_at;
int mock_put_user_fail;
int mock_get_user_fail;
int mock_iomap_fail_at;
int mock_irq_map_fail;
int mock_request_irq_fail;
int mock_clk_get_fail_mask;
int mock_clk_get_null_mask;
int mock_clk_enable_fail_mask;
int mock_reset_get_fail;
int mock_reset_get_null;
int mock_reset_deassert_fail;
int mock_class_create_fail;
int mock_device_create_fail;
int mock_cdev_alloc_fail;
int mock_cdev_add_fail;
int mock_chrdev_region_fail;
int mock_pool_create_fail;

int mock_lock_depth;
int mock_spin_depth;
int mock_iomap_calls;
int mock_iomap_successes;
int mock_iounmap_calls;
int mock_unmap_while_irq;
int mock_irq_requested;
int mock_irq_freed;
int mock_node_gets;
int mock_node_puts;
int mock_reset_gets;
int mock_reset_puts;
int mock_reset_deasserts;
int mock_reset_asserts;
int mock_clk_gets;
int mock_clk_puts;
int mock_enabled_depth;
int mock_region_allocated;
int mock_cdev_added;
int mock_class_created;
int mock_device_created;
int mock_pool_created;

void mock_log(const char *fmt, ...)
{
	va_list ap;

	if (!mock_verbose)
		return;

	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

void mock_fail(const char *fmt, ...)
{
	va_list ap;

	mock_failures++;
	fputs("    FAIL: ", stderr);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

/* ------------------------------------------------------ allocation tracking */

struct mock_alloc {
	void *ptr;
	size_t size;
	int freed;
};

static struct mock_alloc *allocs;
static int n_allocs;
static int cap_allocs;
static int alloc_calls;

static struct mock_alloc *find_alloc(void *ptr)
{
	int i;

	for (i = 0; i < n_allocs; i++) {
		if (allocs[i].ptr == ptr)
			return &allocs[i];
	}
	return NULL;
}

static void track_alloc(void *ptr, size_t size)
{
	if (n_allocs == cap_allocs) {
		cap_allocs = cap_allocs ? cap_allocs * 2 : 64;
		allocs = realloc(allocs, (size_t)cap_allocs * sizeof(*allocs));
		if (!allocs) {
			fprintf(stderr, "mock: out of memory\n");
			exit(2);
		}
	}
	allocs[n_allocs].ptr = ptr;
	allocs[n_allocs].size = size;
	allocs[n_allocs].freed = 0;
	n_allocs++;
}

void *mock_kzalloc(size_t size, gfp_t flags)
{
	void *ptr;

	(void)flags;
	alloc_calls++;
	if (mock_alloc_fail_at && alloc_calls == mock_alloc_fail_at)
		return NULL;

	ptr = calloc(1, size ? size : 1);
	if (!ptr)
		return NULL;

	track_alloc(ptr, size ? size : 1);
	return ptr;
}

void mock_kfree(void *ptr)
{
	struct mock_alloc *rec;

	if (!ptr)
		return;

	rec = find_alloc(ptr);
	if (!rec) {
		mock_fail("kfree(%p) of a pointer the driver does not own",
			  ptr);
		return;
	}
	if (rec->freed) {
		mock_fail("double kfree(%p)", ptr);
		return;
	}
	rec->freed = 1;
	/* Quarantine: poison the contents but keep the mapping alive. */
	memset(ptr, 0xDD, rec->size);
}

int mock_live_allocs(void)
{
	int i;
	int live = 0;

	for (i = 0; i < n_allocs; i++) {
		if (!allocs[i].freed)
			live++;
	}
	return live;
}

/* ------------------------------------------------------- user copy helpers */

int mock_copy_from_user(void *to, const void *from, unsigned long n)
{
	mock_copy_from_calls++;

	if (mock_copy_from_fail_at && mock_copy_from_calls == mock_copy_from_fail_at) {
		/* Emulate a partial copy, like the real access_ok fault path. */
		if (n > 1)
			memcpy(to, from, (size_t)n / 2);
		return (int)(n ? n : 1);
	}

	if (n)
		memcpy(to, from, (size_t)n);
	return 0;
}

int mock_copy_to_user(void *to, const void *from, unsigned long n)
{
	mock_copy_to_calls++;

	if (mock_copy_to_fail_at && mock_copy_to_calls == mock_copy_to_fail_at)
		return (int)(n ? n : 1);

	if (n)
		memcpy(to, from, (size_t)n);
	return 0;
}

int mock_put_user_int(int value, int *ptr)
{
	if (mock_put_user_fail)
		return -14; /* -EFAULT */

	if (!ptr)
		return -14;
	*ptr = value;
	return 0;
}

int mock_get_user_int(int *value, const int *ptr)
{
	if (mock_get_user_fail || !ptr)
		return -14;

	*value = *ptr;
	return 0;
}

/* ------------------------------------------------------------- lock mocks */

void mock_mutex_lock(struct mutex *lock)
{
	(void)lock;
	mock_lock_depth++;
}

void mock_mutex_unlock(struct mutex *lock)
{
	(void)lock;
	mock_lock_depth--;
	if (mock_lock_depth < 0) {
		mock_fail("mutex_unlock without matching lock");
		mock_lock_depth = 0;
	}
}

void mock_spin_init(spinlock_t *lock)
{
	lock->dummy = 0;
}

void mock_spin_lock(spinlock_t *lock, unsigned long *flags)
{
	(void)lock;
	*flags = 0;
	mock_spin_depth++;
}

void mock_spin_unlock(spinlock_t *lock, unsigned long flags)
{
	(void)lock;
	(void)flags;
	mock_spin_depth--;
	if (mock_spin_depth < 0) {
		mock_fail("spin_unlock without matching lock");
		mock_spin_depth = 0;
	}
}

/* --------------------------------------------------------- class / device */

static struct class mock_class;
static struct device mock_device;

struct class *mock_class_create(const void *owner, const char *name)
{
	(void)owner;
	(void)name;

	if (mock_class_create_fail)
		return ERR_PTR(-12);
	if (mock_class_created)
		mock_fail("class_create called twice");
	mock_class_created = 1;
	return &mock_class;
}

void mock_class_destroy(struct class *cls)
{
	(void)cls;
	if (!mock_class_created)
		mock_fail("class_destroy without class_create");
	mock_class_created = 0;
}

struct device *mock_device_create(struct class *cls, struct device *parent,
				  dev_t devt, void *drvdata, const char *fmt, ...)
{
	(void)cls;
	(void)parent;
	(void)devt;
	(void)drvdata;
	(void)fmt;

	if (mock_device_create_fail)
		return ERR_PTR(-12);
	if (mock_device_created)
		mock_fail("device_create called twice");
	mock_device_created = 1;
	memset(&mock_device, 0, sizeof(mock_device));
	return &mock_device;
}

void mock_device_destroy(struct class *cls, dev_t devt)
{
	(void)cls;
	(void)devt;
	if (!mock_device_created)
		mock_fail("device_destroy without device_create");
	mock_device_created = 0;
}

/* ------------------------------------------------------------------ cdev */

struct cdev *mock_cdev_alloc(void)
{
	if (mock_cdev_alloc_fail)
		return NULL;
	return mock_kzalloc(sizeof(struct cdev), GFP_KERNEL);
}

void mock_cdev_init(struct cdev *cdev, const struct file_operations *fops)
{
	cdev->ops = fops;
}

int mock_cdev_add(struct cdev *cdev, dev_t dev, unsigned int count)
{
	(void)cdev;
	(void)dev;
	(void)count;

	if (mock_cdev_add_fail)
		return -22;
	if (mock_cdev_added)
		mock_fail("cdev_add called twice");
	mock_cdev_added = 1;
	return 0;
}

void mock_cdev_del(struct cdev *cdev)
{
	/*
	 * cdev_del() drops the last kobject reference, which frees a
	 * cdev_alloc()ed device.  The kernel allows it before cdev_add()
	 * (cdev_unmap() of an empty range is a no-op), so the mock does too.
	 */
	mock_cdev_added = 0;
	mock_kfree(cdev);
}

/* -------------------------------------------------------- char device dev */

static dev_t region_dev;

int mock_alloc_chrdev_region(dev_t *dev, unsigned int baseminor,
			     unsigned int count, const char *name)
{
	(void)name;
	(void)count;

	if (mock_chrdev_region_fail)
		return -22;
	if (mock_region_allocated)
		mock_fail("alloc_chrdev_region called twice");
	region_dev = 0x0CE00000u | baseminor;
	*dev = region_dev;
	mock_region_allocated = 1;
	return 0;
}

void mock_unregister_chrdev_region(dev_t dev, unsigned int count)
{
	(void)count;

	if (!mock_region_allocated) {
		mock_fail("unregister_chrdev_region without allocation");
		return;
	}
	if (dev != region_dev) {
		mock_fail("unregister_chrdev_region(0x%x) uses a stale dev_t "
			  "(expected 0x%x)", dev, region_dev);
		return;
	}
	mock_region_allocated = 0;
}

/* -------------------------------------------------------------- dma pool */

static struct dma_pool mock_pool;

struct dma_pool *mock_dma_pool_create(const char *name, struct device *dev,
				      size_t size, size_t align, size_t boundary)
{
	(void)name;
	(void)size;
	(void)align;
	(void)boundary;

	if (IS_ERR(dev)) {
		mock_fail("dma_pool_create with an ERR_PTR device");
		return NULL;
	}
	if (mock_pool_create_fail)
		return NULL;
	if (mock_pool_created)
		mock_fail("dma_pool_create called twice");
	mock_pool_created = 1;
	return &mock_pool;
}

void mock_dma_pool_destroy(struct dma_pool *pool)
{
	(void)pool;
	if (!mock_pool_created)
		mock_fail("dma_pool_destroy without dma_pool_create");
	mock_pool_created = 0;
}

/* ------------------------------------------------------------------- OF */

static struct device_node mock_node;
static u8 mock_io_region[64];

struct device_node *mock_of_find_compatible_node(struct device_node *from,
						 const char *type,
						 const char *compatible)
{
	(void)from;
	(void)type;
	(void)compatible;

	mock_node_gets++;
	return &mock_node;
}

void mock_of_node_put(struct device_node *node)
{
	(void)node;
	mock_node_puts++;
	if (mock_node_puts > mock_node_gets)
		mock_fail("of_node_put without a matching reference");
}

void __iomem *mock_of_iomap(struct device_node *node, int index)
{
	(void)node;
	(void)index;

	mock_iomap_calls++;
	if (mock_iomap_fail_at && mock_iomap_calls == mock_iomap_fail_at)
		return NULL;
	mock_iomap_successes++;
	return mock_io_region;
}

void mock_iounmap(void __iomem *addr)
{
	(void)addr;
	mock_iounmap_calls++;
	if (mock_irq_requested)
		mock_unmap_while_irq++;
	if (mock_iounmap_calls > mock_iomap_successes)
		mock_fail("iounmap without a successful of_iomap");
}

int mock_of_property_read_u32(struct device_node *node, const char *name,
			      u32 *out)
{
	(void)node;
	(void)name;

	*out = 24000000;
	return 0;
}

/* ------------------------------------------------------------------ IRQ */

unsigned int mock_irq_of_parse_and_map(struct device_node *node, int index)
{
	(void)node;
	(void)index;

	if (mock_irq_map_fail)
		return 0;
	return 42;
}

int mock_request_irq(unsigned int irq, irqreturn_t (*handler)(int, void *),
		     unsigned long flags, const char *name, void *dev)
{
	(void)irq;
	(void)handler;
	(void)flags;
	(void)name;
	(void)dev;

	if (mock_request_irq_fail)
		return -16;
	mock_irq_requested++;
	return 0;
}

void mock_free_irq(unsigned int irq, void *dev)
{
	(void)irq;
	(void)dev;

	if (mock_irq_requested <= 0) {
		mock_fail("free_irq without request_irq");
		return;
	}
	mock_irq_requested--;
	mock_irq_freed++;
}

/* ---------------------------------------------------------------- clocks */

enum {
	CLK_SRC,
	CLK_CE,
	CLK_BUS,
	CLK_MBUS,
	CLK_SYS,
	CLK_COUNT,
};

static struct clk mock_clks[CLK_COUNT];
static const char *mock_clk_names[CLK_COUNT] = {
	"clk_src", "ce_clk", "bus_ce", "mbus_ce", "ce_sys_clk",
};
static int clk_obtained[CLK_COUNT];
static int clk_put_done[CLK_COUNT];

static int clk_index(struct clk *clk)
{
	if (clk < &mock_clks[0] || clk >= &mock_clks[CLK_COUNT])
		return -1;
	return (int)(clk - &mock_clks[0]);
}

struct clk *mock_of_clk_get_by_name(struct device_node *node, const char *name)
{
	int i;

	(void)node;

	for (i = 0; i < CLK_COUNT; i++) {
		if (strcmp(name, mock_clk_names[i]))
			continue;
		if (mock_clk_get_null_mask & (1 << i))
			return NULL;
		if (mock_clk_get_fail_mask & (1 << i))
			return ERR_PTR(-2);
		if (clk_obtained[i]) {
			mock_fail("clock %s obtained twice", name);
			return &mock_clks[i];
		}
		clk_obtained[i] = 1;
		mock_clk_gets++;
		return &mock_clks[i];
	}

	return ERR_PTR(-2);
}

static int enabled_stack[8];
static int enabled_top;

int mock_clk_prepare_enable(struct clk *clk)
{
	int idx = clk_index(clk);

	if (idx < 0 || !clk_obtained[idx]) {
		mock_fail("clk_prepare_enable on an unowned clock");
		return -22;
	}
	if (mock_clk_enable_fail_mask & (1 << idx))
		return -16;
	if (enabled_top >= (int)(sizeof(enabled_stack) / sizeof(enabled_stack[0]))) {
		mock_fail("clock enable depth overflow");
		return -22;
	}
	enabled_stack[enabled_top++] = idx;
	mock_enabled_depth = enabled_top;
	return 0;
}

void mock_clk_disable_unprepare(struct clk *clk)
{
	int idx = clk_index(clk);
	int top;

	if (idx < 0) {
		mock_fail("clk_disable_unprepare on a foreign clock");
		return;
	}
	if (enabled_top == 0) {
		mock_fail("clk_disable_unprepare with no clock enabled");
		return;
	}
	top = enabled_stack[enabled_top - 1];
	if (top != idx) {
		mock_fail("clk_disable_unprepare(%s) out of order, top is %s",
			  mock_clk_names[idx], mock_clk_names[top]);
		return;
	}
	enabled_top--;
	mock_enabled_depth = enabled_top;
}

unsigned long mock_clk_get_rate(struct clk *clk)
{
	(void)clk;
	return 24000000ul;
}

void mock_clk_put(struct clk *clk)
{
	int idx = clk_index(clk);

	if (idx < 0) {
		mock_fail("clk_put on a foreign clock");
		return;
	}
	if (!clk_obtained[idx]) {
		mock_fail("clk_put(%s) without clk_get", mock_clk_names[idx]);
		return;
	}
	if (clk_put_done[idx]) {
		mock_fail("double clk_put(%s)", mock_clk_names[idx]);
		return;
	}
	clk_put_done[idx] = 1;
	mock_clk_puts++;
}

/* ----------------------------------------------------------------- reset */

static struct reset_control mock_reset_ctl;
static int reset_deasserted;

struct reset_control *mock_of_reset_control_get(struct device_node *node,
						const char *id)
{
	(void)node;
	(void)id;

	if (mock_reset_get_null)
		return NULL;
	if (mock_reset_get_fail)
		return ERR_PTR(-2);
	mock_reset_gets++;
	return &mock_reset_ctl;
}

int mock_reset_control_deassert(struct reset_control *rst)
{
	(void)rst;

	if (mock_reset_deassert_fail)
		return -16;
	if (reset_deasserted)
		mock_fail("reset deasserted twice");
	reset_deasserted = 1;
	mock_reset_deasserts++;
	return 0;
}

int mock_reset_control_assert(struct reset_control *rst)
{
	(void)rst;

	if (!reset_deasserted)
		mock_fail("reset_control_assert without deassert");
	reset_deasserted = 0;
	mock_reset_asserts++;
	return 0;
}

void mock_reset_control_put(struct reset_control *rst)
{
	(void)rst;
	mock_reset_puts++;
}

/* --------------------------------------------------------------- harness */

void mock_check_clean(void)
{
	int live = mock_live_allocs();
	int i;

	if (mock_lock_depth != 0)
		mock_fail("ce_lock still held (depth %d)", mock_lock_depth);
	if (mock_spin_depth != 0)
		mock_fail("spinlock still held (depth %d)", mock_spin_depth);
	if (live != 0) {
		mock_fail("%d kernel allocation(s) leaked", live);
		for (i = 0; i < n_allocs; i++) {
			if (!allocs[i].freed)
				fprintf(stderr, "      leaked %p (%zu bytes)\n",
					allocs[i].ptr, allocs[i].size);
		}
	}
	if (mock_iomap_successes != mock_iounmap_calls)
		mock_fail("iomap/iounmap imbalance: %d mapped, %d unmapped",
			  mock_iomap_successes, mock_iounmap_calls);
	if (mock_irq_requested != 0)
		mock_fail("IRQ still registered");
	if (mock_node_gets != mock_node_puts)
		mock_fail("device_node ref imbalance: %d gets, %d puts",
			  mock_node_gets, mock_node_puts);
	if (mock_reset_gets != mock_reset_puts)
		mock_fail("reset control ref imbalance: %d gets, %d puts",
			  mock_reset_gets, mock_reset_puts);
	if (mock_reset_deasserts != mock_reset_asserts)
		mock_fail("reset deassert/assert imbalance: %d/%d",
			  mock_reset_deasserts, mock_reset_asserts);
	if (mock_clk_gets != mock_clk_puts)
		mock_fail("clock ref imbalance: %d gets, %d puts",
			  mock_clk_gets, mock_clk_puts);
	if (mock_enabled_depth != 0)
		mock_fail("clocks left enabled (depth %d)", mock_enabled_depth);
	if (mock_region_allocated)
		mock_fail("chrdev region left registered");
	if (mock_cdev_added)
		mock_fail("cdev left added");
	if (mock_class_created)
		mock_fail("class left created");
	if (mock_device_created)
		mock_fail("device left created");
	if (mock_pool_created)
		mock_fail("dma pool left alive");
}

void mock_reset(void)
{
	int i;

	for (i = 0; i < n_allocs; i++)
		free(allocs[i].ptr);
	free(allocs);
	allocs = NULL;
	n_allocs = 0;
	cap_allocs = 0;

	alloc_calls = 0;
	mock_copy_from_calls = 0;
	mock_copy_to_calls = 0;

	mock_alloc_fail_at = 0;
	mock_copy_from_fail_at = 0;
	mock_copy_to_fail_at = 0;
	mock_put_user_fail = 0;
	mock_get_user_fail = 0;
	mock_iomap_fail_at = 0;
	mock_irq_map_fail = 0;
	mock_request_irq_fail = 0;
	mock_clk_get_fail_mask = 0;
	mock_clk_get_null_mask = 0;
	mock_clk_enable_fail_mask = 0;
	mock_reset_get_fail = 0;
	mock_reset_get_null = 0;
	mock_reset_deassert_fail = 0;
	mock_class_create_fail = 0;
	mock_device_create_fail = 0;
	mock_cdev_alloc_fail = 0;
	mock_cdev_add_fail = 0;
	mock_chrdev_region_fail = 0;
	mock_pool_create_fail = 0;

	mock_lock_depth = 0;
	mock_spin_depth = 0;
	mock_iomap_calls = 0;
	mock_iomap_successes = 0;
	mock_iounmap_calls = 0;
	mock_unmap_while_irq = 0;
	mock_irq_requested = 0;
	mock_irq_freed = 0;
	mock_node_gets = 0;
	mock_node_puts = 0;
	mock_reset_gets = 0;
	mock_reset_puts = 0;
	mock_reset_deasserts = 0;
	mock_reset_asserts = 0;
	mock_clk_gets = 0;
	mock_clk_puts = 0;
	mock_enabled_depth = 0;
	mock_region_allocated = 0;
	mock_cdev_added = 0;
	mock_class_created = 0;
	mock_device_created = 0;
	mock_pool_created = 0;

	memset(&mock_device, 0, sizeof(mock_device));
	memset(mock_clks, 0, sizeof(mock_clks));
	memset(clk_obtained, 0, sizeof(clk_obtained));
	memset(clk_put_done, 0, sizeof(clk_put_done));
	enabled_top = 0;
	reset_deasserted = 0;
	region_dev = 0;

	mock_failures = 0;
}
