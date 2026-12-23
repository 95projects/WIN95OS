# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import random,subprocess,glob,os,sys
random.seed(int(sys.argv[1])); fs=glob.glob('/tmp/mt/eml/*.eml'); bad=0
env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0')
for i in range(int(sys.argv[2])):
    d=bytearray(open(random.choice(fs),'rb').read())
    for _ in range(random.randint(1,15)): d[random.randrange(len(d))]=random.randrange(256)
    if random.random()<.2: d=d[:random.randrange(len(d))]
    open('/tmp/mt/fz.eml','wb').write(d)
    r=subprocess.run(['/tmp/mt/t_mime','/tmp/mt/fz.eml'],capture_output=True,env=env,timeout=20)
    e=r.stderr.decode(errors='ignore')
    if 'runtime error' in e or 'AddressSanitizer' in e: bad+=1; open(f'/tmp/mt/badm{bad}.eml','wb').write(d); print(e[:300])
print('bad',bad)
