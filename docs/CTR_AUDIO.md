# 3DS audio: the DSP at a high level

Milestone 1's audio part (docs/CTR_RUNTIME.md). The 3DS plays sound on a DSP running firmware the title uploads
(`LoadComponent`). We never run that firmware: `dsp::DSP` accepts it and the runtime does what it does each audio frame
in C++. Behaviour follows Zakuro's DSP (fearkov, MIT, notice in `THIRD_PARTY_NOTICES.md`), the runtime whose traces
ours are compared with; structure layouts from 3dbrew.org ("DSP Memory Region").

| File | What |
|---|---|
| `src/ctr/audio/dsp_hle.*` | the firmware: shared regions, 24 voices, three mixes, the final frame. No runtime, no SDL: `unit_test_ctr_audio` drives it alone |
| `src/ctr/runtime/dsp.cpp` | the `dsp::DSP` service (pipes, semaphore, interrupt events, LoadComponent) and `Runtime::AudioFrame` |
| `tools/personarm_ctr/main.cpp` | `run --mute`, `run --dump-audio <wav>`, and the speakers through SDL3 when built with `PRM_WITH_SDL3` |

## The handshake

1. The title writes 0 (initialize) to the audio pipe (2). The firmware answers on the same pipe with 15 DSP word
   addresses: frame counter 0xBFFF, source configurations 0x9E92, source statuses 0x8680, ADPCM coefficients 0xA792,
   DSP configuration 0x9430, DSP status 0x8400, final samples 0x8540, intermediate mix samples 0x9492, compressor
   0x8710, debug 0x8410, and five more. Every state change (initialize, shut down, wake, sleep) signals the semaphore
   event and the interrupt events.
2. The title converts each address twice (`ConvertProcessAddressFromDspDram`, `0x1FF00000 + word * 2 + 0x40000`): every
   structure exists in **two regions**, 0 at 0x1FF50000 and 1 at 0x1FF70000.
3. Each audio frame (160 samples at 32,728 Hz, 4.89 ms, `kCyclesPerAudioFrame`) the title fills one region, bumps that
   region's **frame counter** (the last halfword, 0x1FF57FFE / 0x1FF77FFE) and signals the DSP. The firmware reads the
   region with the newer counter (0xFFFF wrapping to 0 counts as older) and writes its answers (voice statuses, the
   final samples, the intermediate mixes for the title's effects) to the other one, which the title reads while it
   fills that one next. The title writes the counters; the firmware only reads them.
4. Then the firmware signals the semaphore event and the interrupt events; `GetSemaphore` reports the mask
   `SetSemaphoreMask` gave as satisfied. The sound thread (thread6 in SMT IV) does one update per interrupt.

## One audio frame (`audio::Dsp::Tick`)

- **Voices (24).** A configuration's dirty word says which fields changed; each is taken in and the word cleared:
  reset, enable, sync count, rate (a float, input samples per output sample), interpolation, ADPCM coefficients,
  gains (3 mixes x 4 channels, faded over the frame when they change), simple and biquad filters, format (PCM8, PCM16,
  ADPCM; mono or stereo), the embedded buffer, the play position, and the four buffer-queue slots.
- **Buffers.** The lowest id waiting plays next; a looping one stays queued and starts again from its beginning; a
  buffer running out on the frame's last sample is followed on from the next frame's first. ADPCM (GC style, 8-byte
  frames of 14 samples) is decoded when a buffer starts, from its own history or the one the last buffer left.
  Samples are read by physical address from FCRAM or VRAM; missing memory plays silence.
- **Status** (12 bytes a voice): enabled, buffer started, sync count, play position at the frame's start, the buffer
  playing and the one that finished. Out of buffers, a voice switches itself off and reports its last buffer; a
  title waits on that to know a sound is over.
- **Mixes.** Each voice adds to the three intermediate mixes (front left/right, back left/right). Mix 0 goes straight
  to the output; mixes 1 and 2 (the aux buses) go to the title when it enables them, and what it made of the previous
  frame's comes back: **reverb and delay are the title's own code**, not the firmware's. Master and aux return volumes,
  stereo or mono (surround comes out as stereo), clamped to 16 bits, written to the final samples.
- **Output.** `Runtime::audio_out` (stereo, 32,728 Hz, at most a second kept). `personarm_ctr run` writes it to a WAV
  with `--dump-audio` and, built with SDL3 and without `--mute`, queues it on an SDL audio stream, which resamples to
  the device's rate (the same SDL setup as the PS1 host's); the run is then paced by the sound, a tenth of a second
  ahead at most. A window also keeps the console's frame clock; whenever the stream holds less than 50 ms it runs
  frames without waiting until it holds that again, so a late frame eats into that lead instead of playing a gap (paced
  by the clock alone the stream held under one frame, and IV: Apocalypse's opening movie, whose decoder takes 12-20 ms
  of a 16.7 ms frame, sounded distorted in a window while its `--dump-audio` was clean). A run slower than the console
  for long still plays gaps. `--mute` opens no audio device. Test runs always pass `--mute`.

Not done (each a `shortcut:` or a stop in the code): the AAC decoder on pipe 3 stops the run with a message (SMT IV
does not use it to the title); the firmware's polyphase interpolation plays as linear; the compressor, DSP status
and debug structures are not written; no headphone detection (always speakers). The same as Zakuro's except AAC.

## Checking it

`unit_test_ctr_audio`: ADPCM decoding (prediction, negative nibbles, a count ending mid-frame, clamping), the frame
counters (which region is newer, wrapping) and the handshake (configuration read and cleared in the newer region,
statuses in the other), voices mixed (two voices at their gains, a buffer ending mid-frame and the voice switching
off, looping, master volume, mono output, PCM8 at twice the rate).

With `--trace` each audio frame logs `dsp: tick, frame counters A / B, reading region N` (Zakuro's line, so the two
traces line up) and `dsp: voice N on/off` when a voice changes.

To the title (3,600 frames, no input) SMT IV turns no voice on, on Zakuro as on ours: the dump is silence, as
expected. The mixer is set up (volumes 1.0, both aux buses on).

## The sound thread's divergence at call 345

docs/CTR_RUNTIME.md put thread6's first difference from Zakuro (call 345, one wait earlier into its next audio
frame) down to the silent DSP. That was not the cause. With the HLE above the trace is the same as before:
`scripts/ctr-trace-diff.sh` against Zakuro's 600 frames gives thread6 call 345, main 1361, thread3 1849 with the silent
DSP and with this one.

The cause is when the audio frames fall. Zakuro's first frame after initialize lands while the main thread is still
converting the 15 addresses; ours lands about 0.9 M cycles later, after them, so thread6 starts its loop one frame
behind and every later frame comes one loop earlier relative to the main thread. Moving only our audio frames (the
next one 100,000 to 260,000 cycles after initialize instead of where our clock puts it) makes **all 12,491** of
thread6's calls match. With a copy of Zakuro that logs its clock, run on the same library, the two clocks agree to
the cycle up to the first frame boundary (cycle 1,310,720), where Zakuro runs the last instructions before the
boundary one at a time in its interpreter and stops exactly on it, while ours runs one more block (the shortcut in
`kernel.cpp`, "goes with the interpreter") and overshoots by 70-112 cycles; that error carries on, and the idle skips before the DSP starts decide where its frames
fall from it. Charging that remainder differently without an interpreter does not reproduce Zakuro's count
(a spinning loop interpreted costs 4 cycles a turn, compiled more). So the fix is the interpreter (milestone 2), not
the DSP.
