/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Host regression tests for sunxi_ce_cdev.c resource management.
 *
 * The driver source is compiled into this translation unit with a mocked
 * kernel API.  The tests inject faults at each allocation and user-copy
 * point, then verify:
 *   - the ioctl mutex is always released,
 *   - no driver kfree() touches a user pointer or an already freed block,
 *   - every kernel buffer is freed exactly once,
 *   - hardware init unwinds in reverse order on every failure, and
 *   - the cdev/device registration path has no leaks or use after free.
 */

#include "mock_kernel.h"

/*
 * Skip the real driver header (its crypto dependencies are irrelevant to
 * these tests) but keep the include guards defined so the real file, when
 * compiled against the driver directory, is skipped as well.
 */
#define _SUNXI_CE_CDEV_H_ 1
#define _SUNXI_SECURITY_SYSTEM_REG_H_ 1

#ifndef CE_CDEV_SRC
#define CE_CDEV_SRC "../../sunxi_ce_cdev.c"
#endif
#include CE_CDEV_SRC

/* ---------------------------------------------------------- driver stubs */

int mock_do_result;
int mock_do_mutate_iv;
int mock_channel_seen = -99;
static int mock_hwrng_registered;
static int mock_hwrng_register_fail;
static int mock_hwrng_register_calls;
static int mock_hwrng_unregister_calls;

static void mock_hwrng_reset(void)
{
	mock_hwrng_registered = 0;
	mock_hwrng_register_fail = 0;
	mock_hwrng_register_calls = 0;
	mock_hwrng_unregister_calls = 0;
}

int sunxi_register_hwrng(sunxi_ce_cdev_t *ce_dev)
{
	(void)ce_dev;

	mock_hwrng_register_calls++;
	if (mock_hwrng_register_fail)
		return -EIO;
	if (mock_hwrng_registered)
		mock_fail("hwrng registered twice");
	mock_hwrng_registered = 1;
	return 0;
}

void sunxi_unregister_hwrng(sunxi_ce_cdev_t *ce_dev)
{
	(void)ce_dev;

	mock_hwrng_unregister_calls++;
	if (!mock_hwrng_registered) {
		mock_fail("hwrng unregistered without registration");
		return;
	}
	if (mock_irq_requested != 1 || mock_enabled_depth == 0 ||
	    mock_iounmap_calls != 0)
		mock_fail("hwrng unregistered after hardware teardown");
	mock_hwrng_registered = 0;
}

int do_aes_crypto(crypto_aes_req_ctx_t *req)
{
	mock_channel_seen = req->channel_id;
	if (mock_do_mutate_iv)
		req->iv_buf = req->dst_buffer + 1;
	return mock_do_result;
}

int do_rsa_crypto(crypto_rsa_req_ctx_t *req)
{
	mock_channel_seen = req->channel_id;
	return mock_do_result;
}

int do_ecc_crypto(crypto_ecc_req_ctx_t *req)
{
	mock_channel_seen = req->channel_id;
	return mock_do_result;
}

int do_hash_crypto(crypto_hash_req_ctx_t *req)
{
	mock_channel_seen = req->channel_id;
	return mock_do_result;
}

int do_rng_crypto(crypto_rng_req_ctx_t *req)
{
	mock_channel_seen = req->channel_id;
	return mock_do_result;
}

irqreturn_t sunxi_ce_irq_handler(int irq, void *dev_id)
{
	(void)irq;
	(void)dev_id;
	return 0;
}

void ss_trng_dbl_ent_en(void)
{
}

/* ------------------------------------------------------------- framework */

static int cases_total;
static int cases_failed;

typedef void (*case_fn)(void);

static void run_case(const char *name, case_fn fn)
{
	int failed_before;

	mock_reset();
	mock_hwrng_reset();
	printf("[CASE] %s\n", name);
	failed_before = mock_failures;
	fn();
	mock_check_clean();
	if (mock_hwrng_registered)
		mock_fail("hwrng left registered after case");
	if (mock_failures != failed_before) {
		printf("[FAIL] %s (%d failed checks)\n", name,
		       mock_failures - failed_before);
		cases_failed++;
	} else {
		printf("[ ok ] %s\n", name);
	}
	cases_total++;
	mock_reset();
	mock_hwrng_reset();
}

/* -------------------------------------------------------- user buffers */

static u8 user_area[65536];

#define U(off) (user_area + (off))

/* ---------------------------------------------------------- ioctl cases */

typedef int (*ce_ioctl_fn)(unsigned int cmd, unsigned long arg);

static ce_ioctl_fn g_fn;
static unsigned int g_cmd;
static void *g_req;
static int g_alloc_fail;
static int g_from_fail;
static int g_to_fail;
static long g_expect;

static void scenario_ioctl(void)
{
	long ret;

	mock_alloc_fail_at = g_alloc_fail;
	mock_copy_from_fail_at = g_from_fail;
	mock_copy_to_fail_at = g_to_fail;

	ret = g_fn(g_cmd, (unsigned long)(uintptr_t)g_req);
	if (ret != g_expect)
		mock_fail("ioctl returned %ld, expected %ld", ret, g_expect);
}

static crypto_aes_req_ctx_t aes_req;
static crypto_rsa_req_ctx_t rsa_req;
static crypto_ecc_req_ctx_t ecc_req;
static crypto_hash_req_ctx_t hash_req;
static crypto_rng_req_ctx_t rng_req;

static void init_requests(void)
{
	memset(user_area, 0xAA, sizeof(user_area));
	memset(&aes_req, 0, sizeof(aes_req));
	memset(&rsa_req, 0, sizeof(rsa_req));
	memset(&ecc_req, 0, sizeof(ecc_req));
	memset(&hash_req, 0, sizeof(hash_req));
	memset(&rng_req, 0, sizeof(rng_req));

	aes_req.src_buffer = U(0);
	aes_req.src_length = 64;
	aes_req.dst_buffer = U(128);
	aes_req.dst_length = 64;
	aes_req.key_buffer = U(256);
	aes_req.key_length = 16;
	aes_req.iv_buf = U(288);
	aes_req.iv_length = 16;
	aes_req.channel_id = 0;

	rsa_req.dst_buffer = U(512);
	rsa_req.dst_length = 64;
	rsa_req.sign_buffer = U(640);
	rsa_req.sign_length = 64;
	rsa_req.pkey_buffer = U(768);
	rsa_req.pkey_length = 128;
	rsa_req.channel_id = 0;

	ecc_req.dst_buffer = U(1024);
	ecc_req.dst_length = 64;
	ecc_req.iv_buffer = U(1152);
	ecc_req.iv_length = 16;
	ecc_req.key_buffer = U(1216);
	ecc_req.key_length = 32;
	ecc_req.src_buffer = U(1280);
	ecc_req.src_length = 64;
	ecc_req.channel_id = 0;

	hash_req.text_buffer = U(1536);
	hash_req.text_length = 64;
	hash_req.key_buffer = U(1664);
	hash_req.key_length = 16;
	hash_req.dst_buffer = U(1728);
	hash_req.dst_length = 32;
	hash_req.iv_buffer = U(1792);
	hash_req.iv_length = 16;
	hash_req.channel_id = 0;

	rng_req.key_buffer = U(2048);
	rng_req.key_length = 20;
	rng_req.dst_buffer = U(2112);
	rng_req.dst_length = 32;
	rng_req.trng = 1;
	rng_req.channel_id = 0;
}

static void run_ioctl_suite(const char *tag, ce_ioctl_fn fn,
			    unsigned int cmd, void *req, int buffer_copies)
{
	char name[160];
	int k;

	g_fn = fn;
	g_cmd = cmd;
	g_req = req;
	g_alloc_fail = 0;
	g_from_fail = 0;
	g_to_fail = 0;
	g_expect = 0;

	init_requests();

	g_alloc_fail = 1;
	g_expect = -ENOMEM;
	snprintf(name, sizeof(name),
		 "%s: kzalloc(ctx) failure releases ce_lock", tag);
	run_case(name, scenario_ioctl);

	g_alloc_fail = 0;
	g_from_fail = 1;
	g_expect = -EFAULT;
	snprintf(name, sizeof(name),
		 "%s: request struct copy failure frees only owned memory",
		 tag);
	run_case(name, scenario_ioctl);

	for (k = 1; k <= buffer_copies; k++) {
		g_from_fail = k + 1;
		g_expect = -EFAULT;
		snprintf(name, sizeof(name),
			 "%s: buffer %d copy failure leaks no user pointer",
			 tag, k);
		run_case(name, scenario_ioctl);
	}

	g_from_fail = 0;
	g_expect = 0;
	snprintf(name, sizeof(name), "%s: success path releases everything",
		 tag);
	run_case(name, scenario_ioctl);

	g_to_fail = 1;
	g_expect = -EFAULT;
	snprintf(name, sizeof(name), "%s: copy_to_user failure cleans up",
		 tag);
	run_case(name, scenario_ioctl);
}

static void case_aes_iv_repoint(void)
{
	long ret;

	g_fn = ioctl_aes_crypto;
	g_cmd = CE_IOC_AES_CRYPTO;
	g_req = &aes_req;
	g_alloc_fail = 0;
	g_from_fail = 0;
	g_to_fail = 0;
	g_expect = 0;

	mock_do_mutate_iv = 1;
	ret = ioctl_aes_crypto(CE_IOC_AES_CRYPTO,
			       (unsigned long)(uintptr_t)&aes_req);
	if (ret)
		mock_fail("aes ioctl returned %ld", ret);
}

/* --------------------------------------------------------- channel cases */

static sunxi_ce_cdev_t chan_cdev;

static void prepare_channel_cdev(void)
{
	int i;

	memset(&chan_cdev, 0, sizeof(chan_cdev));
	memset(chan_cdev.flows_guard_pre, 0x5A,
	       sizeof(chan_cdev.flows_guard_pre));
	memset(chan_cdev.flows_guard_post, 0x5A,
	       sizeof(chan_cdev.flows_guard_post));
	for (i = 0; i < SS_FLOW_NUM; i++)
		chan_cdev.flows[i].available = SS_FLOW_AVAILABLE;
	ce_cdev = &chan_cdev;
}

static int channel_guards_intact(void)
{
	unsigned int i;

	for (i = 0; i < sizeof(chan_cdev.flows_guard_pre); i++) {
		if (chan_cdev.flows_guard_pre[i] != 0x5A)
			return 0;
	}
	for (i = 0; i < sizeof(chan_cdev.flows_guard_post); i++) {
		if (chan_cdev.flows_guard_post[i] != 0x5A)
			return 0;
	}
	return 1;
}

static void case_channel_put_user_fail(void)
{
	int slot = -1;
	long ret;

	prepare_channel_cdev();
	mock_put_user_fail = 1;
	ret = sunxi_ce_ioctl(NULL, CE_IOC_REQUEST, (unsigned long)&slot);
	if (ret != -EFAULT)
		mock_fail("CE_IOC_REQUEST returned %ld, expected -EFAULT", ret);
	if (chan_cdev.flows[0].available != SS_FLOW_AVAILABLE)
		mock_fail("channel 0 leaked after put_user failure");
}

static void case_channel_free_bad_id(void)
{
	int bad_ids[] = { -1, SS_FLOW_NUM };
	unsigned int i;
	long ret;

	for (i = 0; i < sizeof(bad_ids) / sizeof(bad_ids[0]); i++) {
		prepare_channel_cdev();
		ret = sunxi_ce_ioctl(NULL, CE_IOC_FREE,
				     (unsigned long)&bad_ids[i]);
		if (ret != -EINVAL)
			mock_fail("CE_IOC_FREE(%d) returned %ld, expected -EINVAL",
				  bad_ids[i], ret);
		if (!channel_guards_intact())
			mock_fail("CE_IOC_FREE(%d) wrote outside flows[]",
				  bad_ids[i]);
	}
}

static void case_channel_roundtrip(void)
{
	int slot = -1;
	long ret;

	prepare_channel_cdev();
	ret = sunxi_ce_ioctl(NULL, CE_IOC_REQUEST, (unsigned long)&slot);
	if (ret || slot < 0 || slot >= SS_FLOW_NUM)
		mock_fail("CE_IOC_REQUEST failed (ret %ld slot %d)", ret, slot);
	else if (chan_cdev.flows[slot].available != SS_FLOW_UNAVAILABLE)
		mock_fail("requested channel %d not marked busy", slot);

	ret = sunxi_ce_ioctl(NULL, CE_IOC_FREE, (unsigned long)&slot);
	if (ret)
		mock_fail("CE_IOC_FREE failed (ret %ld)", ret);
	else if (chan_cdev.flows[slot].available != SS_FLOW_AVAILABLE)
		mock_fail("channel %d not released", slot);
}

static void expect_invalid_channel(const char *tag, unsigned int cmd, void *req,
				   int channel_id)
{
	long ret;

	init_requests();
	switch (cmd) {
	case CE_IOC_AES_CRYPTO:
		aes_req.channel_id = channel_id;
		break;
	case CE_IOC_RSA_CRYPTO:
		rsa_req.channel_id = channel_id;
		break;
	case CE_IOC_ECC_CRYPTO:
		ecc_req.channel_id = channel_id;
		break;
	case CE_IOC_HASH_CRYPTO:
		hash_req.channel_id = channel_id;
		break;
	case CE_IOC_RNG_CRYPTO:
		rng_req.channel_id = channel_id;
		break;
	}

	mock_channel_seen = -99;
	ret = sunxi_ce_ioctl(NULL, cmd, (unsigned long)(uintptr_t)req);
	if (ret != -EINVAL)
		mock_fail("%s accepted invalid channel id %d (ret %ld)",
			  tag, channel_id, ret);
	if (mock_channel_seen != -99)
		mock_fail("%s forwarded invalid channel id %d to v5",
			  tag, channel_id);
}

static void expect_valid_channel(const char *tag, unsigned int cmd, void *req,
				 int channel_id)
{
	long ret;

	init_requests();
	switch (cmd) {
	case CE_IOC_AES_CRYPTO:
		aes_req.channel_id = channel_id;
		break;
	case CE_IOC_RSA_CRYPTO:
		rsa_req.channel_id = channel_id;
		break;
	case CE_IOC_ECC_CRYPTO:
		ecc_req.channel_id = channel_id;
		break;
	case CE_IOC_HASH_CRYPTO:
		hash_req.channel_id = channel_id;
		break;
	case CE_IOC_RNG_CRYPTO:
		rng_req.channel_id = channel_id;
		break;
	}

	mock_channel_seen = -99;
	ret = sunxi_ce_ioctl(NULL, cmd, (unsigned long)(uintptr_t)req);
	if (ret) {
		mock_fail("%s rejected valid channel id %d (ret %ld)",
			  tag, channel_id, ret);
		return;
	}
	if (mock_channel_seen != channel_id)
		mock_fail("%s did not forward valid channel id %d",
			  tag, channel_id);
}

static void case_invalid_channel_rejected(void)
{
	struct {
		const char *tag;
		unsigned int cmd;
		void *req;
	} cases[] = {
		{ "aes", CE_IOC_AES_CRYPTO, &aes_req },
		{ "rsa", CE_IOC_RSA_CRYPTO, &rsa_req },
		{ "ecc", CE_IOC_ECC_CRYPTO, &ecc_req },
		{ "hash", CE_IOC_HASH_CRYPTO, &hash_req },
		{ "rng", CE_IOC_RNG_CRYPTO, &rng_req },
	};
	unsigned int i;

	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		expect_invalid_channel(cases[i].tag, cases[i].cmd,
				       cases[i].req, -1);
		expect_invalid_channel(cases[i].tag, cases[i].cmd,
				       cases[i].req, SS_FLOW_NUM);
	}
}

static void case_valid_channel_forwarded(void)
{
	struct {
		const char *tag;
		unsigned int cmd;
		void *req;
	} cases[] = {
		{ "aes", CE_IOC_AES_CRYPTO, &aes_req },
		{ "rsa", CE_IOC_RSA_CRYPTO, &rsa_req },
		{ "ecc", CE_IOC_ECC_CRYPTO, &ecc_req },
		{ "hash", CE_IOC_HASH_CRYPTO, &hash_req },
		{ "rng", CE_IOC_RNG_CRYPTO, &rng_req },
	};
	unsigned int i;

	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
		expect_valid_channel(cases[i].tag, cases[i].cmd,
				     cases[i].req, SS_FLOW_NUM - 1);
}

/* ------------------------------------------------------------ hw cases */

static sunxi_ce_cdev_t hw_cdev;

static void hw_prepare(void)
{
	memset(&hw_cdev, 0, sizeof(hw_cdev));
	ce_cdev = &hw_cdev;
}

static void expect_hw_init_fail(const char *what)
{
	int ret = sunxi_ce_hw_init(ce_cdev);

	if (ret >= 0)
		mock_fail("%s: sunxi_ce_hw_init returned %d, expected failure",
			  what, ret);
}

static void case_hw_init_success(void)
{
	long ret;

	hw_prepare();
	ret = sunxi_ce_hw_init(ce_cdev);
	if (ret)
		mock_fail("hw_init returned %ld", ret);
	if (mock_iomap_calls != 1)
		mock_fail("of_iomap called %d times, expected 1",
			  mock_iomap_calls);
	if (mock_irq_requested != 1)
		mock_fail("IRQ not requested");
	if (mock_enabled_depth != 4)
		mock_fail("expected 4 clocks enabled, got %d",
			  mock_enabled_depth);

	ret = sunxi_ce_hw_exit();
	if (ret)
		mock_fail("hw_exit returned %ld", ret);
	if (mock_unmap_while_irq)
		mock_fail("iounmap before free_irq");
	if (mock_irq_requested != 0)
		mock_fail("IRQ still registered after hw_exit");
}

static void case_hw_init_irq_fail(void)
{
	hw_prepare();
	mock_request_irq_fail = 1;
	expect_hw_init_fail("request_irq failure");
}

static void case_hw_init_iomap_fail(void)
{
	hw_prepare();
	mock_iomap_fail_at = 1;
	expect_hw_init_fail("of_iomap failure");
}

static void case_hw_init_ce_clk_fail(void)
{
	hw_prepare();
	mock_clk_get_fail_mask = 1 << MOCK_CLK_CE;
	expect_hw_init_fail("ce_clk acquisition failure");
}

static void case_hw_init_ce_clk_null(void)
{
	hw_prepare();
	mock_clk_get_null_mask = 1 << MOCK_CLK_CE;
	expect_hw_init_fail("ce_clk NULL acquisition result");
}

static void case_hw_init_bus_clk_null(void)
{
	hw_prepare();
	mock_clk_get_null_mask = 1 << MOCK_CLK_BUS;
	expect_hw_init_fail("bus_clk NULL acquisition result");
}

static void case_hw_init_reset_null(void)
{
	hw_prepare();
	mock_reset_get_null = 1;
	expect_hw_init_fail("reset NULL acquisition result");
}

static void case_hw_init_bus_clk_fail(void)
{
	hw_prepare();
	mock_clk_enable_fail_mask = 1 << MOCK_CLK_BUS;
	expect_hw_init_fail("bus_clk enable failure");
}

static void case_hw_init_ce_clk_enable_fail(void)
{
	hw_prepare();
	mock_clk_enable_fail_mask = 1 << MOCK_CLK_CE;
	expect_hw_init_fail("ce_clk enable failure");
}

static void case_hw_init_reset_fail(void)
{
	hw_prepare();
	mock_reset_get_fail = 1;
	expect_hw_init_fail("reset acquisition failure");
}

static void case_hw_init_deassert_fail(void)
{
	hw_prepare();
	mock_reset_deassert_fail = 1;
	expect_hw_init_fail("reset deassert failure");
}

static void case_hw_init_optional_clk_fail(void)
{
	long ret;

	hw_prepare();
	mock_clk_get_fail_mask = 1 << MOCK_CLK_SRC;
	ret = sunxi_ce_hw_init(ce_cdev);
	if (ret)
		mock_fail("optional clk_src failure should not abort init (%ld)",
			  ret);
	ret = sunxi_ce_hw_exit();
	if (ret)
		mock_fail("hw_exit returned %ld", ret);
}

/* --------------------------------------------------------- cdev cases */

static void case_setup_roundtrip(void)
{
	long ret;

	ret = sunxi_ce_setup_cdev();
	if (ret) {
		mock_fail("setup_cdev returned %ld", ret);
		return;
	}
	if (!mock_region_allocated || !mock_cdev_added ||
	    !mock_class_created || !mock_device_created || !mock_pool_created)
		mock_fail("setup_cdev did not register every object");

	ret = sunxi_ce_exit_cdev();
	if (ret)
		mock_fail("exit_cdev returned %ld", ret);
	if (ce_cdev)
		mock_fail("ce_cdev not cleared after exit");
}

static void case_setup_cdev_alloc_fail(void)
{
	mock_cdev_alloc_fail = 1;
	if (sunxi_ce_setup_cdev() >= 0)
		mock_fail("setup_cdev should fail when cdev_alloc fails");
	if (ce_cdev)
		mock_fail("ce_cdev left dangling after setup failure");
}

static void case_setup_cdev_add_fail(void)
{
	mock_cdev_add_fail = 1;
	if (sunxi_ce_setup_cdev() >= 0)
		mock_fail("setup_cdev should fail when cdev_add fails");
	if (ce_cdev)
		mock_fail("ce_cdev left dangling after setup failure");
}

static void case_setup_class_fail(void)
{
	mock_class_create_fail = 1;
	if (sunxi_ce_setup_cdev() >= 0)
		mock_fail("setup_cdev should fail when class_create fails");
	if (ce_cdev)
		mock_fail("ce_cdev left dangling after setup failure");
}

static void case_setup_device_fail(void)
{
	mock_device_create_fail = 1;
	if (sunxi_ce_setup_cdev() >= 0)
		mock_fail("setup_cdev should fail when device_create fails");
	if (ce_cdev)
		mock_fail("ce_cdev left dangling after setup failure");
}

static void case_setup_pool_fail(void)
{
	mock_pool_create_fail = 1;
	if (sunxi_ce_setup_cdev() >= 0)
		mock_fail("setup_cdev should fail when dma_pool_create fails");
	if (ce_cdev)
		mock_fail("ce_cdev left dangling after setup failure");
}

/* ------------------------------------------------------- module cases */

static void case_module_roundtrip(void)
{
	long ret;

	ret = sunxi_ce_module_init();
	if (ret) {
		mock_fail("module_init returned %ld", ret);
		return;
	}
	if (mock_hwrng_register_calls != 1 || !mock_hwrng_registered)
		mock_fail("module_init did not register hwrng");
	sunxi_ce_module_exit();
	if (ce_cdev)
		mock_fail("ce_cdev not cleared after module_exit");
	if (mock_hwrng_unregister_calls != 1)
		mock_fail("module_exit did not unregister hwrng");
}

static void case_module_hwrng_fail(void)
{
	mock_hwrng_register_fail = 1;
	if (sunxi_ce_module_init() >= 0)
		mock_fail("module_init should fail when hwrng registration fails");
	if (ce_cdev)
		mock_fail("ce_cdev left registered after hwrng failure");
	if (mock_hwrng_registered)
		mock_fail("hwrng marked registered after failure");
}

static void case_module_hw_fail(void)
{
	mock_request_irq_fail = 1;
	if (sunxi_ce_module_init() >= 0)
		mock_fail("module_init should fail when IRQ cannot be claimed");
	if (ce_cdev)
		mock_fail("ce_cdev left registered after module_init failure");
}

static void case_module_setup_fail(void)
{
	mock_cdev_alloc_fail = 1;
	if (sunxi_ce_module_init() >= 0)
		mock_fail("module_init should fail when cdev_alloc fails");
	if (ce_cdev)
		mock_fail("ce_cdev left dangling after module_init failure");
}

/* ---------------------------------------------------------------- main */

int main(int argc, char **argv)
{
	mock_verbose = (argc > 1 && !strcmp(argv[1], "-v"));

	run_ioctl_suite("aes", ioctl_aes_crypto, CE_IOC_AES_CRYPTO,
			&aes_req, 4);
	run_ioctl_suite("rsa", ioctl_rsa_crypto, CE_IOC_RSA_CRYPTO,
			&rsa_req, 3);
	run_ioctl_suite("ecc", ioctl_ecc_crypto, CE_IOC_ECC_CRYPTO,
			&ecc_req, 4);
	run_ioctl_suite("hash", ioctl_hash_crypto, CE_IOC_HASH_CRYPTO,
			&hash_req, 4);
	run_ioctl_suite("rng", ioctl_rng_crypto, CE_IOC_RNG_CRYPTO,
			&rng_req, 2);

	run_case("aes: do_aes_crypto repoints iv_buf, cleanup keeps ownership",
		 case_aes_iv_repoint);

	run_case("channel: put_user failure releases the channel",
		 case_channel_put_user_fail);
	run_case("channel: invalid id is rejected without OOB write",
		 case_channel_free_bad_id);
	run_case("channel: request/free roundtrip", case_channel_roundtrip);
	run_case("channel: invalid id is rejected for every crypto ioctl",
		 case_invalid_channel_rejected);
	run_case("channel: upper valid id is forwarded for every crypto ioctl",
		 case_valid_channel_forwarded);

	run_case("hw: init success maps once and exit unwinds",
		 case_hw_init_success);
	run_case("hw: request_irq failure unwinds", case_hw_init_irq_fail);
	run_case("hw: of_iomap failure unwinds", case_hw_init_iomap_fail);
	run_case("hw: ce_clk acquisition failure unwinds",
		 case_hw_init_ce_clk_fail);
	run_case("hw: ce_clk NULL is treated as failure",
		 case_hw_init_ce_clk_null);
	run_case("hw: bus_clk NULL is treated as failure",
		 case_hw_init_bus_clk_null);
	run_case("hw: reset NULL is treated as failure",
		 case_hw_init_reset_null);
	run_case("hw: bus_clk enable failure unwinds",
		 case_hw_init_bus_clk_fail);
	run_case("hw: ce_clk enable failure unwinds",
		 case_hw_init_ce_clk_enable_fail);
	run_case("hw: reset acquisition failure unwinds",
		 case_hw_init_reset_fail);
	run_case("hw: reset deassert failure unwinds",
		 case_hw_init_deassert_fail);
	run_case("hw: optional clk_src failure is tolerated",
		 case_hw_init_optional_clk_fail);

	run_case("cdev: setup/exit roundtrip", case_setup_roundtrip);
	run_case("cdev: cdev_alloc failure cleans up",
		 case_setup_cdev_alloc_fail);
	run_case("cdev: cdev_add failure cleans up",
		 case_setup_cdev_add_fail);
	run_case("cdev: class_create failure cleans up",
		 case_setup_class_fail);
	run_case("cdev: device_create failure cleans up",
		 case_setup_device_fail);
	run_case("cdev: dma_pool_create failure cleans up",
		 case_setup_pool_fail);

	run_case("module: init/exit roundtrip", case_module_roundtrip);
	run_case("module: hw failure leaves nothing registered",
		 case_module_hw_fail);
	run_case("module: hwrng failure leaves nothing registered",
		 case_module_hwrng_fail);
	run_case("module: setup failure leaves nothing registered",
		 case_module_setup_fail);

	printf("\n%d case(s), %d passed, %d failed\n",
	       cases_total, cases_total - cases_failed, cases_failed);

	return cases_failed ? 1 : 0;
}
