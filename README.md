# Live Dictate for Windows

A minimal Windows sibling of [Live Dictate](https://github.com/amx-community/live-dictate) (macOS): local Russian
and English dictation and Russian read-aloud on the CPU, with [audio.cpp](https://github.com/amx-community/audio.cpp)
linked into one exe. No cloud, no GPU; the internet is used once, to download the models.

- **Dictation without streaming.** A tray app. Hold **F12**, speak, release: the whole utterance is recognized by
  GigaAM-v4 and the text is inserted into the focused window (clipboard + Ctrl+V; the previous clipboard comes
  back, and the dictated text is kept out of Win+V history).
- **Read a text file aloud.** Tray menu **Read a text file aloud…**, or drop a `.txt` file on the exe: GigaEdge TTS
  (Russian, female voice) writes `<file>.wav` next to the text file.
- **Command line** for tests and scripts, through the same engine code: `asr <file.wav>` and `say <in.txt> <out.wav>`.

It is the first, minimal version: no settings window, no streaming, no live preview (see "Known gaps").

## Download

[Releases](https://github.com/amx-community/live-dictate-win/releases): `live-dictate-win-<version>-x64.zip` and
its SHA-256. The zips are built by GitHub Actions (`.github/workflows/release.yml`) from the release tag, with the
official LLVM release (pinned version and checksum) and audio.cpp at the commit pinned in
`scripts/fetch-audiocpp.bat`; the build checks that the `optimized_v1` kernels and their AMX tier are compiled in.

## Use

1. Unzip `live-dictate-win-<version>-x64.zip` anywhere (the exe and `libomp.dll` must stay together).
2. Run `live-dictate-win.exe`. A microphone icon appears in the tray (it may sit in the overflow, `^`). On first
   start it downloads GigaAM-v4 (271 MB) and says "Live Dictate is ready".
3. Put the cursor where the text should go, hold **F12**, speak, release. The icon turns red while recording and
   amber while recognizing. F12 is taken over by the app while it runs (it does not reach other programs).

Windows must allow desktop apps to use the microphone (Settings › Privacy & security › Microphone).

The tray menu: status, **Read a text file aloud…**, **Open models folder**, **Open log**, **Quit**.

### Read aloud

**Read a text file aloud…** (or a `.txt` dropped on `live-dictate-win.exe`, or `live-dictate-win.exe file.txt`)
downloads GigaEdge TTS on first use (212 MB with its dictionaries) and writes `file.wav` (16-bit PCM, 24 kHz, mono)
next to `file.txt`, replacing an older one. The text is UTF-8 (with or without BOM), UTF-16 with BOM, or, if it is
not valid UTF-8, the system ANSI code page (Notepad's "ANSI", e.g. windows-1251). It is split into sentences
(at `. ! ? …`, line breaks that end a sentence, paragraphs; hard-wrapped lines are joined; a sentence over 300
characters is cut at a clause mark or a space) and each sentence is one synthesis request, with pauses of 500 ms
after a sentence, 150 ms after a cut and 900 ms after a paragraph.

### Command line

```
live-dictate-win.exe asr <file.wav> [--threads N] [--impl auto|optimized_v1|default] [--repeat N] [-v]
live-dictate-win.exe say <in.txt> <out.wav> [--voice female|male] [--threads N] [--amx] [--conv1d X] [-v]
live-dictate-win.exe download [asr|tts|all]
live-dictate-win.exe --help | --version
```

- `asr` reads WAV (PCM 16/24/32-bit or float, any rate and channel count; converted to 16 kHz mono), prints the
  text on stdout and the timings on stderr:
  `audio 60.18 s | resample 0.001 s | load 0.018 s | session 0.190 s | recognize 0.407 s (x148 real time) | optimized_v1, 16 threads`.
  `--repeat N` recognizes N times in one process and prints each time.
- `say` writes the WAV and prints the sentence count, speech length, synthesis time and its real-time factor.
- A missing model is downloaded first (`--no-download` refuses instead). `-v` shows the engine log (the chosen
  kernels, e.g. `CPU: optimized_v1 isa=avx512+amx`).
- The exe is a GUI-subsystem program: in a pipe, a redirect, PowerShell capture or ssh the output is normal; typed
  in an interactive `cmd` window, the prompt comes back before the output appears (use `start /wait` or a pipe).
- Status: 0 done, 1 failed, 2 usage error.
- Environment: `LDW_MODELS_DIR` (another models folder), `AUDIOCPP_AMX=0` (every AMX path off),
  `GGML_OPTIMIZED_AMX=0` (only optimized_v1's AMX tier off).

## Models

The same files, revisions and checksums as the macOS app, downloaded into `%LOCALAPPDATA%\LiveDictateWin\models`
through `<file>.part` (resumed with HTTP Range), checked for size and SHA-256 before they are moved into place:

| | file | size | source (pinned revision) | SHA-256 |
|---|---|---|---|---|
| recognition | `gigaam-v4-rnnt-q8_0.gguf` | 270,912,032 | [amx-community/GigaAM-v4-GGUF](https://huggingface.co/amx-community/GigaAM-v4-GGUF) `395373af` | `14ad051b…be53` |
| speech | `gigaedge-tts-f16.gguf` | 207,949,472 | [amx-community/GigaEdge-TTS-GGUF](https://huggingface.co/amx-community/GigaEdge-TTS-GGUF) `77a0cda3` | `0017363f…d770` |
| dictionary ('ё') | `gigaedge-tts-text-ru\yo.dict` | 732,419 | [ai-sage/GigaEdge-Models](https://huggingface.co/ai-sage/GigaEdge-Models/tree/main/tts/model/text/ru) `d73a095e` | `2d7af547…c52e` |
| dictionary (numbers) | `gigaedge-tts-text-ru\morph.dict` | 3,473,259 | same | `20aa9dcf…4380` |

The dictionaries are passed to the engine as `gigaedge_tts.text_data_path`. GigaAM-v4 and GigaEdge TTS are MIT
(Sber); the two dictionaries are CC BY-SA 4.0 and are downloaded unchanged from the original repository, never
bundled. See `THIRD-PARTY-NOTICES.txt`.

## How it uses the CPU

One exe for any x86-64 CPU with AVX2 (Haswell, 2013, or newer):

- audio.cpp is built without `-march=native`: ggml's baseline kernels are AVX2.
- The fast paths are chosen at run time: GigaAM runs with audio.cpp's `optimized_v1` implementation (its kernels
  have AVX2, AVX-512 and AMX-INT8 tiers, picked by CPUID), GigaEdge's direct Conv1d kernels pick AVX2 or AVX-512.
  If `optimized_v1` is unavailable, the default implementation runs.
- AMX: Windows enables the AMX tile state by itself (XCR0 bits 17/18); the app's audio.cpp branch checks XCR0
  where Linux asks the kernel (`arch_prctl`). GigaEdge's AMX-BF16 convolutions stay opt-in (`say --amx`), as in
  audio.cpp, because they are not bit-exact with the F32 path.

### Measured

Machine: Xeon Gold 5412U, Windows 11 VM, 16 vCPU (the physical CPU is shared with other VMs, which were running;
times are medians of 3 interleaved runs, 16 threads).

Recognition time is the model run only (the model is already loaded); a whole `asr` process adds about 0.3 s
(load 0.02-0.07 s, session 0.2 s, process start).

GigaAM-v4 Q8_0, Russian speech:

| Build and switch | 60 s clip | 10 min |
|---|---:|---:|
| this exe (AVX2 baseline), AMX on (default) | 0.46 s | 4.74 s |
| this exe, `AUDIOCPP_AMX=0` | 0.67 s | 6.43 s |
| this exe, `GGML_OPTIMIZED_AMX=0` | 0.65 s | 6.27 s |
| this exe, `--impl default` (plain ggml, no `optimized_v1`) | 0.93 s | 9.86 s |
| native build for this CPU (`-DLDW_NATIVE_CPU=ON`), AMX on | 0.40 s | 4.00 s |
| native build, `AUDIOCPP_AMX=0` | 0.61 s | 6.21 s |

AMX makes recognition about 1.4x faster. The text does not change with AMX on or off (byte-identical, both builds, both
files). The portable exe and the native build differ in 3 words of 1257 on the 10-minute file (ggml's baseline
kernels round differently); plain ggml (`--impl default`) gives a slightly different text too.

GigaEdge TTS, F16, a 1232-character Russian text (16 sentences, 81 s of speech):

| Switch | Synthesis | RTF |
|---|---:|---:|
| default: direct Conv1d kernels, F32 | 2.07 s | 0.026 |
| `say --amx` (AMX-BF16 convolutions) | 1.76 s | 0.022 |
| `say --conv1d off` (ggml im2col path) | 7.81 s | 0.096 |
| `say --amx` with `AUDIOCPP_AMX=0` | 2.01 s | 0.025 |

`--amx` with `AUDIOCPP_AMX=0` writes a WAV byte-identical to the default one. The `--amx` WAV is not bit-exact; read
back with GigaAM it gives the same text as the default WAV except one punctuation mark. Loading GigaEdge takes
0.25 s plus 0.25 s for the session.

## Build

Needs Windows 10/11 x64, Visual Studio 2022 or its Build Tools with the C++ workload (for the Windows SDK and the
linker environment), [LLVM](https://github.com/llvm/llvm-project/releases) (clang-cl; built and tested with 22.1.8,
`winget install LLVM.LLVM`), CMake 3.24+, Ninja, Git.

```bat
git clone https://github.com/amx-community/live-dictate-win
cd live-dictate-win
scripts\fetch-audiocpp.bat     :: audio.cpp, branch win-amx, pinned commit -> third_party\audio.cpp
scripts\build.bat              :: build\bin\live-dictate-win.exe and build\package\live-dictate-win-<version>-x64.zip
```

Why clang-cl: audio.cpp's `optimized_v1` kernels and the AMX paths need GCC-style target attributes and
`__builtin_cpu_supports`, which MSVC's `cl` does not have (with `cl` the build works but runs the slower default
kernels). The build uses the static C runtime, so the exe needs no Visual C++ Redistributable; OpenMP is LLVM's
`libomp.dll`, shipped next to the exe.

audio.cpp is [amx-community/audio.cpp](https://github.com/amx-community/audio.cpp) branch `win-amx`: the fork's
`amx` branch plus five Windows commits: the optimized_v1 AMX tier on Windows (XCR0 instead of `arch_prctl`),
XCR0 in the fork's AMX check, GigaEdge's direct and AMX Conv1d kernels built by clang-cl, compiler-rt builtins
linked automatically under clang-cl, and `/W4` instead of `-Wall` (which clang-cl reads as `-Weverything`).
It is built from source as a CMake subdirectory (`AUDIOCPP_BUILD_C_API_STATIC`, families `gigaam_asr` and
`gigaedge_tts`, model specs compiled in) and used through its C API (`include/audiocpp.h`).

For comparisons only: `-DLDW_NATIVE_CPU=ON` builds ggml for the build machine's CPU (`/arch:AVX512` on the test
machine); that exe may not start on other CPUs.

Icons: `python3 scripts/make-icons.py` draws `res/*.ico` (standard library only).

## Known gaps

- No streaming and no live text: the text appears after F12 is released.
- The hotkey is fixed (F12); no settings window; no autostart; English UI only.
- The large model (GigaAM Multilingual-v2), speakers, meetings, recordings, replacements of the macOS app are not
  here. Read aloud has one voice in the menu (`say --voice male` on the command line) and writes WAV only.
- Not tested on a CPU without AVX-512/AMX (the run-time selection is audio.cpp's; the AVX2 baseline was the only
  build); not tested on ARM64.
- Insertion is clipboard + Ctrl+V: windows that ignore Ctrl+V (some terminals) or run elevated (UIPI) do not get
  the text. A recognized text gets a trailing space.
- Tested in a Windows 11 VM through RDP (microphone redirected): F12 dictation into Notepad with the clipboard
  restored afterwards, read-aloud from the tray menu and from a file passed to the exe; not yet on a physical
  microphone.
- The text goes to whatever window has the keyboard focus when F12 is released.
- The exe is not signed: SmartScreen may warn on first start.

## License

MIT (`LICENSE`). Third-party components and model licenses: `THIRD-PARTY-NOTICES.txt`.

Built with [Claude Code](https://claude.com/claude-code).
