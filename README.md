# k230-face-door

## 智能人脸识别门禁系统 — K230 + RT-Thread Smart

本项目基于嘉楠 K230 开发板与 RT-Thread Smart 环境，设计并实现了一套智能人脸识别门禁系统。系统围绕"视频采集显示、AI 人脸识别、事件控制、日志管理、Web 管理"展开，支持 TFT 实时预览、人脸检测与识别、人员录入、触摸/按键交互、陌生人报警、开门模拟、考勤记录和 Web 可视化管理。

---

## 一、项目目标

- 基于 K230 RT-Smart AI 套件实现端侧人脸识别门禁；
- 实现摄像头实时采集与 TFT 显示；
- 实现 KPU 加速的人脸检测与识别；
- 支持人员注册与识别；
- 支持实体按键和触摸屏交互；
- 通过 IPC 将 AI 识别结果发送给事件控制进程；
- 事件控制进程执行开门模拟、陌生人报警、考勤日志记录；
- 提供 Web 管理界面查看日志和管理人员姓名；
- 支持通过 Wi-Fi / 局域网 Web 页面查看识别事件与考勤日志；
- 目标识别响应时间控制在 500ms 内；
- 通过多帧投票、触摸防抖和异常过滤提高系统稳定性。

---

## 二、系统总体架构

系统由以下程序协同工作：

### 1. face_recognition.elf

运行于 K230 RT-Smart 大核，承担：
- 摄像头视频采集；
- TFT 显示与 OSD 叠加；
- KPU 人脸检测与识别推理；
- 人员注册与数据库匹配；
- 多帧投票识别；
- 本地 OSD 入口屏；
- FT5x06 触摸输入；
- K1/K2/K3 按键交互；
- 通过 IPC 文件队列发送识别事件。

### 2. event_control.elf

运行于 K230 RT-Smart 大核，承担：
- 读取 IPC 事件队列；
- 控制 GPIO43 LED，模拟开门；
- 控制 GPIO27 蜂鸣器，执行陌生人报警；
- 4 秒自动关门；
- 写入考勤日志 `/sharefs/access_log.csv`。

### 3. access_web_server

运行于小核 Linux，承担：
- Web 管理服务（默认端口 8080）；
- 查看考勤日志；
- 查看和修改人员编号与显示姓名映射；
- 支持通过 Wi-Fi / 局域网访问 Web 页面。

### 数据流转示意

```
摄像头 / TFT / 触摸 / 按键
        ↓
face_recognition.elf
视频采集 + 显示 + AI识别 + 交互
        ↓ IPC 文件队列
/sharefs/face_event_queue.csv
        ↓
event_control.elf
LED / 蜂鸣器 / 自动关门 / 日志
        ↓
/sharefs/access_log.csv
        ↓
access_web_server
Web 查看与人员管理
```

### 关键文件

| 文件 | 用途 |
|---|---|
| `/sharefs/face_event_queue.csv` | IPC 事件队列，传递 OPEN_DOOR / ALARM 等事件 |
| `/sharefs/access_log.csv` | 考勤日志记录 |
| `/sharefs/face_recognize_vote/enroll_name.txt` | 人员内部 ID 与显示姓名映射 |

---

## 三、与题目三进程要求的对应关系

| 题目要求 | 当前系统实现 |
|---|---|
| 视频采集与显示进程 | 在 face_recognition.elf 中实现摄像头采集、TFT 显示、OSD 入口屏、按键/触摸交互 |
| AI 人脸处理进程 | 在 face_recognition.elf 中实现 KPU 人脸检测与识别、人员注册、数据库匹配、多帧投票 |
| 事件控制进程 | event_control.elf 独立运行，接收 IPC 事件并控制 LED/蜂鸣器、记录日志 |
| IPC 通信 | 使用 `/sharefs/face_event_queue.csv` 文件队列传递 OPEN_DOOR / ALARM 等事件 |
| 考勤日志 | event_control.elf 写入 `/sharefs/access_log.csv` |
| Wi-Fi / Web 管理 | access_web_server 运行在小核 Linux，支持通过 Wi-Fi / 局域网 Web 页面查看识别事件、考勤日志，并管理人员姓名映射 |
| 陌生人报警 | UNKNOWN / ALARM 事件触发蜂鸣器报警 |
| 开门模拟 | KNOWN / OPEN_DOOR 事件触发 GPIO43 LED，4 秒后自动关闭 |
| 多进程隔离 | AI 主程序、事件控制程序和 Web 管理服务分离，控制逻辑与 Web 管理独立运行 |
| 鲁棒性设计 | 多帧投票、触摸异常点过滤、触摸坐标稳定性检测、K1/K2/K3 实体按键兜底 |

---

## 四、硬件组成

| 硬件 | 作用 |
|---|---|
| K230 开发板 | 主控平台，运行 RT-Smart 与 Linux |
| 摄像头 | 实时采集人脸图像 |
| TFT 显示屏 | 显示入口屏、摄像头预览、识别状态和触摸按钮 |
| FT5x06 触摸屏 | I2C 触摸输入，地址 0x38 |
| GPIO43 LED | 模拟开门状态 |
| GPIO27 蜂鸣器 | 陌生人报警 |
| K1（GPIO28 + GPIO18） | 矩阵键盘，按住触发识别 |
| K2（GPIO28 + GPIO19） | 矩阵键盘，长按触发录入 |
| K3（GPIO28 + GPIO33） | 矩阵键盘，入口屏切换 |

---

## 五、功能说明

### 1. 视频采集与 TFT 显示

系统启动后初始化摄像头和显示通路，采集摄像头数据并在 TFT 屏幕上实时预览。屏幕支持 OSD 叠加显示，包括入口屏、识别状态、人脸框、人员名称、RECOGNIZE / ENROLL 触摸按钮等。

**入口屏：** 程序启动后首先显示静态入口屏，包含系统名称与操作提示。按下 K3 后进入正常使用界面，显示 WAITING 状态及 RECOGNIZE / ENROLL 触摸按钮。

### 2. AI 人脸检测与识别

系统在 face_recognition.elf 中运行 KPU 加速的人脸检测与识别模型，支持人脸检测、特征提取、人员注册和数据库匹配。系统通过多帧投票机制降低单帧误判风险。

**人员录入：**
- K2 长按录入；
- 触摸 ENROLL 区域长按录入；
- 内部 ID 格式 user-001、user-002，依次递增；
- 显示姓名通过 `/sharefs/face_recognize_vote/enroll_name.txt` 映射。

**识别流程：**
- K1 按住触发识别；
- 触摸 RECOGNIZE 区域触发识别；
- 已知人员匹配成功触发 OPEN_DOOR 事件；
- 未识别人员触发 ALARM 事件。

### 3. 多帧投票与响应时间

系统采用 500ms 识别投票窗口，对连续多帧识别结果进行统计，减少瞬时误识别。系统以门禁交互场景下 500ms 级响应为设计目标。

系统设计目标为正常光照条件下识别准确率达到 95% 以上，当前版本通过多帧投票和注册库匹配提高识别稳定性，后续可进一步进行标准化准确率测试。

### 4. 触摸交互

触摸屏采用 FT5x06 芯片，I2C 地址 0x38。系统采用 raw I2C 方式直接读取触摸芯片寄存器实现触控输入。

**触摸功能：**
- RECOGNIZE 区域：等价于 K1 按键；
- ENROLL 区域：长按等价于 K2 按键；
- 软件防抖；
- 仅接受单指触摸；
- 过滤异常 points 和无效 event；
- 坐标范围检查与连续性判断；
- 针对 ISP 工作时的电磁干扰进行软件滤波和稳定性判断。

### 5. 事件控制

face_recognition.elf 不直接控制 LED 和蜂鸣器，而是将识别结果写入 IPC 文件队列。event_control.elf 独立读取事件队列并执行相应动作。

**事件队列格式示例：**

```
seq,name,result,action,score
2488001,peng,KNOWN,OPEN_DOOR,87.65
2488002,UNKNOWN,UNKNOWN,ALARM,0.00
```

**动作说明：**
- OPEN_DOOR：GPIO43 LED 点亮，模拟开门；
- 4 秒后自动关闭 LED（模拟自动关门）；
- ALARM：GPIO27 蜂鸣器非阻塞报警；
- 每次事件均记录考勤日志。

### 6. Web 管理面板

小核 Linux 侧运行 access_web_server，默认端口 8080。

**访问地址：** `http://<board-ip>:8080/`

**功能：**
- 通过 Wi-Fi / 局域网访问 Web 页面；
- 查看 `/sharefs/access_log.csv` 考勤记录；
- 查看识别事件和考勤记录；
- 查看 `/sharefs/face_recognize_vote/enroll_name.txt` 人员映射；
- 修改 user-xxx 对应的显示姓名；
- Web 页面用于管理考勤记录和人员映射。

---

## 六、文件与目录说明

| 路径 | 用途 |
|---|---|
| `/sharefs/face_recognize_vote/face_recognition.elf` | 人脸识别主程序 |
| `/sharefs/event_control.elf` | 事件控制程序 |
| `/sharefs/access_web_server` | Web 管理服务程序 |
| `/sharefs/face_event_queue.csv` | IPC 事件队列文件 |
| `/sharefs/access_log.csv` | 考勤日志文件 |
| `/sharefs/face_recognize_vote/enroll_name.txt` | 人员 ID 与显示姓名映射 |
| `/sharefs/face_recognize_vote/enroll_counter.txt` | 录入计数器 |
| `/sharefs/face_recognize_vote/db` | 人脸特征数据库 |
| `/sharefs/face_recognize_vote/entry_bg.png` | 入口屏背景图片 |
| `/sharefs/time_base.txt` | 系统时间基准文件 |

---

## 七、运行方式

### 1. 启动事件控制进程

```bash
cd /sharefs
./event_control.elf &
```

### 2. 启动人脸识别主程序

```bash
cd /sharefs/face_recognize_vote
./face_recognition.elf face_detect_640.kmodel 0.6 0.2 face_recognize.kmodel 100 75 None 0 db
```

### 3. 启动 Web 管理服务

```bash
cd /sharefs
./access_web_server 8080 &
```

浏览器访问 `http://<board-ip>:8080/` 即可进入 Web 管理面板。

---

## 八、系统特点

- 基于 K230 KPU 的端侧人脸识别；
- RT-Smart 大核运行 AI 识别与事件控制程序；
- 小核 Linux 提供 Web 管理服务；
- 支持多程序协同与 IPC 通信；
- 支持本地静态入口屏；
- 支持 K1/K2/K3 实体按键；
- 支持 FT5x06 触摸交互；
- 支持多帧投票识别；
- 支持陌生人报警；
- 支持 4 秒自动关门；
- 支持考勤日志记录；
- 支持通过 Wi-Fi / 局域网 Web 页面查看识别事件与考勤日志；
- 支持 Web 修改人员显示姓名；
- 针对触摸干扰加入稳定性过滤和防抖机制。

---

## 九、鲁棒性设计

- 通过多帧投票机制降低单帧识别波动带来的误判风险；
- 通过人员注册库和姓名映射文件实现稳定的人员身份管理；
- 通过实体按键与触摸按钮两种交互方式提高系统可用性；
- 通过触摸 points/event/坐标范围/坐标连续性过滤降低误触发风险；
- 通过事件控制进程独立运行降低 AI 主程序异常对 GPIO 控制和日志记录的影响；
- 通过 Web 管理页面实现日志查看和人员映射维护，便于系统调试和运行管理；
- 更复杂光照、强逆光、大角度侧脸和照片攻击等场景属于后续优化方向。

---

## 十、后续优化方向

- 将视频采集显示模块与 AI 人脸处理模块进一步拆分为独立进程；
- 增加简单活体检测功能；
- 增加 Web 登录认证；
- 增加日志搜索、日期筛选、CSV 下载功能；
- 在现有 Wi-Fi / 局域网 Web 管理页面基础上，进一步扩展主动消息推送功能（如 MQTT、HTTP 回调或移动端通知）；
- 扩展人员库规模并进行标准化准确率测试；
- 优化强光、弱光、侧脸场景下的识别效果。

---

## 十一、实现说明

当前版本采用多程序协同方式实现系统功能。其中，face_recognition.elf 集成了视频采集显示与 AI 人脸处理模块，主要考虑到摄像头帧、显示缓冲和 KPU 推理之间存在较大的图像数据传递开销，集成处理有利于降低数据传输复杂度并提高演示实时性。event_control.elf 与 access_web_server 分别独立承担事件控制和 Web 管理功能，使识别、控制和管理模块之间保持较清晰的职责划分。

后续如果进一步严格拆分，可将 face_recognition.elf 内部的视频显示模块和 AI 处理模块拆分为 video_display.elf 与 face_ai.elf，并通过共享内存或消息队列传递图像帧和识别结果。
