# R2 试验版 · P01 头板与 P02E 增强底板（已下单打样）

[← 项目总览](../README.md) · [R2 打样与复核](../docs/R2-打样与复核.md) · [嘉立创 R2 工程](Desktop-AI-Robot-F2R-R2/Desktop-AI-Robot-F2R-R2.eprj3) · [U1 散热孔半塞油图](P02-U1-孔位.svg)

**当前状态（2026-12-25）**：R2 双板已于 12 月 24 日在嘉立创下单打样，U3（TPS61022RWUR）与 C58（1 nF C0G）已于 12 月 25 日补齐，**全部板上元器件已齐套**。R2 之前的旧工程与旧版 Gerber 已清理，本目录仅保留最终已投产的 R2 基线。

## 生产与核查文件一览（唯一有效版本）

| 文件类型 | P01R2 头板（46 × 45 mm） | P02R2 增强底板（75 × 50 mm，背面带 YWY Logo） |
|---|---|---|
| **Gerber 打板包（已下单）** | [P01R2-Gerber.zip](生产/R2/P01R2-Gerber.zip) (`74b68123f1b4`) | [P02R2-Gerber.zip](生产/R2/P02R2-Gerber.zip) (`8bcc301f855e`) |
| 生产 BOM / CPL | [P01R2-BOM.csv (62 位)](生产/R2/P01R2-BOM.csv) · [CPL](生产/R2/P01R2-CPL.csv) | [P02R2-BOM.csv (78 位)](生产/R2/P02R2-BOM.csv) · [CPL（U3 偏移 0.175 mm，勿直交 SMT）](生产/R2/P02R2-CPL.csv) |
| 逐位装配表 | [装配逐位-P01.csv](../procurement/装配逐位-P01.csv) | [装配逐位-P02E.csv](../procurement/装配逐位-P02E.csv) · [P02E 补料清单](../procurement/P02E-补料清单.csv) |
| 原理图 PDF | [P4 主控](原理图/P01-P4-主控与有线.pdf) · [P5 图像音频显示](原理图/P01-P5-隐私图像音频显示.pdf) · [P7 功放](原理图/P01-P7-机身语音与提示音.pdf) | [P02R2 底板 3 页原理图](原理图/P02R2-底板原理图.pdf) |
| 手焊装配图 PDF | [P01R2-EDA.pdf](核查/R2/P01R2-EDA.pdf) | [P02R2-EDA.pdf](核查/R2/P02R2-EDA.pdf) |
| 渲染实图 | [顶面](核查/R2/P01R2-T.png) · [底面](核查/R2/P01R2-B.png) | [顶面](核查/R2/P02R2-T.png) · [背面 Logo](核查/R2/P02R2-B.png) |
| 原生 ERC / DRC & 仿真 | [ERC](核查/R2/P01-ERC.json) · [DRC (0 错误)](核查/R2/P01R2-DRC.json) | [ERC](核查/R2/P02R2-ERC.json) · [DRC (0 错误)](核查/R2/P02R2-DRC.json) · [ngspice 仿真](核查/R2/ngspice/仿真.csv) |

## 关键电路与焊接门禁

- **USB 硬件两档限流（P02R2 U7）**：`TPS2553DRVR` 配 `R8=66.5 kΩ`（J8 开路低档 351～449 mA，典型 397 mA）、`R11=27 kΩ`（J8 装帽高档 1.24～1.44 A，仅限独立 5 V / ≥2 A 电源，严禁接电脑）、`R10=430 Ω` 独立接 `U1.8`。
- **舵机升压增强（P02R2 U3）**：`TI TPS61022RWUR`（VQFN-7 2×2 mm，6.5 A 谷值限流，支持关断隔离；顶视 1 脚 GND 在右下角 3 焊盘侧，MODE 接地为自动 PFM）。反馈 `R31=47 kΩ + R86=27 kΩ` / `R32=10 kΩ`，前馈 `C58=1 nF C0G`（零点 2.15 kHz），标称输出 `5.040 V`。
- **头板时钟缓冲（P01R2 U6）**：`SN74LVC2G125DCUR` 自定义扩焊盘封装 `0.30 × 0.85 mm` / `0.500 mm` 脚距，设计阻焊桥 `0.0984 mm`。
- **分段焊接与上电判据**：到货后严格按 [docs/R2-打样与复核.md](../docs/R2-打样与复核.md) 与 [docs/P02E-投板复核.md](../docs/P02E-投板复核.md) 执行分段焊测（J8 开路、先 U7 后 U1，暂不接电池/舵机/未核相机与 BL）。
