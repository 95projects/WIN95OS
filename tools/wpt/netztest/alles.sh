#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
cd $(dirname $0)
pkill -f relay.py; pkill -f bruecke.py; pkill dnsmasq; sleep 1
python3 relay.py &
VERLUST=${VERLUST:-0.01} VERZ=${VERZ:-0.02} python3 bruecke.py &
dnsmasq --no-daemon --interface=tap0 --bind-interfaces --no-resolv --address=/#/10.9.0.1 --dhcp-range=10.9.0.50,10.9.0.100,12h --dhcp-option=3,10.9.0.1 --dhcp-option=6,10.9.0.1 --log-dhcp > /tmp/dnsmasq.log 2>&1 &
wait
