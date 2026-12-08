/* SPDX-License-Identifier: GPL-2.0 */
/*
 * DAMON Physical Address Space Operation Set Unit Tests
 */

#ifdef CONFIG_DAMON_PADDR_KUNIT_TEST

#ifndef _DAMON_PADDR_TEST_H
#define _DAMON_PADDR_TEST_H

#include <kunit/test.h>

static void damon_test_pa_phys_addr(struct kunit *test)
{
	KUNIT_EXPECT_EQ(test, damon_pa_phys_addr(SZ_4K, 1), SZ_4K);
	KUNIT_EXPECT_EQ(test, damon_pa_phys_addr(SZ_256K, SZ_4K), SZ_1G);
}

static void damon_test_pa_core_addr(struct kunit *test)
{
	KUNIT_EXPECT_EQ(test, damon_pa_core_addr(SZ_16M, SZ_4K), SZ_4K);
	/* The conversion rounds down. */
	KUNIT_EXPECT_EQ(test, damon_pa_core_addr(SZ_8K - 1, SZ_4K), 1);
	KUNIT_EXPECT_EQ(test, damon_pa_core_addr(SZ_4K - 1, SZ_4K), 0);
}

static void damon_test_pa_addr_over_4g(struct kunit *test)
{
#ifdef CONFIG_PHYS_ADDR_T_64BIT
	unsigned long addr = SZ_4G - 1;
	unsigned long addr_unit = SZ_4K;
	u64 pa = SZ_16T - SZ_4K;

	KUNIT_EXPECT_EQ(test, damon_pa_phys_addr(addr, addr_unit), pa);
	KUNIT_EXPECT_EQ(test, damon_pa_core_addr(pa, addr_unit), addr);
#else
	kunit_skip(test, "phys_addr_t is 32-bit");
#endif
}

static struct kunit_case damon_paddr_test_cases[] = {
	KUNIT_CASE(damon_test_pa_phys_addr),
	KUNIT_CASE(damon_test_pa_core_addr),
	KUNIT_CASE(damon_test_pa_addr_over_4g),
	{},
};

static struct kunit_suite damon_paddr_test_suite = {
	.name = "damon-paddr",
	.test_cases = damon_paddr_test_cases,
};
kunit_test_suite(damon_paddr_test_suite);

#endif /* _DAMON_PADDR_TEST_H */

#endif	/* CONFIG_DAMON_PADDR_KUNIT_TEST */
