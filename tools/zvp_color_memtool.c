/*
 * ZV-E10 净室色彩管道独立纯 RAM 冒烟验证工具 (zvp_color_memtool)。
 *
 * 特性：
 *  - 零 .ko 内核依赖、零 Flash / Backup.bin 写入，纯用户态 /dev/mem 读写物理内存。
 *  - 子命令: status | install | apply <matrix|coef|gamma|lut3d|all|bypass> [--strength 0..100] | uninstall
 *  - 全部关键写入均执行写前签名校验与写后回读校验，支持幂等 install 与完整 uninstall 还原。
 */

#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "zvp_color_blob.h"
#include "zvp_color_shm.h"
#include "zvp_color_stock_tables.h"

#define ZVP_PAGE_SIZE 4096U
#define ZVP_PAGE_MASK (~(ZVP_PAGE_SIZE - 1U))

typedef struct mem_ctx {
    int fd;
} mem_ctx_t;

static int mem_open(mem_ctx_t *ctx)
{
    ctx->fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (ctx->fd < 0) {
        fprintf(stderr, "错误: 无法打开 /dev/mem: %s (请使用 root 运行)\n", strerror(errno));
        return -1;
    }
    return 0;
}

static void mem_close(mem_ctx_t *ctx)
{
    if (ctx->fd >= 0) {
        close(ctx->fd);
        ctx->fd = -1;
    }
}

static int phys_read_buf(const mem_ctx_t *ctx, uint32_t paddr, void *out, size_t len)
{
    uint8_t *dst = (uint8_t *)out;
    size_t done = 0;

    while (done < len) {
        uint32_t cur = paddr + (uint32_t)done;
        uint32_t page = cur & ZVP_PAGE_MASK;
        uint32_t off = cur - page;
        size_t chunk = ZVP_PAGE_SIZE - off;
        void *map;

        if (chunk > len - done) {
            chunk = len - done;
        }
        map = mmap(NULL, ZVP_PAGE_SIZE, PROT_READ, MAP_SHARED, ctx->fd, (off_t)page);
        if (map == MAP_FAILED) {
            fprintf(stderr, "错误: mmap 读 0x%08X 失败: %s\n", page, strerror(errno));
            return -1;
        }
        {
            const volatile uint8_t *src = (const volatile uint8_t *)map + off;
            size_t i;
            for (i = 0; i < chunk; ++i) {
                dst[done + i] = src[i];
            }
        }
        munmap(map, ZVP_PAGE_SIZE);
        done += chunk;
    }
    return 0;
}

static int phys_write_buf_verify(const mem_ctx_t *ctx, uint32_t paddr, const void *data, size_t len)
{
    const uint8_t *src = (const uint8_t *)data;
    size_t done = 0;
    uint8_t verify[ZVP_PAGE_SIZE];

    while (done < len) {
        uint32_t cur = paddr + (uint32_t)done;
        uint32_t page = cur & ZVP_PAGE_MASK;
        uint32_t off = cur - page;
        size_t chunk = ZVP_PAGE_SIZE - off;
        void *map;

        if (chunk > len - done) {
            chunk = len - done;
        }
        map = mmap(NULL, ZVP_PAGE_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, ctx->fd, (off_t)page);
        if (map == MAP_FAILED) {
            fprintf(stderr, "错误: mmap 写 0x%08X 失败: %s\n", page, strerror(errno));
            return -1;
        }
        /* 若地址与长度按 4 字节对齐，优先以 32-bit 总线宽度写入 */
        if (((off & 3U) == 0U) && ((chunk & 3U) == 0U)) {
            volatile uint32_t *dst32 = (volatile uint32_t *)((uint8_t *)map + off);
            size_t words = chunk / 4U;
            size_t i;
            for (i = 0; i < words; ++i) {
                uint32_t w;
                memcpy(&w, src + done + i * 4U, 4U);
                dst32[i] = w;
            }
        } else {
            volatile uint8_t *dst8 = (volatile uint8_t *)map + off;
            size_t i;
            for (i = 0; i < chunk; ++i) {
                dst8[i] = src[done + i];
            }
        }
        __sync_synchronize();
        {
            const volatile uint8_t *chk = (const volatile uint8_t *)map + off;
            size_t i;
            for (i = 0; i < chunk; ++i) {
                verify[i] = chk[i];
            }
        }
        munmap(map, ZVP_PAGE_SIZE);

        if (memcmp(verify, src + done, chunk) != 0) {
            fprintf(stderr, "错误: 写后回读校验失败 @ 0x%08X (len=%zu)\n", cur, chunk);
            return -1;
        }
        done += chunk;
    }
    return 0;
}

static int phys_read32(const mem_ctx_t *ctx, uint32_t paddr, uint32_t *out)
{
    if ((paddr & 3U) != 0U) {
        return -1;
    }
    return phys_read_buf(ctx, paddr, out, sizeof(uint32_t));
}

static int phys_write32_verify(const mem_ctx_t *ctx, uint32_t paddr, uint32_t val)
{
    if ((paddr & 3U) != 0U) {
        return -1;
    }
    return phys_write_buf_verify(ctx, paddr, &val, sizeof(uint32_t));
}

static int parse_blob_header(zvp_color_header_t *hdr)
{
    if (ZVP_COLOR_BLOB_SIZE < sizeof(*hdr)) {
        fprintf(stderr, "错误: 内嵌 Hook 二进制过小 (%u bytes)\n", (unsigned)ZVP_COLOR_BLOB_SIZE);
        return -1;
    }
    memcpy(hdr, g_zvp_color_hook_blob, sizeof(*hdr));
    if (hdr->hdr_magic != ZVP_COLOR_HDR_MAGIC || hdr->proto_ver != ZVP_COLOR_PROTO_VER ||
        hdr->code_vma != ZVP_COLOR_CODE_VMA || hdr->shm_vma != ZVP_COLOR_SHM_VMA) {
        fprintf(stderr, "错误: 内嵌 Hook 头部校验失败 (magic=0x%08X)\n", hdr->hdr_magic);
        return -1;
    }
    return 0;
}

typedef enum table_state {
    TBL_STOCK = 0,
    TBL_HOOKED = 1,
    TBL_MISMATCH = 2
} table_state_t;

static table_state_t inspect_tables(const mem_ctx_t *ctx, const zvp_color_header_t *hdr,
                                    uint32_t *ec_cur_out, int *ec_hooked_cnt_out)
{
    int a_stock = 1, a_hooked = 1;
    int b_stock = 1, b_hooked = 1;
    uint32_t i;

    for (i = 0; i < ZVP_COLOR_CAP_ACTIVE_SLOTS; ++i) {
        uint32_t v = 0;
        if (phys_read32(ctx, ZVP_COLOR_VMA_TO_PA(g_zvp_stock_cap_slot_vas[i]), &v) != 0) {
            return TBL_MISMATCH;
        }
        if (v != g_zvp_stock_cap_orig_fn[i]) {
            a_stock = 0;
        }
        if (v != hdr->cap_thunks[i]) {
            a_hooked = 0;
        }
    }

    for (i = 0; i < ZVP_COLOR_LIVE_ACTIVE_SLOTS; ++i) {
        uint32_t v = 0;
        uint8_t hi = g_zvp_stock_live_slot_hook_idx[i];
        if (phys_read32(ctx, ZVP_COLOR_VMA_TO_PA(g_zvp_stock_live_slot_vas[i]), &v) != 0) {
            return TBL_MISMATCH;
        }
        if (v != g_zvp_stock_live_slot_orig_fn[i]) {
            b_stock = 0;
        }
        if (v != hdr->live_thunks[hi]) {
            b_hooked = 0;
        }
    }

    if (ec_cur_out != NULL) {
        if (phys_read_buf(ctx, ZVP_COLOR_VMA_TO_PA(ZVP_COLOR_EC_DIR_VA), ec_cur_out, ZVP_COLOR_EC_DIR_SLOTS * 4U) != 0) {
            return TBL_MISMATCH;
        }
        if (ec_hooked_cnt_out != NULL) {
            int redir = 0;
            for (i = 0; i < ZVP_COLOR_EC_DIR_SLOTS; ++i) {
                if (ec_cur_out[i] != g_zvp_stock_ec_dir_orig[i]) {
                    redir++;
                }
            }
            *ec_hooked_cnt_out = redir;
        }
    }

    if (a_hooked && b_hooked) {
        return TBL_HOOKED;
    }
    if (a_stock && b_stock) {
        return TBL_STOCK;
    }
    return TBL_MISMATCH;
}

static void init_bank_defaults(zvp_color_bank_t *bank)
{
    uint32_t i;
    memset(bank, 0, sizeof(*bank));
    for (i = 0; i < 9U; ++i) {
        bank->photo_mat3x3[i] = g_zvp_stock_identity_mat3x3[i];
        bank->live_mat3x3[i] = g_zvp_stock_identity_mat3x3[i];
    }
    bank->lut_blend_y = 0x20U;
    bank->lut_blend_c = 0x20U;
    bank->lut_mode_flag = 1U;
    memcpy(&bank->ec_rec_sub0, g_zvp_stock_ec_gamma_sub0, sizeof(bank->ec_rec_sub0));
    memcpy(&bank->ec_rec_sub1, g_zvp_stock_ec_gamma_sub1, sizeof(bank->ec_rec_sub1));
}

static int cmd_status(const mem_ctx_t *ctx)
{
    zvp_color_header_t hdr;
    zvp_color_shm_t shm;
    uint32_t ec_cur[ZVP_COLOR_EC_DIR_SLOTS];
    int ec_diff = 0;
    table_state_t st;
    const char *st_str;
    uint32_t i;

    if (parse_blob_header(&hdr) != 0) {
        return 1;
    }
    st = inspect_tables(ctx, &hdr, ec_cur, &ec_diff);
    st_str = (st == TBL_HOOKED) ? "HOOKED" : (st == TBL_STOCK ? "STOCK" : "MISMATCH");

    if (phys_read_buf(ctx, ZVP_COLOR_SHM_PA, &shm, sizeof(shm)) != 0) {
        return 1;
    }

    printf("VTable A/B 状态 : %s\n", st_str);
    printf("EC 目录偏移项数 : %d / %u\n", ec_diff, (unsigned)ZVP_COLOR_EC_DIR_SLOTS);
    printf("SHM magic       : 0x%08X (%s)\n", shm.magic,
           shm.magic == ZVP_COLOR_MAGIC ? "VALID" : "INACTIVE");
    if (shm.magic != ZVP_COLOR_MAGIC) {
        return 0;
    }

    printf("SHM ver/mode    : v%u mode=%s active_bank=%u gen=%u ec_redir=%u\n",
           shm.proto_ver,
           shm.mode == ZVP_COLOR_MODE_ACTIVE ? "ACTIVE" : "BYPASS",
           shm.active_bank,
           shm.generation,
           shm.ec_dir_redirected);
    printf("命中计数        : cap=%u live=%u bypass=%u null=%u ec_sync=%u\n",
           shm.cap_hits, shm.live_hits, shm.bypass_hits, shm.null_guard_hits, shm.ec_sync_count);
    printf("写入计数        : mat=%u coef=%u lut3d=%u last_cap=%u last_live=%u coord=0x%08X\n",
           shm.matrix_writes, shm.coef_writes, shm.lut3d_writes,
           shm.last_cap_slot, shm.last_live_slot, shm.last_coord_out);
    printf("Active bank     : ch_mask=0x%X flags=0x%X lut_gen=%u lut_left=%u\n",
           shm.banks[shm.active_bank & 1U].ch_mask,
           shm.banks[shm.active_bank & 1U].flags,
           shm.live_lut_applied_gen,
           shm.live_lut_refresh_left);
    printf("回采原厂 Matrix :");
    for (i = 0; i < 9U; ++i) {
        printf(" %d", shm.sampled_stock_mat[i]);
    }
    printf("\n回采原厂 Coef8  :");
    for (i = 0; i < 8U; ++i) {
        printf(" %d", shm.sampled_stock_coef[i]);
    }
    printf("\n回采原厂 LUT    : en=%u ptr=0x%08X\n",
           shm.sampled_stock_lut_en, shm.sampled_stock_lut_ptr);
    printf("24-Coef 统计    : dyn_writes=%u dyn_fallback=%u\n",
           shm.dyn_chroma_writes, shm.dyn_chroma_fallback);
    printf("色度插值权重    : r1=%u w0=%u w1=%u w2=%u blend=%u\n",
           shm.sampled_chroma_weights[0], shm.sampled_chroma_weights[1],
           shm.sampled_chroma_weights[2], shm.sampled_chroma_weights[3],
           shm.sampled_chroma_weights[4]);
    printf("色度校正 corr   :");
    for (i = 0; i < 8U; ++i) {
        printf(" %d", shm.sampled_chroma_corr[i]);
    }
    printf("\n动态输出 Coef8  :");
    for (i = 0; i < 8U; ++i) {
        printf(" %d", shm.sampled_dyn_coef[i]);
    }
    printf("\n");
    return 0;
}

static int cmd_install(const mem_ctx_t *ctx)
{
    zvp_color_header_t hdr;
    uint32_t ec_cur[ZVP_COLOR_EC_DIR_SLOTS];
    int ec_diff = 0;
    table_state_t st;
    zvp_color_shm_t *shm;
    uint32_t i;
    int rc = 1;

    if (parse_blob_header(&hdr) != 0) {
        return 1;
    }

    st = inspect_tables(ctx, &hdr, ec_cur, &ec_diff);
    if (st == TBL_HOOKED) {
        uint32_t cur_magic = 0;
        if (phys_read32(ctx, ZVP_COLOR_SHM_PA, &cur_magic) == 0 && cur_magic == ZVP_COLOR_MAGIC) {
            printf("install: 已处于 HOOKED 状态且 SHM 有效，幂等跳过。\n");
            return 0;
        }
        fprintf(stderr, "错误: VTable 已处于 HOOKED 状态但 SHM magic 无效 (0x%08X)，拒绝覆盖。\n", cur_magic);
        return 1;
    }
    if (st == TBL_MISMATCH) {
        fprintf(stderr, "错误: VTable A/B 包含非预期指针（固件版本可能不匹配），已中止安装。\n");
        return 1;
    }
    if (ec_diff != 0) {
        fprintf(stderr, "错误: EC_Gamma 目录 (%d/72) 与原厂签名不一致，已中止安装。\n", ec_diff);
        return 1;
    }

    /* 1. 写入 LIRO CODE 段并全量回读校验 */
    if (phys_write_buf_verify(ctx, ZVP_COLOR_CODE_PA, g_zvp_color_hook_blob, ZVP_COLOR_BLOB_SIZE) != 0) {
        return 1;
    }

    /* 2. 在堆上准备 SHM 镜像（先写 magic=0 防止写入半途被触发，最后原子写入 magic） */
    shm = (zvp_color_shm_t *)calloc(1U, sizeof(*shm));
    if (shm == NULL) {
        fprintf(stderr, "错误: 内存分配失败\n");
        return 1;
    }
    shm->magic = 0U;
    shm->proto_ver = ZVP_COLOR_PROTO_VER;
    shm->mode = ZVP_COLOR_MODE_BYPASS;
    shm->active_bank = 0U;
    shm->generation = 0U;

    for (i = 0; i < ZVP_COLOR_CAP_ACTIVE_SLOTS; ++i) {
        shm->orig_cap_fn[i] = g_zvp_stock_cap_orig_fn[i];
    }
    for (i = 0; i < ZVP_COLOR_LIVE_UNIQUE_FNS; ++i) {
        shm->orig_live_fn[i] = g_zvp_stock_live_unique_orig[i];
    }
    for (i = 0; i < ZVP_COLOR_EC_DIR_SLOTS; ++i) {
        shm->orig_ec_dir[i] = ec_cur[i];
    }
    init_bank_defaults(&shm->banks[0]);
    init_bank_defaults(&shm->banks[1]);

    if (phys_write_buf_verify(ctx, ZVP_COLOR_SHM_PA, shm, sizeof(*shm)) != 0) {
        goto out;
    }
    if (phys_write32_verify(ctx, ZVP_COLOR_SHM_PA + offsetof(zvp_color_shm_t, magic), ZVP_COLOR_MAGIC) != 0) {
        goto out;
    }

    /* 3. 逐槽安装 VTable A (7 槽) 与 VTable B (16 槽) */
    for (i = 0; i < ZVP_COLOR_CAP_ACTIVE_SLOTS; ++i) {
        if (phys_write32_verify(ctx, ZVP_COLOR_VMA_TO_PA(g_zvp_stock_cap_slot_vas[i]), hdr.cap_thunks[i]) != 0) {
            goto out;
        }
    }
    for (i = 0; i < ZVP_COLOR_LIVE_ACTIVE_SLOTS; ++i) {
        uint8_t hi = g_zvp_stock_live_slot_hook_idx[i];
        if (phys_write32_verify(ctx, ZVP_COLOR_VMA_TO_PA(g_zvp_stock_live_slot_vas[i]), hdr.live_thunks[hi]) != 0) {
            goto out;
        }
    }

    printf("install: 成功部署 Hook (%uB @ 0x%08X) 与 SHM (0x%08X), mode=BYPASS。\n",
           (unsigned)ZVP_COLOR_BLOB_SIZE, ZVP_COLOR_CODE_VMA, ZVP_COLOR_SHM_VMA);
    rc = 0;

out:
    free(shm);
    return rc;
}

static int32_t lerp_i32(int32_t a, int32_t b, int strength)
{
    return a + ((b - a) * strength) / 100;
}

static uint32_t pack_lut_delta(int32_t dy, int32_t dcb, int32_t dcr)
{
    if (dy < -64) dy = -64;
    if (dy > 63) dy = 63;
    if (dcb < -64) dcb = -64;
    if (dcb > 63) dcb = 63;
    if (dcr < -64) dcr = -64;
    if (dcr > 63) dcr = 63;
    return (((uint32_t)dy & 0x7FU) << 16) | (((uint32_t)dcb & 0x7FU) << 8) | ((uint32_t)dcr & 0x7FU);
}

static void build_test_bank(zvp_color_bank_t *bank, uint32_t mask, int strength, uint32_t gen)
{
    /* 暖色/青橙明显测试矩阵 (Q10) */
    static const int16_t target_mat[9] = {
        1260, -140, -60,
         -50, 1020,  54,
        -120,  -90, 1180
    };
    /* 高反差 + 色偏明显 8-Coef 样板 */
    static const int16_t target_coef[8] = {
        320, -90, 260, -70, 220, -60, 280, -80
    };
    uint32_t i, iy, icb, icr;

    init_bank_defaults(bank);
    bank->generation = gen;
    bank->ch_mask = mask;
    bank->flags = 0U;

    /* 1. Matrix */
    for (i = 0; i < 9U; ++i) {
        int16_t v = (int16_t)lerp_i32(g_zvp_stock_identity_mat3x3[i], target_mat[i], strength);
        bank->photo_mat3x3[i] = v;
        bank->live_mat3x3[i] = v;
    }

    /* 2. Coef8 */
    for (i = 0; i < 8U; ++i) {
        int16_t v = (int16_t)lerp_i32(0, target_coef[i], strength);
        bank->photo_coef8[i] = v;
        bank->live_coef8[i] = v;
    }

    /* 3. Gamma96: 围绕中灰施加分段单调 S 型反差偏移 */
    for (i = 0; i < 96U; ++i) {
        /* 规范化输入 u in [0, 1000] */
        int32_t u = (int32_t)(i * 1000U) / 95;
        /* 平滑 S 曲线偏移：sin-like cubic u*(u-500)*(u-1000)，中心 500 处斜率陡增 */
        int32_t delta = ((u - 500) * (1000 - abs(u - 500) * 2)) / 220;
        int32_t scaled_delta = (delta * strength) / 100;
        int32_t y0 = (int32_t)g_zvp_stock_ec_gamma_sub0[i] + scaled_delta * 20;
        int32_t y1 = (int32_t)g_zvp_stock_ec_gamma_sub1[i] + scaled_delta * 20;
        if (y0 < 0) y0 = 0;
        if (y0 > 65500) y0 = 65500;
        if (y1 < 0) y1 = 0;
        if (y1 > 65500) y1 = 65500;
        if (i > 0U && (uint32_t)y0 < bank->ec_rec_sub0.y[i - 1U]) {
            y0 = (int32_t)bank->ec_rec_sub0.y[i - 1U];
        }
        if (i > 0U && (uint32_t)y1 < bank->ec_rec_sub1.y[i - 1U]) {
            y1 = (int32_t)bank->ec_rec_sub1.y[i - 1U];
        }
        bank->ec_rec_sub0.y[i] = (uint32_t)y0;
        bank->ec_rec_sub1.y[i] = (uint32_t)y1;
    }

    /* 4. 3D LUT: 5(Y) x 9(Cb) x 9(Cr) 暖高光+青阴影色移并按 0x63ED54FE 重排 */
    for (iy = 0; iy < 5U; ++iy) {
        for (icb = 0; icb < 9U; ++icb) {
            for (icr = 0; icr < 9U; ++icr) {
                uint32_t idx = iy * 81U + icb * 9U + icr;
                uint16_t hw_idx = g_zvp_stock_lut3d_perm[idx];
                int32_t dy = ((int32_t)iy - 2) * 3;
                int32_t dcb = (iy <= 1U ? 10 : -14);
                int32_t dcr = (iy >= 2U ? 16 : -10);
                dy = (dy * strength) / 100;
                dcb = (dcb * strength) / 100;
                dcr = (dcr * strength) / 100;
                bank->lut3d_hw[hw_idx] = pack_lut_delta(dy, dcb, dcr);
            }
        }
    }
}

static int cmd_apply(const mem_ctx_t *ctx, const char *mode_arg, int strength)
{
    zvp_color_header_t hdr;
    zvp_color_shm_t shm;
    uint32_t mask = 0U;
    uint32_t next_bank;
    uint32_t new_gen;
    zvp_color_bank_t bank;
    uint32_t bank_paddr;

    if (parse_blob_header(&hdr) != 0) {
        return 1;
    }
    if (inspect_tables(ctx, &hdr, NULL, NULL) != TBL_HOOKED) {
        fprintf(stderr, "错误: VTable 尚未安装 Hook，请先执行 install。\n");
        return 1;
    }
    if (phys_read_buf(ctx, ZVP_COLOR_SHM_PA, &shm, sizeof(shm)) != 0 ||
        shm.magic != ZVP_COLOR_MAGIC) {
        fprintf(stderr, "错误: SHM magic 无效，请先执行 install。\n");
        return 1;
    }

    if (strcmp(mode_arg, "bypass") == 0) {
        if (phys_write32_verify(ctx, ZVP_COLOR_SHM_PA + offsetof(zvp_color_shm_t, mode), ZVP_COLOR_MODE_BYPASS) != 0) {
            return 1;
        }
        printf("apply: 已切换为 BYPASS 透传模式（EC 目录将在下一刷新周期自动归位）。\n");
        return 0;
    }

    if (strcmp(mode_arg, "matrix") == 0) {
        mask = ZVP_COLOR_CH_MATRIX;
    } else if (strcmp(mode_arg, "coef") == 0) {
        mask = ZVP_COLOR_CH_COEF8;
    } else if (strcmp(mode_arg, "gamma") == 0) {
        mask = ZVP_COLOR_CH_GAMMA96;
    } else if (strcmp(mode_arg, "lut3d") == 0) {
        mask = ZVP_COLOR_CH_LUT3D;
    } else if (strcmp(mode_arg, "all") == 0) {
        mask = ZVP_COLOR_CH_MATRIX | ZVP_COLOR_CH_COEF8 | ZVP_COLOR_CH_GAMMA96 | ZVP_COLOR_CH_LUT3D;
    } else {
        fprintf(stderr, "错误: 未知通道 '%s'\n", mode_arg);
        return 1;
    }

    next_bank = (shm.active_bank & 1U) ^ 1U;
    new_gen = shm.generation + 1U;
    build_test_bank(&bank, mask, strength, new_gen);

    bank_paddr = ZVP_COLOR_SHM_PA + (uint32_t)offsetof(zvp_color_shm_t, banks) +
                 next_bank * (uint32_t)sizeof(zvp_color_bank_t);

    if (phys_write_buf_verify(ctx, bank_paddr, &bank, sizeof(bank)) != 0) {
        return 1;
    }
    if (phys_write32_verify(ctx, ZVP_COLOR_SHM_PA + offsetof(zvp_color_shm_t, generation), new_gen) != 0 ||
        phys_write32_verify(ctx, ZVP_COLOR_SHM_PA + offsetof(zvp_color_shm_t, active_bank), next_bank) != 0 ||
        phys_write32_verify(ctx, ZVP_COLOR_SHM_PA + offsetof(zvp_color_shm_t, mode), ZVP_COLOR_MODE_ACTIVE) != 0) {
        return 1;
    }

    printf("apply: 已激活 '%s' (ch_mask=0x%X, strength=%d%%, bank=%u, gen=%u)\n",
           mode_arg, mask, strength, next_bank, new_gen);
    return 0;
}

static int cmd_probe(const mem_ctx_t *ctx, const char *probe_name)
{
    zvp_color_header_t hdr;
    zvp_color_shm_t shm;
    uint32_t next_bank;
    uint32_t new_gen;
    zvp_color_bank_t bank;
    uint32_t bank_paddr;
    uint32_t i, iy, icb, icr;

    if (parse_blob_header(&hdr) != 0) {
        return 1;
    }
    if (inspect_tables(ctx, &hdr, NULL, NULL) != TBL_HOOKED) {
        fprintf(stderr, "错误: VTable 尚未安装 Hook，请先执行 install。\n");
        return 1;
    }
    if (phys_read_buf(ctx, ZVP_COLOR_SHM_PA, &shm, sizeof(shm)) != 0 ||
        shm.magic != ZVP_COLOR_MAGIC) {
        fprintf(stderr, "错误: SHM magic 无效，请先执行 install。\n");
        return 1;
    }

    next_bank = (shm.active_bank & 1U) ^ 1U;
    new_gen = shm.generation + 1U;
    init_bank_defaults(&bank);
    bank.generation = new_gen;

    if (strcmp(probe_name, "mat_mul") == 0) {
        static const int16_t mul_mat[9] = {
            1150, -100, -26,
              40,  980,   4,
             -30,   50, 1004
        };
        bank.ch_mask = ZVP_COLOR_CH_MATRIX;
        bank.flags = ZVP_COLOR_FLAG_MATRIX_MUL;
        for (i = 0; i < 9U; ++i) {
            bank.photo_mat3x3[i] = mul_mat[i];
            bank.live_mat3x3[i] = mul_mat[i];
        }
    } else if (strcmp(probe_name, "gamma_probe") == 0) {
        bank.ch_mask = ZVP_COLOR_CH_GAMMA96;
        /* 对 96 个节点围绕中段做确定性提亮偏移，保持单调增 */
        for (i = 0; i < 96U; ++i) {
            int32_t num = (int32_t)(i * (95U - i)); /* 0..2256 */
            int32_t bump = (num * 9000) / 2256;
            int32_t y0 = (int32_t)g_zvp_stock_ec_gamma_sub0[i] + bump;
            int32_t y1 = (int32_t)g_zvp_stock_ec_gamma_sub1[i] + bump;
            if (y0 > 65500) y0 = 65500;
            if (y1 > 65500) y1 = 65500;
            if (i > 0U && (uint32_t)y0 < bank.ec_rec_sub0.y[i - 1U]) y0 = (int32_t)bank.ec_rec_sub0.y[i - 1U];
            if (i > 0U && (uint32_t)y1 < bank.ec_rec_sub1.y[i - 1U]) y1 = (int32_t)bank.ec_rec_sub1.y[i - 1U];
            bank.ec_rec_sub0.y[i] = (uint32_t)y0;
            bank.ec_rec_sub1.y[i] = (uint32_t)y1;
        }
    } else if (strcmp(probe_name, "coef_a") == 0) {
        static const int16_t ca[8] = { 280, 0, -280, 0, 280, 0, -280, 0 };
        bank.ch_mask = ZVP_COLOR_CH_COEF8;
        for (i = 0; i < 8U; ++i) {
            bank.photo_coef8[i] = ca[i];
            bank.live_coef8[i] = ca[i];
        }
    } else if (strcmp(probe_name, "coef_b") == 0) {
        static const int16_t cb[8] = { 0, 280, 0, -280, 0, 280, 0, -280 };
        bank.ch_mask = ZVP_COLOR_CH_COEF8;
        for (i = 0; i < 8U; ++i) {
            bank.photo_coef8[i] = cb[i];
            bank.live_coef8[i] = cb[i];
        }
    } else if (strcmp(probe_name, "coef_id") == 0) {
        /* 合法中性 8-Coef + 全零 3D LUT 基线 */
        static const int16_t cid[8] = { 0, 0, 0, 0, 64, 64, 64, 64 };
        bank.ch_mask = ZVP_COLOR_CH_COEF8 | ZVP_COLOR_CH_LUT3D;
        for (i = 0; i < 8U; ++i) {
            bank.photo_coef8[i] = cid[i];
            bank.live_coef8[i] = cid[i];
        }
    } else if (strcmp(probe_name, "coef_diag") == 0) {
        /* 合法主对角差异探针 [32, 96, 128, 48] + 全零 3D LUT */
        static const int16_t cdiag[8] = { 0, 0, 0, 0, 32, 96, 128, 48 };
        bank.ch_mask = ZVP_COLOR_CH_COEF8 | ZVP_COLOR_CH_LUT3D;
        for (i = 0; i < 8U; ++i) {
            bank.photo_coef8[i] = cdiag[i];
            bank.live_coef8[i] = cdiag[i];
        }
    } else if (strcmp(probe_name, "coef_cross") == 0) {
        /* 合法交叉项探针 [+96, +64, -96, -64, 64, 64, 64, 64] + 全零 3D LUT */
        static const int16_t ccross[8] = { 96, 64, -96, -64, 64, 64, 64, 64 };
        bank.ch_mask = ZVP_COLOR_CH_COEF8 | ZVP_COLOR_CH_LUT3D;
        for (i = 0; i < 8U; ++i) {
            bank.photo_coef8[i] = ccross[i];
            bank.live_coef8[i] = ccross[i];
        }
    } else if (strcmp(probe_name, "lut3d_probe") == 0) {
        bank.ch_mask = ZVP_COLOR_CH_LUT3D;
        for (iy = 0; iy < 5U; ++iy) {
            for (icb = 0; icb < 9U; ++icb) {
                for (icr = 0; icr < 9U; ++icr) {
                    uint32_t idx = iy * 81U + icb * 9U + icr;
                    uint16_t hw_idx = g_zvp_stock_lut3d_perm[idx];
                    int32_t dy = (iy == 2U) ? 16 : ((iy == 1U) ? -16 : 0);
                    int32_t dcb = (icb >= 5U) ? 20 : ((icb <= 3U) ? -20 : 0);
                    int32_t dcr = (icr >= 5U) ? 20 : ((icr <= 3U) ? -20 : 0);
                    bank.lut3d_hw[hw_idx] = pack_lut_delta(dy, dcb, dcr);
                }
            }
        }
    } else {
        fprintf(stderr, "错误: 未知标定波形 '%s'\n", probe_name);
        return 1;
    }

    bank_paddr = ZVP_COLOR_SHM_PA + (uint32_t)offsetof(zvp_color_shm_t, banks) +
                 next_bank * (uint32_t)sizeof(zvp_color_bank_t);
    if (phys_write_buf_verify(ctx, bank_paddr, &bank, sizeof(bank)) != 0 ||
        phys_write32_verify(ctx, ZVP_COLOR_SHM_PA + offsetof(zvp_color_shm_t, generation), new_gen) != 0 ||
        phys_write32_verify(ctx, ZVP_COLOR_SHM_PA + offsetof(zvp_color_shm_t, active_bank), next_bank) != 0 ||
        phys_write32_verify(ctx, ZVP_COLOR_SHM_PA + offsetof(zvp_color_shm_t, mode), ZVP_COLOR_MODE_ACTIVE) != 0) {
        return 1;
    }

    printf("probe: 已激活 '%s' (ch_mask=0x%X, flags=0x%X, bank=%u, gen=%u)\n",
           probe_name, bank.ch_mask, bank.flags, next_bank, new_gen);
    return 0;
}

static int activate_bank(const mem_ctx_t *ctx, const zvp_color_shm_t *shm, zvp_color_bank_t *bank)
{
    uint32_t next_bank = (shm->active_bank & 1U) ^ 1U;
    uint32_t new_gen = shm->generation + 1U;
    uint32_t bank_paddr = ZVP_COLOR_SHM_PA + (uint32_t)offsetof(zvp_color_shm_t, banks) +
                          next_bank * (uint32_t)sizeof(zvp_color_bank_t);
    bank->generation = new_gen;
    if (phys_write_buf_verify(ctx, bank_paddr, bank, sizeof(*bank)) != 0 ||
        phys_write32_verify(ctx, ZVP_COLOR_SHM_PA + offsetof(zvp_color_shm_t, generation), new_gen) != 0 ||
        phys_write32_verify(ctx, ZVP_COLOR_SHM_PA + offsetof(zvp_color_shm_t, active_bank), next_bank) != 0 ||
        phys_write32_verify(ctx, ZVP_COLOR_SHM_PA + offsetof(zvp_color_shm_t, mode), ZVP_COLOR_MODE_ACTIVE) != 0) {
        return 1;
    }
    return 0;
}

static int cmd_load(const mem_ctx_t *ctx, const char *bank_path)
{
    zvp_color_header_t hdr;
    zvp_color_shm_t shm;
    zvp_color_bank_t bank;
    FILE *fp;
    size_t nread;

    if (parse_blob_header(&hdr) != 0) {
        return 1;
    }
    if (inspect_tables(ctx, &hdr, NULL, NULL) != TBL_HOOKED) {
        fprintf(stderr, "错误: VTable 尚未安装 Hook，请先执行 install。\n");
        return 1;
    }
    if (phys_read_buf(ctx, ZVP_COLOR_SHM_PA, &shm, sizeof(shm)) != 0 ||
        shm.magic != ZVP_COLOR_MAGIC) {
        fprintf(stderr, "错误: SHM magic 无效，请先执行 install。\n");
        return 1;
    }

    fp = fopen(bank_path, "rb");
    if (fp == NULL) {
        perror("fopen bank");
        return 1;
    }
    nread = fread(&bank, 1U, sizeof(bank), fp);
    fclose(fp);
    if (nread != sizeof(bank)) {
        fprintf(stderr, "错误: bank 文件大小不匹配 (%zu != %zu)\n", nread, sizeof(bank));
        return 1;
    }

    if (activate_bank(ctx, &shm, &bank) != 0) {
        return 1;
    }
    printf("load: 已加载 '%s' (ch_mask=0x%X, flags=0x%X, gen=%u)\n",
           bank_path, bank.ch_mask, bank.flags, bank.generation);
    return 0;
}

static int cmd_uninstall(const mem_ctx_t *ctx)
{
    zvp_color_shm_t shm;
    int shm_ok = 0;
    const uint32_t *ec_restore = g_zvp_stock_ec_dir_orig;
    uint32_t i;

    if (phys_read_buf(ctx, ZVP_COLOR_SHM_PA, &shm, sizeof(shm)) == 0 && shm.magic == ZVP_COLOR_MAGIC) {
        shm_ok = 1;
        phys_write32_verify(ctx, ZVP_COLOR_SHM_PA + offsetof(zvp_color_shm_t, mode), ZVP_COLOR_MODE_BYPASS);
        if (shm.orig_ec_dir[0] == g_zvp_stock_ec_dir_orig[0] &&
            shm.orig_ec_dir[1] == g_zvp_stock_ec_dir_orig[1]) {
            ec_restore = shm.orig_ec_dir;
        }
    }

    /* 1. 恢复 EC_Gamma 72 项指针目录 */
    if (phys_write_buf_verify(ctx, ZVP_COLOR_VMA_TO_PA(ZVP_COLOR_EC_DIR_VA), ec_restore, ZVP_COLOR_EC_DIR_SLOTS * 4U) != 0) {
        return 1;
    }

    /* 2. 恢复 VTable A (7 槽) 与 VTable B (16 槽) */
    for (i = 0; i < ZVP_COLOR_CAP_ACTIVE_SLOTS; ++i) {
        if (phys_write32_verify(ctx, ZVP_COLOR_VMA_TO_PA(g_zvp_stock_cap_slot_vas[i]), g_zvp_stock_cap_orig_fn[i]) != 0) {
            return 1;
        }
    }
    for (i = 0; i < ZVP_COLOR_LIVE_ACTIVE_SLOTS; ++i) {
        if (phys_write32_verify(ctx, ZVP_COLOR_VMA_TO_PA(g_zvp_stock_live_slot_vas[i]), g_zvp_stock_live_slot_orig_fn[i]) != 0) {
            return 1;
        }
    }

    if (shm_ok) {
        phys_write32_verify(ctx, ZVP_COLOR_SHM_PA + offsetof(zvp_color_shm_t, ec_dir_redirected), 0U);
        phys_write32_verify(ctx, ZVP_COLOR_SHM_PA + offsetof(zvp_color_shm_t, magic), 0U);
    }

    printf("uninstall: 已还原 VTable A (7槽)、VTable B (16槽) 及 EC_Gamma (72项) 为原厂状态。\n");
    return 0;
}

static void print_usage(const char *prog)
{
    fprintf(stderr,
            "用法:\n"
            "  %s status\n"
            "  %s install\n"
            "  %s apply <matrix|coef|gamma|lut3d|all|bypass> [--strength <0..100>]\n"
            "  %s probe <mat_mul|gamma_probe|coef_a|coef_b|coef_id|coef_diag|coef_cross|lut3d_probe>\n"
            "  %s load <look.bank>\n"
            "  %s uninstall\n",
            prog, prog, prog, prog, prog, prog);
}

int main(int argc, char **argv)
{
    mem_ctx_t ctx;
    int rc = 1;

    if (argc < 2) {
        print_usage(argv[0]);
        return 1;
    }

    if (mem_open(&ctx) != 0) {
        return 1;
    }

    if (strcmp(argv[1], "status") == 0) {
        rc = cmd_status(&ctx);
    } else if (strcmp(argv[1], "install") == 0) {
        rc = cmd_install(&ctx);
    } else if (strcmp(argv[1], "apply") == 0) {
        int strength = 100;
        if (argc < 3) {
            print_usage(argv[0]);
            goto done;
        }
        if (argc >= 5 && strcmp(argv[3], "--strength") == 0) {
            strength = atoi(argv[4]);
            if (strength < 0) strength = 0;
            if (strength > 100) strength = 100;
        } else if (argc != 3) {
            print_usage(argv[0]);
            goto done;
        }
        rc = cmd_apply(&ctx, argv[2], strength);
    } else if (strcmp(argv[1], "probe") == 0) {
        if (argc != 3) {
            print_usage(argv[0]);
            goto done;
        }
        rc = cmd_probe(&ctx, argv[2]);
    } else if (strcmp(argv[1], "load") == 0) {
        if (argc != 3) {
            print_usage(argv[0]);
            goto done;
        }
        rc = cmd_load(&ctx, argv[2]);
    } else if (strcmp(argv[1], "uninstall") == 0) {
        rc = cmd_uninstall(&ctx);
    } else {
        print_usage(argv[0]);
    }

done:
    mem_close(&ctx);
    return rc;
}
