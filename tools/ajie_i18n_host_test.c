#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "ajie_i18n.h"
int main(void) {
    assert(!strcmp(aj_tr("设置"), "设置"));            // 中文原样 / Chinese unchanged
    ajie_i18n_set_lang(AJ_LANG_EN);
    assert(!strcmp(aj_tr("设置"), "Settings"));
    assert(!strcmp(aj_tr("连续阅读 %d 天"), "Streak: %d days"));
    assert(!strcmp(aj_tr("这句没有翻译"), "这句没有翻译"));   // 回退 / fallback
    assert(!strcmp(aj_tr("Hello"), "Hello"));
    assert(!strcmp(aj_tr("书架"), "Shelf"));
    assert(!strcmp(aj_tr("第 %d / %d 步"), "Step %d of %d"));
    puts("i18n host test ok");
    return 0;
}
