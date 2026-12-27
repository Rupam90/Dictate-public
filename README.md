# Dictate for Windows

Dictate is a Windows tray app that transcribes English speech locally with Parakeet Unified INT8. Press **F4** to dictate into the focused text field and **Esc** to discard pending words.

## Build and run

Install Visual Studio Build Tools with Desktop development with C++ and the Windows SDK. Run the following in Windows PowerShell. The first build downloads the model, runtime and headers. Allow about 1.3 GB for model preparation. Dictation works offline after setup.

```powershell
git clone https://github.com/Rupam90/Dictate-public.git
Set-Location Dictate-public
powershell.exe -NoProfile -File .\build.ps1 -Test
.\Dictate.exe
```

## Using Dictate

A waveform icon appears in the system tray. Your microphone stays off until you start a recording. Right-click the icon to quit. Dictate does not add itself to Windows startup.

1. Click in the chat box or Codex prompt where you want the text. Select any words you want to replace.
2. Tap **F4** and release the key. Start speaking when the blue dots appear at the top center of the screen containing your focused app. They appear after the microphone starts. The bars rise and fall with your voice.
3. Words appear in small batches as you speak. Tap **F4** again and release to insert the remaining words.
4. Review the inserted text. You decide when to send it.

Press **Esc** to stop and discard the words still waiting for insertion. Text already inserted stays in place. The waveform shrinks to dots in silence and disappears when dictation finishes. It lets clicks pass through and shows no labels or timer. A recording finishes automatically after three minutes.

## Where the text goes

Dictate inserts a single line at the caret. It never presses Enter. The first batch replaces a selection in editors that support typing over a selection. Wait until the indicator closes before editing or moving the caret.

`Dictate.exe` uses the Parakeet Unified English INT8 model without encoder weight prepacking at startup. It runs the encoder on four threads with 1.92 s of retained left context, checks at 640, 832, 1,024 and 1,216 ms of audio, then every 320 ms, and keeps terminal clipboard pastes available for 300 ms. Actual delays vary with speech, model loading and processing speed.

The `-Lite` build (`Dictate-lite.exe`) lowers active CPU by running the unpacked encoder on two threads, updating every 384 ms after 1,216 ms, and holding terminal clipboard pastes for 350 ms. The `-Stage` build (`Dictate-stage.exe`) prepacks encoder weights on startup, uses four encoder threads with 2.56 s of left context, starts decoding at 768 ms and checks every 256 ms through 1,536 ms, then every 512 ms. Run only one tray version at a time so it can register F4.

All builds wait for three matching predictions (or two matches spanning at least 384 ms on slower cadences) for unfinished speech and hold back the last two words. Completed phrases need two matches, and if the remaining tail stays unchanged across three decodes spanning at least 960 ms (768 ms in `-Lite`), Dictate flushes it automatically even in room noise. During mid-recording pauses, a single trailing period is held back without using Backspace so continuing a sentence avoids a stray full stop; it is inserted with the next capitalized sentence or on F4 finish. Longer pauses (at least 2 s of quiet, or 2.5 s frozen in noise) reset the acoustic window cleanly with a 320 ms pre-speech buffer so resumed speech keeps its opening words. Stopping runs the final decode and flushes any remaining words.

Dictate defers insertion while the left mouse button or a navigation key is held. Once released, a waiting batch can go to the current caret in the same field. This may include words spoken before the move. For precise placement, stop with F4 before moving the caret and start again afterward.

Before comparing predictions, Dictate corrects a small set of phrases in `src/vocabulary.h`, including “moon sign tiny” and “rave file”. These rules can misinterpret literal phrases. They leave isolated words like “dining” and “rave” alone. Dictate does not automatically remove fillers, restarts or repeated words.

Dictate only appends new text. It tries to align revised predictions with the words already inserted. An early error can remain in the field even when a later prediction corrects it. Check the prompt before submitting.

Keep the same field focused. Dictate checks the foreground window, Windows control and, where available, the focused accessibility element. If it detects a change, it stops inserting new words. Some apps expose multiple chat boxes or terminal panes as one control. Avoid switching tabs, panes or chats mid-recording. Avoid password fields. Dictate blocks password controls it can recognize.

Standard fields receive Unicode keyboard input directly. Herdr and Windows Terminal use **Ctrl + Shift + V** with temporary clipboard text. Dictate requests exclusion from clipboard history and restores the prior plain text unless something else changes the clipboard. When the clipboard holds rich content or is unavailable, Dictate tries Unicode typing instead. Some custom editors, elevated apps, and alternate terminal keybindings can ignore simulated input.

## Local processing

Audio stays in the local recording process. The focused application receives words during recording. Dictate writes no audio or transcript files in normal use, and no terminal launches. The receiving application or third-party clipboard tools can have their own history. The recording process exits after each prompt to release model memory.

The recording process and file tests ask Windows to disable execution speed throttling for their own process. This can reduce lag on battery and may increase power use during dictation. The idle tray and system power plan stay unchanged. If Windows declines the request, Dictate continues with default scheduling.

If the waveform stays flat, check Windows Settings > System > Sound > Input. Make sure desktop apps have access under Privacy & security > Microphone. Hover over the tray icon for the shortcut or the most recent error.

## Development

Run these commands in PowerShell from this directory. Close the tray app before rebuilding the active executable.

```powershell
.\Dictate.exe --check | Out-Host
.\Dictate.exe --wav ".\sample.wav" | Out-Host
.\Dictate.exe --paced-wav ".\sample.wav" | Out-Host
powershell.exe -NoProfile -File .\build.ps1 -Parakeet -Stage -Test
powershell.exe -NoProfile -File .\build.ps1 -Parakeet -Lite -Test
```

Only the explicit file test prints live and final text to the console. Use a 16 kHz mono 16-bit signed PCM WAV of up to three minutes. Exit codes are 0 for speech, 2 for silence and 1 for invalid audio. The format check does not start recording.

The paced test feeds the file at speaking speed. It measures wall time from the start of model loading to the first simulated terminal insertion, and the delay after the last sample. It excludes process creation, microphone setup and actual clipboard delivery. The timestamps on Live lines are positions in the audio.

Run `.\tests\accuracy.ps1` in Windows PowerShell to synthesize 14 phrases with each installed English desktop voice. To compare two builds on identical clips, run `.\tests\accuracy.ps1 -Apps Dictate.exe,Dictate-stage.exe`. Each result includes the expected phrase, the simulated standard and terminal drafts, and the final prediction after phrase corrections. Add `-Fast` to test 22 phrases per voice at synthesis rate +4. Divide the sum of TerminalErrors by the sum of ReferenceWords for each build to compare word error rates. The scoring ignores case and punctuation and counts insertions, deletions and substitutions. Older binaries leave the terminal column blank. The script removes its temporary WAV on exit. These checks do not measure accuracy on your own voice.

The tests exercise the input sequence with an isolated Windows edit control, a simulated clipboard, and a mock keyboard. They also launch a worker with no target to verify early cancellation and exercise speech recognition on locally synthesized audio. To test a separate binary while Dictate is running, use `-Stage -Test`.

## Rebuilding

The default build uses Parakeet Unified INT8. The optional `-Parakeet` switch selects the same model. Close Dictate before rebuilding the active executable. Use Windows PowerShell with Visual Studio C++ x64 Build Tools and the Windows SDK installed. The build downloads missing dependencies and verifies pinned SHA-256 hashes. Running the app requires no network, Python, Node or browser.

Parakeet uses the [INT8 ONNX export](https://huggingface.co/laniakita/parakeet-unified-en-0.6b-ONNX) of [NVIDIA Parakeet Unified English 0.6B](https://huggingface.co/nvidia/parakeet-unified-en-0.6b), licensed by NVIDIA Corporation under the [NVIDIA Open Model License](https://www.nvidia.com/en-us/agreements/enterprise-software/nvidia-open-model-license/). The first build optimizes the encoder on this PC using ONNX Runtime. Allow about 1.3 GB of disk space during initial preparation. Once the prepared pair has passed testing, the original encoder.int8.onnx and encoder.int8.onnx.data can be removed. Rebuilds reuse the prepared pair when present. The worker runs on CPU and needs `ready.onnx`, `ready.data`, `decoder_joint.int8.onnx` and `vocab.txt` under `models\parakeet-unified-en-0.6b`. Regenerate the prepared pair on a different CPU or after changing the runtime by moving both ready files out of that folder before rebuilding. The tray process only checks files. The worker loads the model for each recording and exits afterward.

The Windows ONNX Runtime DLL comes from the pinned [Moonshine Voice distribution](https://pypi.org/project/moonshine-voice/0.1.6/). The included license notice is retained. The default build does not install the Moonshine engine or its models. Keep the runtime directory and model folder next to the executable.
