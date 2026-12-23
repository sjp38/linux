.. SPDX-License-Identifier: GPL-2.0

==============================================================
DAMON: Data Attributes/Access Monitoring and Operations eNgine
==============================================================

:doc:`DAMON </mm/damon/index>` is a Linux kernel subsystem for automating
:ref:`data attributes monitoring <damon_design_monitoring>` and
:ref:`attributes-driven system operations <damon_design_damos>`.  The
attributes include the access pattern and memory management states for the
data.  The operations include reclamation and migration of the data'ms memory.

.. toctree::
   :maxdepth: 2

   start
   usage
   reclaim
   lru_sort
   stat
