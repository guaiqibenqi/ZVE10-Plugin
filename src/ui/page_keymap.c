#include "zvp_ui_internal.h"
#include "zvp_key_remap.h"

/* ============================================================================
 * 按键自定义页（一级页）
 *
 * 主页（正常布局 640x372）：
 *   可滚动列表，每行一个按键：键名 | 短按功能 | 长按功能。
 * 二级页（子页布局 640x428，zvp_ui_shell_set_submode）：
 *   子页头（键名 + 返回） + [短按设置] / [长按设置] 两张卡片。
 * 三级页（子页布局）：
 *   子页头（键名 / 短按|长按 + 返回） + 2 列可滚动动作网格。
 *
 * 选中动作立即写入配置并返回二级页（便于连续设置短按与长按）。
 * ========================================================================== */

typedef enum {
    KM_SUB_HOME = 0,
    KM_SUB_SEG,
    KM_SUB_ACTION
} km_sub_t;

#define KM_ACTION_MAX 64

typedef struct {
    km_sub_t submode;
    zvp_remap_key_t cur_key;  /* 当前正在编辑的按键 */
    uint8_t seg_target;       /* 0=短按 1=长按 */

    /* 主页 */
    lv_obj_t *home_box;
    lv_obj_t *row_btns[ZVP_RK_COUNT];
    lv_obj_t *row_short[ZVP_RK_COUNT];
    lv_obj_t *row_long[ZVP_RK_COUNT];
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
} km_ctx_t;

static km_ctx_t s_km;

static void enter_seg(zvp_ui_t *ui, zvp_remap_key_t key);
static void enter_action(zvp_ui_t *ui, uint8_t target);
static void exit_to_action_seg(zvp_ui_t *ui);
static void exit_to_home(zvp_ui_t *ui, zvp_remap_key_t focus_key);

/* ---- 数据访问 ---- */
static uint16_t current_act(zvp_remap_key_t key, uint8_t target)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return ZVP_RACT_DEFAULT;
    return target == 0u ? rt->input.remap_cfg.keys[key].short_act
                        : rt->input.remap_cfg.keys[key].long_act;
}

static void set_act(zvp_remap_key_t key, uint8_t target, uint16_t act)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (target == 0u) rt->input.remap_cfg.keys[key].short_act = act;
    else              rt->input.remap_cfg.keys[key].long_act  = act;
    memset(&rt->input.remap_state, 0, sizeof(rt->input.remap_state));
    zvp_runtime_save_prefs();
    zvp_logf("[keymap] key=%d target=%u act=0x%04x", (int)key, (unsigned)target, (unsigned)act);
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
static void refresh_home(void)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    for (int i = 0; i < s_km.row_cnt; ++i) {
        zvp_remap_key_t key = (zvp_remap_key_t)i;
        char buf[64];
        snprintf(buf, sizeof(buf), "%s: %s",
                 ZVP_TR("短按", "Short", "Ngắn", "短押", "กดสั้น"),
                 zvp_ract_label(rt->input.remap_cfg.keys[key].short_act, ZVP_RACT_LANG));
        zvp_ui_set_label_if_changed(s_km.row_short[i], buf);
        snprintf(buf, sizeof(buf), "%s: %s",
                 ZVP_TR("长按", "Long", "Dài", "長押", "กดค้าง"),
                 zvp_ract_label(rt->input.remap_cfg.keys[key].long_act, ZVP_RACT_LANG));
        zvp_ui_set_label_if_changed(s_km.row_long[i], buf);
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
        zvp_ui_set_label_if_changed(s_km.lbl_seg_short_val,
            zvp_ract_label(rt->input.remap_cfg.keys[s_km.cur_key].short_act, ZVP_RACT_LANG));
    }
    if (s_km.lbl_seg_long_val) {
        zvp_ui_set_label_if_changed(s_km.lbl_seg_long_val,
            zvp_ract_label(rt->input.remap_cfg.keys[s_km.cur_key].long_act, ZVP_RACT_LANG));
    }
}

static void refresh_action(void)
{
    uint16_t cur = current_act(s_km.cur_key, s_km.seg_target);
    for (int i = 0; i < s_km.act_cnt; ++i) {
        bool sel = (s_km.act_values[i] == cur);
        zvp_ui_set_m1_card_active(s_km.act_btns[i], sel);
        zvp_ui_set_text_color_if_changed(s_km.act_lbls[i],
                                         sel ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_WHITE);
    }
}

/* ---- 事件回调 ---- */
static void on_row_clicked(lv_event_t *e)
{
    int idx = (int)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || idx < 0 || idx >= s_km.row_cnt) return;
    enter_seg(&rt->ui, (zvp_remap_key_t)idx);
}

static void on_seg_click(lv_event_t *e)
{
    intptr_t which = (intptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (which < 0) exit_to_home(&rt->ui, s_km.cur_key);
    else enter_action(&rt->ui, (uint8_t)which);
}

static void on_seg_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) exit_to_home(&rt->ui, s_km.cur_key);
}

static void on_act_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) exit_to_action_seg(&rt->ui);
}

static void on_act_click(lv_event_t *e)
{
    int idx = (int)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || idx < 0 || idx >= s_km.act_cnt) return;
    set_act(s_km.cur_key, s_km.seg_target, s_km.act_values[idx]);
    exit_to_action_seg(&rt->ui);
}

/* ---- 子页切换 ---- */
static void enter_seg(zvp_ui_t *ui, zvp_remap_key_t key)
{
    s_km.submode = KM_SUB_SEG;
    s_km.cur_key = key;
    s_km.seg_target = 0u;
    if (s_km.home_box) lv_obj_add_flag(s_km.home_box, LV_OBJ_FLAG_HIDDEN);
    if (s_km.act_box)  lv_obj_add_flag(s_km.act_box, LV_OBJ_FLAG_HIDDEN);
    if (s_km.seg_box)  lv_obj_clear_flag(s_km.seg_box, LV_OBJ_FLAG_HIDDEN);
    refresh_seg();
    zvp_ui_shell_set_submode(ui, true);
    zvp_ui_refresh(ui);
    if (s_km.btn_seg_short) zvp_ui_set_focus_obj(ui, s_km.btn_seg_short);
}

static void enter_action(zvp_ui_t *ui, uint8_t target)
{
    s_km.submode = KM_SUB_ACTION;
    s_km.seg_target = target;
    if (s_km.seg_box) lv_obj_add_flag(s_km.seg_box, LV_OBJ_FLAG_HIDDEN);
    if (s_km.act_box) lv_obj_clear_flag(s_km.act_box, LV_OBJ_FLAG_HIDDEN);

    if (s_km.lbl_act_title) {
        char buf[96];
        snprintf(buf, sizeof(buf), "%s / %s",
                 zvp_remap_key_label(s_km.cur_key, ZVP_RACT_LANG),
                 target == 0u ? ZVP_TR("短按", "Short", "Ngắn", "短押", "กดสั้น")
                              : ZVP_TR("长按", "Long", "Dài", "長押", "กดค้าง"));
        zvp_ui_set_label_if_changed(s_km.lbl_act_title, buf);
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

static void exit_to_action_seg(zvp_ui_t *ui)
{
    s_km.submode = KM_SUB_SEG;
    if (s_km.act_box) lv_obj_add_flag(s_km.act_box, LV_OBJ_FLAG_HIDDEN);
    if (s_km.seg_box) lv_obj_clear_flag(s_km.seg_box, LV_OBJ_FLAG_HIDDEN);
    refresh_seg();
    lv_obj_t *focus = (s_km.seg_target == 0u) ? s_km.btn_seg_short : s_km.btn_seg_long;
    if (focus) zvp_ui_set_focus_obj(ui, focus);
}

static void exit_to_home(zvp_ui_t *ui, zvp_remap_key_t focus_key)
{
    s_km.submode = KM_SUB_HOME;
    if (s_km.act_box) lv_obj_add_flag(s_km.act_box, LV_OBJ_FLAG_HIDDEN);
    if (s_km.seg_box) lv_obj_add_flag(s_km.seg_box, LV_OBJ_FLAG_HIDDEN);
    if (s_km.home_box) lv_obj_clear_flag(s_km.home_box, LV_OBJ_FLAG_HIDDEN);
    zvp_ui_shell_set_submode(ui, false);
    refresh_home();
    lv_obj_t *focus = s_km.row_btns[(int)focus_key] ? s_km.row_btns[(int)focus_key]
                                                    : (s_km.row_cnt > 0 ? s_km.row_btns[0] : NULL);
    if (focus) zvp_ui_set_focus_obj(ui, focus);
}

/* ---- 构建 ---- */
static void keymap_build(zvp_ui_t *ui, lv_obj_t *page)
{
    (void)ui;
    memset(&s_km, 0, sizeof(s_km));
    s_km.submode = KM_SUB_HOME;

    /* ---------- 主页：可滚动按键列表（640x372） ---------- */
    s_km.home_box = lv_obj_create(page);
    lv_obj_set_pos(s_km.home_box, 0, 0);
    lv_obj_set_size(s_km.home_box, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_km.home_box, 0, 0);
    lv_obj_set_style_border_width(s_km.home_box, 0, 0);
    lv_obj_set_style_pad_all(s_km.home_box, 0, 0);
    zvp_ui_style_scrollbar_3px(s_km.home_box);
    lv_obj_add_flag(s_km.home_box, LV_OBJ_FLAG_SCROLLABLE);

    for (int i = 0; i < (int)ZVP_RK_COUNT; ++i) {
        zvp_remap_key_t key = (zvp_remap_key_t)i;
        lv_obj_t *r = lv_button_create(s_km.home_box);
        lv_obj_set_pos(r, 16, 4 + i * 50);
        lv_obj_set_size(r, 608, 46);
        zvp_ui_style_m1_row(r);
        lv_obj_add_event_cb(r, on_row_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

        lv_obj_t *ln = zvp_ui_make_label(r, zvp_remap_key_label(key, ZVP_RACT_LANG),
                                         &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_set_pos(ln, 12, 11);
        lv_obj_set_width(ln, 116);
        lv_label_set_long_mode(ln, LV_LABEL_LONG_CLIP);

        lv_obj_t *ls = zvp_ui_make_label(r, "", &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
        lv_obj_set_pos(ls, 130, 11);
        lv_obj_set_width(ls, 236);
        lv_label_set_long_mode(ls, LV_LABEL_LONG_CLIP);

        lv_obj_t *ll = zvp_ui_make_label(r, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        lv_obj_set_pos(ll, 372, 11);
        lv_obj_set_width(ll, 224);
        lv_label_set_long_mode(ll, LV_LABEL_LONG_CLIP);

        s_km.row_btns[i] = r;
        s_km.row_short[i] = ls;
        s_km.row_long[i] = ll;
        s_km.row_cnt++;
    }

    /* ---------- 二级页：短按 / 长按选择（640x428 子页布局） ---------- */
    s_km.seg_box = lv_obj_create(page);
    lv_obj_set_pos(s_km.seg_box, 0, 0);
    lv_obj_set_size(s_km.seg_box, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_km.seg_box, 0, 0);
    lv_obj_set_style_border_width(s_km.seg_box, 0, 0);
    lv_obj_set_style_pad_all(s_km.seg_box, 0, 0);
    lv_obj_clear_flag(s_km.seg_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_km.seg_box, LV_OBJ_FLAG_HIDDEN);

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
                                        ZVP_TR("短按设置", "Short press", "Cài ngắn", "短押設定", "ตั้งกดสั้น"),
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
                                        ZVP_TR("长按设置", "Long press", "Cài dài", "長押設定", "ตั้งกดค้าง"),
                                        &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_set_pos(t, 20, 14);
        s_km.lbl_seg_long_val = zvp_ui_make_label(s_km.btn_seg_long, "", &zvp_font_zh18,
                                                  ZVP_COLOR_FOCUS_AMBER);
        lv_obj_set_pos(s_km.lbl_seg_long_val, 20, 58);
        lv_obj_set_width(s_km.lbl_seg_long_val, 552);
        lv_label_set_long_mode(s_km.lbl_seg_long_val, LV_LABEL_LONG_CLIP);
    }

    /* ---------- 三级页：动作网格（640x428 子页布局） ---------- */
    s_km.act_box = lv_obj_create(page);
    lv_obj_set_pos(s_km.act_box, 0, 0);
    lv_obj_set_size(s_km.act_box, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_km.act_box, 0, 0);
    lv_obj_set_style_border_width(s_km.act_box, 0, 0);
    lv_obj_set_style_pad_all(s_km.act_box, 0, 0);
    lv_obj_clear_flag(s_km.act_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_km.act_box, LV_OBJ_FLAG_HIDDEN);

    s_km.act_head = zvp_ui_make_m1_subhead(s_km.act_box, "", on_act_back_clicked, NULL,
                                           &s_km.btn_act_back, &s_km.lbl_act_hint);
    s_km.lbl_act_title = lv_obj_get_child(s_km.act_head, 2);

    s_km.act_grid = lv_obj_create(s_km.act_box);
    lv_obj_set_pos(s_km.act_grid, 16, 66);
    lv_obj_set_size(s_km.act_grid, 608, 352);
    lv_obj_set_style_bg_opa(s_km.act_grid, 0, 0);
    lv_obj_set_style_border_width(s_km.act_grid, 0, 0);
    lv_obj_set_style_pad_all(s_km.act_grid, 0, 0);
    lv_obj_set_style_pad_row(s_km.act_grid, 8, 0);
    lv_obj_set_style_pad_column(s_km.act_grid, 10, 0);
    lv_obj_set_flex_flow(s_km.act_grid, LV_FLEX_FLOW_ROW_WRAP);
    zvp_ui_style_scrollbar_3px(s_km.act_grid);
    lv_obj_add_flag(s_km.act_grid, LV_OBJ_FLAG_SCROLLABLE);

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
}

static void keymap_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    (void)rt;
    if (s_km.submode == KM_SUB_HOME) refresh_home();
    else if (s_km.submode == KM_SUB_SEG) refresh_seg();
    else refresh_action();
}

static lv_obj_t *keymap_initial_focus(void)
{
    return s_km.row_cnt > 0 ? s_km.row_btns[0] : NULL;
}

static bool keymap_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    (void)rt;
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
            enter_seg(ui, (zvp_remap_key_t)i);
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
                exit_to_home(ui, s_km.cur_key);
            } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
                zvp_ui_set_focus_obj(ui, s_km.btn_seg_short);
            }
            return true;
        }
        if (cur == s_km.btn_seg_short) {
            if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_RIGHT)) {
                enter_action(ui, 0u);
            } else if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
                zvp_ui_set_focus_obj(ui, s_km.btn_seg_back);
            } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
                zvp_ui_set_focus_obj(ui, s_km.btn_seg_long);
            }
            return true;
        }
        if (cur == s_km.btn_seg_long) {
            if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_RIGHT)) {
                enter_action(ui, 1u);
            } else if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
                zvp_ui_set_focus_obj(ui, s_km.btn_seg_short);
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
                exit_to_action_seg(ui);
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
            set_act(s_km.cur_key, s_km.seg_target, s_km.act_values[cur_idx]);
            exit_to_action_seg(ui);
        } else if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
            if (cur_idx >= 2) zvp_ui_set_focus_obj(ui, s_km.act_btns[cur_idx - 2]);
            else zvp_ui_set_focus_obj(ui, s_km.btn_act_back);
        } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
            if (cur_idx + 2 < s_km.act_cnt) zvp_ui_set_focus_obj(ui, s_km.act_btns[cur_idx + 2]);
        } else if (act_mask & ZVP_ACT_NAV_LEFT) {
            if ((cur_idx % 2) == 1 && cur_idx > 0) zvp_ui_set_focus_obj(ui, s_km.act_btns[cur_idx - 1]);
            else exit_to_action_seg(ui);
        } else if (act_mask & ZVP_ACT_NAV_RIGHT) {
            if ((cur_idx % 2) == 0 && cur_idx + 1 < s_km.act_cnt) {
                zvp_ui_set_focus_obj(ui, s_km.act_btns[cur_idx + 1]);
            }
        }
        return true;
    }
    return false;
}

static void keymap_on_leave(zvp_ui_t *ui, zvp_runtime_t *rt)
{
    (void)rt;
    if (s_km.submode != KM_SUB_HOME) exit_to_home(ui, s_km.cur_key);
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
