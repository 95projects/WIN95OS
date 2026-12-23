# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
echo "== start"
uname -a
ls -l /bin/sh /etc
echo hallo > /tmp/x
cat /tmp/x
cp /tmp/x /tmp/y && mv /tmp/y /tmp/z && ls /tmp
mkdir -p /tmp/a/b/c && ln -s /tmp/a /tmp/lnk && ls -l /tmp/lnk/b
echo "a b c" | wc -w
seq 1 5 | while read i; do echo n$i; done
find /tmp -type f
tar cf /tmp/t.tar /tmp/x && tar tf /tmp/t.tar
id
echo "== ende"
