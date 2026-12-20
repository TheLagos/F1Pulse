> **Status: archived.** This repository is the final coursework release (v0.2.0) and is no longer maintained. Further development continues in a private repository.

# F1 Pulse

A local, offline AI assistant for Formula 1 telemetry analysis, written in C++23 on top of [llama.cpp](https://github.com/ggerganov/llama.cpp).

## v0.2: desktop app

The Qt Quick desktop app compares any two drivers on any lap of the same Race. You pick Driver A, Driver B (or none) and the lap. The app shows:

- the lap and sector times;
- the gap per sector;
- a telemetry summary;
- the circuit map;
- speed, throttle and brake traces over lap distance.

A race engineer chat answers questions about the selected comparison only. It uses the same local model and the same grounding as the console, and every value it receives can be inspected under "What the model sees". Settings choose the answer language (Auto, Ukrainian, English), the detail, the sampling and the model file. Telemetry works without a model.

![HAM vs VER, lap 3](docs/screenshots/compare.png)

![The chat beside the charts](docs/screenshots/chat.png)

![Settings](docs/screenshots/settings.png)

Build and run: [BUILD.md](BUILD.md#4-run-the-desktop-app-windows).

## v0.1.0: grounded console chat

Release v0.1.0 is a console application that answers questions about one fixed comparison: **Hamilton (HAM) vs Verstappen (VER), lap 3 of the 2024 British Grand Prix Race**.

1. `src/telemetry` loads the local Race recording and computes deterministic lap metrics for both drivers.
2. `src/assistant` turns the comparison into a bounded text context and formats the prompt for the Llama 3 Instruct template, neutralizing control markers in user and data text.
3. The console sends each question through `InferenceService` (one worker thread, FIFO queue) to a local GGUF model loaded by llama.cpp, and streams the answer.

The model receives only the grounding rules, the comparison and your question. Nothing leaves your machine.

## Requirements

- Windows 10/11 with Visual Studio 2026 (MSVC) and CMake 4.2+, or Ubuntu 24.04 with GCC 13, CMake and Ninja. Exact versions: [BUILD.md](BUILD.md#2-verify-the-cpu-build).
- The llama.cpp submodule (`git clone --recurse-submodules`).
- The local 2024 British GP Race recording (not shipped, see below).
- A chat-tuned Llama 3.x Instruct GGUF model (not shipped, see below).

## Build

```sh
git clone --recurse-submodules https://github.com/TheLagos/F1Pulse.git
cd F1Pulse
```

```powershell
# Windows: x64 Developer PowerShell for Visual Studio 2026
cmake --preset windows-msvc-cpu
cmake --build --preset windows-msvc-cpu
```

```sh
# Linux: Ubuntu 24.04
cmake --preset linux-gcc-cpu
cmake --build --preset linux-gcc-cpu
```

Tests, the optional Vulkan build and troubleshooting: [BUILD.md](BUILD.md).

## Data and model

Neither the telemetry nor the model is included in the repository. Both `data/raw/` and `model/` are git-ignored.

- **Telemetry:** copy the pinned TracingInsights Race recording to `data/raw/tracinginsights/2024/British Grand Prix/Race/`, as described in [data/README.md](data/README.md).
- **Model:** put a single-file GGUF into `model/`. Recommended: **Llama-3.2-3B-Instruct, Q4_K_M**, for example `model/llama-3.2-3b-instruct-q4_k_m.gguf`.

The built-in default model path is `model/Meta-Llama-3.1-8B-Instruct-Q4_K_M.gguf`. To use the recommended 3B model, pass its path on the command line or enter it at the setup prompt.

## Run

From the repository root:

```powershell
# Windows
.\build\windows-msvc-cpu\src\cli\Release\f1_pulse.exe model\llama-3.2-3b-instruct-q4_k_m.gguf
```

```sh
# Linux
./build/linux-gcc-cpu/src/cli/f1_pulse model/llama-3.2-3b-instruct-q4_k_m.gguf
```

```
f1_pulse [model.gguf] [--race <dir>] [--help]
```

- `model.gguf` uses the automatic profile and skips the setup prompts. Without it, a terminal session opens interactive setup, where Enter selects the default 8B path.
- `--race <dir>` loads a different Race directory. The default is the `data/raw/...` path above.
- `--help` prints the usage and exits with status 0. Invalid arguments print the usage to standard error and exit with status 1.

The console loads the telemetry first, prints the HAM vs VER lap 3 comparison, then loads the model. Type a question and press Enter.

- `/context` prints the comparison again.
- `exit` or end of input (Ctrl+D on Linux, Ctrl+Z then Enter on Windows) quits.

Setup options, memory budgets and further details: [BUILD.md](BUILD.md#3-run-the-console-with-a-model).

## Known limitations

- **Single-turn only.** Each question is answered without chat history. Ctrl+C terminates the process; there is no in-console cancellation.
- **Llama 3 prompt format only.** Other model families may answer poorly.
- **Memory.** The recommended 3B Q4_K_M model needs about 5.3 GiB of free RAM (measured; may vary with hardware and settings).
- **Plain-text instructions.** Control markers in questions and data are neutralized, but small models may still follow instructions written as plain text in a question instead of the grounding rules.
- **Data and model are not shipped.** Both must be obtained and placed locally.
- **Fixed scope (console).** The console offers only the HAM vs VER lap 3 comparison; its default model path still points to the 8B model. The desktop app covers every driver and lap of the one Race.
- **Desktop app.**
  - The interface is English only; Ukrainian applies to answers.
  - Retry on an error asks the question again as a new message; the failed turn stays in the history.
  - Closing the window while the model is still reading a long prompt can take about 10 s on a CPU.
  - Missing race data needs a restart after the files are in place.

## Roadmap

- v0.2: desktop UI (Qt Quick).

## Platform support

| Platform | Compiler | CPU | Vulkan |
|---|---|---|---|
| Windows 10/11 | MSVC (Visual Studio 2026) | verified | verified |
| Ubuntu 24.04 (WSL, Docker) | GCC 13 | verified | not verified |

## Architecture

```
cli, gui      console chat and model setup; Qt Quick desktop app (optional)
  |
services      inference service (single worker, FIFO queue)
  |
ai            IAIEngine interface, LlamaEngine (llama.cpp wrapper)
  |
textstream    UTF-8 and stop-sequence streaming buffer

assistant     Llama 3 prompt formatting, telemetry comparison context
telemetry     offline Race loading and lap metrics
configurator  hardware, backend and GGUF inspection, resource budgets
storage/math  in-memory vector store, cosine similarity
```

Each module is a separate static library with its own `CMakeLists.txt`.

| Module | Responsibility |
|---|---|
| `src/cli` | Console application and interactive model setup |
| `src/gui` | Qt Quick desktop app: telemetry controller, chat bridge, settings, chart and map painters (built with `F1_BUILD_GUI=ON`) |
| `src/services` | `InferenceService`: task queue, worker thread, cancellation |
| `src/ai` | `IAIEngine` interface and `LlamaEngine`: init, tokenize, embed, streaming inference |
| `src/textstream` | `Accumulator`: turns raw token bytes into safe-to-display text |
| `src/assistant` | Llama 3 prompt formatting with control-marker neutralization, bounded telemetry context |
| `src/telemetry` | Local Race loading and deterministic lap metrics ([details](src/telemetry/README.md)) |
| `src/configurator` | Hardware, backend and model inspection, configuration advice and validation |
| `src/storage`, `src/math` | In-memory vector store and vector math (not used by the console) |

### Design notes

- **Events instead of return values.** Every generation ends with exactly one terminal event (`Done`, `Cancelled` or `Failed`).
- **No exceptions across the engine boundary.** Errors are values: `std::expected` for one-shot calls, a `Failed` event for streaming.
- **Cooperative cancellation** through `std::stop_token`, checked between prompt chunks and generated tokens.
