#include "zvp_ui_internal.h"
#include "zvp_key_remap.h"

/* ============================================================================
 * 按键自定义页（一级页）
 * 主页：列出所有可映射按键，显示其短按/长按当前功能。
 * 二级：选中某键 -> 选短按/长按段 -> 选动作。
 * 动作：原厂默认 / 禁用 / 原厂功能 / 插件功能。
 * ========================================================================== */

typedef enum {
    KM_SUB_HOME = 0,
    KM_SUB_SEG,
    KM_SUB_ACTION
} km_sub_t;

typedef struct {
    km_sub_t submode;
    lv_obj_t *home_box;
    lv_obj_t *seg_box;
    lv_obj_t *act_box;

    lv_obj_t *row_btns[ZVP_RK_COUNT];
    lv_obj_t *row_short[ZVP_RK_COUNT];
    lv_obj_t *row_long[ZVP_RK_COUNT];
    int row_cnt;

    lv_obj_t *lbl_seg_key;
    lv_obj_t *btn_seg_short;
    lv_obj_t *btn_seg_long;
    lv_obj_t *btn_seg_back;
    uint8_t seg_target; /* 0=short, 1=long */
    zvp_remap_key_t cur_key;

    lv_obj_t *lbl_act_title;
    lv_obj_t *btn_act_back;
    lv_obj_t *act_btns[64];
    lv_obj_t *act_lbls[64];
    uint16_t act_values[64];
    int act_cnt;
} km_ctx_t;

static km_ctx_t s_km;

static void enter_seg(zvp_ui_t *ui, zvp_remap_key_t key);
static void enter_action(zvp_ui_t *ui, uint8_t target);
static void exit_to_action_seg(zvp_ui_t *ui);
static void exit_to_home(zvp_ui_t *ui, zvp_remap_key_t focus_key);

/* ---- 动作列表 ---- */
static void build_action_list(void)
{
    s_km.act_cnt = 0;
    s_km.act_values[s_km.act_cnt++] = ZVP_RACT_DEFAULT;
    s_km.act_values[s_km.act_cnt++] = zvp_ract_disable();
    for (int i = 0; i < (int)ZVP_RSF_COUNT && s_km.act_cnt < 64; ++i) {
        if (zvp_ract_stock_supported((zvp_remap_stock_func_t)i)) {
            s_km.act_values[s_km.act_cnt++] = zvp_ract_stock((zvp_remap_stock_func_t)i);
        }
    }
    for (int i = 0; i < (int)ZVP_RPF_COUNT && s_km.act_cnt < 64; ++i) {
        /* 模式拨盘需要独立的 W/T 手势与 ready 状态，不适合作为单键动作，暂不列入 */
        if (i == (int)ZVP_RPF_MODE_DIAL) continue;
        s_km.act_values[s_km.act_cnt++] = zvp_ract_plugin((zvp_remap_plugin_func_t)i);
    }
}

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
    zvp_logf("[keymap] key=%d target=%u act=0x%04x", (int)key, target, act);
}

static void refresh_home(void)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    for (int i = 0; i < s_km.row_cnt; ++i) {
        zvp_remap_key_t key = (zvp_remap_key_t)i;
        zvp_ui_set_label_if_changed(s_km.row_short[i],
            zvp_ract_label(rt->input.remap_cfg.keys[key].short_act, ZVP_RACT_LANG));
        zvp_ui_set_label_if_changed(s_km.row_long[i],
            zvp_ract_label(rt->input.remap_cfg.keys[key].long_act, ZVP_RACT_LANG));
    }
}

/* ---- 主页行点击 ---- */
static void on_row_clicked(lv_event_t *e)
{
    int idx = (int)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || idx < 0 || idx >= s_km.row_cnt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_km.row_btns[idx]);
    enter_seg(&rt->ui, (zvp_remap_key_t)idx);
}

static void add_row(zvp_remap_key_t key, int32_t y, int32_t h)
{
    int idx = s_km.row_cnt;
    if (idx >= ZVP_RK_COUNT) return;
    char buf[64];

    lv_obj_t *r = lv_button_create(s_km.home_box);
    lv_obj_set_pos(r, 12, y);
    lv_obj_set_size(r, 616, h);
    zvp_ui_style_m1_row(r);
    lv_obj_add_event_cb(r, on_row_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)idx);

    lv_obj_t *lt = zvp_ui_make_label(r, zvp_remap_key_label(key, ZVP_RACT_LANG),
                                     &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lt, 12, 8);
    lv_obj_set_width(lt, 200);
    lv_label_set_long_mode(lt, LV_LABEL_LONG_CLIP);

    snprintf(buf, sizeof(buf), "%s: %s",
             ZVP_TR("短按", "Short", "Ngắn", "短押", "กดสั้น"),
             zvp_ract_label(current_act(key, 0), ZVP_RACT_LANG));
    lv_obj_t *ls = zvp_ui_make_label(r, buf, &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_set_pos(ls, 220, 8);
    lv_obj_set_width(ls, 380);
    lv_label_set_long_mode(ls, LV_LABEL_LONG_CLIP);

    snprintf(buf, sizeof(buf), "%s: %s",
             ZVP_TR("长按", "Long", "Dài", "長押", "กดค้าง"),
             zvp_ract_label(current_act(key, 1), ZVP_RACT_LANG));
    lv_obj_t *ll = zvp_ui_make_label(r, buf, &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(ll, 220, 26);
    lv_obj_set_width(ll, 380);
    lv_label_set_long_mode(ll, LV_LABEL_LONG_CLIP);

    s_km.row_btns[idx] = r;
    s_km.row_short[idx] = ls;
    s_km.row_long[idx] = ll;
    s_km.row_cnt++;
}

/* ---- 二级：段选择 ---- */
static void on_seg_click(lv_event_t *e)
{
    intptr_t which = (intptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (which < 0) {
        exit_to_home(&rt->ui, s_km.cur_key);
    } else {
        enter_action(&rt->ui, (uint8_t)which);
    }
}

static void on_act_back_click(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) exit_to_action_seg(&rt->ui);
}

static void enter_seg(zvp_ui_t *ui, zvp_remap_key_t key)
{
    s_km.submode = KM_SUB_SEG;
    s_km.cur_key = key;
    if (s_km.home_box) lv_obj_add_flag(s_km.home_box, LV_OBJ_FLAG_HIDDEN);
    if (s_km.seg_box) lv_obj_clear_flag(s_km.seg_box, LV_OBJ_FLAG_HIDDEN);
    if (s_km.lbl_seg_key) {
        zvp_ui_set_label_if_changed(s_km.lbl_seg_key, zvp_remap_key_label(key, ZVP_RACT_LANG));
    }
    zvp_ui_shell_set_submode(ui, true);
    zvp_ui_refresh(ui);
    zvp_ui_set_focus_obj(ui, s_km.btn_seg_short);
    (void)ui;
}

/* ---- 三级：动作选择 ---- */
static void on_act_click(lv_event_t *e)
{
    int idx = (int)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || idx < 0 || idx >= s_km.act_cnt) return;
    uint16_t act = s_km.act_values[idx];
    set_act(s_km.cur_key, s_km.seg_target, act);
    zvp_ui_set_focus_obj(&rt->ui, s_km.act_btns[idx]);
    zvp_ui_refresh(&rt->ui);
}

static void enter_action(zvp_ui_t *ui, uint8_t target)
{
    s_km.submode = KM_SUB_ACTION;
    s_km.seg_target = target;
    if (s_km.seg_box) lv_obj_add_flag(s_km.seg_box, LV_OBJ_FLAG_HIDDEN);
    if (s_km.act_box) lv_obj_clear_flag(s_km.act_box, LV_OBJ_FLAG_HIDDEN);

    build_action_list();
    if (s_km.lbl_act_title) {
        char buf[96];
        snprintf(buf, sizeof(buf), "%s / %s",
                 zvp_remap_key_label(s_km.cur_key, ZVP_RACT_LANG),
                 target == 0u ? ZVP_TR("短按", "Short", "Ngắn", "短押", "กดสั้น")
                              : ZVP_TR("长按", "Long", "Dài", "長押", "กดค้าง"));
        zvp_ui_set_label_if_changed(s_km.lbl_act_title, buf);
    }

    /* 重建动作按钮（数量固定最大，隐藏多余的） */
    uint16_t cur = current_act(s_km.cur_key, target);
    int focus_idx = 0;
    for (int i = 0; i < s_km.act_cnt && i < 64; ++i) {
        if (!s_km.act_btns[i]) continue;
        lv_obj_clear_flag(s_km.act_btns[i], LV_OBJ_FLAG_HIDDEN);
        if (s_km.act_lbls[i]) {
            zvp_ui_set_label_if_changed(s_km.act_lbls[i],
                                        zvp_ract_label(s_km.act_values[i], ZVP_RACT_LANG));
        }
        if (s_km.act_values[i] == cur) focus_idx = i;
    }
    for (int i = s_km.act_cnt; i < 64; ++i) {
        if (s_km.act_btns[i]) lv_obj_add_flag(s_km.act_btns[i], LV_OBJ_FLAG_HIDDEN);
    }
    zvp_ui_shell_set_submode(ui, true);
    zvp_ui_set_focus_obj(ui, s_km.act_btns[focus_idx] ? s_km.act_btns[focus_idx] : s_km.btn_act_back);
    (void)ui;
}

static void exit_to_action_seg(zvp_ui_t *ui)
{
    s_km.submode = KM_SUB_SEG;
    if (s_km.act_box) lv_obj_add_flag(s_km.act_box, LV_OBJ_FLAG_HIDDEN);
    if (s_km.seg_box) lv_obj_clear_flag(s_km.seg_box, LV_OBJ_FLAG_HIDDEN);
    zvp_ui_set_focus_obj(ui, s_km.seg_target == 0u ? s_km.btn_seg_short : s_km.btn_seg_long);
}

static void exit_to_home(zvp_ui_t *ui, zvp_remap_key_t focus_key)
{
    s_km.submode = KM_SUB_HOME;
    if (s_km.act_box) lv_obj_add_flag(s_km.act_box, LV_OBJ_FLAG_HIDDEN);
    if (s_km.seg_box) lv_obj_add_flag(s_km.seg_box, LV_OBJ_FLAG_HIDDEN);
    if (s_km.home_box) lv_obj_clear_flag(s_km.home_box, LV_OBJ_FLAG_HIDDEN);
    zvp_ui_shell_set_submode(ui, false);
    refresh_home();
    zvp_ui_set_focus_obj(ui, s_km.row_btns[(int)focus_key] ? s_km.row_btns[(int)focus_key] : s_km.row_btns[0]);
}

/* ---- build ---- */
static void keymap_build(zvp_ui_t *ui, lv_obj_t *page)
{
    (void)ui;
    memset(&s_km, 0, sizeof(s_km));
    s_km.submode = KM_SUB_HOME;

    /* 主页：纵向按键列表（18 行，紧凑排布 + 可滚动） */
    s_km.home_box = lv_obj_create(page);
    lv_obj_set_pos(s_km.home_box, 0, 0);
    lv_obj_set_size(s_km.home_box, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_km.home_box, 0, 0);
    lv_obj_set_style_border_width(s_km.home_box, 0, 0);
    lv_obj_set_style_pad_all(s_km.home_box, 0, 0);
    lv_obj_clear_flag(s_km.home_box, LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < (int)ZVP_RK_COUNT; ++i) {
        add_row((zvp_remap_key_t)i, 2 + i * 26, 25);
    }

    /* 段选择子页 */
    s_km.seg_box = lv_obj_create(page);
    lv_obj_set_pos(s_km.seg_box, 0, 0);
    lv_obj_set_size(s_km.seg_box, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_km.seg_box, 0, 0);
    lv_obj_set_style_border_width(s_km.seg_box, 0, 0);
    lv_obj_set_style_pad_all(s_km.seg_box, 0, 0);
    lv_obj_clear_flag(s_km.seg_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_km.seg_box, LV_OBJ_FLAG_HIDDEN);

    s_km.lbl_seg_key = zvp_ui_make_label(s_km.seg_box, "", &zvp_font_zh24, ZVP_COLOR_WHITE);
    lv_obj_set_pos(s_km.lbl_seg_key, 24, 24);

    s_km.btn_seg_short = lv_button_create(s_km.seg_box);
    lv_obj_set_pos(s_km.btn_seg_short, 24, 96);
    lv_obj_set_size(s_km.btn_seg_short, 592, 84);
    zvp_ui_style_m1_card(s_km.btn_seg_short, false);
    lv_obj_add_event_cb(s_km.btn_seg_short, on_seg_click, LV_EVENT_CLICKED, (void *)0);
    {
        lv_obj_t *l = zvp_ui_make_label(s_km.btn_seg_short, ZVP_TR("短按设置", "Short press", "Cài ngắn", "短押設定", "ตั้งกดสั้น"),
                                        &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_set_pos(l, 20, 30);
    }

    s_km.btn_seg_long = lv_button_create(s_km.seg_box);
    lv_obj_set_pos(s_km.btn_seg_long, 24, 192);
    lv_obj_set_size(s_km.btn_seg_long, 592, 84);
    zvp_ui_style_m1_card(s_km.btn_seg_long, false);
    lv_obj_add_event_cb(s_km.btn_seg_long, on_seg_click, LV_EVENT_CLICKED, (void *)1);
    {
        lv_obj_t *l = zvp_ui_make_label(s_km.btn_seg_long, ZVP_TR("长按设置", "Long press", "Cài dài", "長押設定", "ตั้งกดค้าง"),
                                        &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_set_pos(l, 20, 30);
    }

    s_km.btn_seg_back = lv_button_create(s_km.seg_box);
    lv_obj_set_pos(s_km.btn_seg_back, 24, 300);
    lv_obj_set_size(s_km.btn_seg_back, 592, 60);
    zvp_ui_style_m1_mini_btn(s_km.btn_seg_back, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_km.btn_seg_back, on_seg_click, LV_EVENT_CLICKED, (void *)-1);
    {
        lv_obj_t *l = zvp_ui_make_label(s_km.btn_seg_back, ZVP_TR("返回", "Back", "Quay lại", "戻る", "กลับ"),
                                        &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_set_pos(l, 20, 18);
    }

    /* 动作选择子页 */
    s_km.act_box = lv_obj_create(page);
    lv_obj_set_pos(s_km.act_box, 0, 0);
    lv_obj_set_size(s_km.act_box, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_km.act_box, 0, 0);
    lv_obj_set_style_border_width(s_km.act_box, 0, 0);
    lv_obj_set_style_pad_all(s_km.act_box, 0, 0);
    lv_obj_clear_flag(s_km.act_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_km.act_box, LV_OBJ_FLAG_HIDDEN);

    s_km.lbl_act_title = zvp_ui_make_label(s_km.act_box, "", &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(s_km.lbl_act_title, 24, 12);

    s_km.btn_act_back = lv_button_create(s_km.act_box);
    lv_obj_set_pos(s_km.btn_act_back, 24, 42);
    lv_obj_set_size(s_km.btn_act_back, 592, 36);
    zvp_ui_style_m1_mini_btn(s_km.btn_act_back, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_km.btn_act_back, on_act_back_click, LV_EVENT_CLICKED, NULL);
    {
        lv_obj_t *l = zvp_ui_make_label(s_km.btn_act_back, ZVP_TR("返回", "Back", "Quay lại", "戻る", "กลับ"),
                                        &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_set_pos(l, 12, 8);
    }

    /* 动作按钮网格：4 列，最多 64 项 */
    build_action_list();
    for (int i = 0; i < 64; ++i) {
        int col = i % 2;
        int row = i / 2;
        s_km.act_btns[i] = lv_button_create(s_km.act_box);
        lv_obj_set_pos(s_km.act_btns[i], 24 + col * 300, 88 + row * 26);
        lv_obj_set_size(s_km.act_btns[i], 292, 24);
        zvp_ui_style_m1_mini_btn(s_km.act_btns[i], ZVP_UI_TONE_NEUTRAL);
        lv_obj_add_event_cb(s_km.act_btns[i], on_act_click, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        lv_obj_t *l = zvp_ui_make_label(s_km.act_btns[i], "", &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_set_pos(l, 6, 2);
        lv_obj_set_width(l, 280);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        s_km.act_lbls[i] = l;
        if (i >= s_km.act_cnt) lv_obj_add_flag(s_km.act_btns[i], LV_OBJ_FLAG_HIDDEN);
        else zvp_ui_set_label_if_changed(l, zvp_ract_label(s_km.act_values[i], ZVP_RACT_LANG));
    }
    /* -2 返回走的是 on_seg_click 的 default 分支，改为专门处理见 modal key */
}

static void keymap_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    (void)rt;
    if (s_km.submode == KM_SUB_HOME) refresh_home();
}

static lv_obj_t *keymap_initial_focus(void)
{
    return s_km.row_cnt > 0 ? s_km.row_btns[0] : NULL;
}

static bool keymap_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    (void)rt;
    if (s_km.submode != KM_SUB_HOME) return false; /* 子页由 modal 处理 */
    lv_obj_t *cur = ui->focused_obj;
    for (int i = 0; i < s_km.row_cnt; ++i) {
        if (cur != s_km.row_btns[i]) continue;
        if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
            if (i == 0) zvp_ui_shell_focus_active_tab(ui);
            else zvp_ui_set_focus_obj(ui, s_km.row_btns[i - 1]);
        } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
            if (i + 1 < s_km.row_cnt) zvp_ui_set_focus_obj(ui, s_km.row_btns[i + 1]);
        } else if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_RIGHT)) {
            zvp_runtime_t *r = zvp_runtime_get();
            if (r) enter_seg(ui, (zvp_remap_key_t)i);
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
            } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
                zvp_ui_set_focus_obj(ui, s_km.btn_seg_short);
            } else if (act_mask & ZVP_ACT_NAV_UP) {
                zvp_ui_set_focus_obj(ui, s_km.btn_seg_long);
            }
            return true;
        }
        int idx = (cur == s_km.btn_seg_short) ? 0 : (cur == s_km.btn_seg_long) ? 1 : 0;
        if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
            if (idx == 0) zvp_ui_set_focus_obj(ui, s_km.btn_seg_back);
            else zvp_ui_set_focus_obj(ui, s_km.btn_seg_short);
        } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
            if (idx == 0) zvp_ui_set_focus_obj(ui, s_km.btn_seg_long);
            else zvp_ui_set_focus_obj(ui, s_km.btn_seg_back);
        } else if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_RIGHT)) {
            enter_action(ui, (uint8_t)idx);
        } else if (act_mask & ZVP_ACT_NAV_LEFT) {
            exit_to_home(ui, s_km.cur_key);
        }
        return true;
    }

    if (s_km.submode == KM_SUB_ACTION) {
        if (cur == s_km.btn_act_back) {
            if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_LEFT)) {
                exit_to_action_seg(ui);
            } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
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
            zvp_ui_refresh(ui);
        } else if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
            if (cur_idx >= 2) zvp_ui_set_focus_obj(ui, s_km.act_btns[cur_idx - 2]);
            else zvp_ui_set_focus_obj(ui, s_km.btn_act_back);
        } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
            if (cur_idx + 2 < s_km.act_cnt) zvp_ui_set_focus_obj(ui, s_km.act_btns[cur_idx + 2]);
        } else if (act_mask & ZVP_ACT_NAV_LEFT) {
            if ((cur_idx % 2) == 1 && cur_idx > 0) zvp_ui_set_focus_obj(ui, s_km.act_btns[cur_idx - 1]);
            else exit_to_action_seg(ui);
        } else if (act_mask & ZVP_ACT_NAV_RIGHT) {
            if ((cur_idx % 2) == 0 && cur_idx + 1 < s_km.act_cnt) zvp_ui_set_focus_obj(ui, s_km.act_btns[cur_idx + 1]);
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
