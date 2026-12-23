/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <dlfcn.h>
#include <string.h>
#include <stdint.h>
typedef int (*pfn)();
int main(void) {
    void* h = dlopen("libvulkan.so.1", RTLD_NOW);
    if (!h) { printf("dlopen: %s\n", dlerror()); return 1; }
    int (*ci)(const void*, const void*, void**) = dlsym(h, "vkCreateInstance");
    int (*ed)(void*, uint32_t*, void**) = dlsym(h, "vkEnumeratePhysicalDevices");
    void (*gp)(void*, void*) = dlsym(h, "vkGetPhysicalDeviceProperties");
    uint32_t info[16]; memset(info, 0, sizeof info); info[0] = 1; /* VK_STRUCTURE_TYPE_APPLICATION_INFO=0, INSTANCE_CREATE_INFO=1 */
    uint32_t app[16]; memset(app, 0, sizeof app); app[0] = 0; app[6] = (1u << 22);
    info[0] = 1; info[3] = (uint32_t)(uintptr_t)app;
    void* inst = 0; int r = ci(info, 0, &inst); printf("vkCreateInstance=%d\n", r); if (r) return 1;
    uint32_t n = 0; r = ed(inst, &n, 0); printf("Geraete=%u (r=%d)\n", n, r);
    void* dev[4]; if (n > 4) n = 4; ed(inst, &n, dev);
    if (n) { char props[1024]; memset(props, 0, sizeof props); gp(dev[0], props); printf("Name: %s\n", props + 20); }
    return 0;
}
