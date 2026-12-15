# Building F1 Pulse

| Platform | Compiler | Preset (CPU) | Preset (Vulkan) |
|---|---|---|---|
| Windows x64 | MSVC (Visual Studio 2026) | `windows-msvc-cpu` | `windows-msvc-vulkan` |
| Ubuntu 24.04 WSL2 (x86-64) | GCC 13 | `linux-gcc-cpu` | `linux-gcc-vulkan` |

## 1. Sources

```sh
git clone --recurse-submodules --branch develop https://github.com/TheLagos/F1Pulse.git
cd F1Pulse
```

Already cloned without the submodule (llama.cpp)? Run `git submodule update --init --recursive`.

## 2. Verify the CPU build

Both CPU presets build Release binaries with project tests enabled (`F1_BUILD_TESTS=ON`). CPU verification runs without GGUF weights, a GPU, or Qt. From the repository root, configure, build, and test in order. Run each command only after the previous one succeeds.

The presets use `build/windows-msvc-cpu` and `build/linux-gcc-cpu`, respectively. Give Windows, WSL2, and container builds separate build directories so each CMake cache records the correct compiler, generator, and paths.

CTest's `--no-tests=error` option fails when no tests are selected. Expect `textstream.accumulator` in the results. Use `-V` to see the doctest output.

### Windows

Install Visual Studio 2026 with the **Desktop development with C++** workload, the x64 MSVC tools, a Windows SDK, and CMake/CTest 4.2 or newer. The project declares CMake 3.22 as its minimum. The Windows preset's `Visual Studio 18 2026` generator was added in CMake 4.2. [CMake generator reference](https://cmake.org/cmake/help/v4.2/generator/Visual%20Studio%2018%202026.html)

Tested on Windows 11 x64 with Visual Studio 2026 Insiders 18.13.0, MSVC 19.52.37032.0, Windows SDK 10.0.26100.0, and CMake/CTest 4.3.1-msvc1.

Open the x64 *Developer PowerShell for Visual Studio 2026*. Check that `cmake --help` lists `Visual Studio 18 2026`, then run the CPU verification commands.

```powershell
cmake --preset windows-msvc-cpu
cmake --build --preset windows-msvc-cpu
ctest --preset windows-msvc-cpu --no-tests=error -V
```

### Linux (Ubuntu 24.04 WSL2)

In Ubuntu, install GCC/G++ 13, CMake/CTest 3.28.x, and Ninja from the Ubuntu packages.

```sh
sudo apt update
sudo apt install build-essential cmake ninja-build
```

Tested on Ubuntu 24.04.4 LTS under WSL2 with GCC/G++ 13.3.0, CMake/CTest 3.28.3, and Ninja 1.11.1. Run the following from the repository root inside Ubuntu.

```sh
cmake --preset linux-gcc-cpu
cmake --build --preset linux-gcc-cpu
ctest --preset linux-gcc-cpu --no-tests=error -V
```

On Linux, GGUF tests use a private directory on a supported writable filesystem. They try the system temporary directory, `/tmp`, then `/dev/shm`. This lets tests use the distro filesystem in WSL2 or tmpfs in a container with an overlay-backed `/tmp`. If none of these locations works, the fixture tests fail with a diagnostic. On Windows, fixtures use the system temporary directory.

### GitHub Actions

The [CPU CI workflow](.github/workflows/cpu-ci.yml) runs on all branch pushes and on `opened`, `synchronize`, `reopened`, and `edited` events for pull requests targeting `develop` or `main`. Pull request jobs build GitHub's test merge commit.

| Check | GitHub-hosted runner | CPU preset |
|---|---|---|
| `CPU / Windows MSVC` | `windows-2025-vs2026` | `windows-msvc-cpu` |
| `CPU / Linux GCC` | `ubuntu-24.04` | `linux-gcc-cpu` |

The jobs run independently and use tools preinstalled on their runners. Each verifies the event revision and the llama.cpp submodule against the checked-out gitlink, then configures, builds all default Release targets, and runs the full CTest suite with `--no-tests=error`. Each job checks the JUnit report for a passing, non-skipped `textstream.accumulator` result. Use the platform commands above to reproduce the build and test locally.

On Windows, CI uses `vswhere` to locate Visual Studio 2026 with C++ tools for CMake, then runs that installation's bundled CMake and CTest by absolute path. Both tools must be at least 4.2, and CMake must provide the `Visual Studio 18 2026` generator. CI passes the discovered path as `CMAKE_GENERATOR_INSTANCE` and verifies the selected instance in the CMake cache. If tool discovery fails, check the runner image and the tool paths and versions in **Verify Windows toolchain**. On Linux, check **Log Linux toolchain** and **Verify selected GCC compilers** for the installed tools and the C and C++ compiler paths selected by CMake. Both compilers must be GCC 13.

#### Merge gate

After both checks pass on GitHub, the repository owner requires them from GitHub Actions on `develop` and on `main` once it exists. Require a pull request, block force pushes, leave routine bypass disabled for all roles, and require zero human approvals. Enable up-to-date checks if compatible with the integration flow.

Changes to the CI workflow or configuration that defines the gate require explicit repository owner review before merge. Green checks alone cannot establish that a modified workflow still runs the required build and tests.

Verify that an up-to-date integration PR is eligible to merge with both checks passing. For the negative case, the owner creates a disposable branch from the CI-enabled candidate, makes one unit test fail, and opens a PR to the same protected branch. Confirm GitHub blocks the merge because of the failing required check. Record the PR and run links and the tested revisions for both cases. Close the disposable PR without merging it and delete its branch.

## 3. Run the console with a model

Place a local, chat-tuned, single-file GGUF model in `model/` or pass its path when you start the console. The default is **Meta-Llama-3.1-8B-Instruct, Q4_K_M** (about 5 GB).

```
F1Pulse/model/Meta-Llama-3.1-8B-Instruct-Q4_K_M.gguf
```

`model/` is git-ignored. The chat prompt is written for the **Llama 3** template, so other model families may answer poorly. From the repository root, run the CPU executable for your platform.

```powershell
.\build\windows-msvc-cpu\src\cli\Release\f1_pulse.exe
```

```sh
./build/linux-gcc-cpu/src/cli/f1_pulse
```

### Run options

```
f1_pulse [path/to/model.gguf] [--race <dir>] [--help]
```

`--race` selects the local Race directory. The default is `data/raw/tracinginsights/2024/British Grand Prix/Race` in the source tree, as described in [data/README.md](data/README.md). The console loads the Race telemetry before the model. If the directory is missing or invalid, it prints the path, the error code, file and field, and exits with status 1 without loading the model. `--help` prints the usage to standard output and exits with status 0. `--race` without a value, an unknown `--` option, or a second model path prints the usage to standard error and exits with status 1.

At startup the console prints the HAM vs VER lap 3 comparison that the model receives as its only data.

Run without an argument in a terminal to open model setup. Enter the model path as written on disk or press Enter for the default. Review the proposed context, threads, CPU or full-GPU mode, and memory reserves. Choose **Accept**, **Edit**, or **Quit**. End of input also cancels setup. A load failure offers reconfiguration and requires a new confirmation before retrying.

Pass a positional model path to use the validated automatic profile and skip the setup prompts. Quote shell arguments that contain spaces. With redirected input or output and no positional path, the console uses the default model path. Windows accepts Unicode through native positional arguments. Interactive path entry depends on the console host's UTF-8 support.

After the model loads, type your question and press Enter. The answer streams as it is generated.

- Each question is answered on its own, without chat history. The model receives only the grounding rules, the comparison and the question.
- `/context` prints the comparison again.
- `exit` or end of input (Ctrl+D on Linux, Ctrl+Z then Enter on Windows) quits. Input piped from a file with CRLF line endings works too.
- Questions longer than 4096 bytes are refused.
- Ctrl+C terminates the process. There is no in-console cancellation.
- The prompt uses the Llama 3.x Instruct template only.

### Setup limits

- The inspector reads the file's GGUF metadata and checks declared tensor ranges. Keep the selected file unchanged throughout setup and loading. The metadata preflight is limited to 64 MiB, 4,096 keys of up to 4,096 bytes each, 16,384 tensor descriptors, and 1,048,576 elements per metadata array.
- Linux model inspection requires `openat2()` (Linux 5.6 or newer) and procfs. It rejects symlinks in the selected path and checks the opened file's kernel mount type. Regular files on ext-family, XFS, Btrfs, or tmpfs are supported. Network and unverified filesystem types are refused before reading GGUF data. Path resolution and attribute checks may still involve network I/O. WSL2 Windows-drive mounts such as `/mnt/d` are unsupported for model loading. Store models on the Linux distro filesystem and pass that path to the console.
- Windows setup checks the drive mapping and parent directories by pathname and rejects reparse points on the final opened file. A concurrent local process with access to change a drive mapping or parent directory can redirect a later path lookup. This is an accepted v0.1 limitation. On both platforms, the engine reopens the model by pathname after inspection, so keep the path and file stable until loading finishes.
- Budgets use available RAM and preserve OS headroom, including for full GPU offload. Linux also accounts for visible finite cgroup v2 limits. Windows RAM figures come from `GlobalMemoryStatusEx`. The same file-size estimate applies across supported contexts. Free memory can change before allocation, and successful inspection can still be followed by a load error.
- Automatic context is the largest of 4096, 2048, and 1024 tokens within the model's training context. Manual requests can use any value from 1024 to 4096 within that limit. The requested value is preserved in `EngineConfig`. llama.cpp pads runtime context to a multiple of 256 tokens, so a request for 3000 can allocate 3072.
- Setup allows up to eight threads and respects known effective logical CPU capacity. CPU and full GPU are the two offload choices. The chat loop requests up to 512 generated tokens, and the grounding rules plus the comparison add about 2.3 KB of prompt text. A 1024-token context can report context overflow for a chat request.

## 4. Run the desktop app (Windows)

The Qt Quick desktop app is optional and builds only with `F1_BUILD_GUI=ON`. It needs the Qt 6.8 LTS kit for MSVC (`msvc2022_64`) with the Quick, Quick Controls 2, Svg, Concurrent and Test modules; the default kit selection includes all of them. Point `F1_QT_DIR` at the kit for the configure step only:

```powershell
$env:F1_QT_DIR = 'C:\Qt\6.8.3\msvc2022_64'
cmake --preset windows-msvc-gui
cmake --build --preset windows-msvc-gui
ctest --preset windows-msvc-gui
```

After every link, the build runs the kit's `windeployqt` (`--qmldir src/gui/qml --no-translations --no-system-d3d-compiler`). The Qt runtime is copied next to the executable, so `build\windows-msvc-gui\src\gui\Release` runs without Qt on `PATH` and without `F1_QT_DIR`. Configure with `-DF1_GUI_DEPLOY=OFF` to skip this step. The Microsoft Visual C++ runtime is not copied; it is already present wherever Visual Studio or the VC++ Redistributable is installed.

Start the app in any of these ways:

```powershell
.\scripts\run-gui.ps1                                          # from the repository root
.\build\windows-msvc-gui\src\gui\Release\f1_pulse_gui.exe      # from any directory
```

You can also double-click `f1_pulse_gui.exe` in Explorer.

The interface font, Inter, is part of the source tree: `src/gui/fonts/InterVariable.ttf` under the SIL Open Font License (`src/gui/fonts/OFL.txt`). It is compiled into the executable, so nothing has to be installed. If it cannot be loaded, the app logs a warning and uses the system font. The icons are SVG files in `src/gui/qml/assets/`; `windeployqt` copies the `qsvg` image plugin that draws them.

```
f1_pulse_gui [path/to/model.gguf] [--race <dir>]
```

- **Model:** the default is `model\Llama-3.2-3B-Instruct-Q4_K_M.gguf`. A positional GGUF path overrides it.
- **Race:** the default is `data\raw\tracinginsights\2024\British Grand Prix\Race`. `--race <dir>` overrides it.
- **Lookup:** the defaults do not depend on the working directory. The app searches upward from the executable's folder for `model\Llama-3.2-3B-Instruct-Q4_K_M.gguf` and for the Race directory. If not found, it uses the source tree it was built from. Paths given on the command line are relative to the working directory.
- **Settings:** stored in `%APPDATA%\F1Pulse\F1Pulse.ini`. A model path given on the command line becomes the stored choice. A relative model path in the settings resolves from the executable's folder first, then from the repository root of a development build. An unreadable or out-of-range value falls back to its default, and the app shows a "Settings reset" notice.
- **Errors:** missing or invalid race data shows a card with the folder and the loader's reason; place the files and restart. A model that is missing, unsupported or too large for the free RAM shows a card in the chat with the full path and a way to choose another file. The telemetry view works without a model. A usage error opens a message box.

The race loads first and shows HAM vs VER lap 3. The model loads in the background. Model changes in Settings apply through "Apply and reload model".

Closing the window stops a running answer and unloads the model behind a "Closing…" overlay. During a model load it waits for the load to finish, because llama.cpp cannot interrupt it. While the model is still reading the prompt, the stop takes effect only after that step, which can take about 10 s on a CPU.

## Optional GPU build (Vulkan)

The backend is chosen at **build time**. A Vulkan build can propose full offload when ggml exposes one verified dedicated device with trustworthy free VRAM and both RAM and VRAM budgets fit. Shared memory, ambiguous device identity, or unavailable memory readings lead to CPU mode. The Vulkan check matches the ggml device by PCI identity and uses the driver's memory budget extension.

Requirements: a GPU with a Vulkan driver and the **Vulkan SDK including `glslc`**.

- Windows: install the LunarG Vulkan SDK, then reopen the shell.
- Ubuntu: `sudo apt install libvulkan-dev glslc` (not verified).

```powershell
cmake --preset windows-msvc-vulkan
cmake --build --preset windows-msvc-vulkan
```

The first Vulkan build is slow because hundreds of shaders are compiled.

To check that the GPU is used, run `f1_pulse.exe 2> run.log` and look in `run.log` for the detected Vulkan device and the number of layers offloaded to it.

**Windows path-length problem.** The Vulkan build creates very deep folders. MSBuild may fail with `The C compiler ... is not able to compile a simple test program` and `MSB6003 ... DirectoryNotFoundException` even though the compiler is fine. The fix is a short build folder. Create `CMakeUserPresets.json` in the project root (it is git-ignored). Its `version` must equal the one in `CMakePresets.json`:

```json
{
  "version": 3,
  "configurePresets": [
    { "name": "wvk", "inherits": "windows-msvc-vulkan", "binaryDir": "D:/b/vk" }
  ],
  "buildPresets": [
    { "name": "wvk", "inherits": "windows-msvc-vulkan", "configurePreset": "wvk" }
  ]
}
```

Then use `cmake --preset wvk` and `cmake --build --preset wvk`; the executable is in `D:\b\vk\src\cli\Release\`.

Select CUDA with `-DF1_GPU_BACKEND=CUDA`. The configurator uses CPU mode when it cannot verify dedicated GPU memory. For macOS builds, `-DF1_GPU_BACKEND=METAL` selects Metal. Model startup on macOS is unsupported because the configurator cannot determine effective available RAM.

## Troubleshooting

| Symptom | Fix |
|---|---|
| `Could not use disabled preset` | The preset belongs to another OS. Run `cmake --list-presets`. |
| `llama.h` or llama.cpp sources not found | Submodule is missing: `git submodule update --init --recursive`. |
| `cmake` or `ctest` missing or the wrong version on Windows | Open the VS 2026 Developer PowerShell. Run `Get-Command cmake,ctest` to check the resolved tools, then check both versions. |
| `Visual Studio 18 2026` missing from `cmake --help` | Use CMake 4.2 or newer. If CMake lists the generator but cannot find the instance, check the VS 2026 C++ workload and Windows SDK in Visual Studio Installer. |
| `gcc`, `g++`, `cmake`, `ctest`, or `ninja` missing in Ubuntu | Install `build-essential`, `cmake`, and `ninja-build` in the Ubuntu WSL2 distribution used for the build. |
| Model not found | Put the `.gguf` into `model/` or pass its path as an argument. In the desktop app, choose the file in Settings. |
| Desktop app icons are blank | The `qsvg` plugin is missing next to the executable (`imageformats\qsvg.dll`). Rebuild with `F1_GUI_DEPLOY=ON`, or run `windeployqt` on the executable. |
| Setup reports insufficient RAM, or the process is killed while loading | Try a smaller model. If you control the container or WSL2 memory limit, check the effective limit and current usage. |
| Vulkan configure stops with a message about the SDK | Install the Vulkan SDK and make sure `glslc` is available. |
| Vulkan build fails with `MSB6003` / "compiler broken" | Path too long, see the section above. |
| Vulkan model load runs out of GPU memory | Reconfigure and select CPU mode if the RAM budget fits, or use a smaller model. |
| Garbled characters in the console | Use a font with Cyrillic support. The program already switches the Windows console to UTF-8. |
| Cache refers to a different build environment | Check which preset and build directory you selected. Use an independent directory for each environment. |

## Other commands

| Command | Purpose |
|---|---|
| `cmake --list-presets` | presets available on this OS |
| `cmake --preset <name> --fresh` | recreate the cache and `CMakeFiles/` in the selected build directory (CMake 3.24+) |
| `cmake --build --preset <name> --parallel 8` | build with 8 jobs |
| `cmake --build --preset <name> --verbose` | print full compiler commands |
| `ctest --preset <name> --no-tests=error --output-on-failure` | fail when no tests run and show output of failing tests |

## Formatting and new modules

`.clang-format` defines the style. The scripts format only `src/`, never `third_party/`:

```sh
scripts/format.sh            # or --check
```

```powershell
.\scripts\format.ps1         # or -Check
```

To add a module, create `src/<name>/CMakeLists.txt`:

```cmake
f1_add_module(<name>
    SOURCES MyFile.cpp
    PRIVATE_DEPS f1::textstream)
```

and add `add_subdirectory(<name>)` to `src/CMakeLists.txt`. Unit tests in `src/<name>/tests/` are picked up automatically.

Configurator and CLI setup tests live under `tests/configurator/` and `tests/cli/`, with separate unit and integration sources. `tests/CMakeLists.txt` registers both directories when `F1_BUILD_TESTS` is enabled. Check formatting for these sources directly with `clang-format --style=file --dry-run --Werror`.
