# Live Dictate for Windows

A Windows sibling of [Live Dictate](https://github.com/amx-community/live-dictate) (macOS): local Russian and
English dictation, transcription of audio files with speakers, and Russian read-aloud on the CPU, with
[audio.cpp](https://github.com/amx-community/audio.cpp) linked into one exe. No cloud, no GPU, no LLM; the internet
is used only to download the models.

- **Dictation without streaming.** A tray app. Hold the dictation key (**F12** by default; Right Alt, Right Ctrl,
  Caps Lock or another non-typing key in Settings), speak, release: the whole utterance is recognized and the text
  is inserted into the focused window (clipboard + Ctrl+V; the previous clipboard comes back, and the dictated text
  is kept out of Win+V history). Hold, toggle, or hold with a double tap for hands-free; Esc cancels.
- **Two recognition models.** GigaAM-v4 (Russian and English, the default) and GigaAM Multilingual-v2 (21
  languages, with a speech-language hint). Punctuated (e2e) or raw output, hotwords.
- **Replacements.** The macOS app's table for Russian IT speech («пул реквест» → pull request), your own rules with
  TSV import/export, optional filler removal.
- **My Recordings** (off by default): the last 100 dictations with their audio, searchable, playable and
  re-transcribable with the other model.
- **Transcribe a File.** Any audio file Windows can decode (WAV, MP3, FLAC, M4A/AAC, WMA, …), optionally with
  speakers ("who said what") through NVIDIA's Nemotron 3 Diarization. Copy, or save as `.txt` / `.md`.
- **Read a text file aloud** with GigaEdge TTS (Russian) into a WAV.
- **English and Russian UI**, following Windows' display language unless chosen in Settings.
- **Command line** for tests and scripts, through the same engine code: `asr <audio file> [--speakers]`,
  `say <in.txt> <out.wav>`, `download`.

Not here (see "Known gaps"): streaming and live preview, phrase fixes, meetings, an installer, a signed exe.

![Settings, General](docs/screenshots/settings-general-en.png)

## Download

[Releases](https://github.com/amx-community/live-dictate-win/releases): `live-dictate-win-<version>-x64.zip` and
its SHA-256. The zips are built by GitHub Actions (`.github/workflows/release.yml`) from the release tag, with the
official LLVM release (pinned version and checksum) and audio.cpp at the commit pinned in
`scripts/fetch-audiocpp.bat`; the build checks that the `optimized_v1` kernels and their AMX tier are compiled in.


## Use

1. Unzip `live-dictate-win-<version>-x64.zip` anywhere (the exe and `libomp.dll` must stay together).
2. Run `live-dictate-win.exe`. A microphone icon appears in the tray (it may sit in the overflow, `^`). The first
   start opens a welcome window: pick the microphone and download one recognition model (GigaAM-v4, 271 MB, or
   Multilingual-v2, 868 MB); the others are in Settings › Models.
3. Put the cursor where the text should go, hold the dictation key, speak, release. The icon turns red while
   recording and amber while recognizing. The dictation key is taken over by the app while it runs (it does not
   reach other programs).

Windows must allow desktop apps to use the microphone (Settings › Privacy & security › Microphone).

The tray menu: status, **Transcribe a File…**, **My Recordings…**, **Read a Text File Aloud…**, **Settings…**,
**Open Log**, **Quit**. While a model downloads, its progress is a menu item; clicking it cancels the download.

| | |
|---|---|
| ![Welcome window](docs/screenshots/first-launch-en.png) | ![Tray menu](docs/screenshots/tray-menu-ru.png) |
| ![Download cancelled](docs/screenshots/first-launch-cancel-ru.png) | ![Download resumed](docs/screenshots/first-launch-resume-ru.png) |

### Settings

| Tab | What is there |
|---|---|
| General | Dictation key: a list (Right Ctrl, Right Alt, Right Shift, Caps Lock, Scroll Lock, Insert, Pause, F1-F24) or **Press a key to use…**; keys that type, Enter, Tab, Backspace, Space, Esc, the Windows keys and the left modifiers are refused with the reason. Mode: hold to talk; toggle; hold to talk with a double tap (a tap under 0.3 s, the second within 0.4 s) for hands-free until the next press. Esc cancels a recording. Space between dictations. Interface language (System, English, Russian). Start with Windows. Microphone (the system default or a chosen one; while the chosen one is unplugged, the default is used and the choice is kept). |
| Recognition | Model (GigaAM-v4 or Multilingual-v2), speech language for Multilingual-v2 (automatic, Russian + English, or one of 21), output (e2e: punctuation and capitals; raw), hotwords (comma-separated, from the next dictation). A model that is not downloaded is never replaced by another one: dictation says so and points to Models. |
| Models | GigaAM-v4, GigaAM Multilingual-v2, Nemotron 3 Diarization, GigaEdge TTS: size and state; Download (with progress), Cancel, Use, Delete, Open folder. |
| Replacements | Built-in IT table (178 rules), terms that are also ordinary words (27 rules, off by default), your rules (a rule for the same words wins over a built-in one; switch, add, remove, Import/Export TSV), filler removal with two editable lists. |
| Recordings | Keep recordings (last 100, off by default), My Recordings, Open folder, Delete All Recordings. |

The settings are in `HKCU\Software\LiveDictateWin`, your replacement rules in
`%LOCALAPPDATA%\LiveDictateWin\replacements.tsv`; "Start with Windows" is the `HKCU\…\CurrentVersion\Run` value
itself. Every window works from the keyboard (Tab, Ctrl+Tab between tabs, Esc closes).

| | |
|---|---|
| ![Recognition](docs/screenshots/settings-recognition-ru.png) | ![Models](docs/screenshots/settings-models-en.png) |
| ![Replacements](docs/screenshots/settings-replacements-en.png) | ![Recordings](docs/screenshots/settings-recordings-ru.png) |

### Hotkey

The key is read by a low-level keyboard hook and stored as a virtual key with its extended flag, never as a
character, so it works in every keyboard layout. The key, its auto-repeats and its release are swallowed: Right Alt
does not open a window's menu or move the focus, and the phantom Left Ctrl that Windows sends before Right Alt on
AltGr layouts (German, Polish, …) is swallowed with it, so Ctrl never stays stuck. The hook is installed again after
the session is unlocked or the machine resumes. The keystrokes the app sends itself (Ctrl+V) are marked and ignored
by the hook.

### Space between dictations

As in the macOS app: a dictation gets a leading space only when it continues the previous one — the same program,
the previous text does not end in a space, and since the previous dictation began there was no Enter, Tab, Esc,
arrow, Home/End/Page Up/Page Down, no Ctrl/Alt/Win shortcut and no mouse click outside this app. A recognized text
has no trailing space. The reason is written to the log and to the recording (`different_app`,
`same_app_continuation`, `reset_by_input`, …).

### Models

The Models tab downloads one model at a time, through `<file>.part`: a cancelled or interrupted download resumes
where it stopped (HTTP Range); the file is checked for size and SHA-256 before it is moved into place. Delete
follows the macOS app's rules: deleting the dictation model asks for confirmation and says that dictation stops
until it is downloaded again or another one is chosen; deleting the speaker model switches Speakers off; a model
that is downloading, recording, transcribing or reading aloud cannot be deleted until it finishes.

### Replacements and fillers

The transcript goes through the replacement table (whole words, case-insensitive, ё = е, several words across
spaces or one hyphen) and then, when switched on, filler removal (at a sentence start: «ну», «вот», «типа», …;
hesitations anywhere: «э», «ээ», «эмм», …; a word said twice). The same cleanup applies to dictation,
re-transcription and Transcribe a File. The TSV format: `from<TAB>to` per line, `#` starts a comment, a third
column `off` disables the rule; UTF-8 with or without BOM, CRLF or LF.

### My Recordings

With Settings › Recordings › Keep recordings on, each dictation is kept as
`%LOCALAPPDATA%\LiveDictateWin\recordings\<UTC time>-<id>\audio.wav` (16 kHz mono) and `record.json` (what was
typed, how it was recognized, the model, the program, the leading-space reason) — the macOS app's layout. The last
100 are kept; turning the switch off keeps the recordings already there. My Recordings lists them with search (text
and program), plays the audio, copies the text, deletes, and re-transcribes with either model (the result is added
to the record, the original stays).

![My Recordings](docs/screenshots/my-recordings-ru.png)

### Transcribe a File

**Transcribe a File…** in the tray menu: Choose a File or drop one on the window. The file is decoded by Media
Foundation (our own reader for plain WAV), recognized in chunks with the selected model and settings, and shown
with times (`[mm:ss] text`). With **Speakers** on (it downloads Nemotron 3 Diarization, 107 MB, on first use), the
diarizer says who spoke when, each recognized word goes to the voice whose turns cover it, and consecutive words
of one voice become one replica: `[00:05] B: …`. Up to 8 voices, labelled A, B, … in order of appearance (the macOS
app's attribution rules). Copy, Save As (`.txt` UTF-8 with BOM, or `.md`), Cancel.

| | |
|---|---|
| ![Transcribe a File](docs/screenshots/transcribe-en.png) | ![Расшифровать файл](docs/screenshots/transcribe-ru.png) |

### Pasting into an elevated window

Windows does not let a normal program type into a program that runs as administrator. When the focused window
belongs to an elevated process, the text is left on the clipboard and a notice says to press Ctrl+V.

### Read aloud

**Read a Text File Aloud…** (or a `.txt` dropped on `live-dictate-win.exe`, or `live-dictate-win.exe file.txt`)
downloads GigaEdge TTS on first use (212 MB with its dictionaries) and writes `file.wav` (16-bit PCM, 24 kHz, mono)
next to `file.txt`, replacing an older one. The text is UTF-8 (with or without BOM), UTF-16 with BOM, or, if it is
not valid UTF-8, the system ANSI code page (Notepad's "ANSI", e.g. windows-1251). It is split into sentences
(at `. ! ? …`, line breaks that end a sentence, paragraphs; hard-wrapped lines are joined; a sentence over 300
characters is cut at a clause mark or a space) and each sentence is one synthesis request, with pauses of 500 ms
after a sentence, 150 ms after a cut and 900 ms after a paragraph.

### Command line

```
live-dictate-win.exe asr <audio file> [--speakers] [--model v4|multilingual] [--language L|auto] [--raw]
                     [--words] [--turns] [--plain] [--no-replacements] [-o FILE] [--repeat N] [--threads N] [--impl X] [-v]
live-dictate-win.exe say <in.txt> <out.wav> [--voice female|male] [--threads N] [--amx] [--conv1d X] [-v]
live-dictate-win.exe download [asr|multilingual|speakers|tts|all]
live-dictate-win.exe --help | --version
```

- `asr` reads any audio file Windows decodes and prints `[mm:ss.s - mm:ss.s] text` lines on stdout (with
  `--speakers`: `[mm:ss] A: text` replicas; `--plain`: the text only; `--words`: word times and confidences;
  `--turns` with `--speakers`: the diarizer's raw turns, start and end sample at 16 kHz, voice, confidence)
  and the timings on stderr:
  `audio 600.00 s (16000 Hz, 1 ch) | decode 0.034 s | load 0.191 s | recognize 6.536 s (x92 real time) | speakers 12.244 s, 6 voices | GigaAM-v4, e2e, 16 threads | peak memory 0.77 GB (commit 0.50 GB)`.
  The model, speech language, output and replacements default to the app's settings. `-o FILE` writes UTF-8
  through a temporary file. `--repeat N` recognizes N times in one process and prints each time.
- `say` writes the WAV and prints the sentence count, speech length, synthesis time and its real-time factor.
- A missing model is downloaded first (`--no-download` refuses instead). `-v` shows the engine log (the chosen
  kernels, e.g. `CPU: optimized_v1 isa=avx512+amx`).
- The exe is a GUI-subsystem program: in a pipe, a redirect, PowerShell capture or ssh the output is normal; typed
  in an interactive `cmd` window, the prompt comes back before the output appears (use `start /wait` or a pipe).
- Status: 0 done, 1 failed, 2 usage error.
- Environment: `LDW_MODELS_DIR` (another models folder), `AUDIOCPP_AMX=0` (every AMX path off),
  `GGML_OPTIMIZED_AMX=0` (only optimized_v1's AMX tier off).

## Model files

The same files, revisions and checksums as the macOS app, downloaded into `%LOCALAPPDATA%\LiveDictateWin\models`
through `<file>.part` (resumed with HTTP Range), checked for size and SHA-256 before they are moved into place:

| | file | size | source (pinned revision) | SHA-256 |
|---|---|---|---|---|
| recognition | `gigaam-v4-rnnt-q8_0.gguf` | 270,912,032 | [amx-community/GigaAM-v4-GGUF](https://huggingface.co/amx-community/GigaAM-v4-GGUF) `395373af` | `14ad051b…be53` |
| recognition, 21 languages | `gigaam-multilingual-v2-rnnt-q8_0.gguf` | 867,834,368 | [audio-cpp/audio.cpp-gguf](https://huggingface.co/audio-cpp/audio.cpp-gguf) `6ce7ba8b` | `8f513253…9d3f` |
| speakers | `nemotron-3-diarization-q8_0.gguf` | 106,675,136 | [audio-cpp/Nemotron-3-Diarization-GGUF](https://huggingface.co/audio-cpp/Nemotron-3-Diarization-GGUF) `647d39fe` | `9a737455…6d0b` |
| speech | `gigaedge-tts-f16.gguf` | 207,949,472 | [amx-community/GigaEdge-TTS-GGUF](https://huggingface.co/amx-community/GigaEdge-TTS-GGUF) `77a0cda3` | `0017363f…d770` |
| dictionary ('ё') | `gigaedge-tts-text-ru\yo.dict` | 732,419 | [ai-sage/GigaEdge-Models](https://huggingface.co/ai-sage/GigaEdge-Models/tree/main/tts/model/text/ru) `d73a095e` | `2d7af547…c52e` |
| dictionary (numbers) | `gigaedge-tts-text-ru\morph.dict` | 3,473,259 | same | `20aa9dcf…4380` |

The dictionaries are passed to the engine as `gigaedge_tts.text_data_path`. GigaAM-v4, GigaAM Multilingual-v2 and
GigaEdge TTS are MIT (Sber); Nemotron 3 Diarization is OpenMDW-1.1 (NVIDIA); the two dictionaries are CC BY-SA 4.0 and are downloaded unchanged from the original repository, never
bundled. See `THIRD-PARTY-NOTICES.txt`.

## How it uses the CPU

One exe for any x86-64 CPU with AVX2 (Haswell, 2013, or newer):

- audio.cpp is built without `-march=native`: ggml's baseline kernels are AVX2.
- The fast paths are chosen at run time: GigaAM runs with audio.cpp's `optimized_v1` implementation (its kernels
  have AVX2, AVX-512 and AMX-INT8 tiers, picked by CPUID), GigaEdge's direct Conv1d kernels pick AVX2 or AVX-512.
  If `optimized_v1` is unavailable, the default implementation runs. Nemotron 3 Diarization runs on the default
  implementation.
- Threads: the physical cores by default (`--threads N` on the command line); the OpenMP pool is limited to the
  same number on every thread that runs the engine.
- AMX: Windows enables the AMX tile state by itself (XCR0 bits 17/18); the app's audio.cpp branch checks XCR0
  where Linux asks the kernel (`arch_prctl`). GigaEdge's AMX-BF16 convolutions stay opt-in (`say --amx`), as in
  audio.cpp, because they are not bit-exact with the F32 path.

### Measured

Machine: Xeon Gold 5412U, Windows 11 VM, 16 vCPU (the physical CPU is shared with other VMs, which were running;
times are medians of 3 interleaved runs, 16 threads).

Recognition time is the model run only (the model is already loaded); a whole `asr` process adds about 0.3 s
(load 0.02-0.07 s, session 0.2 s, process start).

Measured with 0.1 (engine branch `win-amx`), GigaAM-v4 Q8_0, Russian speech:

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

Measured with 0.1, GigaEdge TTS, F16, a 1232-character Russian text (16 sentences, 81 s of speech):

| Switch | Synthesis | RTF |
|---|---:|---:|
| default: direct Conv1d kernels, F32 | 2.07 s | 0.026 |
| `say --amx` (AMX-BF16 convolutions) | 1.76 s | 0.022 |
| `say --conv1d off` (ggml im2col path) | 7.81 s | 0.096 |
| `say --amx` with `AUDIOCPP_AMX=0` | 2.01 s | 0.025 |

`--amx` with `AUDIOCPP_AMX=0` writes a WAV byte-identical to the default one. The `--amx` WAV is not bit-exact; read
back with GigaAM it gives the same text as the default WAV except one punctuation mark. Loading GigaEdge takes
0.25 s plus 0.25 s for the session.

Measured with 0.2 (engine branch `win-amx-2`), whole `asr` processes, single runs; the same 60-second clip and
10-minute file (one Russian narrator with several short quoted speakers). The host was busier than for the 0.1
tables: the same 16-thread GigaAM-v4 run on the 10-minute file took 4.2-4.3 s earlier in the evening and 6.5 s
during the Multilingual-v2 run, so compare the rows within one block only.

| 10-minute file, 16 threads | Recognize | Speakers | Peak working set | Peak commit |
|---|---:|---:|---:|---:|
| GigaAM-v4 | 4.31 s (x139) | | 0.77 GB | 0.50 GB |
| GigaAM-v4 `--speakers` | 4.33 s | 8.86 s, 6 voices | 0.77 GB | 3.45 GB |

Later, with the host busier:

| | 60 s clip | 10 min | Peak working set (10 min) |
|---|---:|---:|---:|
| GigaAM-v4 | | 6.48 s (x93) | 0.77 GB |
| GigaAM Multilingual-v2, `--language ru` | 1.57 s (x38) | 22.7 s (x26) | 2.01 GB |
| GigaAM-v4 `--threads 4` | | 11.6 s | 0.76 GB |
| GigaAM-v4 `--threads 4 --speakers` | | 14.9 s + speakers 32.9 s | 0.76 GB (commit 3.44 GB, before the fix below) |

- Speakers costs about twice the recognition time.
- The 3.45 GB of commit in the tables above came from the diarizer's engine defaults, not from its work: audio.cpp
  gives each of the model's three ggml contexts (tensor and graph metadata; weights and activations have their own
  buffers) 1 GiB, and on Windows the C runtime's aligned malloc commits it all, where Linux and macOS only reserve
  the pages nobody touches. Those contexts hold 0.12, 1.9 and 40.3 MiB whatever the file's length. The app now
  sizes them (`nemotron_3_diar.weight_context_mb` 16, `graph_arena_mb` 64). Same runs after that, 16 threads,
  three interleaved rounds each, a busier host:

  | `asr --speakers` | Speakers before / after | Peak working set | Peak commit before / after |
  |---|---:|---:|---:|
  | 10-minute file | 12.0-12.3 s / 12.2-12.4 s (one noisy 15.5 s) | 0.77 GB | 3.45 / 0.50 GB |
  | two-voice dialogue, 31 s | 1.09-1.16 s / 1.14-1.57 s | 0.61 GB | 3.39 / 0.34 GB |

  The output, raw turns included (`--turns`: start, end, voice, confidence to six digits), is byte-identical before
  and after; 0.50 GB is the recognition's own peak, the diarizer now stays under it.
- In the app (Transcribe a File, the same file, Speakers on, GigaAM-v4 already loaded for dictation), the 0.2.0
  release zip: "10:00 of audio recognized in 4.2 s · 6 voices in 8.4 s"; private bytes 314 MB before the run, peak
  769 MB, 315 MB after it (before the change above the peak was 3.54 GB).
- A two-voice dialogue (two TTS voices taking six turns, 31 s): the replicas alternate A/B exactly at every turn.
- `--threads 4`: CPU time / wall time 3.9 (the OpenMP pool limited), 16 threads: 14. The text is byte-identical
  for 4 and 16 threads.
- Dictation: 6-second phrases are recognized in 0.19-0.20 s with GigaAM Multilingual-v2 selected.

## Build

Needs Windows 10/11 x64, Visual Studio 2022 or its Build Tools with the C++ workload (for the Windows SDK and the
linker environment), [LLVM](https://github.com/llvm/llvm-project/releases) (clang-cl; built and tested with 22.1.8,
`winget install LLVM.LLVM`), CMake 3.24+, Ninja, Git.

```bat
git clone https://github.com/amx-community/live-dictate-win
cd live-dictate-win
scripts\fetch-audiocpp.bat     :: audio.cpp, branch win-amx-2, pinned commit -> third_party\audio.cpp
scripts\build.bat              :: build\bin\live-dictate-win.exe and build\package\live-dictate-win-<version>-x64.zip
```

Why clang-cl: audio.cpp's `optimized_v1` kernels and the AMX paths need GCC-style target attributes and
`__builtin_cpu_supports`, which MSVC's `cl` does not have (with `cl` the build works but runs the slower default
kernels). The build uses the static C runtime, so the exe needs no Visual C++ Redistributable; OpenMP is LLVM's
`libomp.dll`, shipped next to the exe.

audio.cpp is [amx-community/audio.cpp](https://github.com/amx-community/audio.cpp) branch `win-amx-2`: the fork's
`amx` branch plus six Windows commits: the optimized_v1 AMX tier on Windows (XCR0 instead of `arch_prctl`),
XCR0 in the fork's AMX check, GigaEdge's direct and AMX Conv1d kernels built by clang-cl, compiler-rt builtins
linked automatically under clang-cl, `/W4` instead of `-Wall` (which clang-cl reads as `-Weverything`), and sentencepiece's `-fmacro-prefix-map` passed
to clang-cl through `/clang:`.
It is built from source as a CMake subdirectory (`AUDIOCPP_BUILD_C_API_STATIC`, families `gigaam_asr`,
`nemotron_3_diar` and `gigaedge_tts`, model specs compiled in) and used through its C API (`include/audiocpp.h`).

For comparisons only: `-DLDW_NATIVE_CPU=ON` builds ggml for the build machine's CPU (`/arch:AVX512` on the test
machine); that exe may not start on other CPUs.

Icons: `python3 scripts/make-icons.py` draws `res/*.ico` (standard library only). UI strings: `src/i18n.cpp`
(English and Russian side by side); `live-dictate-win.exe --l10n-check` checks them for gaps and placeholders.

## Known gaps

- No streaming and no live text: the text appears after the dictation key is released. No phrase fixes, no
  meetings mode, no LLM post-processing (all in the macOS app).
- Long files are recognized in chunks of up to about 30 s cut at pauses; a sentence cut mid-way may get a capital
  letter or a full stop at the joint.
- Tested in a Windows 11 VM through RDP (redirected microphone, keyboard-only driving): dictation into Notepad and
  Chrome with F12 and Right Alt (also under an AltGr layout), all three modes and Esc, the leading-space rules,
  every Settings tab in English and Russian, model download, cancel, resume and delete, the microphone fallback,
  autostart on/off, My Recordings with re-transcription, Transcribe a File with and without Speakers. Not yet on a
  physical microphone or a physical machine; the paste into an elevated window was not exercised (the test user is
  not an administrator).
- Not tested on a CPU without AVX-512/AMX (the run-time selection is audio.cpp's; the AVX2 baseline was the only
  build); not tested on ARM64.
- Insertion is clipboard + Ctrl+V: windows that ignore Ctrl+V (some terminals) do not get the text.
- The exe is not signed and there is no installer: SmartScreen may warn on first start.

### Known issues in 0.2.0

Found in the acceptance run of the release zip; not fixed yet.

- Settings: with the focus inside a page (for example on "Start with Windows"), Ctrl+Tab rebuilds the page and
  leaves no visible focus; the next Tab lands on Close, and Space then closes the window, so a change made just
  before may be lost. With the focus on the tab strip, Ctrl+Tab works as expected.
- First-launch window: while a model downloads, the disabled button reads "Resume" instead of "Download".
- Transcribe a File: the status line disappears after the interface language is changed.
- My Recordings: the Text column shows the leading space that was inserted between dictations.
- `--version` prints "audio.cpp live-dictate-win" instead of the engine's version or commit.

## License

MIT (`LICENSE`). Third-party components and model licenses: `THIRD-PARTY-NOTICES.txt`.

Built with [Claude Code](https://claude.com/claude-code).
