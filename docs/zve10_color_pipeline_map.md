# ZV-E10 `av-cam.bin` 色彩管道逆向映射表

> 由 [`tools/extract_zve10_color_map.py`](../tools/extract_zve10_color_map.py) 自动校验并生成，仅依据本机 `av-cam.bin` 静态反汇编与二进制实证。

## 1. 固件与内存隔离基准
- **参考固件文件**：`av-cam.bin`
- **固件大小**：`17289388` bytes (`0x0107D0AC`)
- **加载基址 (`BASE`)**：`0x635C6000`（映射末址 `0x646430AC`）
- **GOT 基址**：`0x64638120`
- **SHA-256**：`bc6cba98c1ce5ef9c7692b9701ed855c25958d285a646ef90dc3fdf398f5c4fa`
- **自由 RAM 分配**（避开 `av-cam.bin` 本体与 `zvp_craw` 的 `0x6471AC00..0x6471FFFF`）：
  - `ZVP_COLOR_SHM_VMA`：`0x64720000 .. 0x64723FFF`（16 KiB 无锁 Ping-Pong SHM）
  - `ZVP_COLOR_CODE_VMA`：`0x64724000 .. 0x64727FFF`（16 KiB Thumb-2 LIRO Hook 代码段）

## 2. CC 管道可写 `.data` VTable 映射

两条路径均调用统一槽位函数原型 `void slot_fn(void *param1, void *param2)`，写入同一下游数据结构 `coord_out = *(uint8_t **)((uint8_t *)param2 + 0x64)`，返回后均由 `CC_Conv4 (0x63B1AD9C)` 与 `CC_MatrixExpand (0x63B1AA2C)` 打包进硬件驱动参数块。

### 2.1 VTable A — `CC_Cap` 静照显影（基址 `0x645F0864`）
由 `0x63B2D39C` 经 `0x63B2D3CC: add r3, pc` 分派。跳过 `A[4]` @ `0x645F0874`（no-op `0x63DF0A05`）。

| 槽位 | `.data` VA | 原厂 Thumb 函数 | 对应 Thunk |
| :--- | :--- | :--- | :--- |
| `A[0]` | `0x645F0864` | `0x63B2D70D` | `cap_thunks[0]` |
| `A[1]` | `0x645F0868` | `0x63DF093B` | `cap_thunks[1]` |
| `A[2]` | `0x645F086C` | `0x63DF09B9` | `cap_thunks[2]` |
| `A[3]` | `0x645F0870` | `0x63DF099B` | `cap_thunks[3]` |
| `A[5]` | `0x645F0878` | `0x63DF08E9` | `cap_thunks[4]` |
| `A[6]` | `0x645F087C` | `0x63DF0871` | `cap_thunks[5]` |
| `A[7]` | `0x645F0880` | `0x63DF084F` | `cap_thunks[6]` |

### 2.2 VTable B — `CC_MonLV` 实时取景 / 录像（基址 `0x645F0884`）
由 `0x63B2E70C` 经 `0x63B2E7EA: add r3, pc` 分派。17 个活跃槽位映射到 11 个唯一原厂函数。

| 槽位 | `.data` VA | 原厂 Thumb 函数 | 对应 Thunk |
| :--- | :--- | :--- | :--- |
| `B[1]` | `0x645F0888` | `0x63DF11B9` | `live_thunks[10]` |
| `B[2]` | `0x645F088C` | `0x63DF1165` | `live_thunks[0]` |
| `B[3]` | `0x645F0890` | `0x63DF1111` | `live_thunks[1]` |
| `B[4]` | `0x645F0894` | `0x63DF10A9` | `live_thunks[2]` |
| `B[5]` | `0x645F0898` | `0x63DF10A9` | `live_thunks[2]` |
| `B[6]` | `0x645F089C` | `0x63B2EB0D` | `live_thunks[3]` |
| `B[7]` | `0x645F08A0` | `0x63DF10A9` | `live_thunks[2]` |
| `B[8]` | `0x645F08A4` | `0x63B2EA81` | `live_thunks[4]` |
| `B[9]` | `0x645F08A8` | `0x63B2EA81` | `live_thunks[4]` |
| `B[10]` | `0x645F08AC` | `0x63B2E9ED` | `live_thunks[5]` |
| `B[11]` | `0x645F08B0` | `0x63B2E94D` | `live_thunks[6]` |
| `B[16]` | `0x645F08C4` | `0x63DF1069` | `live_thunks[7]` |
| `B[17]` | `0x645F08C8` | `0x63B2E895` | `live_thunks[8]` |
| `B[18]` | `0x645F08CC` | `0x63B2E9ED` | `live_thunks[5]` |
| `B[19]` | `0x645F08D0` | `0x63DF1111` | `live_thunks[1]` |
| `B[21]` | `0x645F08D8` | `0x63DF10A9` | `live_thunks[2]` |
| `B[22]` | `0x645F08DC` | `0x63DF1033` | `live_thunks[9]` |

### 2.3 `coord_out` 下游参数结构精确偏移
| 偏移 | 类型 | 字段含义 | 说明 |
| :--- | :--- | :--- | :--- |
| `+0x0C` | `uint8_t` | `lut_enable` | `1` 开启 3D LUT，`0` 关闭 |
| `+0x0D` | `uint8_t` | `lut_blend_y` | `0x20` (`32`) = 100% |
| `+0x0E` | `uint8_t` | `lut_blend_c` | `0x20` (`32`) = 100% |
| `+0x0F` | `uint8_t` | `lut_mode_flag` | 常规 `1`（经 `CC_Conv4` 取反后写 `r4+0xA7=0`） |
| `+0x10` | `uint8_t` | `lut_bypass_hi` | 常规 `0` |
| `+0x14` | `uint32_t` | `lut_table_ptr` | 指向 1620 字节预置换 `uint32_t[405]` 表 |
| `+0x18` | `uint8_t` | `lut_write_flag` | `1` 触发硬件 3D LUT DMA 写入 |
| `+0x36` | `int16_t[8]` | `coef8[8]` | 8-Coef 色彩系数（由 `CC_Conv4` 复制到 `r4+0x2E`） |
| `+0x50` | `int16_t[9]` | `mat3x3[9]` | 行主序 Q10 3×3 色彩矩阵（`1.0 = 1024`）；`aux` 镜像于 `*(*(param2+0x58))+0xAE` |

### 2.4 CC 3D LUT 硬件格式（`0x63AFEE10`）
- **网格尺度**：`5(Y) × 9(Cb) × 9(Cr) = 405`，线性索引 `idx = iy * 81 + icb * 9 + icr`。
- **Y 轴 (`0x63ED5828`)**：`(0, 64, 128, 192, 256)`
- **Cb/Cr 轴 (`0x63ED5832`)**：`(-128, -96, -64, -32, 0, 32, 64, 96, 128)`
- **硬件置换表 (`0x63ED54FE`)**：`uint16_t[405]`，`0..404` 全排列，已内嵌至 `g_zvp_stock_lut3d_perm`。
- **32-bit 项位域**：`((dY & 0x7F) << 16) | ((dCb & 0x7F) << 8) | (dCr & 0x7F)`，三通道均为 7-bit 有符号补码（`[-64, +63]`）。

## 3. EC Gamma 管道（96 点 16-bit 分段样条）
- LiveView (`0x63BE0618`)、Still Capture (`0x63BE0898`)、Movie (`0x63BE0DEC`) 全量汇聚至 `EC_Knots (0x63BE0148)`，通过 `.data` 目录 **`0x645F5C28`**（`36 × 2 = 72` 槽位，`gamma_id * 2 + sub_id`）索引静态曲线记录，共有 **36** 个非空指针槽位。
- **记录格式 (`zvp_ec_gamma_rec_t`, 436 bytes = 109 × `uint32_t`)**：
  - `y[96]`：输出值 `0..65500`（硬件输出右移 6 位四舍五入至 `0..1023`）。
  - `exps[9]`：9 段指数，实证 `sum(1 << exps[i]) == 96`（Standard `sub=0` 为 `(2, 2, 3, 4, 4, 4, 4, 3, 3)`，`sub=1` 为 `(2, 2, 3, 4, 4, 4, 3, 3, 4)`）。
  - 尾部 4 字：`bit_depth = 12`, `flag0`, `flag1`, `flag2`。
- **段坐标表**：起始 `0x63EE1D02` = `(0, 32, 64, 128, 256, 512, 1024, 2048, 4096)`，段宽 `0x63EE1D14` = `(32, 32, 64, 128, 256, 512, 1024, 2048, 4096)`。
- **非空原厂目录槽位**：`[0] -> 0x63EAB400`, `[1] -> 0x63EAB24C`, `[2] -> 0x63EA8604`, `[3] -> 0x63EAA144`, `[6] -> 0x63EA7D80`, `[7] -> 0x63EA829C`, `[8] -> 0x63EAB5B4`, `[9] -> 0x63EA896C`, `[10] -> 0x63EA93A4`, `[11] -> 0x63EA7BCC`, `[12] -> 0x63EAA2F8`, `[13] -> 0x63EA80E8`, `[14] -> 0x63EA91F0`, `[15] -> 0x63EA9A74`, `[16] -> 0x63EAA9C8`, `[17] -> 0x63EAAD30`, `[21] -> 0x63EA9C28`, `[23] -> 0x63EA8E88`, `[27] -> 0x63EAB098`, `[29] -> 0x63EA8B20`, `[31] -> 0x63EA87B8`, `[33] -> 0x63EA9F90`, `[35] -> 0x63EA9558`, `[37] -> 0x63EA98C0`, `[45] -> 0x63EAA814`, `[49] -> 0x63EA7F34`, `[51] -> 0x63EA9DDC`, `[53] -> 0x63EA8450`, `[55] -> 0x63EAA4AC`, `[57] -> 0x63EA970C`, `[59] -> 0x63EAA660`, `[63] -> 0x63EA7A18`, `[65] -> 0x63EAAB7C`, `[67] -> 0x63EA8CD4`, `[69] -> 0x63EAAEE4`, `[71] -> 0x63EA903C`
