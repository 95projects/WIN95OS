/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <string.h>
int main(){char b[100];printf("Name? ");fflush(stdout);if(!fgets(b,100,stdin)){printf("EOF\n");return 1;}b[strcspn(b,"\n")]=0;printf("Hallo %s!\n",b);
 while(fgets(b,100,stdin)&&strcmp(b,"q\n")){printf("echo: %s",b);} printf("bye\n");return 0;}
