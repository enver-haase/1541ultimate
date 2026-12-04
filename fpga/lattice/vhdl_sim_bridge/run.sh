#!/bin/bash
# Bridge race experiment (#1173). Run from this directory; needs nvc.
# memreq_halfrate2_sim.vhd / _ce_sim.vhd are copies of memreq_halfrate2.vhd before and
# with the mid-edge enable, with a slow path (1.5 ns) on busy for the simulation.
set -e
R=../../..
rm -rf work
nvc --std=2008 -a --relaxed $R/fpga/ip/busses/vhdl_source/mem_bus_pkg.vhd \
  $R/fpga/ip/synchroniser/vhdl_source/pulse_synchronizer.vhd \
  $R/fpga/ip/busses/vhdl_source/mem_bus_arbiter_pri_32.vhd \
  memreq_halfrate2_sim.vhd memreq_halfrate2_ce_sim.vhd tb_bridge.vhd
for ce in false true; do for sk in "0 ns" "1 ns" "2 ns"; do
  nvc -H 128m --std=2008 -e tb_bridge -gg_ce=$ce "-gg_skew=$sk" -r 2>&1 | grep -E "RESULT|request [0-9]" | head -4
done; done
