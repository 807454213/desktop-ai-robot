# 桌面 AI 机器人（R2 双板已打样 · 9P 结构 · RobotHost）

<p align="center">
  <img src="mechanical/渲染与参考/hero.png" alt="桌面 AI 机器人外观" width="420">
</p>

**当前状态（2026-12-25）**　R2 双板（`P01R2` 头板 + 带背面 YWY Logo 的 `P02R2` 增强底板）已于 12 月 24 日在嘉立创下单打样；新增补料 `U3 (TPS61022RWUR)` 与 `C58 (0603 1 nF C0G)` 已于 12 月 25 日补齐，**全部板上元器件均已齐套**。R2 之前的旧 PCB 工程与旧 Gerber 包已全部清理。上位机 `RobotHost` 已升级至 **1.2 单文件版**（见 [GitHub Releases](https://github.com/807454213/desktop-ai-robot/releases/latest) 或本地 `host/RobotHost.exe`）。整机实物与日用验收：**待验证**。

- **R2 制板与复核**：[R2 打样与复核](docs/R2-打样与复核.md) · [R2 生产目录](pcb/生产/R2/) · [嘉立创 R2 工程](pcb/Desktop-AI-Robot-F2R-R2/Desktop-AI-Robot-F2R-R2.eprj3) · [头板装配图](pcb/核查/R2/P01R2-EDA.pdf) · [底板装配图](pcb/核查/R2/P02R2-EDA.pdf)

## RobotHost 1.2 控制台

![RobotHost 1.2 控制台概览](host/evidence/console-1.2/overview.png)

双击 `host/RobotHost.exe`（可从 [GitHub Releases](https://github.com/807454213/desktop-ai-robot/releases/latest) 下载或按下方命令本地离线构建）直接打开[设备概览](host/evidence/console-1.2/overview.png)。单文件版沿用云语音轻量配置，内含本地人脸模型和运行库，首次启动自动缓存至 `%LOCALAPPDATA%\RobotHost\runtime`。关闭窗口后程序驻留托盘，再次双击可唤回。要完全结束运行，点左下角“退出程序”。

- [设备连接](host/evidence/console-1.2/connection.png) 可选择或手填串口。选串口只填编号，点击“保存并配对”才发起配对。首板必须先通过分段上电检查。
- 右上角可切换家庭、办公和会议模式。家庭模式保存机身播报设置后可试播。[云端语音](host/evidence/console-1.2/cloud-disabled.png)和[云端问答](host/evidence/console-1.2/questions.png)分别授权，弹窗确定后还需在主窗口保存。

**2026-12-25 软件验证**　Windows x64 离线构建。默认 [CTest 回归](host/evidence/console-1.2/release.log) 11/11 通过。单文件版另测首次打开、重复启动唤回、[紧凑窗口](host/evidence/console-1.2/compact.png)、跨页编辑、场景切换、密钥隐藏与撤销、退出和模拟设备回环，均通过。首板配对、真机音视频、云服务实调和日用长测待验证。[本版校验值](host/evidence/console-1.2/SHA256SUMS)以 host 目录为基准。

## 目录结构

| 目录 / 文件 | 内容说明 |
|---|---|
| [pcb/](pcb/README.md) | **唯一终版 R2 双板**（`Desktop-AI-Robot-F2R-R2` 工程、`生产/R2/` 的 Gerber/BOM/CPL、`原理图/` 6 页最新 PDF、`核查/R2/` 装配图/渲染图/ERC/DRC/ngspice 仿真、[U1 半塞油图](pcb/P02-U1-孔位.svg)） |
| [mechanical/](mechanical/README.md) | 9P 屏幕外壳与双轴机械（`F2-9P.step`、`F2-9P-32件打印.zip`、`9P-先试打5件/`、透明 PC 面盖加工与手切图、承力件/操作件说明、CadQuery 源码） |
| [procurement/](procurement/F2R-实购BOM与缺件核对-20261224.xlsx) | 2026-12-24 实购台账、`P02E-补料清单.csv`、`装配逐位-P01.csv`、`装配逐位-P02E.csv` |
| [firmware/](firmware/) | ESP32-S3 固件（ESP-IDF 5.5.7，RobotDevice 0.2.0；默认背光 0%、相机禁用、舵机锁定；原生及联动 11/11、QEMU 双启锁动通过） |
| [host/](host/) | Windows 上位机（C++20 Win32 `RobotHost` 1.2 源码与回归证据；本地 YuNet+SFace 追踪 + 云端 Qwen3-ASR/TTS-Flash，单文件 EXE 见 Releases） |
| [docs/](docs/R2-打样与复核.md) | `R2-打样与复核.md`、`P02E-投板复核.md`、`P02-电源增强方案.md`、`F2R-投板前复核.md`、`CHECKS.md` |
| `tools/` | 离线 Gerber/网表/铜阻复核脚本（历史比对脚本留存） |

## R2 已下单打板基线（冻结不再改板）

| 裸板 | 已下单文件 | 尺寸 | SHA-256 前缀 |
|---|---|---|---|
| P01R2 头板 | [P01R2-Gerber.zip](pcb/生产/R2/P01R2-Gerber.zip) | 46 × 45 mm | `74b68123f1b4` |
| P02R2 增强底板（带背面 Logo） | [P02R2-Gerber.zip](pcb/生产/R2/P02R2-Gerber.zip) | 75 × 50 mm | `8bcc301f855e` |

- **工艺参数**：FR-4 双层、1.6 mm、1 oz、绿油白字、无铅 OSP、各 5 片单片出货、仅裸板（不选 SMT/钢网/加急/付费品质赔付）。
- **P01R2 工艺备注**：`U6 为 0.5 mm 脚距 VSSOP-8，焊盘宽 0.30 mm，铜间距 0.20 mm，原稿阻焊桥 0.0984 mm。请采用 1 oz 绿油保留引脚间阻焊桥，禁止合并开窗。无法保桥请暂停联系确认。`
- **P02R2 工艺备注**：`U3 为 VQFN-7，最窄阻焊桥 0.15 mm，请保桥，禁止合并开窗。U1 中央散热焊盘内有 6 个 Ø0.30 mm 金属化散热过孔，顶面开窗、底面盖油，请按单面开窗过孔做半塞油处理，保持焊盘可焊。如工艺不支持请暂停联系确认。`

## 采购与实装进度（2026-12-25）

- **已购齐**：
  - 原 24 单板料与主要板外件实付 **¥246.38**（货款 ¥196.00 + 运费 ¥50.38）；
  - 摄像头已换购 **勇泰发电子 OV2640 75 mm 120° 小镜头**（淘宝含运 ¥41.60，原 1688 图景电子单单独退款）；
  - **R2 裸板（P01R2 + P02R2）已下单打样**；
  - **P02E/R2 新增 2 颗板料（`U3: TPS61022RWUR`、`C58: 0603 1 nF C0G`）已补齐**，全部板上元器件齐套（去掉运费与余料，单台纯电子+外设物料成本约 ¥131，含耗材与电池预计 ¥155～165）。
- **待确认 / 到货后执行**：
  1. **4 项辅料付款确认**：M3×25 半牙杯头螺钉（20 颗）、1 mm 与 2 mm 闭孔 EVA（各 5 m）、麦克风防尘网（50 个），淘宝合单含运 ¥19.80（待确认付款入账）；另备旧 USB 2.0 屏蔽双绞线、5 V / ≥2 A 限流学生电源。
  2. **来料实测门禁**：实测斯科盾 9P 屏尺寸/孔距/显示偏移及 **8 脚 BL 逻辑电平**后再试打 `mechanical/9P-先试打5件/`；核对勇泰发 OV2640 排线面、1 脚与镜头尺寸；独立限流电源单测 MG90S ×2 峰值电流；检查 PMMA Ø2 mm 导光棒（图纸 Ø1.8 mm）。
  3. **电池与整套外壳打印暂缓**：待 R2 首板无电池分段上电和电源轨实测通过后，再采购 1S 18650 2600 mAh 三线保护包（10 kΩ B3950 NTC、持续放电 ≥3 A）及 JST XA 3P 线束（1 负 / 2 T / 3 正）。

## 安全红线（不可跳过）

- **J8 跳帽默认保持开路**：接电脑或首测严禁装帽；仅在独立稳压 5 V / ≥2 A 电源且完全断电（拔 USB、断电池）后方可更换 J8。
- **首板分段上电**：断电核阻值与 SW1 三档 → 不接电池、舵机、相机和屏幕，装 U1 前先测 U7 两档限流（R8=66.5 kΩ、R11=27 kΩ、R10=430 Ω）→ 恢复 J8 开路后装 U1 测各电源轨 → 模拟器验证 NTC 与升压假负载。固件关闭相机无法阻止 SW2 给 J2 供电。
- **J4 电流边界**：J4（JST XA）额定 3 A，纯电池双轴目标 ≤1 A、独立高档辅助 ≤1.5 A，未实测前严禁解锁 2 A 双轴。
- **9P 屏背光隔离**：确认 8 脚 BL 为 3.3 V 低电流逻辑输入前，屏 8 脚与 `JH3.8` 必须分别绝缘，初装只接前 7 根线，9 脚留空。
- **软件构建命令**：
  ```powershell
  .\host\build.ps1 -Offline -LocalMSVC -Single
  .\firmware\build.ps1 -FirstBoard
  ```
