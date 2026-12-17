# SPDX-License-Identifier: GPL-2.0

def cleanup_vaddr(proc, kdamonds, error):
    if error is not None:
        print(err_msg)
    proc.terminate()
    proc.wait()
    if kdamonds is not None:
        err = kdamonds.stop()
        if err is not None:
            print(err)
            exit(1)
    if error is not None:
        exit(1)
