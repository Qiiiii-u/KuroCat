# DSH 桌面通知气泡设计（仅 Windows）

最后更新：2026-11-30

> 本文档是「DeepSeek Harness 事件 → 猫猫头顶气泡」功能的设计依据。
> 产品铁律要求三端同步，本功能经用户确认**先只在 Windows 落地**，macOS / Linux 后续按需补齐；补齐前在 `docs/PRODUCT_PROGRESS.md` 里登记为平台限定功能。

---

## 一、目标

DeepSeek Harness（DSH）桌面版在三个时刻让 KuroCat 猫猫头顶弹气泡提醒：

| 场景 | DSH 事件 | 气泡行为 |
|---|---|---|
| 一轮回答结束 | `turn/end` | 约 8 秒淡出，**每轮都弹**（不判断 DSH 是否在前台） |
| 需要用户回答 | 用户提问（`user-questions/request`） | 常驻，直到用户回来处理 |
| 权限申请 | 审批（`approval/asked`） | 常驻，直到用户回来处理 |

伴随猫猫抖一下耳朵，并播一声内置合成的短喵。
点击气泡 = 关掉气泡 + 把 DSH 窗口切到前台。

## 二、文案（猫猫口吻 + 具体事）

气泡文字由 KuroCat 端按自身界面语言组装（`pickLang`，三语），DSH 侧只提供结构化的「具体事」文本。

| 场景 | 简体中文 | English | Русский |
|---|---|---|---|
| 结束 | 喵～聊完啦：<具体事> | Meow~ all done: <detail> | Мяу~ всё готово: <detail> |
| 提问 | 喵呜，你来选：<问题> | Meow, your pick: <question> | Мяу, выбирай: <question> |
| 权限 | 喵！点个头让我跑：<动作> | Meow! Approve: <action> | Мяу! Разреши: <action> |

- `<具体事>` 由 DSH 侧给出：结束时取最后一条助手回复的前 60 个字符，提问取首个问题的文本，审批取工具名与理由。猫端最终显示时再按气泡宽度截断。
- 气泡单行，最大宽约 280 设备像素（随桌宠缩放比例缩放），超出截断加省略号。

## 三、通道协议

DSH 插件（Host 侧）→ `127.0.0.1:47311` 短连接 → KuroCat 后台线程。

- 端口 `47311`，只绑回环地址，不对外暴露。
- 每条消息一行 UTF-8 JSON，写完即断开：

```json
{ "v": 1, "kind": "turn-end", "detail": "重构完成，测试已跑过" }
```

| 字段 | 说明 |
|---|---|
| `v` | 协议版本，当前 1；不认识的版本直接忽略 |
| `kind` | `turn-end` / `question` / `approval`，其它值忽略 |
| `detail` | 具体事文本，可空；猫端最多保留 200 字符 |

- `turn-end` = 非阻塞（4.2 秒停留后淡出）；`question` / `approval` = 阻塞（常驻）。
- 新消息覆盖旧气泡：直接替换文本并重置动画。
- KuroCat 未运行时连接被拒，DSH 插件静默忽略（不报错、不排队、不写文件）。
- **为什么是回环 TCP 而不是命名管道**：本机实测命名管道客户端一律返回 `ERROR_ACCESS_DENIED`（同用户同进程 PowerShell 自连也失败，端点在安全策略里被拒），回环 TCP 正常，且绑定回环不会触发防火墙提示。

## 四、DSH 侧

一个 DSH bundle 插件（Host 插件，无 UI），安装后常驻，源码在 `dsh-plugin/`：

- 监听 `session/event`，筛选 `turn/end` 与 `approval/asked`（log-only 审计事件，不干预审批流程）。
- 监听 `user-questions/request`（waterfall），只做旁听：记录问题文本后立刻 `return next()`，绝不占用决策位、不抛错中断提问。
- 组装 `detail` 后连回环端口写一行；连接失败静默。

安装方式：本地目录 bundle，用户通过 DSH「插件 → 添加插件」安装（本次不代装）。

## 五、KuroCat Windows 侧

### 5.1 独立气泡窗口（不动主窗口几何）

气泡不是画在主猫窗口里的，也不是靠给主窗口加顶部留白：它是自己的一层 layered popup 窗口（`WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST`），悬浮在猫窗口正上方居中。

这样做的原因：
- 主窗口的客户区就是 360×320 画布，所有鼠标、拖拽、缩放编辑框的坐标反算都直接按窗口尺寸换算；给它加顶部留白会牵动 5 处以上的坐标映射，是本功能最大的回归风险源。
- 独立窗口跟随主窗口 `WM_MOVE` / `WM_SIZE` 重定位，猫被拖动或缩放时气泡跟着走。

### 5.2 气泡绘制

照 macOS `drawToastPill` 的样式：深色半透明圆角药丸（`26,26,31 @ 0.88`）、白色半粗体文字、1.6px 描边。描边颜色分场景：结束=蓝 `#3B82F6`、提问=橙 `#F59E0B`、权限=红 `#EF4444`。

动画：淡入 0.18 秒（带极轻微回弹），持续 4.2 秒（阻塞类不淡出），淡出 0.26 秒。

### 5.3 接收线程

`NotifyServer` 在 `std::thread` 上 `WSAStartup` → `socket/bind/listen`（只绑 `127.0.0.1:47311`）→ `accept` 一个连接并读到断开 → 解析 → 通过 `PostMessage(WM_DSH_NOTIFY)` 交回主线程。解析失败、版本不符、未知 `kind` 一律丢弃。退出时关掉监听 socket 打断 `accept` 并 join。

### 5.4 猫猫反应

- 抖耳：`CatPhysics::notifyNudge` 由 1 衰减到 0（约 0.6 秒），渲染时叠加到左右耳的 twitch 角度，不改坐姿、不打断现有动画；该值同时进入 `RenderedPoseSnapshot` 并让帧率在抖动期间保持 60Hz。
- 喵声：程序内实时合成 PCM 并包成 WAV 头，`PlaySound(..., SND_MEMORY | SND_ASYNC | SND_NODEFAULT)`；不需要任何音频资源，`CMakeLists.txt` 增加 `winmm`。

### 5.5 点击

气泡窗口自身接收 `WM_LBUTTONDOWN`（`WS_EX_NOACTIVATE`，不抢焦点）：关闭气泡，然后 `EnumWindows` 找进程名为 `DeepSeek Harness.exe` 的最大可见窗口，`SW_RESTORE` + `SetForegroundWindow`；找不到就只关气泡。

### 5.6 设置

`CatSettings` 新增 `dshNotify`（注册表 `DSHNotify`，默认 1），设置页「互动」标签与「始终保持狩猎姿态」同行，三语勾选框「显示 DSH 通知气泡」。关掉时立即隐藏当前气泡并停止动画计时器。

## 六、风险与回归点

1. **气泡窗口层级**：它和猫窗口都是 `HWND_TOPMOST`，每次重绘都重新 `SetWindowPos(HWND_TOPMOST)`，避免被猫或别的置顶窗盖住；但 OBS 绿幕捕获（`obsCaptureMode == 2`）时气泡会一起被捕获，属已知可接受行为。
2. **端口固定**：47311 被别的程序占用时 `bind` 失败，线程每 800ms 重试且不弹任何窗口，功能静默不可用；KuroCat 单实例下正常不会冲突。
3. **每轮结束都弹**：连续多轮会连发气泡，实现上每次消息直接覆盖状态并重置动画，不排队、不闪烁。
4. **穿透与点击**：气泡窗口与猫窗口的 `WS_EX_TRANSPARENT` 互不影响；气泡只在可见期间占一块屏幕矩形。
5. 回归面：猫窗口本身的拖拽、双击缩放、编辑框、全穿透快捷键理论上都不受影响（未改主窗口几何与坐标换算）。

## 七、验收

- DSH 里跑一轮对话结束 → 气泡出现在猫头顶、约 8 秒淡出、猫抖耳、听到喵声。
- 触发一次权限申请 → 气泡常驻显示工具名，点一下 → 气泡消失且 DSH 到前台。
- 触发一次提问 → 气泡常驻显示问题文本。
- 设置里关掉开关 → 三个场景都不再弹，已有气泡立即消失。
- 关掉 DSH 再启动猫 → 无异常；先启动猫再开 DSH → 正常。
- 手动回归：拖拽、双击缩放、编辑框、全穿透快捷键。

## 八、文档更新

完成后必须在 `docs/PRODUCT_PROGRESS.md` 补一条 backlog 记录与版本履历，注明「仅 Windows」。
