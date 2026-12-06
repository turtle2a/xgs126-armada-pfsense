#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>


#note ix and other have more

#EG  TSO4,TSO6,LRO,WOL_UCAST,WOL_MCAST,WOL_MAGIC,VLAN_HWFILTER,VLAN_HWTSO,RXCSUM_IPV6,TXCSUM_IPV6

# 211126

#LO

ifconfig lo0 -txcsum


#MVPS (XGS 126 faceplate ports: Port 1 to 12, F1, F2)

ifconfig mvp6 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu
ifconfig mvp7 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu
ifconfig mvp8 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu
ifconfig mvp9 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu
ifconfig mvp10 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu
ifconfig mvp11 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu
ifconfig mvp12 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu
ifconfig mvp13 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu
ifconfig mvp1 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu
ifconfig mvp3 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu
ifconfig mvp4 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu
ifconfig mvp2 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu
ifconfig mvp15 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu
ifconfig mvp14 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu


#UE (USB Ethernet adapter, management)

ifconfig ue0 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu


#ENP



#IX's 

ifconfig ix0 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu
ifconfig ix1 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu polling

ifconfig ix2 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu
ifconfig ix3 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu


#IGC's 


ifconfig igc0 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu

ifconfig igc1 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu

ifconfig igc2 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu




#IGB"S

ifconfig igb0 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu


ifconfig igb1 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu

ifconfig igb2 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu


#EM"S

ifconfig em0 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu


ifconfig em1 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu polling

ifconfig em2 -vlanhwcsum -wol_magic -wol_ucast -wol_mcast -tso -txcsum6 -txcsum -lro -tso4 -tso6 -vlanhwfilter -vlanhwtag -vlanmtu


exit
