/* 独立单元测试：按键自定义核心逻辑。
 * 编译：gcc -std=c11 -Iinclude tests/test_zvp_key_remap.c src/zvp_key_remap.c -o /tmp/tkr && /tmp/tkr
 * 不依赖 LVGL / 相机桥接，仅验证纯逻辑。 */
#include "zvp_key_remap.h"
#include "zvp_abi.h"
#include "zvp_core.h"
#include <stdio.h>
#include <string.h>

static int g_fail = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s (line %d)\n", msg, __LINE__); g_fail++; } } while (0)

int main(void)
{
    /* --- 键码 <-> 逻辑键 --- */
    zvp_remap_key_t k;
    CHECK(zvp_key_remap_key_from_keycode(ZVP_KEY_MENU, &k) && k == ZVP_RK_MENU, "MENU keycode");
    CHECK(zvp_key_remap_key_from_keycode(ZVP_KEY_FN, &k) && k == ZVP_RK_FN, "FN keycode");
    CHECK(zvp_key_remap_key_from_keycode(ZVP_KEY_LEGACY_MENU, &k) && k == ZVP_RK_MENU, "legacy MENU alias");
    CHECK(!zvp_key_remap_key_from_keycode(ZVP_KEY_POWER, &k), "power key not remappable");
    CHECK(!zvp_key_remap_key_from_keycode(0x15010020u, &k), "shutter S1 not remappable");
    CHECK(!zvp_key_remap_key_from_keycode(ZVP_KEY_DIAL_TOP, &k), "dial not remappable");

    /* --- 动作编码 --- */
    uint16_t iso = zvp_ract_stock(ZVP_RSF_ISO);
    CHECK(ZVP_RACT_KIND(iso) == ZVP_RKIND_STOCK_FUNC, "stock kind");
    CHECK(zvp_ract_stock_keycode(iso) == ZVP_KEY_ISO, "stock ISO keycode");
    CHECK(zvp_ract_is_active(iso), "stock active");
    CHECK(!zvp_ract_is_active(ZVP_RACT_DEFAULT), "default inactive");

    uint16_t menu = zvp_ract_plugin(ZVP_RPF_TOGGLE_MENU);
    CHECK(ZVP_RACT_KIND(menu) == ZVP_RKIND_PLUGIN, "plugin kind");
    CHECK((zvp_ract_plugin_mask(menu) & ZVP_ACT_TOGGLE_MENU) != 0u, "plugin mask toggle menu");
    CHECK(zvp_ract_stock_keycode(menu) == 0u, "plugin has no stock keycode");

    uint16_t dis = zvp_ract_disable();
    CHECK(ZVP_RACT_KIND(dis) == ZVP_RKIND_DISABLE, "disable kind");
    CHECK(zvp_ract_is_active(dis), "disable is active (must consume)");

    /* --- 状态机：短按 --- */
    {
        zvp_key_remap_cfg_t cfg; zvp_key_remap_state_t st; zvp_remap_result_t r;
        memset(&st, 0, sizeof(st));
        zvp_key_remap_reset(&cfg);
        cfg.keys[ZVP_RK_ISO].short_act = iso;   /* ISO 键短按 -> ISO 功能(重放 ISO 键码) */

        CHECK(zvp_key_remap_process(&st, &cfg, ZVP_RK_ISO, true, 1000, 500, false, &r), "short press down taken");
        CHECK(r.consumed && r.replay_keycode == 0u, "down consumed, no replay yet");
        CHECK(zvp_key_remap_process(&st, &cfg, ZVP_RK_ISO, false, 1100, 500, false, &r), "short release taken");
        CHECK(r.replay_keycode == ZVP_KEY_ISO, "short release replays ISO");
        CHECK(r.act_mask == 0u, "short release no plugin mask");
    }

    /* --- 状态机：长按触发插件动作 --- */
    {
        zvp_key_remap_cfg_t cfg; zvp_key_remap_state_t st; zvp_remap_result_t r;
        memset(&st, 0, sizeof(st));
        zvp_key_remap_reset(&cfg);
        cfg.keys[ZVP_RK_MENU].short_act = zvp_ract_disable();  /* 短按禁用(吞) */
        cfg.keys[ZVP_RK_MENU].long_act  = menu;                /* 长按开菜单 */

        zvp_key_remap_process(&st, &cfg, ZVP_RK_MENU, true, 0, 500, false, &r);
        zvp_key_remap_process(&st, &cfg, ZVP_RK_MENU, true, 300, 500, false, &r);
        CHECK(r.act_mask == 0u, "before threshold no action");
        CHECK(zvp_key_remap_process(&st, &cfg, ZVP_RK_MENU, true, 600, 500, false, &r), "at threshold taken");
        CHECK((r.act_mask & ZVP_ACT_TOGGLE_MENU) != 0u, "long fires toggle menu");
        CHECK(zvp_key_remap_process(&st, &cfg, ZVP_RK_MENU, false, 700, 500, false, &r), "release after long taken");
        CHECK(r.act_mask == 0u && r.replay_keycode == 0u, "release after long no double fire");
    }

    /* --- 状态机：只配 long，短按松手被吞掉(不透传) --- */
    {
        zvp_key_remap_cfg_t cfg; zvp_key_remap_state_t st; zvp_remap_result_t r;
        memset(&st, 0, sizeof(st));
        zvp_key_remap_reset(&cfg);
        cfg.keys[ZVP_RK_PLAY].long_act = menu;
        zvp_key_remap_process(&st, &cfg, ZVP_RK_PLAY, true, 0, 500, false, &r);
        CHECK(zvp_key_remap_process(&st, &cfg, ZVP_RK_PLAY, false, 200, 500, false, &r), "short release taken");
        CHECK(r.consumed && r.act_mask == 0u && r.replay_keycode == 0u, "short release swallowed");
    }

    /* --- 状态机：无配置 -> 不接管 --- */
    {
        zvp_key_remap_cfg_t cfg; zvp_key_remap_state_t st; zvp_remap_result_t r;
        memset(&st, 0, sizeof(st));
        zvp_key_remap_reset(&cfg);
        CHECK(!zvp_key_remap_has_custom_any(&cfg, ZVP_RK_WB), "no custom any");
        CHECK(!zvp_key_remap_process(&st, &cfg, ZVP_RK_WB, true, 0, 500, false, &r), "unconfigured press not taken");
    }

    /* --- 菜单内过滤：原厂功能键在菜单打开时不接管 --- */
    {
        zvp_key_remap_cfg_t cfg; zvp_key_remap_state_t st; zvp_remap_result_t r;
        memset(&st, 0, sizeof(st));
        zvp_key_remap_reset(&cfg);
        cfg.keys[ZVP_RK_ISO].short_act = iso;
        CHECK(!zvp_key_remap_process(&st, &cfg, ZVP_RK_ISO, true, 0, 500, true, &r), "stock func blocked in menu");
        cfg.keys[ZVP_RK_MENU].short_act = menu;
        CHECK(zvp_key_remap_action_allowed_in_menu(menu), "toggle menu allowed in menu");
    }

    /* --- 支持性过滤 --- */
    CHECK(zvp_ract_stock_supported(ZVP_RSF_ISO), "ISO supported");
    CHECK(!zvp_ract_stock_supported(ZVP_RSF_METERING), "metering unsupported (no keycode)");

    if (g_fail == 0) printf("ALL KEY_REMAP TESTS PASSED\n");
    else printf("%d TEST(S) FAILED\n", g_fail);
    return g_fail ? 1 : 0;
}
