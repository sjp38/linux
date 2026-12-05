// SPDX-License-Identifier: GPL-2.0
/*
 * DAMON Code for The Physical Address Space
 */

#define pr_fmt(fmt) "damon-pa: " fmt

#include <linux/mmu_notifier.h>
#include <linux/page_idle.h>
#include <linux/pagemap.h>
#include <linux/rmap.h>
#include <linux/swap.h>
#include <linux/memory-tiers.h>
#include <linux/mm_inline.h>
#include <asm/tlb.h>

#include "../internal.h"
#include "ops-common.h"

static phys_addr_t damon_pa_phys_addr(
		unsigned long addr, unsigned long addr_unit)
{
	return (phys_addr_t)addr * addr_unit;
}

static unsigned long damon_pa_core_addr(
		phys_addr_t pa, unsigned long addr_unit)
{
	/*
	 * Use div_u64() for avoiding linking errors related with __udivdi3,
	 * __aeabi_uldivmod, or similar problems.  This should also improve the
	 * performance optimization (read div_u64() comment for the detail).
	 */
	if (sizeof(pa) == 8 && sizeof(addr_unit) == 4)
		return div_u64(pa, addr_unit);
	return pa / addr_unit;
}

static void damon_pa_mkold(phys_addr_t paddr)
{
	struct folio *folio = damon_get_monitor_folio(PHYS_PFN(paddr));

	if (!folio)
		return;

	damon_folio_mkold(folio);
	folio_put(folio);
}

static void __damon_pa_prepare_access_check(struct damon_region *r,
		struct damon_ctx *ctx)
{
	r->sampling_addr = damon_rand(ctx, r->ar.start, r->ar.end);

	damon_pa_mkold(damon_pa_phys_addr(r->sampling_addr, ctx->addr_unit));
}

/* Use page table accessed bits */
static void damon_pa_prepare_access_checks_abit(struct damon_ctx *ctx)
{
	struct damon_target *t;
	struct damon_region *r;

	damon_for_each_target(t, ctx) {
		damon_for_each_region(r, t)
			__damon_pa_prepare_access_check(r, ctx);
	}
}

static bool damon_pa_change_protection_one(struct folio *folio,
		struct vm_area_struct *vma, unsigned long addr, void *arg)
{
	/* todo: batch or remove tlb flushing */
	struct mmu_gather tlb;

	if (!vma_is_accessible(vma))
		return true;

	tlb_gather_mmu(&tlb, vma->vm_mm);

	change_protection(&tlb, vma, addr, addr + PAGE_SIZE, MM_CP_DAMON);

	tlb_finish_mmu(&tlb);
	return true;
}

static void damon_pa_change_protection(unsigned long paddr)
{
	struct folio *folio = damon_get_folio(PHYS_PFN(paddr));
	struct rmap_walk_control rwc = {
		.rmap_one = damon_pa_change_protection_one,
		.anon_lock = folio_lock_anon_vma_read,
	};
	bool need_lock;

	if (!folio)
		return;
	if (!folio_mapped(folio) || !folio_raw_mapping(folio))
		return;

	need_lock = !folio_test_anon(folio) || folio_test_ksm(folio);
	if (need_lock && !folio_trylock(folio))
		return;

	rmap_walk(folio, &rwc);

	if (need_lock)
		folio_unlock(folio);
}

static void damon_pa_prepare_access_checks_faults(struct damon_ctx *ctx)
{
	struct damon_target *t;
	struct damon_region *r;

	damon_for_each_target(t, ctx) {
		damon_for_each_region(r, t) {
			r->sampling_addr = damon_rand(ctx, r->ar.start,
					r->ar.end);
			damon_pa_change_protection(r->sampling_addr);
		}
	}
}

static void damon_pa_prepare_access_checks(struct damon_ctx *ctx)
{
	if (ctx->sample_control.primitives_enabled.page_table)
		damon_pa_prepare_access_checks_abit(ctx);
	if (ctx->sample_control.primitives_enabled.page_fault)
		damon_pa_prepare_access_checks_faults(ctx);
}

static bool damon_pa_young(phys_addr_t paddr)
{
	struct folio *folio = damon_get_monitor_folio(PHYS_PFN(paddr));
	bool accessed;

	if (!folio)
		return false;

	accessed = damon_folio_young(folio);
	folio_put(folio);
	return accessed;
}

static void __damon_pa_check_access(struct damon_region *r,
		unsigned long addr_unit)
{
	bool accessed;
	phys_addr_t sampling_addr = damon_pa_phys_addr(
			r->sampling_addr, addr_unit);

	accessed = damon_pa_young(sampling_addr);
	damon_update_region_access_rate(r, accessed);
}

static unsigned int damon_pa_check_accesses(struct damon_ctx *ctx)
{
	struct damon_target *t;
	struct damon_region *r;
	unsigned int max_nr_accesses = 0;

	damon_for_each_target(t, ctx) {
		damon_for_each_region(r, t) {
			__damon_pa_check_access(r, ctx->addr_unit);
			max_nr_accesses = max(r->nr_accesses, max_nr_accesses);
		}
	}

	return max_nr_accesses;
}

static void damon_pa_prep_probes_region(struct damon_region *r,
		struct damon_probe *probe, struct damon_ctx *ctx)
{
	struct damon_prep *p;

	damon_for_each_prep(p, probe) {
		switch (p->action) {
		case DAMON_PREP_SET_PGIDLE:
			damon_pa_mkold(damon_pa_phys_addr(r->sampling_addr,
						ctx->addr_unit));
			break;
		default:
			break;
		}
	}
}

static void damon_pa_prep_probes(struct damon_ctx *ctx, bool set_samples)
{
	struct damon_target *t;
	struct damon_region *r;
	struct damon_probe *p;

	damon_for_each_target(t, ctx) {
		damon_for_each_region(r, t) {
			if (set_samples)
				r->sampling_addr = damon_rand(ctx, r->ar.start,
						r->ar.end);
			damon_for_each_probe(p, ctx)
				damon_pa_prep_probes_region(r, p, ctx);
		}
	}
}

static bool damon_pa_filter_match(struct damon_filter *filter,
		struct folio *folio, phys_addr_t pa, struct damon_ctx *ctx)
{
	bool matched = false;
	struct damon_addr_range addr_range;

	switch (filter->type) {
	case DAMON_FILTER_TYPE_PGIDLE_UNSET:
		if (!folio)
			matched = false;
		else
			matched = damon_folio_young(folio);
		break;
	case DAMON_FILTER_TYPE_PGIDLE_SET:
		if (!folio)
			matched = false;
		else
			matched = damon_folio_young(folio) == false;
		break;
	case DAMON_FILTER_TYPE_REPORT_MADE:
		addr_range.start = damon_pa_core_addr(pa, ctx->addr_unit);
		addr_range.end = addr_range.start + 1;
		matched = damon_report_exist(filter->report_type, &addr_range,
				jiffies -
				usecs_to_jiffies(ctx->attrs.sample_interval));
		break;
	default:
		return damon_ops_filter_match(filter, folio);
	}
	return matched == filter->matching;
}

static bool damon_pa_filter_pass(struct folio *folio, struct damon_probe *p,
		phys_addr_t pa, struct damon_ctx *ctx)
{
	struct damon_filter *f;
	bool pass = true;

	damon_for_each_filter(f, p) {
		if (damon_pa_filter_match(f, folio, pa, ctx)) {
			pass = f->allow;
			break;
		}
		pass = !f->allow;
	}
	return pass;
}

static unsigned int damon_pa_apply_probes(struct damon_ctx *ctx,
		bool set_samples, bool return_max_wsum)
{
	struct damon_target *t;
	struct damon_region *r;
	struct damon_probe *p;
	unsigned int max_wsum = 0;

	damon_for_each_target(t, ctx) {
		damon_for_each_region(r, t) {
			int i = 0;
			phys_addr_t pa;
			struct folio *folio;

			if (set_samples)
				r->sampling_addr = damon_rand(ctx, r->ar.start,
						r->ar.end);
			pa = damon_pa_phys_addr(r->sampling_addr,
					ctx->addr_unit);
			folio = damon_get_folio(PHYS_PFN(pa));
			damon_for_each_probe(p, ctx) {
				if (damon_pa_filter_pass(folio, p, pa, ctx))
					r->probe_hits[i]++;
				i++;
			}
			if (folio)
				folio_put(folio);
			if (return_max_wsum)
				max_wsum = max(damon_probe_hits_wsum(r, false,
							false, ctx), max_wsum);
		}
	}
	return max_wsum;
}

/*
 * damos_pa_filter_out - Return true if the page should be filtered out.
 */
static bool damos_pa_filter_out(struct damos *scheme, struct folio *folio)
{
	struct damos_filter *filter;

	if (scheme->core_filters_allowed)
		return false;

	damos_for_each_ops_filter(filter, scheme) {
		if (damos_folio_filter_match(filter, folio))
			return !filter->allow;
	}
	return scheme->ops_filters_default_reject;
}

static bool damon_pa_invalid_damos_folio(struct folio *folio, struct damos *s)
{
	if (!folio)
		return true;
	if (folio == s->last_applied) {
		folio_put(folio);
		return true;
	}
	return false;
}

static void damos_pa_walk_folio(struct damon_region *r,
		unsigned long addr_unit, struct damos *s,
		unsigned long *sz_filter_passed,
		struct folio *(walk_fn)(phys_addr_t, unsigned long,
			struct damos *, unsigned long *, void *),
		void *walk_fn_arg)
{
	phys_addr_t addr, end, size;
	struct folio *folio_to_put = NULL;

	addr = damon_pa_phys_addr(r->ar.start, addr_unit);
	end = damon_pa_phys_addr(r->ar.end, addr_unit);
	while (addr < end) {
		folio_to_put = walk_fn(addr, addr_unit, s, sz_filter_passed,
				walk_fn_arg);
		if (!folio_to_put) {
			size = PAGE_SIZE;
		} else {
			addr = PFN_PHYS(folio_pfn(folio_to_put));
			size = folio_size(folio_to_put);
			folio_put(folio_to_put);
		}
		addr = size < end - addr ? addr + size : end;
	}
	s->last_applied = folio_to_put;
};

static __maybe_unused struct folio *damos_pa_get_stat_folio(bool *valid,
		phys_addr_t addr, struct damos *s,
		unsigned long *sz_filter_passed, unsigned long addr_unit)
{
	struct folio *folio;

	*valid = false;
	if (s->action == DAMOS_PAGEOUT) {
		folio = damon_get_monitor_folio(PHYS_PFN(addr));
		if (folio && !folio_test_lru(folio))
			return folio;
	} else {
		folio = damon_get_folio(PHYS_PFN(addr));
	}
	if (damon_pa_invalid_damos_folio(folio, s))
		return NULL;
	if (damos_pa_filter_out(s, folio))
		return folio;
	*valid = true;
	*sz_filter_passed += folio_size(folio) / addr_unit;
	return folio;
}

static struct folio * damos_pa_pageout_walk_fn(phys_addr_t addr,
		unsigned long addr_unit, struct damos *s,
		unsigned long *sz_filter_passed, void *arg)
{
	struct folio *folio;
	struct list_head *folio_list = arg;

	folio = damon_get_monitor_folio(PHYS_PFN(addr));
	if (folio && !folio_test_lru(folio))
		return folio;
	if (damon_pa_invalid_damos_folio(folio, s))
		return NULL;
	if (damos_pa_filter_out(s, folio))
		return folio;
	else
		*sz_filter_passed += folio_size(folio) / addr_unit;

	/* The region is cold, better drop the hotness info. */
	folio_clear_lru_refs(folio);
	if (!folio_isolate_lru(folio))
		return folio;
	if (folio_test_unevictable(folio))
		folio_putback_lru(folio);
	else
		list_add(&folio->lru, folio_list);
	return folio;
}

static unsigned long damon_pa_pageout(struct damon_region *r,
		unsigned long addr_unit, struct damos *s,
		unsigned long *sz_filter_passed)
{
	phys_addr_t applied;
	LIST_HEAD(folio_list);
	bool install_young_filter = true;
	struct damos_filter *filter;

	/* check access in page level again by default */
	damos_for_each_ops_filter(filter, s) {
		if (filter->type == DAMOS_FILTER_TYPE_YOUNG) {
			install_young_filter = false;
			break;
		}
	}
	if (install_young_filter) {
		filter = damos_new_filter(
				DAMOS_FILTER_TYPE_YOUNG, true, false);
		if (!filter)
			return 0;
		damos_add_filter(s, filter);
	}
	damos_pa_walk_folio(r, addr_unit, s, sz_filter_passed,
			damos_pa_pageout_walk_fn, &folio_list);
	if (install_young_filter)
		damos_destroy_filter(filter);
	applied = reclaim_pages(&folio_list);
	cond_resched();
	return damon_pa_core_addr(applied * PAGE_SIZE, addr_unit);
}

static struct folio * damos_pa_de_activate_walk_fn(phys_addr_t addr,
		unsigned long addr_unit, struct damos *s,
		unsigned long *sz_filter_passed, void *arg)
{
	struct folio *folio;
	phys_addr_t *applied;

	folio = damon_get_folio(PHYS_PFN(addr));
	if (damon_pa_invalid_damos_folio(folio, s))
		return NULL;
	if (damos_pa_filter_out(s, folio))
		return folio;
	else
		*sz_filter_passed += folio_size(folio) / addr_unit;

	if (s->action == DAMOS_LRU_PRIO)
		folio_activate(folio);
	else
		folio_deactivate(folio);
	*applied += folio_nr_pages(folio);
	return folio;
}

static inline unsigned long damon_pa_de_activate(
		struct damon_region *r, unsigned long addr_unit,
		struct damos *s, bool activate,
		unsigned long *sz_filter_passed)
{
	phys_addr_t applied = 0;

	damos_pa_walk_folio(r, addr_unit, s, sz_filter_passed,
			damos_pa_de_activate_walk_fn, &applied);
	return damon_pa_core_addr(applied * PAGE_SIZE, addr_unit);
}

static unsigned long damon_pa_activate_pages(struct damon_region *r,
		unsigned long addr_unit, struct damos *s,
		unsigned long *sz_filter_passed)
{
	return damon_pa_de_activate(r, addr_unit, s, true, sz_filter_passed);
}

static unsigned long damon_pa_deactivate_pages(struct damon_region *r,
		unsigned long addr_unit, struct damos *s,
		unsigned long *sz_filter_passed)
{
	return damon_pa_de_activate(r, addr_unit, s, false, sz_filter_passed);
}

static struct folio * damos_pa_migrate_walk_fn(phys_addr_t addr,
		unsigned long addr_unit, struct damos *s,
		unsigned long *sz_filter_passed, void *arg)
{
	struct folio *folio;
	struct list_head *folio_list = arg;

	folio = damon_get_folio(PHYS_PFN(addr));
	if (damon_pa_invalid_damos_folio(folio, s))
		return NULL;
	if (damos_pa_filter_out(s, folio))
		return folio;
	else
		*sz_filter_passed += folio_size(folio) / addr_unit;

	if (folio_nid(folio) == s->target_nid)
		return folio;
	if (!folio_isolate_lru(folio))
		return folio;
	node_stat_add_folio(folio, NR_ISOLATED_ANON +
			folio_is_file_lru(folio));
	list_add(&folio->lru, folio_list);
	return folio;
}

static unsigned long damon_pa_migrate(struct damon_region *r,
		unsigned long addr_unit, struct damos *s,
		unsigned long *sz_filter_passed)
{
	phys_addr_t applied;
	LIST_HEAD(folio_list);

	damos_pa_walk_folio(r, addr_unit, s, sz_filter_passed,
			damos_pa_migrate_walk_fn, &folio_list);
	applied = damon_migrate_pages(&folio_list, s->target_nid);
	cond_resched();
	return damon_pa_core_addr(applied * PAGE_SIZE, addr_unit);
}

static struct folio * damos_pa_stat_walk_fn(phys_addr_t addr,
		unsigned long addr_unit, struct damos *s,
		unsigned long *sz_filter_passed, void *arg)
{
	struct folio *folio;

	folio = damon_get_folio(PHYS_PFN(addr));
	if (damon_pa_invalid_damos_folio(folio, s))
		return NULL;
	if (damos_pa_filter_out(s, folio))
		return folio;
	else
		*sz_filter_passed += folio_size(folio) / addr_unit;
	return folio;
}

static unsigned long damon_pa_stat(struct damon_region *r,
		unsigned long addr_unit, struct damos *s,
		unsigned long *sz_filter_passed)
{
	if (!damos_ops_has_filter(s))
		return 0;

	damos_pa_walk_folio(r, addr_unit, s, sz_filter_passed,
			damos_pa_stat_walk_fn, NULL);
	return 0;
}

#ifdef CONFIG_ACMA

static bool damon_pa_preempted(unsigned long pfn)
{
	/* todo: implement */
}

/* always success for preempted=false */
static int damon_pa_set_preempted(unsigned long pfn, bool preempted)
{
	/* todo: implement */
}

/*
 * Return ownership of the memory to the system.  At the moment, only user of
 * this function is virtio-balloon.  They could use page fault-based mechanisms
 * to catch returned ownership.  Therefore this function doesn't notify this
 * event to the report subscribers.  In future, we could add some notification
 * system of this event for more users such as contig memory allocator.
 */
static int damon_pa_free(unsigned long pfn, struct damos *scheme)
{
	if (!damon_pa_preemted(pfn))
		return -EINVAL;

	free_contig_range(pfn, DAMON_MEM_PREEMPT_PAGES);
	damon_pa_set_preempted(pfn, false);
	/*
	 * We intentionally do not report this event to the preempted memory
	 * report subscriber.  They could use page fault handler like
	 * mechanisms.
	 */
	return 0;
}

/*
 * Pass ownership of the memory to page reporting subscribers.  The subscribers
 * can use the reported memory for their purpose, e.g., letting Host
 * re-allocate it to other guest, or use as contig allocation memory pool.
 */
static int damon_pa_alloc(unsigned long pfn, struct damos *scheme)
{
	int err;

	if (damon_pa_preempted(pfn))
		return -EINVAL;
	if (alloc_contig_range(pfn, pfn + DAMON_MEM_PREEMPT_PAGES,
				MIGRATE_MOVABLE, GFP_KERNEL))
		return -ENOMEM;
	err = damon_pa_set_preempted(pfn, true);
	if (err) {
		free_contig_range(pfn, DAMON_MEM_PREEMPT_PAGES);
		return err;
	}
	if (!scheme->alloc_callback)
		return 0;
	err = scheme->alloc_callback(PFN_PHYS(pfn));
	if (err) {
		damon_pa_free(pfn);
		return err;
	}
	return 0;
}

/* Preempt or yield memory regions from system */
static unsigned long damon_pa_alloc_or_free(
		struct damon_region *r, struct damos *s, bool alloc)
{
	unsigned long pfn;
	unsigned long applied = 0;

	for (pfn = PHYS_PFN(r->start); pfn < PHYS_PFN(r->end);
			pfn += DAMON_MEM_PREEMPT_PAGES) {
		if (alloc) {
			if (damon_pa_alloc(pfn, s))
				continue;
		} else {
			if (damon_pa_free(pfn, s))
				continue;
		}
		applied += 1;
	}
	return applied * PAGE_SIZE * DAMON_MEM_PREEMPT_PAGES;
}

#endif

static unsigned long damon_pa_apply_scheme(struct damon_ctx *ctx,
		struct damon_target *t, struct damon_region *r,
		struct damos *scheme, unsigned long *sz_filter_passed)
{
	unsigned long aunit = ctx->addr_unit;

	switch (scheme->action) {
	case DAMOS_PAGEOUT:
		return damon_pa_pageout(r, aunit, scheme, sz_filter_passed);
	case DAMOS_LRU_PRIO:
		return damon_pa_activate_pages(r, aunit, scheme,
				sz_filter_passed);
	case DAMOS_LRU_DEPRIO:
		return damon_pa_deactivate_pages(r, aunit, scheme,
				sz_filter_passed);
	case DAMOS_MIGRATE_HOT:
	case DAMOS_MIGRATE_COLD:
		return damon_pa_migrate(r, aunit, scheme, sz_filter_passed);
#ifdef CONFIG_ACMA
	case DAMOS_ALLOC:
		return damon_pa_alloc_or_free(r, scheme, true);
	case DAMOS_FREE:
		return damon_pa_alloc_or_free(r, scheme, false);
#endif
	case DAMOS_STAT:
		return damon_pa_stat(r, aunit, scheme, sz_filter_passed);
	default:
		/* DAMOS actions that not yet supported by 'paddr'. */
		break;
	}
	return 0;
}

static int damon_pa_scheme_score(struct damon_ctx *context,
		struct damon_region *r, struct damos *scheme)
{
	switch (scheme->action) {
	case DAMOS_PAGEOUT:
		return damon_cold_score(context, r, scheme);
	case DAMOS_LRU_PRIO:
		return damon_hot_score(context, r, scheme);
	case DAMOS_LRU_DEPRIO:
		return damon_cold_score(context, r, scheme);
	case DAMOS_MIGRATE_HOT:
		return damon_hot_score(context, r, scheme);
	case DAMOS_MIGRATE_COLD:
		return damon_cold_score(context, r, scheme);
	default:
		break;
	}

	return DAMOS_MAX_SCORE;
}

static int __init damon_pa_initcall(void)
{
	struct damon_operations ops = {
		.id = DAMON_OPS_PADDR,
		.init = NULL,
		.update = NULL,
		.prepare_access_checks = damon_pa_prepare_access_checks,
		.check_accesses = damon_pa_check_accesses,
		.prep_probes = damon_pa_prep_probes,
		.apply_probes = damon_pa_apply_probes,
		.target_valid = NULL,
		.apply_scheme = damon_pa_apply_scheme,
		.get_scheme_score = damon_pa_scheme_score,
	};

	return damon_register_ops(&ops);
}

subsys_initcall(damon_pa_initcall);

#include "tests/paddr-kunit.h"
