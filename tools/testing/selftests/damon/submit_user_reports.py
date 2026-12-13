#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0

import argparse
import time

import _damon_sysfs

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--nr_regions', type=int, metavar='<int>',
                        required=True,
                        help='number of regions to submit report for')
    parser.add_argument('--sz_region', type=int, metavar='<bytes>',
                        required=True,
                        help='size of each region')
    parser.add_argument('--time_per_region_ms', type=int, metavar='<int>',
                        required=True,
                        help='time to keep reporting for each region')
    parser.add_argument('--repeat', action='store_true',
                        help='repeat reporting')
    args = parser.parse_args()

    addr = 0
    producers = []
    for i in range(args.nr_regions):
        producers.append(_damon_sysfs.ReportProducer(
            report_type='user_report', producer_state='on', addr_start=addr,
            addr_end=addr + args.sz_region))
        addr += args.sz_region
    producers = _damon_sysfs.ReportProducers(producers=producers)

    while True:
        for i in range(args.nr_regions):
            producers[i].submit()
            time.sleep(0.005)
        if args.repeat is not True:
            break

if __name__ == '__main__':
    main()
