<p align="right"><strong>简体中文</strong> · <a href="README.md">English</a></p>

# 随身 Idea 记录器

本分支把硬件测试菜单替换为 AI Passport 语音想法记录应用。

## 当前实现

- 设备以 16 kHz、16 位、单声道分块录制 WAV 音频，每块 512 个采样。
- 每条录音最多 20 秒，保存在 `idea_store` SPIFFS 分区。
- 确定键短按开始或停止录音，长按播放当前选中的录音，上／下键浏览已存录音。
- 本地 HTTP 桥接程序可接收 WAV，并把原音频和 Markdown 笔记写入可配置的收件目录。
- 桥接程序可调用本机已安装的 `whisper.cpp` 与本地模型转写，不会把音频发送到云端。

## 尚未接通

- 固件目前还不能配网、上传录音或配置同步地址。
- NFC 是被动 NTAG213 标签，没有连接 MCU 的固件接口。预期流程是标签打开手机配置页，
  手机用户明确确认后，再通过 BLE 配网；本次增量还没有集成设备侧 BLUFI。
- 桥接程序会将路由状态保存为 `pending_codex_review`，不会向 Codex 或 ChatGPT 项目对话
  写入消息。Codex 应用没有面向设备的对话写入接口；截图中的 Ideas 是 ChatGPT 项目，
  不是本机目录。在获得受支持的 Codex 集成方式前，本地收件箱只是交接点。
- 非本机监听必须提供 TLS 证书和私钥。设备端仍需实现证书信任与桥接地址配置信息，
  才能安全连接。

## 存储格式

设备把完成的录音保存为 SPIFFS 中的 `idea-XXXXXX.wav`。录音过程中使用 `.tmp` 后缀，
只有 WAV 文件头成功写入后才改名，这样断电的半成品不会被计为已保存 Idea。分区大小
为 3 MiB。目前不会自动删除文件。

桥接程序为每条同步录音创建一个目录，内含 `voice.wav`、`metadata.json`、`idea.md`，
配置本地转写后还会生成 `transcript.txt`。默认收件目录为此 checkout 中的
`data/ideas/inbox/`。

## 启动本地桥接程序

将 `IDEA_BRIDGE_TOKEN` 设为至少 24 个字符的随机值，然后运行：

```text
python3 tools/idea_bridge.py
```

服务器默认只监听 `127.0.0.1:8765`。如需监听局域网地址，必须同时提供
`--tls-cert` 与 `--tls-key`；不要暴露未经加密的 HTTP 服务。设备端需要信任该证书后
才能上传。要启用本地语音转写，需同时提供
`--whisper-cli` 和 `--whisper-model`，指向已安装的 whisper.cpp 程序和本地模型。
HTTP 接口为 `POST /v1/ideas/<device-id>/<idea-id>`，接收 `audio/wav`、Bearer token，
以及可选的 `X-Captured-At` 请求头；`GET /health` 可查询就绪状态。

请谨慎选择输出目录，语音录音属于私密数据。桥接程序将文件权限限制为当前用户可读写，
且不在日志中记录 Idea 编号或请求路径。

## 后续开发

1. 加入需要手机明确确认的 BLE 配网流程，并连接用户选中的 Wi-Fi。
2. 加入安全的桥接服务发现／配置，以及带重试和确认的离线队列上传。
3. 确认 Codex 接收转写文字的方式：本地收件箱、受支持的项目 API，或由用户触发的
   Codex 操作；不要自动化私有应用内部接口。
4. 增加已确认同步后的删除或归档能力，并在真机上调整存储上限。
5. 在真机验证麦克风录音、Flash 写入连续性、播放、字体与布局、Wi-Fi/BLE 共存和
   NDEF 唤起行为。
