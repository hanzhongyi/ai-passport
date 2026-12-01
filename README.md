<p align="right"><a href="README.zh_CN.md">简体中文</a> · <strong>English</strong></p>

# AI Passport Idea Recorder

A custom FoloToy AI Passport application for capturing short spoken ideas.

The firmware stores 20-second, 16 kHz mono WAV recordings in a dedicated SPIFFS
partition and provides button-based browsing and playback. A local Python bridge
can receive recordings and optionally transcribe them with a local whisper.cpp
model. See [the application notes](docs/idea-recorder/README.md) for controls,
setup, data handling, and current integration boundaries.

This application is developed on the `feature/idea-recorder` branch of the
official [FoloToy AI Passport repository](https://github.com/FoloToy/ai-passport).
