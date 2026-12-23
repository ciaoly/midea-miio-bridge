#!/bin/bash
set -e
W=/opt/vyatta/sbin/vyatta-cfg-cmd-wrapper
SUB="service dhcp-server shared-network-name LAN subnet 192.168.1.0/24 static-mapping MideaBridge"

$W begin
$W set $SUB ip-address 192.168.1.47
$W set $SUB mac '<MAC>'
$W commit
$W save
$W end
