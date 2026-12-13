#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0

'''
Sequentially submit user report for a given regions.
'''

import argparse
import time

import _damon_sysfs

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('region_start_addr', type=int, metavar='<addr>',
                        help='first region\'s start address')
    parser.add_argument('nr_regions', type=int, metavar='<int>',
                        help='number of regions to submit report for')
    parser.add_argument('sz_region', type=int, metavar='<bytes>',
                        help='size of each region')
    parser.add_argument('time_per_region_sec', type=float, metavar='<seconds>',
                        help='time to keep reporting for each region')
    parser.add_argument('report_interval_sec', type=float, metavar='<seconds>',
                        help='interval between report submissions')
    parser.add_argument('--repeat', action='store_true',
                        help='repeat reporting')
    args = parser.parse_args()

    producer_list = []
    for i in range(args.nr_regions):
        if i == 0:
            addr = args.region_start_addr
        else:
            addr = producer_list[-1].addr_end
        producer_list.append(_damon_sysfs.ReportProducer(
            report_type='user_report', producer_state='on', addr_start=addr,
            addr_end=addr + args.sz_region))
    producers = _damon_sysfs.ReportProducers(producers=producer_list)
    producers.write()

    while True:
        for i in range(args.nr_regions):
            end_time = time.time() + args.time_per_region_sec
            while time.time() < end_time:
                err = producers.producers[i].submit()
                if err is not None:
                    print('submit fail: %s' % err)
                    exit(1)
                time.sleep(args.report_interval_sec)
        if args.repeat is not True:
            break

if __name__ == '__main__':
    main()
