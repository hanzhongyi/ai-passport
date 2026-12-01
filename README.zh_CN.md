<p align="right"><strong>简体中文</strong> · <a href="README.md">English</a></p>

# AI Passport 随身 Idea 记录器

这是为 FoloToy AI Passport 定制的语音想法记录应用。

固件将最多 20 秒的 16 kHz 单声道录音保存为 WAV，提供实体按键浏览和回放。本地
Python 桥接程序可以接收录音，并可选用本地 whisper.cpp 模型进行转写。按键、启动、
数据处理和当前集成边界请见[应用说明](docs/idea-recorder/README.zh_CN.md)。

本应用在官方 [FoloToy AI Passport 仓库](https://github.com/FoloToy/ai-passport)
的 `feature/idea-recorder` 分支开发。
