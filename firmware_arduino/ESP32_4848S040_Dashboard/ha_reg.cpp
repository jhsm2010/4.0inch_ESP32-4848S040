#include "app_state.h"
#include <string.h>

// 动态实体注册表：页面设计里所有"只读数值/HA 开关"槽位的 entity_id 去重集合。
// HA WebSocket 订阅、REST 兜底、屏幕刷新都以它为准，不再依赖写死实体表。
void haRegRebuild() {
    static HaItem old[HA_MAX_ENTS];   // static：96 项约 14.7KB，放 BSS 避免栈溢出（loopTask 栈仅 8KB）
    int oldN = app.haCount;
    memcpy(old, app.ha, sizeof(old));
    memset(app.ha, 0, sizeof(app.ha));
    app.haCount = 0;
    for (int p = 0; p < app.ui.pageCount; p++) {
        const PageCfg &pg = app.ui.page[p];
        if (pg.kind != 1) continue;
        for (int j = 0; j < UI_MAX_SLOTS; j++) {
            const SlotCfg &s = pg.slot[j];
            if ((s.type != 1 && s.type != 2) || !s.entity[0]) continue;
            if (haRegFind(s.entity) >= 0) continue;
            if (app.haCount >= HA_MAX_ENTS) continue;
            HaItem &it = app.ha[app.haCount++];
            strncpy(it.entity, s.entity, sizeof(it.entity) - 1);
            for (int k = 0; k < oldN; k++)          // 保留已有实时值，避免重建后闪 "--"
                if (strcmp(old[k].entity, it.entity) == 0) {
                    strcpy(it.state, old[k].state);
                    strcpy(it.unit, old[k].unit);
                    it.ok = old[k].ok;
                    break;
                }
        }
    }
}

int haRegCount() { return app.haCount; }

int haRegFind(const char *entity) {
    if (!entity || !entity[0]) return -1;
    for (int i = 0; i < app.haCount; i++)
        if (strcmp(app.ha[i].entity, entity) == 0) return i;
    return -1;
}

const char *haRegEntity(int i) {
    return (i >= 0 && i < app.haCount) ? app.ha[i].entity : "";
}