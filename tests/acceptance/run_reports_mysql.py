#!/usr/bin/env python3
"""Run report persistence and authenticated APIs in a disposable real MySQL 8 instance."""
import argparse
import os
from run_equipment_mysql import run
if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir',default='.build/linux')
    parser.add_argument('--mysqld',default='mysqld')
    parser.add_argument('--mysql',default='mysql')
    parser.add_argument('--scale',action='store_true')
    args=parser.parse_args();
    if args.scale:
        os.environ['POWERCOMMSCADA_REPORT_SCALE']='1'
        os.environ['QTEST_FUNCTION_TIMEOUT']='1800000'
    args.target='reports';run(args)
