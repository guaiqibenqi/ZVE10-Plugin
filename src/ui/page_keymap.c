#include "zvp_ui_internal.h"
#include "zvp_key_remap.h"

/* ============================================================================
 * 按键自定义页（独立一级页，排在原五页之后，不改动原有页面排布）
 *
 * 主页（正常布局 640x372）：
 *   可滚动列表：
 *     第 0 行 = 「插件菜单呼出键」当前值（点击进入呼出键选择页）
 *     其后每行 = 一个 ZV-E10 实体按键：键名 | 短按功能 | 长按功能
 *     MENU 键短按固定原厂菜单，短按一列不可进入修改
 * 二级页（子页布局 640x428）：
 *   子页头 + [短按设置] / [长按设置] 两张卡片（MENU 的短按卡片锁定）
 * 三级页（子页布局）：
 *   子页头 + 2 列可滚动动作网格；选中立即写入配置并返回二级页
 * 呼出键页（子页布局）：
 *   子页头 + 2 列可滚动列表「按键 × 短按/长按」，选中立即生效并返回主页
 * ========================================================================== */

typedef enum {
    KM_SUB_HOME = 0,
    KM_SUB_SEG,
    KM_SUB_ACTION,
    KM_SUB_MENUHK
} km_sub_t;

#define KM_ACTION_MAX 64
#define KM_HK_MAX     (ZVP_RK_COUNT * 2)
/* 主页行：0=插件菜单呼出键，1=Fn 联动总开关，2..5=四个组合键，其后=10 个实体键 */
#define KM_ROW_HOTKEY     0
#define KM_ROW_COMBO_SW   1
#define KM_ROW_COMBO_BASE 2
#define KM_ROW_KEY_BASE   (KM_ROW_COMBO_BASE + ZVP_COMBO_COUNT)
#define KM_HOME_ROWS      (KM_ROW_KEY_BASE + ZVP_RK_COUNT)

typedef struct {
    km_sub_t submode;
    zvp_remap_key_t cur_key;  /* 当前正在编辑的按键 */
    uint8_t seg_target;       /* 0=短按 1=长按 */
    bool editing_combo;       /* 动作选择页是否正在编辑组合键 */
    zvp_remap_combo_t cur_combo;

    /* 主页 */
    lv_obj_t *home_box;
    lv_obj_t *row_btns[KM_HOME_ROWS];
    lv_obj_t *row_lbl_a[KM_HOME_ROWS]; /* 键名 */
    lv_obj_t *row_lbl_b[KM_HOME_ROWS]; /* 短按值 / 呼出键值 */
    lv_obj_t *row_lbl_c[KM_HOME_ROWS]; /* 长按值 */
    int row_cnt;

    /* 二级：短按/长按选择 */
    lv_obj_t *seg_box;
    lv_obj_t *seg_head;
    lv_obj_t *lbl_seg_title;
    lv_obj_t *btn_seg_back;
    lv_obj_t *lbl_seg_hint;
    lv_obj_t *btn_seg_short;
    lv_obj_t *lbl_seg_short_val;
    lv_obj_t *btn_seg_long;
    lv_obj_t *lbl_seg_long_val;

    /* 三级：动作网格 */
    lv_obj_t *act_box;
    lv_obj_t *act_head;
    lv_obj_t *lbl_act_title;
    lv_obj_t *btn_act_back;
    lv_obj_t *lbl_act_hint;
    lv_obj_t *act_grid;
    lv_obj_t *act_btns[KM_ACTION_MAX];
    lv_obj_t *act_lbls[KM_ACTION_MAX];
    uint16_t act_values[KM_ACTION_MAX];
    int act_cnt;

    /* 呼出键选择页 */
    lv_obj_t *hk_box;
    lv_obj_t *hk_head;
    lv_obj_t *lbl_hk_title;
    lv_obj_t *btn_hk_back;
    lv_obj_t *lbl_hk_hint;
    lv_obj_t *hk_grid;
    lv_obj_t *hk_btns[KM_HK_MAX];
    lv_obj_t *hk_lbls[KM_HK_MAX];
    zvp_remap_key_t hk_keys[KM_HK_MAX];
    uint8_t hk_longs[KM_HK_MAX];
    int hk_cnt;
} km_ctx_t;

static km_ctx_t s_km;

static void enter_seg(zvp_ui_t *ui, zvp_remap_key_t key);
static void enter_action(zvp_ui_t *ui, uint8_t target);
static void enter_combo_action(zvp_ui_t *ui, zvp_remap_combo_t combo);
static void enter_menuhk(zvp_ui_t *ui);
static void exit_to_action_seg(zvp_ui_t *ui);
static void exit_to_home(zvp_ui_t *ui, int focus_row);

static bool row_is_key(int r, zvp_remap_key_t *out)
{
    if (r < KM_ROW_KEY_BASE || r >= KM_HOME_ROWS) return false;
    if (out) *out = (zvp_remap_key_t)(r - KM_ROW_KEY_BASE);
    return true;
}

static bool row_is_combo(int r, zvp_remap_combo_t *out)
{
    if (r < KM_ROW_COMBO_BASE || r >= KM_ROW_KEY_BASE) return false;
    if (out) *out = (zvp_remap_combo_t)(r - KM_ROW_COMBO_BASE);
    return true;
}

/* ---- 数据访问 ---- */
/* 槽位锁定原因：0=可编辑 1=MENU 短按固定原厂菜单 2=被设为插件菜单呼出键占用 3=Fn 联动占用长按 */
static uint8_t slot_lock_reason(zvp_remap_key_t key, uint8_t target)
{
    if (key == ZVP_RK_MENU && target == 0u) return 1u;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt && rt->input.remap_cfg.combo_enabled != 0u &&
        key == ZVP_RK_FN && target == 1u) {
        return 3u;
    }
    if (rt && zvp_key_remap_slot_is_menu_hotkey(&rt->input.remap_cfg, key, target != 0u)) return 2u;
    return 0u;
}

static bool slot_locked(zvp_remap_key_t key, uint8_t target)
{
    return slot_lock_reason(key, target) != 0u;
}

static uint16_t current_act(zvp_remap_key_t key, uint8_t target)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return ZVP_RACT_DEFAULT;
    return target == 0u ? rt->input.remap_cfg.keys[key].short_act
                        : rt->input.remap_cfg.keys[key].long_act;
}

/* Fn 长按未自定义时的插件默认（沿用输入层 fn_long_mode：出厂默认=调色盘） */
static const char *fn_long_default_label(void)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    zvp_fn_long_mode_t m = rt ? rt->input.fn_long_mode : ZVP_FN_LONG_PALETTE;
    if (m == ZVP_FN_LONG_PALETTE) {
        return zvp_plugin_func_label(ZVP_RPF_TOGGLE_PALETTE, ZVP_RACT_LANG);
    }
    if (m == ZVP_FN_LONG_LUT) {
        return zvp_plugin_func_label(ZVP_RPF_LUT_DRAWER, ZVP_RACT_LANG);
    }
    return zvp_ract_label(ZVP_RACT_DEFAULT, ZVP_RACT_LANG);
}

/* 槽位当前显示文本（锁定槽位显示固定/占用说明） */
static void format_slot_value(zvp_remap_key_t key, uint8_t target, char *buf, size_t cap)
{
    uint8_t r = slot_lock_reason(key, target);
    if (r == 2u) {
        snprintf(buf, cap, "%s",
                 ZVP_TR("插件菜单呼出键", "Menu Hotkey", "Phím menu", "メニュー呼出", "ปุ่มเปิดเมนู", "Tombol Menu"));
    } else if (r == 1u) {
        snprintf(buf, cap, "%s", zvp_stock_func_label(ZVP_RSF_MENU, ZVP_RACT_LANG));
    } else if (r == 3u) {
        snprintf(buf, cap, "%s",
                 ZVP_TR("Fn 联动", "Fn Combo", "Fn liên kết", "Fn 連動", "Fn เชื่อมโยง", "Fn Kombinasi"));
    } else {
        uint16_t act = current_act(key, target);
        if (act == ZVP_RACT_DEFAULT && key == ZVP_RK_FN && target == 1u) {
            /* Fn 长按的未配置态即插件默认功能（出厂=调色盘） */
            snprintf(buf, cap, "%s", fn_long_default_label());
        } else {
            snprintf(buf, cap, "%s", zvp_ract_label(act, ZVP_RACT_LANG));
        }
    }
}

static void set_act(zvp_remap_key_t key, uint8_t target, uint16_t act)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (slot_locked(key, target)) return; /* 固定/占用槽位不可修改 */
    if (target == 0u) rt->input.remap_cfg.keys[key].short_act = act;
    else              rt->input.remap_cfg.keys[key].long_act  = act;
    memset(&rt->input.remap_state, 0, sizeof(rt->input.remap_state));
    zvp_runtime_save_prefs();
    zvp_logf("[keymap] key=%d target=%u act=0x%04x", (int)key, (unsigned)target, (unsigned)act);
}

static uint16_t current_combo_act(zvp_remap_combo_t combo)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return ZVP_RACT_DEFAULT;
    return zvp_key_remap_combo_act(&rt->input.remap_cfg, combo);
}

static void set_combo_act(zvp_remap_combo_t combo, uint16_t act)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_key_remap_set_combo_act(&rt->input.remap_cfg, combo, act);
    zvp_runtime_save_prefs();
    zvp_logf("[keymap] combo=%d act=0x%04x", (int)combo, (unsigned)act);
}

static void set_combos_enabled(bool enabled)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_key_remap_set_combos_enabled(&rt->input.remap_cfg, enabled);
    memset(&rt->input.remap_state, 0, sizeof(rt->input.remap_state));
    rt->input.combo_fn_held = false;
    rt->input.combo_fn_used = false;
    rt->input.combo_fn_press_ms = 0u;
    memset(rt->input.combo_key_fired, 0, sizeof(rt->input.combo_key_fired));
    memset(rt->input.combo_key_main_down, 0, sizeof(rt->input.combo_key_main_down));
    memset(rt->input.combo_key_aux_down, 0, sizeof(rt->input.combo_key_aux_down));
    zvp_runtime_save_prefs();
    zvp_logf("[keymap] combos_enabled=%u", enabled ? 1u : 0u);
}

/* 当前插件菜单呼出键（始终有效，默认 C1 短按） */
static void current_menu_hotkey(zvp_remap_key_t *key, bool *is_long)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) {
        *key = ZVP_RK_C1;
        *is_long = false;
        return;
    }
    if (rt->input.remap_cfg.menu_hotkey_key < (uint8_t)ZVP_RK_COUNT) {
        *key = (zvp_remap_key_t)rt->input.remap_cfg.menu_hotkey_key;
        *is_long = rt->input.remap_cfg.menu_hotkey_long != 0u;
    } else {
        *key = ZVP_RK_C1;
        *is_long = false;
    }
}

static void set_menu_hotkey(zvp_remap_key_t key, bool is_long)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_key_remap_set_menu_hotkey(&rt->input.remap_cfg, key, is_long);
    memset(&rt->input.remap_state, 0, sizeof(rt->input.remap_state));
    zvp_runtime_save_prefs();
    zvp_logf("[keymap] menu_hotkey key=%d long=%u", (int)key, is_long ? 1u : 0u);
}

/* 动作列表：原厂默认 / 禁用 / 支持的原厂功能 / 插件功能（跳过需要独立手势的模式拨盘） */
static void build_action_list(void)
{
    s_km.act_cnt = 0;
    s_km.act_values[s_km.act_cnt++] = ZVP_RACT_DEFAULT;
    s_km.act_values[s_km.act_cnt++] = zvp_ract_disable();
    for (int i = 0; i < (int)ZVP_RSF_COUNT && s_km.act_cnt < KM_ACTION_MAX; ++i) {
        if (zvp_ract_stock_supported((zvp_remap_stock_func_t)i)) {
            s_km.act_values[s_km.act_cnt++] = zvp_ract_stock((zvp_remap_stock_func_t)i);
        }
    }
    for (int i = 0; i < (int)ZVP_RPF_COUNT && s_km.act_cnt < KM_ACTION_MAX; ++i) {
        if (i == (int)ZVP_RPF_MODE_DIAL) continue;
        s_km.act_values[s_km.act_cnt++] = zvp_ract_plugin((zvp_remap_plugin_func_t)i);
    }
}

/* ---- 刷新 ---- */
static void hk_option_text(zvp_remap_key_t key, bool is_long, char *buf, size_t cap)
{
    snprintf(buf, cap, "%s · %s",
             zvp_remap_key_label(key, ZVP_RACT_LANG),
             is_long ? ZVP_TR("长按", "Long", "Dài", "長押", "กดค้าง", "Tahan")
                     : ZVP_TR("短按", "Short", "Ngắn", "短押", "กดสั้น", "Singkat"));
}

static void refresh_home(void)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    for (int r = 0; r < s_km.row_cnt; ++r) {
        if (r == KM_ROW_HOTKEY) {
            /* 第 0 行：插件菜单呼出键 */
            zvp_remap_key_t hk;
            bool hk_long;
            char buf[96];
            current_menu_hotkey(&hk, &hk_long);
            snprintf(buf, sizeof(buf), "%s · %s",
                     zvp_remap_key_label(hk, ZVP_RACT_LANG),
                     hk_long ? ZVP_TR("长按", "Long", "Dài", "長押", "กดค้าง", "Tahan")
                             : ZVP_TR("短按", "Short", "Ngắn", "短押", "กดสั้น", "Singkat"));
            zvp_ui_set_label_if_changed(s_km.row_lbl_b[r], buf);
            continue;
        }
        if (r == KM_ROW_COMBO_SW) {
            bool en = rt->input.remap_cfg.combo_enabled != 0u;
            const char *txt = en ? ZVP_TR("已开启", "ON", "Bật", "有効", "เปิด", "ON")
                                 : ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด", "OFF");
            zvp_ui_set_label_if_changed(s_km.row_lbl_b[r], txt);
            zvp_ui_set_text_color_if_changed(s_km.row_lbl_b[r],
                                             en ? ZVP_COLOR_EDIT_GREEN : ZVP_COLOR_TEXT_SUB);
            continue;
        }
        zvp_remap_combo_t combo;
        if (row_is_combo(r, &combo)) {
            char buf[128];
            if (rt->input.remap_cfg.combo_enabled == 0u) {
                snprintf(buf, sizeof(buf), "%s",
                         ZVP_TR("未开启", "Off", "Đang tắt", "無効", "ปิดอยู่", "Mati"));
            } else {
                uint16_t act = current_combo_act(combo);
                if (act == ZVP_RACT_DEFAULT) {
                    snprintf(buf, sizeof(buf), "%s: %s",
                             ZVP_TR("动作", "Action", "Hành động", "動作", "การทำงาน", "Aksi"),
                             zvp_ract_label(ZVP_RACT_DEFAULT, ZVP_RACT_LANG));
                } else {
                    snprintf(buf, sizeof(buf), "%s: %s",
                             ZVP_TR("动作", "Action", "Hành động", "動作", "การทำงาน", "Aksi"),
                             zvp_ract_label(act, ZVP_RACT_LANG));
                }
            }
            zvp_ui_set_label_if_changed(s_km.row_lbl_b[r], buf);
            zvp_ui_set_text_color_if_changed(s_km.row_lbl_b[r],
                                             (rt->input.remap_cfg.combo_enabled != 0u)
                                                 ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_TEXT_SUB);
            continue;
        }
        zvp_remap_key_t key;
        if (!row_is_key(r, &key)) continue;
        char buf[96], v[64];
        format_slot_value(key, 0u, v, sizeof(v));
        snprintf(buf, sizeof(buf), "%s: %s",
                 ZVP_TR("短按", "Short", "Ngắn", "短押", "กดสั้น", "Singkat"), v);
        zvp_ui_set_label_if_changed(s_km.row_lbl_b[r], buf);
        format_slot_value(key, 1u, v, sizeof(v));
        snprintf(buf, sizeof(buf), "%s: %s",
                 ZVP_TR("长按", "Long", "Dài", "長押", "กดค้าง", "Tahan"), v);
        zvp_ui_set_label_if_changed(s_km.row_lbl_c[r], buf);
    }
}

static void refresh_seg(void)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (s_km.lbl_seg_title) {
        zvp_ui_set_label_if_changed(s_km.lbl_seg_title,
                                    zvp_remap_key_label(s_km.cur_key, ZVP_RACT_LANG));
    }
    if (s_km.lbl_seg_short_val) {
        char v[64];
        format_slot_value(s_km.cur_key, 0u, v, sizeof(v));
        zvp_ui_set_label_if_changed(s_km.lbl_seg_short_val, v);
    }
    if (s_km.lbl_seg_long_val) {
        char v[64];
        format_slot_value(s_km.cur_key, 1u, v, sizeof(v));
        zvp_ui_set_label_if_changed(s_km.lbl_seg_long_val, v);
    }
}

static uint16_t current_editing_act(void)
{
    if (s_km.editing_combo) return current_combo_act(s_km.cur_combo);
    return current_act(s_km.cur_key, s_km.seg_target);
}

static void refresh_action(void)
{
    uint16_t cur = current_editing_act();
    for (int i = 0; i < s_km.act_cnt; ++i) {
        bool sel = (s_km.act_values[i] == cur);
        zvp_ui_set_m1_card_active(s_km.act_btns[i], sel);
        zvp_ui_set_text_color_if_changed(s_km.act_lbls[i],
                                         sel ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_WHITE);
    }
}

static void refresh_menuhk(void)
{
    zvp_remap_key_t hk;
    bool hk_long;
    current_menu_hotkey(&hk, &hk_long);
    for (int i = 0; i < s_km.hk_cnt; ++i) {
        bool on = (s_km.hk_keys[i] == hk && (s_km.hk_longs[i] != 0u) == hk_long);
        zvp_ui_set_m1_card_active(s_km.hk_btns[i], on);
        zvp_ui_set_text_color_if_changed(s_km.hk_lbls[i],
                                         on ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_WHITE);
    }
}

/* ---- 事件回调 ---- */
static void on_row_clicked(lv_event_t *e)
{
    int idx = (int)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || idx < 0 || idx >= s_km.row_cnt) return;
    if (idx == KM_ROW_HOTKEY) {
        enter_menuhk(&rt->ui);
        return;
    }
    if (idx == KM_ROW_COMBO_SW) {
        set_combos_enabled(rt->input.remap_cfg.combo_enabled == 0u);
        refresh_home();
        zvp_ui_refresh(&rt->ui);
        return;
    }
    zvp_remap_combo_t combo;
    if (row_is_combo(idx, &combo)) {
        if (rt->input.remap_cfg.combo_enabled == 0u) return; /* 联动开关关闭时不可配置 */
        enter_combo_action(&rt->ui, combo);
        return;
    }
    zvp_remap_key_t key;
    if (row_is_key(idx, &key)) enter_seg(&rt->ui, key);
}

static void on_seg_click(lv_event_t *e)
{
    intptr_t which = (intptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (which < 0) {
        exit_to_home(&rt->ui, KM_ROW_KEY_BASE + (int)s_km.cur_key);
    } else {
        if (slot_locked(s_km.cur_key, (uint8_t)which)) return; /* 固定或被呼出键占用 */
        enter_action(&rt->ui, (uint8_t)which);
    }
}

static void on_seg_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) exit_to_home(&rt->ui, KM_ROW_KEY_BASE + (int)s_km.cur_key);
}

static void on_act_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (s_km.editing_combo) exit_to_home(&rt->ui, KM_ROW_COMBO_BASE + (int)s_km.cur_combo);
    else                    exit_to_action_seg(&rt->ui);
}

static void on_act_click(lv_event_t *e)
{
    int idx = (int)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || idx < 0 || idx >= s_km.act_cnt) return;
    if (s_km.editing_combo) {
        set_combo_act(s_km.cur_combo, s_km.act_values[idx]);
        exit_to_home(&rt->ui, KM_ROW_COMBO_BASE + (int)s_km.cur_combo);
    } else {
        set_act(s_km.cur_key, s_km.seg_target, s_km.act_values[idx]);
        exit_to_action_seg(&rt->ui);
    }
}

static void on_hk_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) exit_to_home(&rt->ui, KM_ROW_HOTKEY);
}

static void on_hk_click(lv_event_t *e)
{
    int idx = (int)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || idx < 0 || idx >= s_km.hk_cnt) return;
    if (rt->input.remap_cfg.combo_enabled != 0u &&
        s_km.hk_keys[idx] == ZVP_RK_FN && s_km.hk_longs[idx] != 0u) {
        return; /* 组合键开启时 Fn 长按不可作呼出键 */
    }
    set_menu_hotkey(s_km.hk_keys[idx], s_km.hk_longs[idx] != 0u);
    exit_to_home(&rt->ui, KM_ROW_HOTKEY);
}

/* ---- 子页切换 ---- */
static void show_subpage(zvp_ui_t *ui, lv_obj_t **show_box)
{
    lv_obj_t *boxes[] = { s_km.home_box, s_km.seg_box, s_km.act_box, s_km.hk_box };
    for (int i = 0; i < 4; ++i) {
        if (!boxes[i]) continue;
        if (boxes[i] == *show_box) lv_obj_clear_flag(boxes[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(boxes[i], LV_OBJ_FLAG_HIDDEN);
    }
    zvp_ui_shell_set_submode(ui, *show_box != s_km.home_box);
}

static void enter_seg(zvp_ui_t *ui, zvp_remap_key_t key)
{
    s_km.submode = KM_SUB_SEG;
    s_km.cur_key = key;
    uint8_t initial = slot_locked(key, 0u) ? 1u : 0u;
    if (slot_locked(key, initial)) initial = (initial == 0u) ? 1u : 0u;
    s_km.seg_target = initial;
    show_subpage(ui, &s_km.seg_box);
    refresh_seg();
    zvp_ui_refresh(ui);
    lv_obj_t *focus = (initial == 0u) ? s_km.btn_seg_short : s_km.btn_seg_long;
    if (focus) zvp_ui_set_focus_obj(ui, focus);
}

static void enter_action(zvp_ui_t *ui, uint8_t target)
{
    if (slot_locked(s_km.cur_key, target)) return;
    s_km.editing_combo = false;
    s_km.submode = KM_SUB_ACTION;
    s_km.seg_target = target;
    show_subpage(ui, &s_km.act_box);

    if (s_km.lbl_act_title) {
        char buf[96];
        snprintf(buf, sizeof(buf), "%s / %s",
                 zvp_remap_key_label(s_km.cur_key, ZVP_RACT_LANG),
                 target == 0u ? ZVP_TR("短按", "Short", "Ngắn", "短押", "กดสั้น", "Singkat")
                              : ZVP_TR("长按", "Long", "Dài", "長押", "กดค้าง", "Tahan"));
        zvp_ui_set_label_if_changed(s_km.lbl_act_title, buf);
    }
    /* 第 0 项固定是「原厂默认/未配置」：Fn 长按场景提示其插件默认（调色盘） */
    if (s_km.act_cnt > 0 && s_km.act_lbls[0]) {
        char dbuf[128];
        if (!s_km.editing_combo && s_km.cur_key == ZVP_RK_FN && target == 1u) {
            snprintf(dbuf, sizeof(dbuf), "%s: %s",
                     ZVP_TR("插件默认", "Plugin default", "Mặc định plugin", "プラグイン既定", "ค่าเริ่มต้นปลั๊กอิน", "Bawaan plugin"),
                     fn_long_default_label());
        } else {
            snprintf(dbuf, sizeof(dbuf), "%s", zvp_ract_label(ZVP_RACT_DEFAULT, ZVP_RACT_LANG));
        }
        zvp_ui_set_label_if_changed(s_km.act_lbls[0], dbuf);
    }
    refresh_action();

    /* 焦点落在当前已选动作上，没有匹配则落第一个 */
    uint16_t cur = current_act(s_km.cur_key, target);
    lv_obj_t *focus = NULL;
    for (int i = 0; i < s_km.act_cnt; ++i) {
        if (s_km.act_values[i] == cur) { focus = s_km.act_btns[i]; break; }
    }
    if (!focus && s_km.act_cnt > 0) focus = s_km.act_btns[0];
    if (focus) zvp_ui_set_focus_obj(ui, focus);
}

static void enter_combo_action(zvp_ui_t *ui, zvp_remap_combo_t combo)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || rt->input.remap_cfg.combo_enabled == 0u) return;
    s_km.editing_combo = true;
    s_km.cur_combo = combo;
    s_km.submode = KM_SUB_ACTION;
    show_subpage(ui, &s_km.act_box);

    if (s_km.lbl_act_title) {
        zvp_ui_set_label_if_changed(s_km.lbl_act_title,
                                    zvp_remap_combo_label(combo, ZVP_RACT_LANG));
    }
    if (s_km.act_cnt > 0 && s_km.act_lbls[0]) {
        zvp_ui_set_label_if_changed(s_km.act_lbls[0],
                                    zvp_ract_label(ZVP_RACT_DEFAULT, ZVP_RACT_LANG));
    }
    refresh_action();

    uint16_t cur = current_combo_act(combo);
    lv_obj_t *focus = NULL;
    for (int i = 0; i < s_km.act_cnt; ++i) {
        if (s_km.act_values[i] == cur) { focus = s_km.act_btns[i]; break; }
    }
    if (!focus && s_km.act_cnt > 0) focus = s_km.act_btns[0];
    if (focus) zvp_ui_set_focus_obj(ui, focus);
}

static void enter_menuhk(zvp_ui_t *ui)
{
    s_km.submode = KM_SUB_MENUHK;
    show_subpage(ui, &s_km.hk_box);
    refresh_menuhk();
    zvp_ui_refresh(ui);
    zvp_remap_key_t hk;
    bool hk_long;
    current_menu_hotkey(&hk, &hk_long);
    for (int i = 0; i < s_km.hk_cnt; ++i) {
        if (s_km.hk_keys[i] == hk && (s_km.hk_longs[i] != 0u) == hk_long) {
            zvp_ui_set_focus_obj(ui, s_km.hk_btns[i]);
            break;
        }
    }
}

static void exit_to_action_seg(zvp_ui_t *ui)
{
    s_km.submode = KM_SUB_SEG;
    show_subpage(ui, &s_km.seg_box);
    refresh_seg();
    lv_obj_t *focus = (s_km.seg_target == 1u) ? s_km.btn_seg_long : s_km.btn_seg_short;
    if (focus) zvp_ui_set_focus_obj(ui, focus);
}

static void exit_to_home(zvp_ui_t *ui, int focus_row)
{
    s_km.submode = KM_SUB_HOME;
    s_km.editing_combo = false;
    show_subpage(ui, &s_km.home_box);
    refresh_home();
    int row = focus_row;
    lv_obj_t *focus = (row >= 0 && row < s_km.row_cnt && s_km.row_btns[row])
                          ? s_km.row_btns[row]
                          : (s_km.row_cnt > 0 ? s_km.row_btns[0] : NULL);
    if (focus) zvp_ui_set_focus_obj(ui, focus);
}

/* ---- 构建 ---- */
static lv_obj_t *make_subpage_box(lv_obj_t *page)
{
    lv_obj_t *box = lv_obj_create(page);
    lv_obj_set_pos(box, 0, 0);
    lv_obj_set_size(box, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(box, 0, 0);
    lv_obj_set_style_border_width(box, 0, 0);
    lv_obj_set_style_pad_all(box, 0, 0);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(box, LV_OBJ_FLAG_HIDDEN);
    return box;
}

static lv_obj_t *make_scroll_grid(lv_obj_t *parent, int y, int h)
{
    lv_obj_t *grid = lv_obj_create(parent);
    lv_obj_set_pos(grid, 16, y);
    lv_obj_set_size(grid, 608, h);
    lv_obj_set_style_bg_opa(grid, 0, 0);
    lv_obj_set_style_border_width(grid, 0, 0);
    lv_obj_set_style_pad_all(grid, 0, 0);
    lv_obj_set_style_pad_row(grid, 8, 0);
    lv_obj_set_style_pad_column(grid, 10, 0);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    zvp_ui_style_scrollbar_3px(grid);
    lv_obj_add_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
    return grid;
}

static void keymap_build(zvp_ui_t *ui, lv_obj_t *page)
{
    (void)ui;
    memset(&s_km, 0, sizeof(s_km));
    s_km.submode = KM_SUB_HOME;

    /* ---------- 主页：可滚动列表（640x372） ---------- */
    s_km.home_box = lv_obj_create(page);
    lv_obj_set_pos(s_km.home_box, 0, 0);
    lv_obj_set_size(s_km.home_box, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_km.home_box, 0, 0);
    lv_obj_set_style_border_width(s_km.home_box, 0, 0);
    lv_obj_set_style_pad_all(s_km.home_box, 0, 0);
    zvp_ui_style_scrollbar_3px(s_km.home_box);
    lv_obj_add_flag(s_km.home_box, LV_OBJ_FLAG_SCROLLABLE);

    for (int r = 0; r < KM_HOME_ROWS; ++r) {
        bool is_key_row = (r >= KM_ROW_KEY_BASE);
        bool is_combo_row = (r >= KM_ROW_COMBO_BASE && r < KM_ROW_KEY_BASE);
        bool wide_row = (!is_key_row);
        const char *row_name;
        if (r == KM_ROW_HOTKEY) {
            row_name = ZVP_TR("插件菜单呼出键", "Menu Hotkey", "Phím menu", "メニュー呼出", "ปุ่มเปิดเมนู", "Tombol Menu");
        } else if (r == KM_ROW_COMBO_SW) {
            row_name = ZVP_TR("Fn 联动", "Fn Combos", "Fn liên kết", "Fn 連動", "Fn เชื่อมโยง", "Fn Kombinasi");
        } else if (is_combo_row) {
            row_name = zvp_remap_combo_label((zvp_remap_combo_t)(r - KM_ROW_COMBO_BASE), ZVP_RACT_LANG);
        } else {
            row_name = zvp_remap_key_label((zvp_remap_key_t)(r - KM_ROW_KEY_BASE), ZVP_RACT_LANG);
        }

        lv_obj_t *row = lv_button_create(s_km.home_box);
        lv_obj_set_pos(row, 16, 4 + r * 50);
        lv_obj_set_size(row, 608, 46);
        zvp_ui_style_m1_row(row);
        lv_obj_add_event_cb(row, on_row_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)r);

        lv_obj_t *la = zvp_ui_make_label(row, row_name, &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_set_pos(la, 12, 11);
        lv_obj_set_width(la, 138);
        lv_label_set_long_mode(la, LV_LABEL_LONG_CLIP);

        lv_obj_t *lb = zvp_ui_make_label(row, "", &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
        lv_obj_set_pos(lb, 152, 11);
        lv_obj_set_width(lb, wide_row ? 440 : 216);
        lv_label_set_long_mode(lb, LV_LABEL_LONG_CLIP);

        lv_obj_t *lc = zvp_ui_make_label(row, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        if (is_key_row) {
            lv_obj_set_pos(lc, 376, 11);
            lv_obj_set_width(lc, 220);
            lv_label_set_long_mode(lc, LV_LABEL_LONG_CLIP);
        }

        s_km.row_btns[r] = row;
        s_km.row_lbl_a[r] = la;
        s_km.row_lbl_b[r] = lb;
        s_km.row_lbl_c[r] = lc;
        s_km.row_cnt++;
    }

    /* ---------- 二级页：短按 / 长按选择（640x428 子页布局） ---------- */
    s_km.seg_box = make_subpage_box(page);

    s_km.seg_head = zvp_ui_make_m1_subhead(s_km.seg_box, "", on_seg_back_clicked, NULL,
                                           &s_km.btn_seg_back, &s_km.lbl_seg_hint);
    s_km.lbl_seg_title = lv_obj_get_child(s_km.seg_head, 2);
    if (s_km.lbl_seg_title) {
        lv_obj_set_width(s_km.lbl_seg_title, 230);
        lv_label_set_long_mode(s_km.lbl_seg_title, LV_LABEL_LONG_CLIP);
    }

    s_km.btn_seg_short = lv_button_create(s_km.seg_box);
    lv_obj_set_pos(s_km.btn_seg_short, 24, 76);
    lv_obj_set_size(s_km.btn_seg_short, 592, 104);
    zvp_ui_style_m1_card(s_km.btn_seg_short, false);
    lv_obj_add_event_cb(s_km.btn_seg_short, on_seg_click, LV_EVENT_CLICKED, (void *)0);
    {
        lv_obj_t *t = zvp_ui_make_label(s_km.btn_seg_short,
                                        ZVP_TR("短按设置", "Short press", "Cài ngắn", "短押設定", "ตั้งกดสั้น", "Atur Singkat"),
                                        &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_set_pos(t, 20, 14);
        s_km.lbl_seg_short_val = zvp_ui_make_label(s_km.btn_seg_short, "", &zvp_font_zh18,
                                                   ZVP_COLOR_FOCUS_AMBER);
        lv_obj_set_pos(s_km.lbl_seg_short_val, 20, 58);
        lv_obj_set_width(s_km.lbl_seg_short_val, 552);
        lv_label_set_long_mode(s_km.lbl_seg_short_val, LV_LABEL_LONG_CLIP);
    }

    s_km.btn_seg_long = lv_button_create(s_km.seg_box);
    lv_obj_set_pos(s_km.btn_seg_long, 24, 196);
    lv_obj_set_size(s_km.btn_seg_long, 592, 104);
    zvp_ui_style_m1_card(s_km.btn_seg_long, false);
    lv_obj_add_event_cb(s_km.btn_seg_long, on_seg_click, LV_EVENT_CLICKED, (void *)1);
    {
        lv_obj_t *t = zvp_ui_make_label(s_km.btn_seg_long,
                                        ZVP_TR("长按设置", "Long press", "Cài dài", "長押設定", "ตั้งกดค้าง", "Atur Tahan"),
                                        &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_set_pos(t, 20, 14);
        s_km.lbl_seg_long_val = zvp_ui_make_label(s_km.btn_seg_long, "", &zvp_font_zh18,
                                                  ZVP_COLOR_FOCUS_AMBER);
        lv_obj_set_pos(s_km.lbl_seg_long_val, 20, 58);
        lv_obj_set_width(s_km.lbl_seg_long_val, 552);
        lv_label_set_long_mode(s_km.lbl_seg_long_val, LV_LABEL_LONG_CLIP);
    }

    /* ---------- 三级页：动作网格（640x428 子页布局） ---------- */
    s_km.act_box = make_subpage_box(page);

    s_km.act_head = zvp_ui_make_m1_subhead(s_km.act_box, "", on_act_back_clicked, NULL,
                                           &s_km.btn_act_back, &s_km.lbl_act_hint);
    s_km.lbl_act_title = lv_obj_get_child(s_km.act_head, 2);

    s_km.act_grid = make_scroll_grid(s_km.act_box, 66, 352);

    build_action_list();
    for (int i = 0; i < s_km.act_cnt; ++i) {
        lv_obj_t *b = lv_button_create(s_km.act_grid);
        lv_obj_set_size(b, 294, 46);
        zvp_ui_style_m1_row(b);
        lv_obj_add_event_cb(b, on_act_click, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        lv_obj_t *l = zvp_ui_make_label(b, zvp_ract_label(s_km.act_values[i], ZVP_RACT_LANG),
                                        &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 14, 0);
        lv_obj_set_width(l, 262);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        s_km.act_btns[i] = b;
        s_km.act_lbls[i] = l;
    }

    /* ---------- 呼出键选择页：实体键 × 短按/长按（640x428 子页布局） ---------- */
    s_km.hk_box = make_subpage_box(page);

    s_km.hk_head = zvp_ui_make_m1_subhead(s_km.hk_box,
                                          ZVP_TR("插件菜单呼出键", "Menu Hotkey", "Phím menu", "メニュー呼出", "ปุ่มเปิดเมนู", "Tombol Menu"),
                                          on_hk_back_clicked, NULL,
                                          &s_km.btn_hk_back, &s_km.lbl_hk_hint);
    s_km.lbl_hk_title = lv_obj_get_child(s_km.hk_head, 2);

    s_km.hk_grid = make_scroll_grid(s_km.hk_box, 66, 352);
    s_km.hk_cnt = 0;
    for (int k = 0; k < (int)ZVP_RK_COUNT; ++k) {
        for (int lg = 0; lg < 2; ++lg) {
            /* MENU 短按固定原厂菜单，不可作呼出键 */
            if ((zvp_remap_key_t)k == ZVP_RK_MENU && lg == 0) continue;
            int i = s_km.hk_cnt;
            if (i >= KM_HK_MAX) break;
            char buf[96];
            hk_option_text((zvp_remap_key_t)k, lg != 0, buf, sizeof(buf));
            lv_obj_t *b = lv_button_create(s_km.hk_grid);
            lv_obj_set_size(b, 294, 46);
            zvp_ui_style_m1_row(b);
            lv_obj_add_event_cb(b, on_hk_click, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
            lv_obj_t *l = zvp_ui_make_label(b, buf, &zvp_font_zh18, ZVP_COLOR_WHITE);
            lv_obj_align(l, LV_ALIGN_LEFT_MID, 14, 0);
            lv_obj_set_width(l, 262);
            lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
            s_km.hk_btns[i] = b;
            s_km.hk_lbls[i] = l;
            s_km.hk_keys[i] = (zvp_remap_key_t)k;
            s_km.hk_longs[i] = (uint8_t)(lg != 0 ? 1u : 0u);
            s_km.hk_cnt++;
        }
    }
}

static void keymap_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    (void)rt;
    if (s_km.submode == KM_SUB_HOME) refresh_home();
    else if (s_km.submode == KM_SUB_SEG) refresh_seg();
    else if (s_km.submode == KM_SUB_MENUHK) refresh_menuhk();
    else refresh_action();
}

static lv_obj_t *keymap_initial_focus(void)
{
    return s_km.row_cnt > 0 ? s_km.row_btns[0] : NULL;
}

static bool keymap_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    if (s_km.submode != KM_SUB_HOME) return false; /* 子页由 handle_modal_key 处理 */
    lv_obj_t *cur = ui->focused_obj;
    for (int i = 0; i < s_km.row_cnt; ++i) {
        if (cur != s_km.row_btns[i]) continue;
        if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
            if (i == 0) zvp_ui_shell_focus_active_tab(ui);
            else zvp_ui_set_focus_obj(ui, s_km.row_btns[i - 1]);
        } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
            if (i + 1 < s_km.row_cnt) zvp_ui_set_focus_obj(ui, s_km.row_btns[i + 1]);
        } else if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_RIGHT)) {
            if (i == KM_ROW_HOTKEY) {
                enter_menuhk(ui);
            } else if (i == KM_ROW_COMBO_SW) {
                set_combos_enabled(rt->input.remap_cfg.combo_enabled == 0u);
                refresh_home();
                zvp_ui_refresh(ui);
            } else {
                zvp_remap_combo_t combo;
                if (row_is_combo(i, &combo)) {
                    if (rt->input.remap_cfg.combo_enabled != 0u) enter_combo_action(ui, combo);
                } else {
                    zvp_remap_key_t key;
                    if (row_is_key(i, &key)) enter_seg(ui, key);
                }
            }
        }
        return true;
    }
    return false;
}

static bool keymap_handle_modal_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    (void)rt;
    lv_obj_t *cur = ui->focused_obj;

    if (s_km.submode == KM_SUB_SEG) {
        if (cur == s_km.btn_seg_back) {
            if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_LEFT)) {
                exit_to_home(ui, KM_ROW_KEY_BASE + (int)s_km.cur_key);
            } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
                zvp_ui_set_focus_obj(ui, slot_locked(s_km.cur_key, 0u) ? s_km.btn_seg_long
                                                                      : s_km.btn_seg_short);
            }
            return true;
        }
        if (cur == s_km.btn_seg_short) {
            if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_RIGHT)) {
                if (!slot_locked(s_km.cur_key, 0u)) enter_action(ui, 0u);
            } else if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
                zvp_ui_set_focus_obj(ui, s_km.btn_seg_back);
            } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
                zvp_ui_set_focus_obj(ui, s_km.btn_seg_long);
            }
            return true;
        }
        if (cur == s_km.btn_seg_long) {
            if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_RIGHT)) {
                if (!slot_locked(s_km.cur_key, 1u)) enter_action(ui, 1u);
            } else if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
                zvp_ui_set_focus_obj(ui, slot_locked(s_km.cur_key, 0u)
                                             ? s_km.btn_seg_back : s_km.btn_seg_short);
            } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
                zvp_ui_set_focus_obj(ui, s_km.btn_seg_back);
            }
            return true;
        }
        return true;
    }

    if (s_km.submode == KM_SUB_ACTION) {
        if (cur == s_km.btn_act_back) {
            if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_LEFT)) {
                if (s_km.editing_combo) exit_to_home(ui, KM_ROW_COMBO_BASE + (int)s_km.cur_combo);
                else                    exit_to_action_seg(ui);
            } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
                if (s_km.act_cnt > 0) zvp_ui_set_focus_obj(ui, s_km.act_btns[0]);
            } else if (act_mask & ZVP_ACT_NAV_RIGHT) {
                if (s_km.act_cnt > 0) zvp_ui_set_focus_obj(ui, s_km.act_btns[0]);
            }
            return true;
        }
        int cur_idx = -1;
        for (int i = 0; i < s_km.act_cnt; ++i) {
            if (cur == s_km.act_btns[i]) { cur_idx = i; break; }
        }
        if (cur_idx < 0) return true;
        if (act_mask & ZVP_ACT_NAV_ENTER) {
            if (s_km.editing_combo) {
                set_combo_act(s_km.cur_combo, s_km.act_values[cur_idx]);
                exit_to_home(ui, KM_ROW_COMBO_BASE + (int)s_km.cur_combo);
            } else {
                set_act(s_km.cur_key, s_km.seg_target, s_km.act_values[cur_idx]);
                exit_to_action_seg(ui);
            }
        } else if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
            if (cur_idx >= 2) zvp_ui_set_focus_obj(ui, s_km.act_btns[cur_idx - 2]);
            else zvp_ui_set_focus_obj(ui, s_km.btn_act_back);
        } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
            if (cur_idx + 2 < s_km.act_cnt) zvp_ui_set_focus_obj(ui, s_km.act_btns[cur_idx + 2]);
        } else if (act_mask & ZVP_ACT_NAV_LEFT) {
            if ((cur_idx % 2) == 1 && cur_idx > 0) zvp_ui_set_focus_obj(ui, s_km.act_btns[cur_idx - 1]);
            else if (s_km.editing_combo) exit_to_home(ui, KM_ROW_COMBO_BASE + (int)s_km.cur_combo);
            else exit_to_action_seg(ui);
        } else if (act_mask & ZVP_ACT_NAV_RIGHT) {
            if ((cur_idx % 2) == 0 && cur_idx + 1 < s_km.act_cnt) {
                zvp_ui_set_focus_obj(ui, s_km.act_btns[cur_idx + 1]);
            }
        }
        return true;
    }

    if (s_km.submode == KM_SUB_MENUHK) {
        if (cur == s_km.btn_hk_back) {
            if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_LEFT)) {
                exit_to_home(ui, KM_ROW_HOTKEY);
            } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT | ZVP_ACT_NAV_RIGHT)) {
                if (s_km.hk_cnt > 0) zvp_ui_set_focus_obj(ui, s_km.hk_btns[0]);
            }
            return true;
        }
        int cur_idx = -1;
        for (int i = 0; i < s_km.hk_cnt; ++i) {
            if (cur == s_km.hk_btns[i]) { cur_idx = i; break; }
        }
        if (cur_idx < 0) return true;
        if (act_mask & ZVP_ACT_NAV_ENTER) {
            if (s_km.hk_keys[cur_idx] == ZVP_RK_FN && s_km.hk_longs[cur_idx] != 0u &&
                rt->input.remap_cfg.combo_enabled != 0u) {
                return true; /* 组合键开启时 Fn 长按不可作呼出键 */
            }
            set_menu_hotkey(s_km.hk_keys[cur_idx], s_km.hk_longs[cur_idx] != 0u);
            exit_to_home(ui, KM_ROW_HOTKEY);
        } else if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
            if (cur_idx >= 2) zvp_ui_set_focus_obj(ui, s_km.hk_btns[cur_idx - 2]);
            else zvp_ui_set_focus_obj(ui, s_km.btn_hk_back);
        } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
            if (cur_idx + 2 < s_km.hk_cnt) zvp_ui_set_focus_obj(ui, s_km.hk_btns[cur_idx + 2]);
        } else if (act_mask & ZVP_ACT_NAV_LEFT) {
            if ((cur_idx % 2) == 1 && cur_idx > 0) zvp_ui_set_focus_obj(ui, s_km.hk_btns[cur_idx - 1]);
            else exit_to_home(ui, KM_ROW_HOTKEY);
        } else if (act_mask & ZVP_ACT_NAV_RIGHT) {
            if ((cur_idx % 2) == 0 && cur_idx + 1 < s_km.hk_cnt) {
                zvp_ui_set_focus_obj(ui, s_km.hk_btns[cur_idx + 1]);
            }
        }
        return true;
    }
    return false;
}

static void keymap_on_leave(zvp_ui_t *ui, zvp_runtime_t *rt)
{
    (void)rt;
    if (s_km.submode == KM_SUB_HOME) return;
    if (s_km.submode == KM_SUB_ACTION && s_km.editing_combo) {
        exit_to_home(ui, KM_ROW_COMBO_BASE + (int)s_km.cur_combo);
    } else {
        exit_to_home(ui, KM_ROW_KEY_BASE + (int)s_km.cur_key);
    }
}

static void keymap_reset_state(void)
{
    s_km.submode = KM_SUB_HOME;
}

const zvp_ui_page_ops_t g_zvp_ui_page_keymap = {
    .build             = keymap_build,
    .build_layers      = NULL,
    .refresh           = keymap_refresh,
    .sync_overlay      = NULL,
    .get_initial_focus = keymap_initial_focus,
    .on_key            = keymap_on_key,
    .handle_modal_key  = keymap_handle_modal_key,
    .on_leave          = keymap_on_leave,
    .reset_state       = keymap_reset_state,
};
