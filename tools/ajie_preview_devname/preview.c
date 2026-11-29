// SPDX-FileCopyrightText: 2026 ajie
// SPDX-License-Identifier: Apache-2.0
//
// 设备名称预览：用真实的绘制代码渲染 开机画面、设置名字卡、关于页 在不同名称下的样子（AJIE_DEVNAME 环境变量）。
// 其余页面不用的外部符号靠链接器的 dynamic_lookup 放过，所以这里只调用上面三处。
// Device-name preview: renders the splash, the settings name card and the About page with the real drawing code under a
// chosen name (AJIE_DEVNAME). External symbols the other pages need are left to the linker's dynamic_lookup; only the
// three draws above are called.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../main/apps/app_ajie_settings.c"
#include "../../main/apps/app_ajie_about.c"
